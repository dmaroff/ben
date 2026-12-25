#include "readline/line_access.hpp"

#include <gtest/gtest.h>

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <format>
#include <fstream>
#include <sstream>
#include <tuple>

#include "readline/activation.hpp"
#include "readline/filter.hpp"
#include "session_dir.hpp"
#include "shell_test_support.hpp"

namespace
{

using namespace ben::shell;
using namespace ben::shell::readline;
using namespace std::chrono_literals;
using ben::shell::testing::IntegratedBash;
using ben::shell::testing::read_file;

constexpr Clock::duration kTimeout = 2s;

// A `LineAccess` writing commands to a plain file, so tests can read back what was written,
// with the token the core would own.
struct Fake
{
    SessionDir dir = SessionDir::create().value();
    std::filesystem::path path = dir.path() / "commands";
    SessionToken token = SessionToken::generate().value();
    std::string hex{token.as_hex()};
    LineAccess line_access{path};
    // The keys sent to bash.
    std::string keys;
    KeySender sender = [this](std::string_view bytes)
    {
        keys += bytes;
        return true;
    };

    Fake()
    {
        std::ofstream{path};
    }

    // Starts a read at `now`, so the test controls the deadline.
    void start_read(Clock::time_point now)
    {
        ASSERT_TRUE(line_access.start_read(token, sender, now, kTimeout).has_value());
    }

    // Offers a payload as the core does: authenticated once, then handed to `LineAccess`.
    std::optional<BashLineMessage> offer(std::string_view payload, Clock::time_point now = Clock::now())
    {
        const std::optional<AuthenticatedPayload> authenticated = token.authenticate(payload);
        if (!authenticated)
        {
            return std::nullopt;
        }
        return line_access.handle_reply(*authenticated, now);
    }

    // As `offer`, for a placement's reply.
    std::optional<PlacementMessage> offer_placement(std::string_view payload, Clock::time_point now = Clock::now())
    {
        const std::optional<AuthenticatedPayload> authenticated = token.authenticate(payload);
        if (!authenticated)
        {
            return std::nullopt;
        }
        return line_access.handle_placement(*authenticated, now);
    }

