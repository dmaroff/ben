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
        const char* target = chat->target == Target::ModelDialog ? "ModelDialog, " : "Ask, ";
        *stream << "Granted(" << target << ::testing::PrintToString(chat->held);
        if (chat->line)
        {
            *stream << ", line " << ::testing::PrintToString(*chat->line);
        }
        *stream << ")";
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
using namespace std::string_literals;
using ben::shell::testing::IntegratedBash;
using ben::shell::testing::read_file;

// Alt+M, the key whose handoff these tests drive. The AI shortcut has its own tests below.
const std::string kKey = "\x1bm";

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
    EXPECT_EQ(parse(token, "model-activation-available"), ActivationMessage(activation_message::ModelAvailable{}));
    EXPECT_EQ(parse(token, "activate;id=7"), ActivationMessage(activation_message::Activate{.id = 7}));
    EXPECT_EQ(parse(token, "focused;id=7"), ActivationMessage(activation_message::Focused{.id = 7}));
    EXPECT_EQ(
        parse(token, "focused;id=7;at-end"),
        ActivationMessage(activation_message::Focused{.id = 7, .at_line_end = true}));
    EXPECT_EQ(parse(token, "declined;id=7"), ActivationMessage(activation_message::Declined{.id = 7}));
    EXPECT_EQ(
        parse(token, "toggled;id=7;shown=question"),
        ActivationMessage(activation_message::Toggled{.id = 7, .shown = Shown::Question}));
    EXPECT_EQ(
        parse(token, "toggled;id=8;shown=command"),
        ActivationMessage(activation_message::Toggled{.id = 8, .shown = Shown::Command}));
    // Leading zeros are digits too, and the largest 32-bit number fits.
    EXPECT_EQ(parse(token, "activate;id=007"), ActivationMessage(activation_message::Activate{.id = 7}));
    EXPECT_EQ(
        parse(token, "activate;id=4294967295"), ActivationMessage(activation_message::Activate{.id = 4294967295U}));
    for (const char* other :
         {"prompt",
          "focused;id=",
          "focused;id=+7",
          "focused;id=7;x",
          "focus;id=7",
          "activate;id=4294967296",
          "activate;id=-1",
          "activate;id= 7",
          "activation-available",
          "activation-available;x",
          ";id=7",
          "activate;id=7\n",
          "model-activation-available;x",
          "activate;id=7;at-end",
          "declined;id=7;at-end",
          "focused;id=7;at-end;at-end",
          "focused;id=;at-end",
          "focused;at-end;id=7",
          "focused;id=7;at-en",
          "ask-available;x",
          "ask-conflict;x",
          "activate;id=7;line=6c73;point=2",
          "declined;id=7;line=6c73;point=2",
          "toggled;id=",
          "toggled;id=7;at-end",
          "toggled;id=7;line=6c73;point=2",
          "toggled;id=7",
          "toggled;id=7;shown=",
          "toggled;id=7;shown=other",
          "toggled;id=7;shown=command;at-end",
          "toggled"})
    {
        EXPECT_EQ(parse(token, other), std::nullopt) << other;
    }
}

