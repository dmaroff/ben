#include "readline/prompt.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>

#include "shell_test_support.hpp"

namespace
{

using namespace std::chrono_literals;
using ben::shell::readline::PasteTracker;
using ben::shell::readline::ShellMessage;
using ben::shell::testing::IntegratedBash;

// Long enough for bash to finish a short command and send its messages.
constexpr std::chrono::milliseconds kSettle = 800ms;

// A prompt message as it appears in bash's raw output.
std::string raw_message(const std::string& token_hex, std::string_view fields)
{
    return "\x1b]7777;token=" + token_hex + ";" + std::string(fields) + "\x07";
}

TEST(Prompt, BashReportsPromptThenStartThenPromptAndForgeriesAreRejected)
{
    IntegratedBash bash(std::nullopt);
    EXPECT_EQ(bash.collect(kSettle).messages, std::vector{ShellMessage::Prompt}) << "the first prompt";

    // A running command prints messages claiming that bash is at its prompt.
    const std::string wrong(32, '0');
    std::ofstream(bash.home() / "forged", std::ios::binary)
        << "forged-begin\x1b]7777;token=" << wrong << ";prompt\x07\x1b]7777;prompt\x07" << "forged-end\n";
    bash.type("cat ~/forged; sleep 0.2\r");

    const ben::shell::testing::Collected collected = bash.collect(kSettle);
    EXPECT_EQ(collected.messages, (std::vector{ShellMessage::Start, ShellMessage::Prompt}));
    EXPECT_EQ(collected.forged, 2u) << "both forgeries reached Ben and were rejected";
    EXPECT_TRUE(bash.wait_for("forged-beginforged-end")) << "messages are not displayed";
}

TEST(Prompt, AScalarPromptCommandAndPs0KeepWorkingBeforeBensHook)
{
    // The user's hook ends in `;`, which breaks a hook joined on with another `;`.
    IntegratedBash bash(
        std::string(
            "PROMPT_COMMAND='echo \"user-hook last=$?\";'\n"
            "PS0='[ps0-marker]'\n"
            "PS1='ps1-last=$? $ '\n"));
    bash.type("false\r");

    // PS0 is shown, then Ben's start message; the user's hook sees the status of `false`,
    // then Ben's prompt message follows.
    const std::string expected = "[ps0-marker]" + raw_message(bash.token_hex(), "start") + "user-hook last=1\r\n" +
                                 raw_message(bash.token_hex(), "prompt");
    EXPECT_TRUE(bash.wait_for_raw(expected)) << "raw output: " << bash.raw();
    // Ben's hook ran last, and the prompt still sees the status of `false`.
    EXPECT_TRUE(bash.wait_for("ps1-last=1 $ ")) << "shown: " << bash.shown();
}

TEST(Prompt, AnArrayPromptCommandRunsInOrderBeforeBensHook)
{
    // Bash runs every element of an array `PROMPT_COMMAND` from 5.1.
    if (std::system("bash --norc -c '((BASH_VERSINFO[0] * 100 + BASH_VERSINFO[1] >= 501))'") != 0)
    {
        GTEST_SKIP() << "bash before 5.1 runs only the first element";
    }
    IntegratedBash bash(std::string("PROMPT_COMMAND=('echo first-hook' 'echo second-hook')\n"));
    const std::string expected = "first-hook\r\nsecond-hook\r\n" + raw_message(bash.token_hex(), "prompt");
    EXPECT_TRUE(bash.wait_for_raw(expected)) << "raw output: " << bash.raw();
}

// Ben's prompt mark, as bash prints it: the colour, the symbol, the foreground reset, a
// space. Readline does not print the \[ \] around the colour codes.
std::string printed_mark(std::string_view style, std::string_view symbol)
{
    if (style.empty())
    {
        return std::string(symbol) + " ";
    }
    return "\x1b[" + std::string(style) + "m" + std::string(symbol) + "\x1b[39m ";
}

constexpr std::string_view kBeta = "\xce\xb2";
constexpr std::string_view kTrueColor = "38;2;120;138;155";

// A `~/.bashrc` that selects `locale` and defines `count_marks`, which prints how many β
// and -B marks PS1 holds.
std::string marked_bashrc(std::string_view locale, std::string_view rest)
{
    return "LC_ALL=" + std::string(locale) +
           "\n"
           "count_marks() { local b=${PS1//$'\\xce\\xb2'/} a=${PS1//-B/}; "
           "echo \"marks beta=$(( ${#PS1} - ${#b} )) ascii=$(( (${#PS1} - ${#a}) / 2 ))\"; }\n" +
           std::string(rest);
}

TEST(PromptMark, InAUtf8LocaleBetaInBensColourComesRightBeforeThePrompt)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, std::string(kTrueColor));
    EXPECT_TRUE(bash.wait_for(printed_mark(kTrueColor, kBeta) + "user$ ")) << "shown: " << bash.shown();
    // Each prompt replaces the mark of the one before.
    for (int command = 0; command < 3; ++command)
    {
        bash.type("true\r");
    }
    bash.type("count_marks\r");
    EXPECT_TRUE(bash.wait_for("marks beta=1 ascii=0\r\n")) << "shown: " << bash.shown();
}

