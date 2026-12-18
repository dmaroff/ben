#include "readline/filter.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace
{

using namespace ben::shell::readline;

// Note: a "\x" escape takes every hex digit after it, so literals are split where a hex
// digit follows one ("\x07" "after", not "\x07after").

constexpr std::string_view kPrefix = "\x1b]7777;";

struct Filtered
{
    std::string display;
    std::vector<std::string> payloads;
    // Where each message was in the whole display.
    std::vector<std::size_t> offsets;
};

Filtered filter_chunks(const std::vector<std::string_view>& chunks)
{
    MessageFilter filter;
    Filtered result;
    for (std::string_view chunk : chunks)
    {
        FilterOutput output = filter.push(chunk);
        EXPECT_EQ(output.payload_offsets.size(), output.payloads.size());
        for (std::size_t offset : output.payload_offsets)
        {
            EXPECT_LE(offset, output.display.size());
            result.offsets.push_back(result.display.size() + offset);
        }
        result.display += output.display;
        result.payloads.insert(result.payloads.end(), output.payloads.begin(), output.payloads.end());
    }
    result.display += filter.finish();
    return result;
}

// Checks the result for the whole input, for every byte on its own, and for every split
// into two chunks, so no boundary can change the outcome.
void expect_all_splits(std::string_view input, std::string_view display, const std::vector<std::string>& payloads)
{
    const Filtered whole = filter_chunks({input});
    EXPECT_EQ(whole.display, display) << "whole input";
    EXPECT_EQ(whole.payloads, payloads) << "whole input";
    // However the input is split, each message keeps its place in the output.
    const std::vector<std::size_t> offsets = whole.offsets;

    std::vector<std::string_view> bytes;
    for (std::size_t index = 0; index < input.size(); ++index)
    {
        bytes.push_back(input.substr(index, 1));
    }
    const Filtered bytewise = filter_chunks(bytes);
    EXPECT_EQ(bytewise.display, display) << "one byte at a time";
    EXPECT_EQ(bytewise.payloads, payloads) << "one byte at a time";
    EXPECT_EQ(bytewise.offsets, offsets) << "one byte at a time";

    for (std::size_t split = 0; split <= input.size(); ++split)
    {
        const Filtered two = filter_chunks({input.substr(0, split), input.substr(split)});
        EXPECT_EQ(two.display, display) << "split at " << split;
        EXPECT_EQ(two.payloads, payloads) << "split at " << split;
        EXPECT_EQ(two.offsets, offsets) << "split at " << split;
    }
}

TEST(MessageFilter, OrdinaryTextPassesThrough)
{
    expect_all_splits("plain text\r\n", "plain text\r\n", {});
}

TEST(MessageFilter, AnsiSequencesPassThrough)
{
    const std::string_view input = "\x1b[31mred\x1b[0m\x1b[2K";
    expect_all_splits(input, input, {});
}

TEST(MessageFilter, OtherOscSequencesPassThrough)
{
    const std::string_view with_bel = "\x1b]0;title\x07";
    const std::string_view with_st = "\x1b]2;title\x1b\\";
    expect_all_splits(with_bel, with_bel, {});
    expect_all_splits(with_st, with_st, {});
}

TEST(MessageFilter, MessageTerminatedByBelIsRemoved)
{
    expect_all_splits(
        "before\x1b]7777;line=6c73;point=2\x07"
        "after",
        "beforeafter", {"line=6c73;point=2"});
}

TEST(MessageFilter, MessageTerminatedByStIsRemoved)
{
    expect_all_splits("\x1b]7777;x\x1b\\", "", {"x"});
}

TEST(MessageFilter, SeveralMessagesInOneChunkAreAllRemoved)
{
    const Filtered result = filter_chunks({"a\x1b]7777;one\x07"
                                           "b\x1b]7777;two\x07"
                                           "c"});
    EXPECT_EQ(result.display, "abc");
    EXPECT_EQ(result.payloads, (std::vector<std::string>{"one", "two"}));
    // Each message's place: after "a", and after "ab".
    EXPECT_EQ(result.offsets, (std::vector<std::size_t>{1, 2}));
}

TEST(MessageFilter, EachMessageKeepsItsPlaceInTheOutputHoweverTheOutputIsSplit)
{
    // `ESC \` outside a message is ordinary output.
    constexpr std::string_view kInput = "\x1b]7777;first\x07"
                                        "out\x1b\\put\x1b]7777;second\x1b\\"
                                        "\x1b]7777;third\x07"
                                        "end";
    expect_all_splits(kInput, "out\x1b\\putend", {"first", "second", "third"});
    EXPECT_EQ(filter_chunks({kInput}).offsets, (std::vector<std::size_t>{0, 8, 8}));
}

TEST(MessageFilter, MultibyteUtf8SplitAcrossChunksIsPreserved)
{
    // "héllo ☃ 世界"
    const std::string_view input = "h\xC3\xA9llo \xE2\x98\x83 \xE4\xB8\x96\xE7\x95\x8C";
    expect_all_splits(input, input, {});
}

TEST(MessageFilter, Utf8AroundAMessageIsPreserved)
{
    // "é", a message, then "ü".
    expect_all_splits("\xC3\xA9\x1b]7777;x\x07\xC3\xBC", "\xC3\xA9\xC3\xBC", {"x"});
}

TEST(MessageFilter, MessageWithNonPrintableBytePassesThrough)
{
    const std::string_view input = "\x1b]7777;ab\x01"
                                   "cd\x07";
    expect_all_splits(input, input, {});
}

TEST(MessageFilter, MessageWithNonAsciiPassesThrough)
{
    const std::string_view input = "\x1b]7777;\xC3\xA9\x07";
    expect_all_splits(input, input, {});
}

TEST(MessageFilter, MessageInterruptedByAnotherEscapePassesThrough)
{
    const std::string_view input = "\x1b]7777;ab\x1b[0m";
    expect_all_splits(input, input, {});
}

TEST(MessageFilter, PrefixMismatchPassesThrough)
{
    const std::string_view input = "\x1b]7778;x\x07";
    expect_all_splits(input, input, {});
}

TEST(MessageFilter, EscapeRestartsASequence)
{
    expect_all_splits("\x1b]\x1b]7777;x\x07", "\x1b]", {"x"});
}

TEST(MessageFilter, MessageAtMaximumLengthIsRemoved)
{
    const std::string payload(kMaxMessageLength - kPrefix.size(), 'a');
    const std::string input = std::string(kPrefix) + payload + "\x07";
    const Filtered result = filter_chunks({input});
    EXPECT_TRUE(result.display.empty());
    EXPECT_EQ(result.payloads, std::vector<std::string>{payload});
}

TEST(MessageFilter, OverlongMessagePassesThroughUnchanged)
{
    const std::string payload(kMaxMessageLength, 'a');
    const std::string input = std::string(kPrefix) + payload + "\x07";
    const Filtered result = filter_chunks({input});
    EXPECT_EQ(result.display, input);
    EXPECT_TRUE(result.payloads.empty());
}

TEST(MessageFilter, IncompleteMessageAtEndOfStreamPassesThrough)
{
    expect_all_splits("x\x1b]7777;abc", "x\x1b]7777;abc", {});
}

TEST(MessageFilter, LoneEscapeAtEndOfStreamPassesThrough)
{
    expect_all_splits("x\x1b", "x\x1b", {});
}

// A NUL byte, which C string handling would cut off.

TEST(MessageFilter, NulBytesPassThrough)
{
    using namespace std::string_view_literals;
    const std::string_view input = "a\0b\x1b]7777;x\x07\0"sv;
    expect_all_splits(input, "a\0b\0"sv, {"x"});
}

} // namespace