TEST(ActivationMessage, TheAskConfirmationCarriesTheLineAsBashHoldsIt)
{
    const SessionToken token = SessionToken::generate().value();
    EXPECT_EQ(parse(token, "ask-available"), ActivationMessage(activation_message::AskAvailable{}));
    EXPECT_EQ(parse(token, "ask-conflict"), ActivationMessage(activation_message::AskConflict{}));
    EXPECT_EQ(
        parse(token, "focused;id=3;line=6c73202d6c;point=2"),
        ActivationMessage(activation_message::Focused{.id = 3, .at_line_end = false, .line = "ls -l", .point = 2}));
    // An empty line, and bytes that are not UTF-8 or are control characters: the line is
    // reported as it is, and checked only before it is sent.
    EXPECT_EQ(
        parse(token, "focused;id=3;line=;point=0"),
        ActivationMessage(activation_message::Focused{.id = 3, .at_line_end = false, .line = "", .point = 0}));
    EXPECT_EQ(
        parse(token, "focused;id=3;line=ff1b09;point=3"),
        ActivationMessage(
            activation_message::Focused{.id = 3, .at_line_end = false, .line = "\xff\x1b\t", .point = 3}));
    for (const char* other :
         {"focused;id=3;line=6c7;point=1", "focused;id=3;line=6g;point=0", "focused;id=3;line=6c73;point=3",
          "focused;id=3;line=6c73", "focused;id=3;point=1",
          "focused;id=3;line=6c73;point=", "focused;id=3;line=6c73;point=-1", "focused;id=3;line=6c73;point=1;at-end",
          "focused;id=3;at-end;line=6c73;point=1", "focused;id=3;line=6c73;point=1;x",
          "focused;id=3;line=6c73;point= 1", "focused;id=;line=6c73;point=1"})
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
        static_cast<void>(handoff.message(activation_message::ModelAvailable{}, now));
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

TEST(Handoff, HeldInputGoesToTheDialogOnATimelyMatchingConfirmation)
{
    Driver driver;
    // Text, the key and what follows arrive in one read.
    driver.type("ls -l" + kKey + "echo hi\r");
    EXPECT_EQ(driver.forwarded, "ls -l" + kKey) << "forwarded up to and including the key";
    driver.receive(activation_message::Activate{.id = 1});
    driver.type("x");
    driver.receive(activation_message::Focused{.id = 1});

    EXPECT_EQ(driver.answers, std::vector{focus(1)});
    EXPECT_EQ(driver.resolutions, granted_to(Target::ModelDialog, "echo hi\rx"));
    EXPECT_EQ(driver.forwarded, "ls -l" + kKey) << "nothing held reached bash";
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
        driver.type(kKey + "echo hi\r");
        test.end_hold(driver);
        EXPECT_EQ(driver.resolutions, std::vector{discarded(test.reason)}) << test.name;
        EXPECT_EQ(driver.forwarded, kKey) << test.name << ": nothing held reached bash";
        // Later input passes through again, and is not mistaken for the held input.
        driver.wait(kSecond);
        driver.type("z");
        EXPECT_EQ(driver.forwarded, kKey + "z") << test.name;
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
    EXPECT_EQ(driver.forwarded, kKey + "z") << "input passes through again";
}

TEST(Handoff, ExactlyTheLimitIsHeld)
{
    Driver driver;
    driver.type(kKey + std::string(kMaxHeldBytes, 'a'));
    EXPECT_TRUE(driver.resolutions.empty());
    driver.receive(activation_message::Activate{.id = 1});
    driver.receive(activation_message::Focused{.id = 1});
    EXPECT_EQ(driver.resolutions, granted_to(Target::ModelDialog, std::string(kMaxHeldBytes, 'a')));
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
        driver->type(kKey + "echo hi\r");
        EXPECT_EQ(driver->forwarded.substr(before), kKey + "echo hi\r");
        EXPECT_EQ(driver->handoff.deadline(), std::nullopt) << "no hold started";
        // An activation bash reports anyway is declined.
        driver->receive(activation_message::Activate{.id = 1});
        EXPECT_EQ(driver->answers, std::vector{decline(1)});
    }
}