TEST(PromptMark, ReadlineCountsTheMarkAsTheColumnsItTakes)
{
    // The terminal has 80 columns. Readline wraps the line, printing " \r", when the cursor
    // reaches the last column, which it finds from the prompt's width: β is one column, -B
    // two, and the colour codes none.
    for (const auto& [locale, symbol] : {std::pair<std::string_view, std::string_view>{"C.UTF-8", kBeta}, {"C", "-B"}})
    {
        IntegratedBash bash(
            marked_bashrc(locale, "PS1='u$ '\n"), ben::shell::testing::deliver_token,
            ben::shell::testing::Activation::NotRequested, std::string(kTrueColor));
        const std::size_t prompt_columns = (symbol == kBeta ? 1 : 2) + std::string_view(" u$ ").size();
        bash.type(std::string(80 - prompt_columns - 1, 'x'));
        bash.collect_for(kSettle);
        const std::size_t before_last = bash.raw().size();
        EXPECT_EQ(bash.raw().find(" \r"), std::string::npos) << locale << ": wrapped too early";
        bash.type("x");
        bash.collect_for(kSettle);
        EXPECT_EQ(bash.raw().substr(before_last), "x \r") << locale;
    }
}

TEST(PromptMark, WithoutAUtf8LocaleTheMarkIsAscii)
{
    IntegratedBash bash(
        marked_bashrc("C", "PS1='user$ '\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, "90");
    EXPECT_TRUE(bash.wait_for(printed_mark("90", "-B") + "user$ ")) << "shown: " << bash.shown();
    EXPECT_EQ(bash.shown().find(kBeta), std::string::npos);
}

TEST(PromptMark, ChangingTheLocaleSwapsTheMarkWithoutRepeatingIt)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, std::string(kTrueColor));
    bash.type("LC_ALL=C\r");
    EXPECT_TRUE(bash.wait_for(printed_mark(kTrueColor, "-B") + "user$ ")) << "shown: " << bash.shown();
    bash.type("count_marks\r");
    EXPECT_TRUE(bash.wait_for("marks beta=0 ascii=1\r\n")) << "shown: " << bash.shown();
    bash.type("LC_ALL=C.UTF-8\r");
    bash.type("count_marks\r");
    EXPECT_TRUE(bash.wait_for("marks beta=1 ascii=0\r\n")) << "shown: " << bash.shown();
}