    [[nodiscard]] std::string reply(std::string_view fields) const
    {
        return "token=" + hex + ";" + std::string(fields);
    }
};

std::optional<BashLineMessage> ls_reply(std::uint64_t request)
{
    return BashLineMessage{.request = request, .line = "ls", .cursor = 2};
}

TEST(LineAccess, ReadSendsTheCommandThenTheKeyAndCompletesOnTheReply)
{
    Fake fake;
    ASSERT_TRUE(fake.line_access.start_read(fake.token, fake.sender, Clock::now(), kTimeout).has_value());
    EXPECT_EQ(fake.keys, kReadTrigger);
    EXPECT_EQ(read_file(fake.path), fake.hex + " read 1\n");

    // One request at a time: a second one sends nothing.
    const auto busy = fake.line_access.start_read(fake.token, fake.sender, Clock::now(), kTimeout);
    ASSERT_FALSE(busy.has_value());
    EXPECT_TRUE(std::holds_alternative<line_error::Busy>(busy.error()));
    EXPECT_EQ(fake.keys, kReadTrigger);
    EXPECT_EQ(read_file(fake.path), fake.hex + " read 1\n");

    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6c73;point=2")), ls_reply(1));
    EXPECT_EQ(fake.line_access.deadline(), std::nullopt) << "the request is complete";
}

TEST(LineAccess, ReplaceSendsTheHexLineThenTheKey)
{
    Fake fake;
    const CommandLine line = CommandLine::create("ab").value();
    ASSERT_TRUE(fake.line_access.start_replace(fake.token, line, fake.sender, Clock::now(), kTimeout).has_value());
    EXPECT_EQ(fake.keys, kReplaceTrigger);
    EXPECT_EQ(read_file(fake.path), fake.hex + " replace 1 6162\n");
    EXPECT_EQ(
        fake.offer(fake.reply("request=1;line=6162;point=2")),
        (BashLineMessage{.request = 1, .line = "ab", .cursor = 2}));
}

TEST(LineAccess, PlaceSendsTheExpiryTheExpectedLineAndTheCommandThenTheReplaceKey)
{
    Fake fake;
    const CommandLine command = CommandLine::create("ls -lS").value();
    const auto before = std::chrono::duration_cast<std::chrono::microseconds>(
        (std::chrono::system_clock::now() + kTimeout).time_since_epoch());
    ASSERT_TRUE(fake.line_access.start_place(fake.token, "big files", command, fake.sender, Clock::now(), kTimeout)
                    .has_value());
    const auto after = std::chrono::duration_cast<std::chrono::microseconds>(
        (std::chrono::system_clock::now() + kTimeout).time_since_epoch());
    EXPECT_EQ(fake.keys, kReplaceTrigger);

    std::istringstream fields(read_file(fake.path));
    std::string token;
    std::string kind;
    std::string request;
    std::int64_t expiry = 0;
    std::string expected;
    std::string placed;
    fields >> token >> kind >> request >> expiry >> expected >> placed;
    EXPECT_EQ(token, fake.hex);
    EXPECT_EQ(kind, "place");
    EXPECT_EQ(request, "1");
    EXPECT_GE(expiry, before.count()) << "the deadline, on the system clock, in microseconds";
    EXPECT_LE(expiry, after.count());
    EXPECT_EQ(expected, "6269672066696c6573");
    EXPECT_EQ(placed, "6c73202d6c53");

    // Only a placement reply ends it; a line reply for the same number does not.
    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6c73;point=2")), std::nullopt);
    EXPECT_EQ(
        fake.offer_placement(fake.reply("placement;request=2;outcome=placed;mode=emacs;line=;point=0")), std::nullopt);
    EXPECT_EQ(
        fake.offer_placement(fake.reply("placement;request=1;outcome=placed;mode=vi;line=6c73202d6c53;point=6")),
        (PlacementMessage{
            .request = 1, .result = PlacementResult::Placed, .mode = EditingMode::Vi, .line = "ls -lS", .cursor = 6}));
    EXPECT_EQ(fake.line_access.deadline(), std::nullopt) << "the request is complete";
}

TEST(LineAccess, RecallSendsDashesForAnEmptyLineAndEndsWithAPlacementReply)
{
    Fake fake;
    ASSERT_TRUE(
        fake.line_access
            .start_recall(fake.token, "", CommandLine::create("ls").value(), fake.sender, Clock::now(), kTimeout)
            .has_value());
    EXPECT_EQ(fake.keys, kReplaceTrigger);
    std::istringstream fields(read_file(fake.path));
    std::string token;
    std::string kind;
    std::string request;
    std::int64_t expiry = 0;
    std::string expected;
    std::string placed;
    fields >> token >> kind >> request >> expiry >> expected >> placed;
    EXPECT_EQ(kind, "recall");
    EXPECT_EQ(request, "1");
    EXPECT_EQ(expected, "-") << "the empty line";
    EXPECT_EQ(placed, "6c73");
    EXPECT_EQ(
        fake.offer_placement(fake.reply("placement;request=1;outcome=placed;mode=emacs;line=6c73;point=2")),
        (PlacementMessage{
            .request = 1, .result = PlacementResult::Placed, .mode = EditingMode::Emacs, .line = "ls", .cursor = 2}));

    // Back to the empty line, over the request shown.
    ASSERT_TRUE(
        fake.line_access.start_recall(fake.token, "ls", std::nullopt, fake.sender, Clock::now(), kTimeout).has_value());
    // The pipe's stand-in keeps every command written: the second is the last line.
    std::string commands = read_file(fake.path);
    commands.pop_back();
    std::istringstream second(commands.substr(commands.rfind('\n') + 1));
    second >> token >> kind >> request >> expiry >> expected >> placed;
    EXPECT_EQ(request, "2");
    EXPECT_EQ(expected, "6c73");
    EXPECT_EQ(placed, "-");
}

TEST(LineAccess, APlacementReplyDoesNotEndALineRequest)
{
    Fake fake;
    fake.start_read(Clock::now());
    EXPECT_EQ(
        fake.offer_placement(fake.reply("placement;request=1;outcome=placed;mode=emacs;line=6c73;point=2")),
        std::nullopt);
    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6c73;point=2")), ls_reply(1));
}

TEST(LineAccess, AnUnconfirmedPlacementSuspendsLineRequests)
{
    Fake fake;
    const Clock::time_point start = Clock::now();
    ASSERT_TRUE(
        fake.line_access.start_place(fake.token, "q", CommandLine::create("ls").value(), fake.sender, start, kTimeout)
            .has_value());
    EXPECT_TRUE(fake.line_access.check_timeout(start + kTimeout));
    // A late acknowledgement changes nothing, and nothing more is sent.
    EXPECT_EQ(
        fake.offer_placement(
            fake.reply("placement;request=1;outcome=placed;mode=emacs;line=6c73;point=2"), start + kTimeout),
        std::nullopt);
    const auto again =
        fake.line_access.start_place(fake.token, "q", CommandLine::create("ls").value(), fake.sender, start, kTimeout);
    ASSERT_FALSE(again.has_value());
    EXPECT_TRUE(std::holds_alternative<line_error::Suspended>(again.error()));
    EXPECT_EQ(fake.keys, kReplaceTrigger) << "the key was sent once";
}

TEST(LineAccess, NoKeyIsSentIfTheCommandCannotBeWritten)
{
    // A real pipe that bash never opened, as when the integration is disabled.
    const SessionDir dir = SessionDir::create().value();
    LineAccess line_access(dir.create_pipe().value());
    std::string keys;
    const KeySender sender = [&keys](std::string_view bytes)
    {
        keys += bytes;
        return true;
    };
    const auto result = line_access.start_read(SessionToken::generate().value(), sender, Clock::now(), kTimeout);
    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(std::holds_alternative<line_error::CommandNotSent>(result.error()));
    // ENXIO, in the system's own words: "No such device or address" on Linux, "Device not
    // configured" on macOS.
    EXPECT_EQ(
        to_string(result.error()),
        std::format("the shell integration is unavailable: {} (os error {})", std::strerror(ENXIO), ENXIO));
    EXPECT_TRUE(keys.empty()) << "the key was sent without its command";
    EXPECT_EQ(line_access.deadline(), std::nullopt) << "nothing should be pending";
}

TEST(LineAccess, IgnoresRepliesToOtherRequests)
{
    Fake fake;
    fake.start_read(Clock::now());
    EXPECT_EQ(fake.offer(fake.reply("request=7;line=61;point=1")), std::nullopt);
    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6c73;point=2")), ls_reply(1));
}

TEST(LineAccess, AnExpiredRequestCannotSucceedAndSuspendsLineRequests)
{
    Fake fake;
    const Clock::time_point start = Clock::now();
    fake.start_read(start);
    EXPECT_FALSE(fake.line_access.check_timeout(start + kTimeout / 2));
    const std::string genuine = fake.reply("request=1;line=6c73;point=2");

    // The genuine reply, arriving at the deadline, is too late: the deadline is checked
    // before the reply is accepted.
    EXPECT_EQ(fake.offer(genuine, start + kTimeout), std::nullopt);
    EXPECT_EQ(fake.line_access.deadline(), std::nullopt) << "the request has ended";

    // Line requests stay suspended, and send nothing, even after a late reply.
    fake.keys.clear();
    for (int attempt = 0; attempt < 2; ++attempt)
    {
        const auto result = fake.line_access.start_read(fake.token, fake.sender, start + kTimeout * 2, kTimeout);
        ASSERT_FALSE(result.has_value());
        EXPECT_TRUE(std::holds_alternative<line_error::Suspended>(result.error()));
        EXPECT_EQ(fake.offer(genuine, start + kTimeout * 2), std::nullopt);
    }
    EXPECT_TRUE(fake.keys.empty()) << "a key was sent while suspended";
    EXPECT_EQ(read_file(fake.path), fake.hex + " read 1\n") << "a command was written while suspended";
}

TEST(LineAccess, IgnoresAReplyWithoutAToken)
{
    Fake fake;
    fake.start_read(Clock::now());
    EXPECT_EQ(fake.offer("request=1;line=6c73;point=2"), std::nullopt);
    EXPECT_TRUE(fake.line_access.deadline().has_value()) << "the request is still pending";
    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6c73;point=2")), ls_reply(1));
}

TEST(LineAccess, IgnoresAReplyWithAWrongToken)
{
    Fake fake;
    fake.start_read(Clock::now());
    const SessionToken other = SessionToken::generate().value();
    for (const std::string& wrong : {std::string(other.as_hex()), std::string(32, '0')})
    {
        EXPECT_EQ(fake.offer("token=" + wrong + ";request=1;line=6c73;point=2"), std::nullopt);
    }
    EXPECT_TRUE(fake.line_access.deadline().has_value()) << "the request is still pending";
}

TEST(LineAccess, ForgedAndMalformedRepliesChangeNothing)
{
    Fake fake;
    fake.start_read(Clock::now());
    const std::vector<std::string> forged = {
        "request=1;line=6576696c;point=4",
        "token=" + std::string(32, 'f') + ";request=1;line=6576696c;point=4",
        "request=1;token=0;line=6576696c;point=4",
        // The correct token, but malformed fields.
        fake.reply("request=1;line=zz;point=4"),
        fake.reply("request=1;point=4"),
        fake.reply("garbage"),
        "",
    };
    for (const std::string& payload : forged)
    {
        EXPECT_EQ(fake.offer(payload), std::nullopt) << payload;
    }
    // Request 1 is still the one awaited, and its genuine reply completes it.
    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6c73;point=2")), ls_reply(1));
}

TEST(LineAccess, AFragmentedMessageIsAuthenticatedAfterReassembly)
{
    Fake fake;
    fake.start_read(Clock::now());
    const std::string output = "\x1b]7777;request=1;line=6576696c;point=4\x07some output\x1b]7777;token=" + fake.hex +
                               ";request=1;line=6c73;point=2\x07";

    // Bash's output can arrive in chunks of any size. One byte at a time is the worst case.
    MessageFilter filter;
    std::string displayed;
    std::vector<BashLineMessage> replies;
    for (const char byte : output)
    {
        FilterOutput filtered = filter.push(std::string_view(&byte, 1));
        displayed += filtered.display;
        for (const std::string& payload : filtered.payloads)
        {
            if (std::optional<BashLineMessage> reply = fake.offer(payload))
            {
                replies.push_back(*reply);
            }
        }
    }
    EXPECT_EQ(replies, std::vector<BashLineMessage>{*ls_reply(1)});
    EXPECT_EQ(displayed, "some output");
}

// Against a real bash.

TEST(LineAccess, ReadsTheLineFromBash)
{
    IntegratedBash bash(std::nullopt);
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";
    const auto result = bash.read_line(5s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (BashLineMessage{.request = 1, .line = "ls -l", .cursor = 5}));
}

// `BashLineMessage::cursor` counts bytes, although `READLINE_POINT` counts characters in a
// UTF-8 locale; the integration script converts. With the cursor before the `a` of `é€a`,
// bytes give 5 (2 + 3) and characters give 2. The cursor is mid-line because bash may clamp
// a position at the end, which would hide the difference.
TEST(LineAccess, TheCursorIsAByteOffsetInAUtf8Locale)
{
    IntegratedBash bash(
        std::nullopt,
        [](const SessionToken& token, const SessionDir& dir, ChildCommand& command)
        {
            command.environment.insert_or_assign("LC_ALL", "C.UTF-8");
            ben::shell::testing::deliver_token(token, dir, command);
        });
    bash.type("echo \"charmap=$(locale charmap) bash=$BASH_VERSION\"\n");
    ASSERT_TRUE(bash.wait_for("charmap=UTF-8 bash=")) << "the shell should use a UTF-8 locale: " << bash.shown();

    // Left arrow: the cursor moves back over `a`.
    bash.type("é€a\x1b[D");
    ASSERT_TRUE(bash.wait_for("é€a")) << "typed text should be echoed";
    const auto read = bash.read_line(5s);
    ASSERT_TRUE(read.has_value() && read->has_value()) << "bash should reply";
    EXPECT_EQ((*read)->line, "é€a");
    EXPECT_EQ((*read)->cursor, 5u) << "2 would mean characters, not bytes";

    // Replacing leaves the cursor at the end: 6 bytes, not 3 characters.
    const auto replaced = bash.replace_line(CommandLine::create("é€a").value(), 5s);
    ASSERT_TRUE(replaced.has_value() && replaced->has_value()) << "bash should reply";
    EXPECT_EQ((*replaced)->line, "é€a");
    EXPECT_EQ((*replaced)->cursor, 6u) << "the cursor should be at the end";
}

TEST(LineAccess, ReplacesTheLineInBash)
{
    IntegratedBash bash(std::nullopt);
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";
    const auto result = bash.replace_line(CommandLine::create("cat notes.txt").value(), 5s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (BashLineMessage{.request = 1, .line = "cat notes.txt", .cursor = 13}));
}

TEST(LineAccess, ALineWithRepeatedTextIsSentIntact)
{
    // `od` abbreviates repeated 16-byte rows unless it is given `-v`.
    IntegratedBash bash(std::nullopt);
    const std::string text = "echo " + std::string(48, '-');
    const auto result = bash.replace_line(CommandLine::create(text).value(), 5s);
    ASSERT_TRUE(result.has_value() && result->has_value());
    EXPECT_EQ((*result)->line, text);
}

TEST(LineAccess, CommandOutputCannotImpersonateBash)
{
    IntegratedBash bash(std::nullopt);
    // A file whose contents imitate replies to request 1: without a token, with a wrong
    // token, and with the token field in the wrong place.
    std::ofstream(bash.home() / "forged.txt", std::ios::binary)
        << "\x1b]7777;request=1;line=6576696c;point=4\x07"
        << "\x1b]7777;token=" << std::string(32, '0') << ";request=1;line=6576696c;point=4\x07"
        << "\x1b]7777;request=1;token=x;line=6576696c;point=4\x1b\\";

    bash.type("cat ~/forged.txt; echo shown-$((40+2))\n");
    ASSERT_TRUE(bash.wait_for("shown-42")) << "the file should have been shown";
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";

    const auto result = bash.read_line(5s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (BashLineMessage{.request = 1, .line = "ls -l", .cursor = 5}));
    // The forged messages were well formed, so they were removed from the display.
    EXPECT_EQ(bash.shown().find("\x1b]777"), std::string::npos);
}

TEST(LineAccess, BashIgnoresPipeCommandsWithoutTheToken)
{
    IntegratedBash bash(std::nullopt);
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";

    // Commands that would replace the line with "ab": no token, then a wrong token.
    for (const std::string& command : {std::string("replace 1 6162"), std::string(32, '0') + " replace 1 6162"})
    {
        bash.write_to_pipe(command);
        bash.type(kReplaceTrigger);
    }
    // Readline handles keys in order, so once this is echoed, both presses are handled.
    bash.type(" x");
    ASSERT_TRUE(bash.wait_for("ls -l x")) << "typed text should be echoed";

    const auto result = bash.read_line(5s);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (BashLineMessage{.request = 1, .line = "ls -l x", .cursor = 7}));
}

