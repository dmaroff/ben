#include "readline/line_access.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>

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
    EXPECT_EQ(fake.offer(fake.reply("request=1;line=6162;point=2")),
              (BashLineMessage{.request = 1, .line = "ab", .cursor = 2}));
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
    EXPECT_EQ(to_string(result.error()),
              "the shell integration is unavailable: No such device or address (os error 6)");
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
    IntegratedBash bash(std::nullopt,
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

} // namespace
