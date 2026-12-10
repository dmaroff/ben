#include "readline/prompt.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <fstream>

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
    IntegratedBash bash(std::string("PROMPT_COMMAND='echo \"user-hook last=$?\";'\n"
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