TEST(LineAccess, TracingDoesNotRevealTheToken)
{
    IntegratedBash bash(std::string("set -x\n"));
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";

    const auto replaced = bash.replace_line(CommandLine::create("echo traced").value(), 5s);
    const auto read = bash.read_line(5s);
    bash.type("\n");
    ASSERT_TRUE(bash.wait_for("+ echo traced")) << "tracing should be on";
    bash.collect_for(200ms);

    EXPECT_TRUE(replaced.has_value() && replaced->has_value());
    EXPECT_TRUE(read.has_value() && read->has_value());
    EXPECT_EQ(bash.shown().find(bash.token_hex()), std::string::npos) << "the token was displayed: " << bash.shown();
}

TEST(LineAccess, ALineTooLongForAMessageIsNotSent)
{
    IntegratedBash bash(std::nullopt);
    const std::string longest(8000, 'a');
    bash.type(longest);

    // 8000 bytes is the largest line bash sends.
    const auto result = bash.read_line(10s);
    ASSERT_TRUE(result.has_value() && result->has_value());
    EXPECT_EQ((*result)->line, longest);

    // One more byte, and bash sends nothing, rather than a message the filter would
    // display, token included.
    bash.type("a");
    const auto longer = bash.read_line(2s);
    ASSERT_TRUE(longer.has_value());
    EXPECT_EQ(*longer, std::nullopt);
    bash.collect_for(200ms);
    EXPECT_EQ(bash.shown().find(bash.token_hex()), std::string::npos);
}