TEST(PromptMark, APromptRebuiltByTheUsersHookIsMarkedOnce)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PROMPT_COMMAND='PS1=\"rebuilt-$((++n))$ \"'\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, std::string(kTrueColor));
    EXPECT_TRUE(bash.wait_for(printed_mark(kTrueColor, kBeta) + "rebuilt-1$ ")) << "shown: " << bash.shown();
    bash.type("true\r");
    EXPECT_TRUE(bash.wait_for(printed_mark(kTrueColor, kBeta) + "rebuilt-2$ ")) << "shown: " << bash.shown();
    bash.type("count_marks\r");
    EXPECT_TRUE(bash.wait_for("marks beta=1 ascii=0\r\n")) << "shown: " << bash.shown();
}

TEST(PromptMark, LeadingNewlinesStayFirstSoTheMarkIsOnThePromptsLine)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PS1='\\n\\nuser$ '\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, "");
    // Readline prints the newlines of a prompt its own way, so only the last is matched.
    EXPECT_TRUE(bash.wait_for("\n" + printed_mark("", kBeta) + "user$ ")) << "shown: " << bash.shown();
    bash.type("[[ $PS1 == '\\n\\n'$'\\xce\\xb2'' user$ ' ]] && echo lead-kept-$((1 + 1))\r");
    EXPECT_TRUE(bash.wait_for("lead-kept-2\r\n")) << "shown: " << bash.shown();
}

TEST(PromptMark, AStyleThatIsNotSgrParametersIsIgnoredAndNeverExpanded)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, "1m$(touch ~/expanded)`touch ~/expanded`");
    EXPECT_TRUE(bash.wait_for(printed_mark("", kBeta) + "user$ ")) << "shown: " << bash.shown();
    bash.type("true\r");
    bash.type("count_marks\r");
    EXPECT_TRUE(bash.wait_for("marks beta=1 ascii=0\r\n")) << "shown: " << bash.shown();
    EXPECT_FALSE(std::filesystem::exists(bash.home() / "expanded"));
    EXPECT_EQ(bash.raw().find("\x1b[1m"), std::string::npos);
}

TEST(PromptMark, WithoutAStyleFromBenThereIsNoMarkAndTheVariableIsNotInherited)
{
    IntegratedBash bash(marked_bashrc("C.UTF-8", "PS1='user$ '\n"));
    bash.type("count_marks; echo \"[${BEN_HINT_SGR-unset}]\"\r");
    EXPECT_TRUE(bash.wait_for("marks beta=0 ascii=0\r\n[unset]\r\n")) << "shown: " << bash.shown();

    IntegratedBash marked(
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token,
        ben::shell::testing::Activation::NotRequested, "90");
    marked.type("echo \"[${BEN_HINT_SGR-unset}]\"; env | grep -c __ben_mark\r");
    EXPECT_TRUE(marked.wait_for("[unset]\r\n0\r\n")) << "shown: " << marked.shown();
}

TEST(Prompt, PasteMarkersAreRecognizedWhenSplitAcrossReads)
{
    PasteTracker paste;
    // An ESC that begins no marker, then one that does.
    for (const std::string_view read : {"a\x1b\x1b[2", "0", "0~"})
    {
        paste.observe(read);
    }
    EXPECT_TRUE(paste.in_paste()) << "the start marker arrived in three reads";
    for (const std::string_view read : {"text\x1b", "[201", "~"})
    {
        paste.observe(read);
    }
    EXPECT_FALSE(paste.in_paste()) << "the end marker arrived in three reads";
    // An arrow key shares the marker's first byte but starts no paste.
    paste.observe("\x1b[A");
    EXPECT_FALSE(paste.in_paste());
}

TEST(Prompt, CtrlSpaceInsideAPasteIsPastedText)
{
    PasteTracker paste;
    std::vector<bool> nul_in_paste;
    // One byte per read, the most a marker can be split.
    const std::string input("\0\x1b[200~a\0b\x1b[201~\0", 17);
    for (const char byte : input)
    {
        paste.observe(std::string_view(&byte, 1));
        if (byte == '\0')
        {
            nul_in_paste.push_back(paste.in_paste());
        }
    }
    EXPECT_EQ(nul_in_paste, (std::vector<bool>{false, true, false}));
}

} // namespace