// A driver for which bash has bound Alt+M.
Driver model_driver()
{
    return Driver();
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
    // Bash has not bound Alt+M.
    Driver not_bound;
    not_bound.handoff = Handoff();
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

TEST(Handoff, CtrlRightBracketOpensNothingUnlessItIsTheAiShortcut)
{
    // The Chat preview's key is gone: with another AI shortcut, `Ctrl+]` is an ordinary key.
    Driver driver = model_driver();
    driver.handoff.set_ai_shortcut(AiShortcut::F5);
    static_cast<void>(driver.handoff.message(activation_message::AskAvailable{}, driver.now));
    driver.type("\x1dq");
    EXPECT_EQ(driver.forwarded, "\x1dq");
    EXPECT_EQ(driver.handoff.deadline(), std::nullopt) << "no hold started";
    driver.receive(activation_message::Activate{.id = 1});
    EXPECT_EQ(driver.answers, std::vector{decline(1)});
}

// A driver for which bash has bound the AI shortcut, `shortcut`.
Driver ask_driver(AiShortcut shortcut = AiShortcut::CtrlSpace)
{
    Driver driver;
    driver.handoff.set_ai_shortcut(shortcut);
    static_cast<void>(driver.handoff.message(activation_message::AskAvailable{}, driver.now));
    return driver;
}

// The ask handler's confirmation of activation `id` for `line`.
activation_message::Focused ask_confirmation(std::uint32_t id, std::string line)
{
    return activation_message::Focused{.id = id, .at_line_end = false, .line = std::move(line), .point = 0};
}

TEST(Handoff, CtrlSpaceIsForwardedAsTheAskSequenceAndNeverAsItself)
{
    Driver driver = ask_driver();
    // Text, the key and more keys in one read.
    driver.type("list files\0echo hi\r"s);
    EXPECT_EQ(driver.forwarded, "list files\x18\x06") << "the key's NUL never reaches bash";
    driver.receive(activation_message::Activate{.id = 1});
    driver.type("x");
    driver.receive(ask_confirmation(1, "list files"));
    EXPECT_EQ(driver.answers, std::vector{focus(1)});
    const Resolution granted =
        resolution::Granted{.target = Target::Ask, .held = "echo hi\rx", .at_line_end = false, .line = "list files"};
    EXPECT_EQ(driver.resolutions, std::vector{granted}) << "the held keys are the core's to discard";
    EXPECT_EQ(driver.forwarded, "list files\x18\x06");
}

TEST(Handoff, EverySupportedShortcutInOneReadIsForwardedAsTheAskSequence)
{
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        Driver driver = ask_driver(key.shortcut);
        driver.type("list files" + std::string(key.bytes) + "x");
        EXPECT_EQ(driver.forwarded, "list files\x18\x06") << key.name << ": no byte of the key reaches bash";
        driver.receive(activation_message::Activate{.id = 1});
        driver.receive(ask_confirmation(1, "list files"));
        const Resolution granted =
            resolution::Granted{.target = Target::Ask, .held = "x", .at_line_end = false, .line = "list files"};
        EXPECT_EQ(driver.resolutions, std::vector{granted}) << key.name;

        // Only the configured key is the shortcut: every other one is an ordinary key.
        for (const AiShortcutKey& other : kAiShortcuts)
        {
            if (other.shortcut == key.shortcut)
            {
                continue;
            }
            Driver unconfigured = ask_driver(key.shortcut);
            const std::string typed = "a" + std::string(other.bytes) + "b";
            unconfigured.type(typed);
            EXPECT_EQ(unconfigured.forwarded, typed) << key.name << " configured, " << other.name << " typed";
            EXPECT_EQ(unconfigured.handoff.deadline(), std::nullopt) << "no hold started";
        }
    }
}

TEST(Handoff, TheAiShortcutPassesThroughUnchangedWhenItCannotBeRecognized)
{
    struct Case
    {
        const char* name;
        Driver driver;
        std::string keys;
    };
    std::vector<Case> cases;
    // Bash has not reported its ask binding: before startup ends, or after a conflict.
    cases.push_back({.name = "not bound", .driver = Driver(), .keys = "a\0b"s});
    cases.back().driver.handoff.set_ai_shortcut(AiShortcut::CtrlSpace);
    // A program is running, or the state is unknown.
    cases.push_back({.name = "not at the prompt", .driver = ask_driver(), .keys = "a\0b"s});
    cases.back().driver.at_prompt = false;
    // Inside a bracketed paste.
    cases.push_back({.name = "in a paste", .driver = ask_driver(), .keys = "\x1b[200~a\0b"s});
    cases.push_back({.name = "F5 in a paste", .driver = ask_driver(AiShortcut::F5), .keys = "\x1b[200~a\x1b[15~b"});
    // A function key's sequence split across two reads, as a slow connection could split it.
    cases.push_back({.name = "F5 split", .driver = ask_driver(AiShortcut::F5), .keys = ""});
    cases.back().driver.type("a\x1b[1");
    cases.back().keys = "5~b";
    // `ESC ESC [15~`: Alt+F5, not F5.
    cases.push_back({.name = "after another escape", .driver = ask_driver(AiShortcut::F5), .keys = "a\x1b\x1b[15~b"});

    for (Case& test : cases)
    {
        const std::size_t before = test.driver.forwarded.size();
        test.driver.type(test.keys);
        EXPECT_EQ(test.driver.forwarded.substr(before), test.keys) << test.name;
        EXPECT_EQ(test.driver.forwarded.find(kAskSequence), std::string::npos) << test.name;
        EXPECT_EQ(test.driver.handoff.deadline(), std::nullopt) << test.name << ": no hold started";
        // Bash's own binding of the key, the safety net, reports it anyway: declined.
        test.driver.receive(activation_message::Activate{.id = 1});
        EXPECT_EQ(test.driver.answers, std::vector{decline(1)}) << test.name;
    }
}

