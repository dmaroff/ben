#include "readline/activation.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <format>
#include <fstream>
#include <ostream>
#include <string>
#include <vector>

#include "readline/line_access.hpp"
#include "session_dir.hpp"
#include "shell_test_support.hpp"

namespace ben::shell::readline
{

// Printers for failure messages.
void PrintTo(const Answer& answer, std::ostream* stream)
{
    *stream << answer.command();
}

void PrintTo(const Resolution& resolution, std::ostream* stream)
{
    if (const auto* chat = std::get_if<resolution::Granted>(&resolution))
    {
        *stream << "Granted(" << (chat->target == Target::Chat ? "Chat, " : "ModelDialog, ")
                << ::testing::PrintToString(chat->held) << ")";
    }
    else
    {
        *stream << "Discarded(" << static_cast<int>(std::get<resolution::Discarded>(resolution).reason) << ")";
    }
}

} // namespace ben::shell::readline

namespace
{

using namespace ben::shell;
using namespace ben::shell::readline;
using namespace std::chrono_literals;
using ben::shell::testing::Activation;
using ben::shell::testing::IntegratedBash;
using ben::shell::testing::read_file;

const std::string kKey(1, kActivationKey);

// At least as long as any hold.
constexpr Clock::duration kSecond = 1s;

// What a driver records when the hold for `target` is granted with `held`.
std::vector<Resolution> granted_to(Target target, std::string held)
{
    return {resolution::Granted{.target = target, .held = std::move(held)}};
}

std::optional<ActivationMessage> parse(const SessionToken& token, std::string_view fields)
{
    const std::string payload = std::format("token={};{}", token.as_hex(), fields);
    return parse_activation_message(token.authenticate(payload).value());
}

TEST(ActivationMessage, IsParsedOnlyInItsExactForm)
{
    const SessionToken token = SessionToken::generate().value();
    EXPECT_EQ(parse(token, "activation-available"), ActivationMessage(activation_message::Available{}));
    EXPECT_EQ(parse(token, "model-activation-available"), ActivationMessage(activation_message::ModelAvailable{}));
    EXPECT_EQ(parse(token, "activate;id=7"), ActivationMessage(activation_message::Activate{.id = 7}));
    EXPECT_EQ(parse(token, "focused;id=7"), ActivationMessage(activation_message::Focused{.id = 7}));
    EXPECT_EQ(
        parse(token, "focused;id=7;at-end"),
        ActivationMessage(activation_message::Focused{.id = 7, .at_line_end = true}));
    EXPECT_EQ(parse(token, "declined;id=7"), ActivationMessage(activation_message::Declined{.id = 7}));
    // Leading zeros are digits too, and the largest 32-bit number fits.
    EXPECT_EQ(parse(token, "activate;id=007"), ActivationMessage(activation_message::Activate{.id = 7}));
    EXPECT_EQ(
        parse(token, "activate;id=4294967295"), ActivationMessage(activation_message::Activate{.id = 4294967295U}));
    for (const char* other :
         {"prompt", "focused;id=", "focused;id=+7", "focused;id=7;x", "focus;id=7", "activate;id=4294967296",
          "activate;id=-1", "activate;id= 7", "activation-available;x", ";id=7", "activate;id=7\n",
          "model-activation-available;x", "activate;id=7;at-end", "declined;id=7;at-end", "focused;id=7;at-end;at-end",
          "focused;id=;at-end", "focused;at-end;id=7", "focused;id=7;at-en"})
    {
        EXPECT_EQ(parse(token, other), std::nullopt) << other;
    }
}

TEST(ActivationAnswer, IsWrittenAsOneCommandLineAfterTheToken)
{
    EXPECT_EQ((Answer{.kind = Answer::Kind::Focus, .id = 3}).command(), "focus 3");
    EXPECT_EQ((Answer{.kind = Answer::Kind::Decline, .id = 12}).command(), "decline 12");

    const SessionDir dir = SessionDir::create().value();
    const std::filesystem::path path = dir.path() / "commands";
    std::ofstream(path).close();
    const SessionToken token = SessionToken::generate().value();
    const LineAccess line_access(path);
    ASSERT_TRUE(line_access.send_answer(token, Answer{.kind = Answer::Kind::Focus, .id = 3}).has_value());
    ASSERT_TRUE(line_access.send_answer(token, Answer{.kind = Answer::Kind::Decline, .id = 4}).has_value());
    EXPECT_EQ(read_file(path), std::format("{0} focus 3\n{0} decline 4\n", token.as_hex()));

    // Nothing reading the pipe: the answer fails at once instead of waiting.
    const LineAccess no_reader(dir.create_pipe().value());
    EXPECT_FALSE(no_reader.send_answer(token, Answer{.kind = Answer::Kind::Focus, .id = 1}).has_value());
}

// One handoff, driven as the core would drive it.
struct Driver
{
    Handoff handoff;
    PasteTracker paste;
    bool at_prompt = true;
    Clock::time_point now = Clock::now();
    // Everything forwarded to bash.
    std::string forwarded;
    std::vector<Resolution> resolutions;
    std::vector<Answer> answers;