// Placement and the toggle against a real bash (SUG-9, SUG-10).

// Bash with the AI shortcut set, so the ask handler is bound as well.
IntegratedBash bash_with_ask(const std::optional<std::string>& bashrc = std::nullopt)
{
    return IntegratedBash(
        bashrc,
        [](const SessionToken& token, const SessionDir& dir, ChildCommand& command)
        {
            command.environment.insert_or_assign("BEN_AI_SHORTCUT", "\\C-@");
            command.environment.insert_or_assign("BEN_AI_SHORTCUT_NAME", "Ctrl+Space");
            ben::shell::testing::deliver_token(token, dir, command);
        });
}

// Lower-case hexadecimal, two digits a byte, as Ben encodes lines.
std::string hex(std::string_view bytes)
{
    std::string text;
    for (const char byte : bytes)
    {
        text += std::format("{:02x}", static_cast<unsigned char>(byte));
    }
    return text;
}

// The system clock in microseconds since the epoch, `ahead` from now, as an expiry.
std::int64_t expiry_in(std::chrono::seconds ahead)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               (std::chrono::system_clock::now() + ahead).time_since_epoch())
        .count();
}

// The fields of bash's next placement reply, skipping its other messages.
std::optional<std::string> next_placement(IntegratedBash& bash)
{
    std::optional<std::string> fields;
    do
    {
        fields = bash.next_fields();
    } while (fields && !fields->starts_with("placement;"));
    return fields;
}