TEST(Handoff, AfterEnterTheAiShortcutPassesThroughUntilTheNextPrompt)
{
    for (const std::string_view enter : {"\r", "\n"})
    {
        Driver driver = ask_driver();
        // Enter and the key in one read: the command that starts receives the key unchanged.
        driver.type("cat -v" + std::string(enter) + "\0x"s);
        EXPECT_EQ(driver.forwarded, "cat -v" + std::string(enter) + "\0x"s);
        // In a later read too, until bash shows its prompt again.
        driver.type("\0"s);
        EXPECT_EQ(driver.forwarded.back(), '\0');
        EXPECT_EQ(driver.handoff.deadline(), std::nullopt);

        driver.handoff.prompt_shown();
        driver.type("ls\0"s);
        EXPECT_TRUE(driver.forwarded.ends_with("ls\x18\x06")) << ::testing::PrintToString(driver.forwarded);
        EXPECT_NE(driver.handoff.deadline(), std::nullopt) << "recognized again";
    }
    // Enter inside a paste is text, not a submitted line.
    Driver pasted = ask_driver();
    pasted.type("\x1b[200~a\rb\x1b[201~\0"s);
    EXPECT_TRUE(pasted.forwarded.ends_with("\x1b[201~\x18\x06")) << ::testing::PrintToString(pasted.forwarded);
}

TEST(Handoff, ASecondShortcutWhileOneIsHeldIsHeldAndDropped)
{
    Driver driver = ask_driver();
    driver.type("ls\0\0"s);
    EXPECT_EQ(driver.forwarded, "ls\x18\x06") << "only the first is translated";
    driver.receive(activation_message::Activate{.id = 1});
    driver.receive(ask_confirmation(1, "ls"));
    const Resolution granted =
        resolution::Granted{.target = Target::Ask, .held = "\0"s, .at_line_end = false, .line = "ls"};
    EXPECT_EQ(driver.resolutions, std::vector{granted});
}

TEST(Handoff, AToggleGivesTheHeldKeysBackWithThePasteStateOfTheirStart)
{
    Driver driver = ask_driver();
    driver.type("ls\0ab"s);
    driver.type("\x1b[200~c");
    EXPECT_EQ(driver.forwarded, "ls\x18\x06");
    driver.receive(activation_message::Toggled{.id = 1, .shown = Shown::Command});
    // Not in a paste when the hold began, though the held keys started one.
    EXPECT_TRUE(driver.paste.in_paste());
    const Resolution toggled =
        resolution::Toggled{.held = "ab\x1b[200~c", .paste = PasteTracker{}, .shown = Shown::Command};
    EXPECT_EQ(driver.resolutions, std::vector{toggled});
    EXPECT_TRUE(driver.answers.empty()) << "a toggle needs no answer";
    // Input passes through again.
    driver.type("d");
    EXPECT_EQ(
        driver.forwarded, "ls\x18\x06"
                          "d");
}

TEST(Handoff, AToggleEndsOnlyAnAskHoldNotYetAnswered)
{
    // No hold: a toggle of a key bash received itself.
    Driver idle = ask_driver();
    idle.receive(activation_message::Toggled{.id = 1});
    // The model dialog's hold.
    Driver model;
    model.type(std::string(kKey) + "x");
    model.receive(activation_message::Toggled{.id = 1});
    // A request bash has asked for: only its confirmation or decline ends it.
    Driver asked = ask_driver();
    asked.type("ls\0x"s);
    asked.receive(activation_message::Activate{.id = 1});
    asked.receive(activation_message::Toggled{.id = 1});
    for (Driver* driver : {&idle, &model, &asked})
    {
        EXPECT_TRUE(driver->resolutions.empty());
    }
    EXPECT_TRUE(model.handoff.deadline().has_value()) << "still held";
    EXPECT_TRUE(asked.handoff.deadline().has_value()) << "still held";
}