    Driver()
    {
        static_cast<void>(handoff.message(activation_message::Available{}, now));
    }

    void type(std::string_view bytes)
    {
        InputDecision decision = handoff.input(bytes, paste, at_prompt, now);
        forwarded += decision.forward;
        add(std::move(decision.resolution));
    }

    void receive(const ActivationMessage& message)
    {
        MessageDecision decision = handoff.message(message, now);
        if (decision.answer)
        {
            answers.push_back(*decision.answer);
        }
        add(std::move(decision.resolution));
    }

    void wait(Clock::duration duration)
    {
        now += duration;
        add(handoff.check_timeout(now));
    }

    void add(std::optional<Resolution> resolution)
    {
        if (resolution)
        {
            resolutions.push_back(std::move(*resolution));
        }
    }
};

Answer focus(std::uint32_t id)
{
    return Answer{.kind = Answer::Kind::Focus, .id = id};
}

Answer decline(std::uint32_t id)
{
    return Answer{.kind = Answer::Kind::Decline, .id = id};
}

Resolution discarded(DiscardReason reason)
{
    return resolution::Discarded{.reason = reason};
}

TEST(Handoff, HeldInputGoesToChatOnATimelyMatchingConfirmation)
{
    Driver driver;
    // Text, the key and what follows arrive in one read.
    driver.type(
        "ls -l\x1d"
        "echo hi\r");
    EXPECT_EQ(driver.forwarded, "ls -l\x1d") << "forwarded up to and including the key";
    driver.receive(activation_message::Activate{.id = 1});
    driver.type("x");
    driver.receive(activation_message::Focused{.id = 1});

    EXPECT_EQ(driver.answers, std::vector{focus(1)});
    EXPECT_EQ(driver.resolutions, granted_to(Target::Chat, "echo hi\rx"));
    EXPECT_EQ(driver.forwarded, "ls -l\x1d") << "nothing held reached bash";
    EXPECT_EQ(driver.handoff.deadline(), std::nullopt) << "the hold has ended";
}

TEST(Handoff, AGrantSaysWhetherTheCursorWasAtTheEndOfTheLine)
{
    for (const bool at_line_end : {false, true})
    {
        Driver driver;
        driver.receive(activation_message::ModelAvailable{});
        driver.type("\x1bmx");
        driver.receive(activation_message::Activate{.id = 1});
        driver.receive(activation_message::Focused{.id = 1, .at_line_end = at_line_end});
        const Resolution granted =
            resolution::Granted{.target = Target::ModelDialog, .held = "x", .at_line_end = at_line_end};
        EXPECT_EQ(driver.resolutions, std::vector{granted});
    }
}

TEST(Handoff, HeldInputNeverReachesBashWhenTheHandoffFails)
{
    using activation_message::Activate;
    using activation_message::Declined;
    using activation_message::Focused;
    struct Case
    {
        const char* name;
        void (*end_hold)(Driver&);
        DiscardReason reason;
    };
    // Each case starts holding `echo hi\r`, then ends the hold its own way.
    const Case cases[] = {
        {"declined",
         [](Driver& d)
         {
             d.receive(Activate{.id = 1});
             d.receive(Declined{.id = 1});
         },
         DiscardReason::Declined},
        {"no activation in time",
         [](Driver& d)
         {
             d.wait(kSecond);
         },
         DiscardReason::TimedOut},
        {"no confirmation in time, then a late one",
         [](Driver& d)
         {
             d.receive(Activate{.id = 1});
             d.wait(kSecond);
             d.receive(Focused{.id = 1});
         },
         DiscardReason::TimedOut},
        {"a confirmation after the deadline, before the timeout is checked",
         [](Driver& d)
         {
             d.receive(Activate{.id = 1});
             d.now += kSecond;
             d.receive(Focused{.id = 1});
         },
         DiscardReason::TimedOut},
        {"a command started first",
         [](Driver& d)
         {
             d.add(d.handoff.command_started());
             d.receive(Activate{.id = 1});
             d.receive(Focused{.id = 1});
         },
         DiscardReason::CommandStarted},
        {"a confirmation for another activation",
         [](Driver& d)
         {
             d.receive(Activate{.id = 2});
             d.receive(Focused{.id = 1});
         },
         DiscardReason::Ambiguous},
        {"a confirmation without an answer",
         [](Driver& d)
         {
             d.receive(Focused{.id = 1});
         },
         DiscardReason::Ambiguous},
        {"a second activation",
         [](Driver& d)
         {
             d.receive(Activate{.id = 1});
             d.receive(Activate{.id = 2});
             d.receive(Focused{.id = 1});
         },
         DiscardReason::Ambiguous},
        {"the answer could not be written",
         [](Driver& d)
         {
             d.receive(Activate{.id = 1});
             d.add(d.handoff.answer_not_sent());
             d.receive(Focused{.id = 1});
         },
         DiscardReason::AnswerNotSent},
    };
    for (const Case& test : cases)
    {
        Driver driver;
        driver.type(
            "\x1d"
            "echo hi\r");
        test.end_hold(driver);
        EXPECT_EQ(driver.resolutions, std::vector{discarded(test.reason)}) << test.name;
        EXPECT_EQ(driver.forwarded, kKey) << test.name << ": nothing held reached bash";
        // Later input passes through again, and is not mistaken for the held input.
        driver.wait(kSecond);
        driver.type("z");
        EXPECT_EQ(driver.forwarded, "\x1dz") << test.name;
    }
}

TEST(Handoff, OverflowingInputIsDiscardedUntilTheHoldWouldHaveEnded)
{
    Driver driver;
    driver.type(kKey);
    driver.type(std::string(kMaxHeldBytes + 10, 'a'));
    EXPECT_EQ(driver.resolutions, std::vector{discarded(DiscardReason::Overflow)});
    // The rest of the paste, and bash's confirmation, change nothing.
    driver.type("echo hi\r");
    driver.receive(activation_message::Activate{.id = 1});
    driver.receive(activation_message::Focused{.id = 1});
    EXPECT_EQ(driver.answers, std::vector{decline(1)});
    EXPECT_EQ(driver.resolutions.size(), 1U);
    EXPECT_EQ(driver.forwarded, kKey) << "nothing after the key reached bash";

    driver.wait(kActivationTimeout);
    driver.type("z");
    EXPECT_EQ(driver.forwarded, "\x1dz") << "input passes through again";
}

TEST(Handoff, ExactlyTheLimitIsHeld)
{
    Driver driver;
    driver.type(kKey + std::string(kMaxHeldBytes, 'a'));
    EXPECT_TRUE(driver.resolutions.empty());
    driver.receive(activation_message::Activate{.id = 1});
    driver.receive(activation_message::Focused{.id = 1});
    EXPECT_EQ(driver.resolutions, granted_to(Target::Chat, std::string(kMaxHeldBytes, 'a')));
}

TEST(Handoff, TheKeyPassesThroughWhenNoHoldCanStart)
{
    // Bash has not bound the key.
    Driver not_bound;
    not_bound.handoff = Handoff();
    // A command is running, or the state is unknown.
    Driver not_at_prompt;
    not_at_prompt.at_prompt = false;
    // Inside a bracketed paste.
    Driver in_paste;
    in_paste.type("\x1b[200~");

    for (Driver* driver : {&not_bound, &not_at_prompt, &in_paste})
    {
        const std::size_t before = driver->forwarded.size();
        driver->type(
            "\x1d"
            "echo hi\r");
        EXPECT_EQ(
            driver->forwarded.substr(before), "\x1d"
                                              "echo hi\r");
        EXPECT_EQ(driver->handoff.deadline(), std::nullopt) << "no hold started";
        // An activation bash reports anyway is declined.
        driver->receive(activation_message::Activate{.id = 1});
        EXPECT_EQ(driver->answers, std::vector{decline(1)});
    }
}

// A driver for which bash has bound Alt+M as well as `Ctrl+]`.
Driver model_driver()
{
    Driver driver;
    static_cast<void>(driver.handoff.message(activation_message::ModelAvailable{}, driver.now));
    return driver;
}

TEST(Handoff, AltMInOneReadOpensTheModelDialogWithTheKeysAfterIt)
{
    Driver driver = model_driver();
    driver.type("ls -l\x1bmx");
    EXPECT_EQ(driver.forwarded, "ls -l\x1bm") << "forwarded up to and including the key";
    driver.receive(activation_message::Activate{.id = 1});
    driver.receive(activation_message::Focused{.id = 1});
    EXPECT_EQ(driver.answers, std::vector{focus(1)});
    EXPECT_EQ(driver.resolutions, granted_to(Target::ModelDialog, "x"));
}

TEST(Handoff, AltMStartsNoHoldWhenSplitPastedUnboundOrAfterAnotherEscape)
{
    // Esc, then `m` in a later read: typed one after the other, not the chord.
    Driver split = model_driver();
    split.type("\x1b");
    split.type("mx");
    // Only `Ctrl+]` is bound.
    Driver not_bound;
    not_bound.type("\x1bmx");
    // Inside a bracketed paste.
    Driver in_paste = model_driver();
    in_paste.type("\x1b[200~\x1bmx");
    // `ESC ESC m`, which readline reads as Alt+Esc, then `m`.
    Driver double_escape = model_driver();
    double_escape.type("\x1b\x1bmx");
    // Not at the prompt.
    Driver running = model_driver();
    running.at_prompt = false;
    running.type("\x1bmx");

    for (Driver* driver : {&split, &not_bound, &in_paste, &double_escape, &running})
    {
        EXPECT_TRUE(driver->forwarded.ends_with("mx")) << ::testing::PrintToString(driver->forwarded);
        EXPECT_EQ(driver->handoff.deadline(), std::nullopt) << "no hold started";
        driver->receive(activation_message::Activate{.id = 1});
        EXPECT_EQ(driver->answers, std::vector{decline(1)});
    }
}

TEST(Handoff, CtrlRightBracketStillOpensChatWhenAltMIsBound)
{
    Driver driver = model_driver();
    driver.type("\x1dq");
    driver.receive(activation_message::Activate{.id = 1});
    driver.receive(activation_message::Focused{.id = 1});
    EXPECT_EQ(driver.resolutions, granted_to(Target::Chat, "q"));
}

// With bash: the integration script's side of the handshake. The tests play the core's part
// by hand: they hold, forward and answer as the core would.

// Long enough for bash to finish a short command and send its messages.
constexpr std::chrono::milliseconds kSettle = 800ms;

// The keys typed after the activation key. Once held, they never reach bash.
constexpr std::string_view kHeldKeys = "echo he\"\"ld-keys\r";
// What bash displays if `kHeldKeys` ever run. The quotes keep the typed command from
// matching.
constexpr std::string_view kHeldKeysRan = "held-keys";
// A line for bash to keep while Ben holds the keys.
constexpr std::string_view kKeptLine = "echo ke\"\"pt-line";

constexpr std::chrono::milliseconds kConfirmationWait =
    std::chrono::duration_cast<std::chrono::milliseconds>(kConfirmationTimeout);

// Asserts that bash's next message has the fields `expected`.
void expect_message(IntegratedBash& bash, std::string_view expected)
{
    EXPECT_EQ(bash.next_fields(5s), std::optional<std::string>(expected));
}

// Asserts that bash's next message is its version report, which comes first (FP-1). The
// report itself is checked in version_report_test.cpp.
void expect_version_report(IntegratedBash& bash)
{
    const std::optional<std::string> fields = bash.next_fields(5s);
    ASSERT_TRUE(fields.has_value());
    EXPECT_TRUE(fields->starts_with("version=")) << *fields;
}

// Starts bash with the activation key requested, and waits for its first prompt.
std::unique_ptr<IntegratedBash> start_bash(const std::optional<std::string>& bashrc = std::nullopt)
{
    auto bash = std::make_unique<IntegratedBash>(bashrc, ben::shell::testing::deliver_token, Activation::Requested);
    expect_version_report(*bash);
    expect_message(*bash, "activation-available");
    expect_message(*bash, "model-activation-available");
    expect_message(*bash, "prompt");
    return bash;
}

// Presses Enter on `kKeptLine`, and checks that it is unchanged and that the held keys never
// ran.
void expect_kept_line_unchanged(IntegratedBash& bash)
{
    bash.type("\r");
    expect_message(bash, "start");
    EXPECT_TRUE(bash.wait_for("kept-line")) << "shown: " << bash.shown();
    EXPECT_EQ(bash.shown().find(kHeldKeysRan), std::string::npos);
}

TEST(ActivationWithBash, AConfirmedHandoffLeavesBashAtItsPromptWithTheLineUnchanged)
{
    const auto bash = start_bash();
    // Fast typing: the text and the key reach readline in one read. Ben forwards up to and
    // including the key, and holds `kHeldKeys`.
    bash->type(std::string(kKeptLine) + kKey);
    expect_message(*bash, "activate;id=1");
    bash->send_answer(focus(1));
    EXPECT_EQ(bash->next_fields(kConfirmationWait), std::optional<std::string>("focused;id=1;at-end"))
        << "a timely, matching confirmation";
    // Chat takes `kHeldKeys`. Readline is back at the prompt, with its line unchanged.
    expect_kept_line_unchanged(*bash);
}

TEST(ActivationWithBash, BashDeclinesTheHandoffWhenInputIsQueuedBehindTheKey)
{
    const auto bash = start_bash();
    // The keys after the activation key reached bash with it, so Ben was not holding them:
    // for example, an earlier key that readline reads only now.
    bash->type(kKey + std::string(kHeldKeys));
    expect_message(*bash, "activate;id=1");
    bash->send_answer(focus(1));
    expect_message(*bash, "declined;id=1");
    // No Chat. Input already forwarded follows normal terminal behaviour: bash runs it.
    expect_message(*bash, "start");
    EXPECT_TRUE(bash->wait_for(kHeldKeysRan)) << "shown: " << bash->shown();
}

TEST(ActivationWithBash, AStartBeforeTheActivationMeansTheKeyWentPastThePrompt)
{
    const auto bash = start_bash();
    // Enter, then the key before `start` arrives: Ben still sees the prompt, so it forwards
    // the key and holds what follows.
    bash->type("sleep 0.3\r" + kKey);
    // Readline accepted the line before reaching the key, so `start` comes first. Ben
    // discards the held keys.
    expect_message(*bash, "start");
    // `sleep` leaves the key queued, and readline reads it at the next prompt. Ben is no
    // longer holding anything, so it declines.
    expect_message(*bash, "prompt");
    expect_message(*bash, "activate;id=1");
    bash->send_answer(decline(1));
    expect_message(*bash, "declined;id=1");
}

TEST(ActivationWithBash, AnAnswerThatComesTooLateConfirmsNothing)
{
    const auto bash = start_bash();
    bash->type(kKeptLine);
    ASSERT_TRUE(bash->wait_for("echo ke\"\"pt-line"));
    bash->type(kKey);
    expect_message(*bash, "activate;id=1");
    // Bash gives up waiting for Ben. The answer then arrives, and stays in the pipe.
    expect_message(*bash, "declined;id=1");
    bash->send_answer(focus(1));
    // The next activation skips it, because its number does not match.
    bash->type(kKey);
    expect_message(*bash, "activate;id=2");
    expect_message(*bash, "declined;id=2");
    expect_kept_line_unchanged(*bash);
}

TEST(ActivationWithBash, ReadlineReportsTheKeyOnlyWhenItReadsItAtThePrompt)
{
    const auto bash = start_bash();

    // A running program reads the key itself.
    bash->type("cat -v\r");
    ASSERT_TRUE(bash->wait_for("cat -v"));
    static_cast<void>(bash->collect(kSettle));
    bash->type("x" + kKey + "y\r");
    EXPECT_TRUE(bash->wait_for("x^]y")) << "cat should receive the key";
    bash->type("\x04");
    EXPECT_TRUE(bash->collect(kSettle).other.empty()) << "no activation for cat's key";

    // Readline takes a bracketed paste as text, with no key bindings.
    bash->type("\x1b[200~p" + kKey + "q\x1b[201~");
    EXPECT_TRUE(bash->collect(kSettle).other.empty()) << "no activation in a paste";
}

TEST(ActivationWithBash, WithoutBracketedPasteAPastedKeyStartsTheHandoff)
{
    const auto bash = start_bash("bind 'set enable-bracketed-paste off'\n");
    EXPECT_EQ(bash->raw().find("\x1b[?2004h"), std::string::npos)
        << "readline does not ask the terminal to mark pastes";
    // So a paste arrives as plain keys, and Ben sees no paste around the key. Ben forwards the
    // text and the key as they arrived, and holds the rest.
    bash->type(std::string(kKeptLine) + kKey);
    expect_message(*bash, "activate;id=1");
    bash->send_answer(focus(1));
    expect_message(*bash, "focused;id=1;at-end");
    // Chat takes the rest of the paste. Nothing pasted after the key runs.
    expect_kept_line_unchanged(*bash);
}

TEST(ActivationWithBash, ABindingOfTheUsersOwnIsKept)
{
    // A binding in one keymap keeps the key unbound in all of them.
    IntegratedBash bash(
        "bind '\"\\C-]\": \"[user-macro]\"'\n", ben::shell::testing::deliver_token, Activation::Requested);
    expect_version_report(bash);
    expect_message(bash, "model-activation-available");
    expect_message(bash, "prompt");
    bash.type(kKey);
    EXPECT_TRUE(bash.wait_for("[user-macro]")) << "the user's macro should still run";
    EXPECT_TRUE(bash.collect(kSettle).other.empty());
}

TEST(ActivationWithBash, TheKeyIsBoundOnlyOnRequest)
{
    {
        IntegratedBash bash(std::nullopt);
        expect_version_report(bash);
        expect_message(bash, "model-activation-available");
        expect_message(bash, "prompt");
        bash.type(kKey);
        EXPECT_TRUE(bash.collect(kSettle).other.empty());
    }
    // When requested, the request is not passed on to programs.
    const auto bash = start_bash();
    bash->type("echo \"[${BEN_ACTIVATION-unset}]\"\r");
    EXPECT_TRUE(bash->wait_for("[unset]")) << "shown: " << bash->shown();
}

TEST(ActivationWithBash, AltMIsBoundWithoutTheChatPreviewAndReportedAtThePrompt)
{
    IntegratedBash bash(std::nullopt);
    expect_version_report(bash);
    expect_message(bash, "model-activation-available");
    expect_message(bash, "prompt");
    bash.type(kKeptLine);
    bash.type("\x1bm");
    expect_message(bash, "activate;id=1");
    // Ben's part: answer, and bash confirms.
    bash.send_answer(Answer{.kind = Answer::Kind::Focus, .id = 1});
    expect_message(bash, "focused;id=1;at-end");
    // The line is still bash's, unchanged.
    expect_kept_line_unchanged(bash);
}

TEST(ActivationWithBash, TheConfirmationSaysWhetherTheCursorIsAtTheEndOfTheLine)
{
    IntegratedBash bash(std::nullopt);
    expect_version_report(bash);
    expect_message(bash, "model-activation-available");
    expect_message(bash, "prompt");
    // Ctrl+B moves the cursor back a character: part of the line is after it.
    bash.type(kKeptLine);
    bash.type("\x02");
    bash.type("\x1bm");
    expect_message(bash, "activate;id=1");
    bash.send_answer(Answer{.kind = Answer::Kind::Focus, .id = 1});
    expect_message(bash, "focused;id=1");
    // Ctrl+E moves it to the end.
    bash.type("\x05");
    bash.type("\x1bm");
    expect_message(bash, "activate;id=2");
    bash.send_answer(Answer{.kind = Answer::Kind::Focus, .id = 2});
    expect_message(bash, "focused;id=2;at-end");
    expect_kept_line_unchanged(bash);
}

TEST(ActivationWithBash, AltMIsBoundInEveryKeymap)
{
    // Whichever mode the user's ~/.bashrc chooses.
    for (const char* mode : {"set -o emacs", "set -o vi"})
    {
        IntegratedBash bash(std::string(mode) + "\n");
        expect_version_report(bash);
        expect_message(bash, "model-activation-available");
        expect_message(bash, "prompt");
        bash.type("bind -m vi-insert -X; bind -m vi-command -X; bind -m emacs -X\r");
        expect_message(bash, "start");
        expect_message(bash, "prompt");
        const std::string shown = bash.shown();
        std::size_t count = 0;
        for (std::size_t at = shown.find("\"\\em\" \"__ben_activate\""); at != std::string::npos;
             at = shown.find("\"\\em\" \"__ben_activate\"", at + 1))
        {
            ++count;
        }
        EXPECT_EQ(count, 3U) << mode << ": " << shown;
    }
}

TEST(ActivationWithBash, AnAltMBindingOfTheUsersOwnIsKept)
{
    // A binding in one keymap keeps Alt+M unbound in all of them.
    IntegratedBash bash("bind -m vi-command '\"\\em\": \"[user-alt-m]\"'\nbind '\"\\em\": \"[user-alt-m]\"'\n");
    expect_version_report(bash);
    expect_message(bash, "prompt");
    bash.type("\x1bm");
    EXPECT_TRUE(bash.wait_for("[user-alt-m]")) << "the user's macro should still run";
    EXPECT_TRUE(bash.collect(kSettle).other.empty());
}

} // namespace