// Writes a place command of Ben's, crafted by the test, then presses the replace key, and
// returns bash's reply.
std::optional<std::string> place_raw(
    IntegratedBash& bash,
    std::string_view request,
    std::int64_t expiry,
    std::string_view expected_hex,
    std::string_view command_hex,
    std::string_view kind = "place")
{
    bash.write_to_pipe(
        std::format("{} {} {} {} {} {}", bash.token_hex(), kind, request, expiry, expected_hex, command_hex));
    bash.type(kReplaceTrigger);
    return next_placement(bash);
}

TEST(Placement, BashPlacesTheCommandOverTheExpectedLineWithTheCursorAtTheEnd)
{
    for (const char* bashrc : {"set -o emacs\n", "set -o vi\n"})
    {
        IntegratedBash bash(std::string{bashrc});
        bash.type("show the largest files");
        ASSERT_TRUE(bash.wait_for("largest files"));
        const auto placed = bash.place_line("show the largest files", CommandLine::create("ls -lS").value(), 5s);
        ASSERT_TRUE(placed.has_value() && placed->has_value()) << bashrc;
        EXPECT_EQ(
            **placed, (PlacementMessage{
                          .request = 1,
                          .result = PlacementResult::Placed,
                          .mode = std::string_view(bashrc).find("vi") != std::string_view::npos ? EditingMode::Vi
                                                                                                : EditingMode::Emacs,
                          .line = "ls -lS",
                          .cursor = 6}));
        const auto read = bash.read_line(5s);
        ASSERT_TRUE(read.has_value() && read->has_value());
        EXPECT_EQ((*read)->line, "ls -lS") << "placed, and not run";
    }
}