TEST(Handoff, AConfirmationThatDoesNotMatchTheKeyIsAmbiguous)
{
    // The ask handler always reports the line, and only it does.
    Driver ask = ask_driver();
    ask.type("ls\0x"s);
    ask.receive(activation_message::Activate{.id = 1});
    ask.receive(activation_message::Focused{.id = 1, .at_line_end = true});
    Driver model;
    model.type(std::string(kKey) + "x");
    model.receive(activation_message::Activate{.id = 1});
    model.receive(ask_confirmation(1, "ls"));
    for (Driver* driver : {&ask, &model})
    {
        EXPECT_EQ(driver->resolutions, std::vector{discarded(DiscardReason::Ambiguous)});
        EXPECT_EQ(driver->forwarded.find('x'), std::string::npos) << "held keys never reach bash";
    }
}

TEST(Handoff, AnAskThatBashDeclinesOrNeverConfirmsSendsNothing)
{
    Driver declined = ask_driver();
    declined.type("ls\0x"s);
    declined.receive(activation_message::Activate{.id = 1});
    declined.receive(activation_message::Declined{.id = 1});
    Driver silent = ask_driver();
    silent.type("ls\0x"s);
    silent.wait(kSecond);
    EXPECT_EQ(declined.resolutions, std::vector{discarded(DiscardReason::Declined)});
    EXPECT_EQ(silent.resolutions, std::vector{discarded(DiscardReason::TimedOut)});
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

// Asserts that bash's next message, after any line report, has the fields `expected`, or for
// a prompt or start report, is of that kind. The reports themselves are checked in
// prompt_test.cpp.
void expect_message(IntegratedBash& bash, std::string_view expected)
{
    std::optional<std::string> fields = bash.next_fields(5s);
    while (fields && fields->starts_with("submitted;"))
    {
        fields = bash.next_fields(5s);
    }
    if (fields && (expected == "prompt" || expected == "start"))
    {
        fields = fields->substr(0, fields->find(';'));
    }
    EXPECT_EQ(fields, std::optional<std::string>(expected));
}

// Asserts that bash's next message is its version report, which comes first (FP-1). The
// report itself is checked in version_report_test.cpp.
void expect_version_report(IntegratedBash& bash)
{
    const std::optional<std::string> fields = bash.next_fields(5s);
    ASSERT_TRUE(fields.has_value());
    EXPECT_TRUE(fields->starts_with("version=")) << *fields;
}

// Starts bash, which binds Alt+M, and waits for its first prompt.
std::unique_ptr<IntegratedBash> start_bash(const std::optional<std::string>& bashrc = std::nullopt)
{
    auto bash = std::make_unique<IntegratedBash>(bashrc);
    expect_version_report(*bash);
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
    // The dialog takes `kHeldKeys`. Readline is back at the prompt, with its line unchanged.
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
    // No dialog. Input already forwarded follows normal terminal behaviour: bash runs it.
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
    EXPECT_TRUE(bash->wait_for("x^[my")) << "cat should receive the key";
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
    // The dialog takes the rest of the paste. Nothing pasted after the key runs.
    expect_kept_line_unchanged(*bash);
}

TEST(ActivationWithBash, CtrlRightBracketIsNoLongerBoundForChat)
{
    // Without an AI shortcut, `Ctrl+]` keeps readline's own binding, and bash reports nothing.
    IntegratedBash bash(std::nullopt);
    expect_version_report(bash);
    expect_message(bash, "model-activation-available");
    expect_message(bash, "prompt");
    bash.type("bind -m emacs -p | grep -F '\"\\C-]\"'\r");
    EXPECT_TRUE(bash.wait_for("character-search")) << "shown: " << bash.shown();
    bash.type("\x1d");
    EXPECT_TRUE(bash.collect(kSettle).other.empty()) << "no activation for Ctrl+]";
}

TEST(ActivationWithBash, AltMIsReportedAtThePrompt)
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
        for (std::size_t at = shown.find("\"\\em\" \"__ben_activate \\\"$_\\\"\""); at != std::string::npos;
             at = shown.find("\"\\em\" \"__ben_activate \\\"$_\\\"\"", at + 1))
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