TEST(Placement, BashRefusesWhenTheLineIsNotTheExpectedOne)
{
    IntegratedBash bash(std::nullopt);
    bash.type("show files edited");
    ASSERT_TRUE(bash.wait_for("edited"));
    const auto refused = bash.place_line("show files", CommandLine::create("ls").value(), 5s);
    ASSERT_TRUE(refused.has_value() && refused->has_value());
    EXPECT_EQ((*refused)->result, PlacementResult::Changed);
    EXPECT_EQ((*refused)->line, "show files edited") << "the line is the user's";
}

TEST(Placement, BashServesEachRequestOnceRefusesAnExpiredOrMalformedOneAndQueuedInput)
{
    IntegratedBash bash(std::nullopt);
    bash.type("q");
    ASSERT_TRUE(bash.wait_for("q"));
    const std::int64_t later = expiry_in(10s);
    EXPECT_EQ(
        place_raw(bash, "5", later, hex("q"), hex("ls")),
        "placement;request=5;outcome=placed;mode=emacs;line=" + hex("ls") + ";point=2");
    // Again, and with an earlier number: each was served, or is out of date.
    EXPECT_EQ(
        place_raw(bash, "5", later, hex("ls"), hex("pwd")),
        "placement;request=5;outcome=used;mode=emacs;line=" + hex("ls") + ";point=2");
    EXPECT_EQ(
        place_raw(bash, "4", later, hex("ls"), hex("pwd")),
        "placement;request=4;outcome=used;mode=emacs;line=" + hex("ls") + ";point=2");
    EXPECT_EQ(
        place_raw(bash, "6", expiry_in(-1s), hex("ls"), hex("pwd")),
        "placement;request=6;outcome=expired;mode=emacs;line=" + hex("ls") + ";point=2");
    for (const auto& [request, expected, command] : {
             std::tuple{"7", std::string("6c7"), hex("pwd")},
             std::tuple{"8", hex("ls"), std::string("XY")},
             std::tuple{"9", hex("ls"), std::string("")},
         })
    {
        EXPECT_EQ(
            place_raw(bash, request, later, expected, command),
            std::format("placement;request={};outcome=invalid;mode=emacs;line={};point=2", request, hex("ls")));
    }
    // A key typed behind the replace key: the user is typing, so nothing is placed.
    bash.write_to_pipe(std::format("{} place 10 {} {} {}", bash.token_hex(), later, hex("ls"), hex("pwd")));
    bash.type(std::string(kReplaceTrigger) + "x");
    EXPECT_EQ(next_placement(bash), "placement;request=10;outcome=typing;mode=emacs;line=" + hex("ls") + ";point=2");
    const auto read = bash.read_line(5s);
    ASSERT_TRUE(read.has_value() && read->has_value());
    EXPECT_EQ((*read)->line, "lsx");
}

TEST(Placement, BashIgnoresAPlaceCommandWithoutTheToken)
{
    IntegratedBash bash(std::nullopt);
    bash.type("q");
    ASSERT_TRUE(bash.wait_for("q"));
    bash.write_to_pipe(std::format("{} place 1 {} {} {}", std::string(32, '0'), expiry_in(10s), hex("q"), hex("ls")));
    bash.type(kReplaceTrigger);
    bash.type("z");
    ASSERT_TRUE(bash.wait_for("qz"));
    const auto read = bash.read_line(5s);
    ASSERT_TRUE(read.has_value() && read->has_value());
    EXPECT_EQ((*read)->line, "qz");
}

// The fields of bash's next message from the ask handler: `toggled` when it swapped the line
// itself, `activate` when it asks Ben for a request. No one answers that here, and the handler
// reads the pipe until it gives up, so this waits for its `declined` too.
std::optional<std::string> next_ask(IntegratedBash& bash)
{
    std::optional<std::string> fields;
    do
    {
        fields = bash.next_fields();
    } while (fields && !fields->starts_with("toggled;") && !fields->starts_with("activate;"));
    if (fields && fields->starts_with("activate;"))
    {
        std::optional<std::string> declined;
        do
        {
            declined = bash.next_fields();
        } while (declined && !declined->starts_with("declined;"));
    }
    return fields;
}

// The line bash holds now.
std::string line_of(IntegratedBash& bash)
{
    const auto read = bash.read_line(5s);
    if (!read.has_value() || !read->has_value())
    {
        ADD_FAILURE() << "no line";
        return {};
    }
    return (*read)->line;
}

TEST(Placement, TheAskHandlerTogglesBetweenTheQuestionAndTheUneditedSuggestion)
{
    // Emacs, vi insert mode, and vi command mode after Esc.
    for (const auto& [bashrc, escape] : {
             std::pair{"set -o emacs\n", ""},
             std::pair{"set -o vi\n", ""},
             std::pair{"set -o vi\n", "\x1b"},
         })
    {
        const std::string mode = std::string(bashrc) + (*escape != '\0' ? " (command mode)" : "");
        IntegratedBash bash = bash_with_ask(std::string{bashrc});
        bash.type("show files");
        ASSERT_TRUE(bash.wait_for("show files"));
        ASSERT_TRUE(bash.place_line("show files", CommandLine::create("ls -lS").value(), 5s).value().has_value());
        bash.type(escape);
        // Back and forth, by bash alone: no request.
        bash.type(kAskSequence);
        EXPECT_EQ(next_ask(bash), "toggled;id=1;shown=question") << mode;
        EXPECT_EQ(line_of(bash), "show files") << mode;
        bash.type(kAskSequence);
        EXPECT_EQ(next_ask(bash), "toggled;id=2;shown=command") << mode;
        EXPECT_EQ(line_of(bash), "ls -lS") << mode;
        // Cursor movement changes nothing: Left, or `0` in command mode.
        bash.type(*escape != '\0' ? "0" : "\x1b[D");
        bash.type(kAskSequence);
        EXPECT_EQ(next_ask(bash), "toggled;id=3;shown=question") << mode;
        EXPECT_EQ(line_of(bash), "show files") << mode;
        bash.type(kAskSequence);
        EXPECT_EQ(next_ask(bash), "toggled;id=4;shown=command") << mode;
        EXPECT_EQ(line_of(bash), "ls -lS") << mode;
    }
}

TEST(Placement, RecallPlacesOverOrLeavesAnEmptyLineAndForgetsTheToggle)
{
    IntegratedBash bash = bash_with_ask(std::nullopt);
    const std::int64_t later = expiry_in(10s);
    // A recall over a placed suggestion, even of the same text, ends the toggle: the shortcut
    // over a recalled request asks (AIH-8).
    bash.type("show files");
    ASSERT_TRUE(bash.wait_for("show files"));
    ASSERT_TRUE(bash.place_line("show files", CommandLine::create("ls -lS").value(), 5s).value().has_value());
    EXPECT_EQ(
        place_raw(bash, "2", later, hex("ls -lS"), hex("ls -lS"), "recall"),
        "placement;request=2;outcome=placed;mode=emacs;line=" + hex("ls -lS") + ";point=6");
    bash.type(kAskSequence);
    const std::optional<std::string> asked = next_ask(bash);
    ASSERT_TRUE(asked.has_value());
    EXPECT_TRUE(asked->starts_with("activate;")) << *asked;
    EXPECT_EQ(line_of(bash), "ls -lS");
    // `-` is the empty line, for recall only: a suggestion is never placed over or as one.
    EXPECT_EQ(
        place_raw(bash, "3", later, hex("ls -lS"), "-", "recall"),
        "placement;request=3;outcome=placed;mode=emacs;line=;point=0");
    EXPECT_EQ(
        place_raw(bash, "4", later, "-", hex("ls")), "placement;request=4;outcome=invalid;mode=emacs;line=;point=0");
    EXPECT_EQ(
        place_raw(bash, "5", later, "-", hex("ls"), "recall"),
        "placement;request=5;outcome=placed;mode=emacs;line=" + hex("ls") + ";point=2");
    for (const auto& [request, expected, command] : {
             std::tuple{"6", std::string("--"), hex("pwd")},
             std::tuple{"7", std::string(""), hex("pwd")},
             std::tuple{"8", hex("ls"), std::string("6c7")},
         })
    {
        EXPECT_EQ(
            place_raw(bash, request, later, expected, command, "recall"),
            std::format("placement;request={};outcome=invalid;mode=emacs;line={};point=2", request, hex("ls")));
    }
}

// Places `command` over `line` and returns bash's outcome, or nothing without a reply.
std::optional<PlacementResult> place_over(IntegratedBash& bash, std::string_view line, std::string_view command)
{
    const std::expected<std::optional<PlacementMessage>, LineError> reply =
        bash.place_line(std::string(line), CommandLine::create(std::string(command)).value(), 5s);
    if (!reply || !*reply)
    {
        return std::nullopt;
    }
    return (*reply)->result;
}

TEST(Placement, CyclingKeepsTheQuestionAndTheToggleBringsBackTheSelectedSuggestion)
{
    for (const char* bashrc : {"", "set -o vi\n"})
    {
        IntegratedBash bash = bash_with_ask(std::string{bashrc});
        bash.type("show files");
        ASSERT_TRUE(bash.wait_for("show files"));
        EXPECT_EQ(place_over(bash, "show files", "ls -lS"), PlacementResult::Placed) << bashrc;
        // Cycling: each placement over the suggestion on the line (SUG-4).
        EXPECT_EQ(place_over(bash, "ls -lS", "ls -lh"), PlacementResult::Placed) << bashrc;
        EXPECT_EQ(place_over(bash, "ls -lh", "du -sh *"), PlacementResult::Placed) << bashrc;
        EXPECT_EQ(place_over(bash, "du -sh *", "ls -lh"), PlacementResult::Placed) << bashrc;
        EXPECT_EQ(line_of(bash), "ls -lh") << bashrc;
        // The toggle: the question, then the command selected last, not the first.
        bash.type(kAskSequence);
        EXPECT_EQ(next_ask(bash), "toggled;id=1;shown=question") << bashrc;
        EXPECT_EQ(line_of(bash), "show files") << bashrc;
        bash.type(kAskSequence);
        EXPECT_EQ(next_ask(bash), "toggled;id=2;shown=command") << bashrc;
        EXPECT_EQ(line_of(bash), "ls -lh") << bashrc;
        // An edited suggestion is never cycled over.
        bash.type("x");
        EXPECT_EQ(place_over(bash, "ls -lh", "ls -lS"), PlacementResult::Changed) << bashrc;
        EXPECT_EQ(line_of(bash), "ls -lhx") << bashrc;
    }
}

TEST(Placement, AnEditedSuggestionOrQuestionIsANewRequestAndEndsTheToggle)
{
    IntegratedBash bash = bash_with_ask();
    bash.type("show files");
    ASSERT_TRUE(bash.wait_for("show files"));
    ASSERT_TRUE(bash.place_line("show files", CommandLine::create("ls -lS").value(), 5s).value().has_value());

    // The suggestion, edited: the line is the user's, and the shortcut asks about it.
    bash.type("x");
    bash.type(kAskSequence);
    EXPECT_EQ(next_ask(bash), "activate;id=1");
    EXPECT_EQ(line_of(bash), "ls -lSx");
    // Edited back to the suggestion: forgotten all the same.
    bash.type("\x7f");
    bash.type(kAskSequence);
    EXPECT_EQ(next_ask(bash), "activate;id=2");
    EXPECT_EQ(line_of(bash), "ls -lS");

    // The question, edited after a toggle: a new request, never the old suggestion.
    ASSERT_TRUE(bash.place_line("ls -lS", CommandLine::create("ls -lh").value(), 5s).value().has_value());
    bash.type("\x15show big files");
    ASSERT_TRUE(bash.place_line("show big files", CommandLine::create("du -sh *").value(), 5s).value().has_value());
    bash.type(kAskSequence);
    EXPECT_EQ(next_ask(bash), "toggled;id=3;shown=question");
    EXPECT_EQ(line_of(bash), "show big files");
    bash.type(" now");
    bash.type(kAskSequence);
    EXPECT_EQ(next_ask(bash), "activate;id=4");
    EXPECT_EQ(line_of(bash), "show big files now");
}

TEST(Placement, BashForgetsTheQuestionAtTheNextPrompt)
{
    IntegratedBash bash = bash_with_ask();
    bash.type("say hi");
    ASSERT_TRUE(bash.wait_for("say hi"));
    ASSERT_TRUE(bash.place_line("say hi", CommandLine::create("echo pla\"\"ced").value(), 5s).value().has_value());
    bash.type("\r");
    ASSERT_TRUE(bash.wait_for("placed\r\n")) << ::testing::PrintToString(bash.shown());
    // The same text, typed: not a suggestion of this prompt, so the shortcut asks about it.
    bash.type("echo pla\"\"ced");
    bash.type(kAskSequence);
    EXPECT_EQ(next_ask(bash), "activate;id=1");
    EXPECT_EQ(line_of(bash), "echo pla\"\"ced");
}

} // namespace
