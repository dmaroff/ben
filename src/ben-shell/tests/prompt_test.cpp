#include "readline/prompt.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "shell_test_support.hpp"

namespace
{

using namespace std::chrono_literals;
using ben::shell::SessionToken;
using ben::shell::readline::HistoryEntry;
using ben::shell::readline::HistoryState;
using ben::shell::readline::PasteTracker;
using ben::shell::readline::PromptReport;
using ben::shell::readline::ShellMessage;
using ben::shell::readline::StartReport;
using ben::shell::readline::SubmittedLine;
using ben::shell::testing::IntegratedBash;

// Long enough for bash to finish a short command and send its messages.
constexpr std::chrono::milliseconds kSettle = 800ms;

// The start of a message as it appears in bash's raw output, up to `fields`.
std::string raw_message_start(const std::string& token_hex, std::string_view fields)
{
    return "\x1b]7777;token=" + token_hex + ";" + std::string(fields);
}

// Whether `parts` occur in `text` in order, each after the one before.
bool contains_in_order(std::string_view text, std::initializer_list<std::string_view> parts)
{
    std::size_t from = 0;
    for (const std::string_view part : parts)
    {
        const std::size_t found = text.find(part, from);
        if (found == std::string_view::npos)
        {
            return false;
        }
        from = found + part.size();
    }
    return true;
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

    // Ben's hook ran last, and the prompt still sees the status of `false`.
    EXPECT_TRUE(bash.wait_for("ps1-last=1 $ ")) << "shown: " << bash.shown();
    // PS0 is shown, then Ben's start message; the user's hook sees the status of `false`,
    // then Ben's prompt message follows, with that status too.
    EXPECT_TRUE(contains_in_order(
        bash.raw(), {"[ps0-marker]", raw_message_start(bash.token_hex(), "start;n=1;"), "\x07user-hook last=1\r\n",
                     raw_message_start(bash.token_hex(), "prompt;n=2;status=1;pipe=1;last=1;hooks=1;")}))
        << "raw output: " << bash.raw();
}

TEST(Prompt, AnArrayPromptCommandRunsInOrderBeforeBensHook)
{
    // Bash runs every element of an array `PROMPT_COMMAND` from 5.1.
    if (std::system("bash --norc -c '((BASH_VERSINFO[0] * 100 + BASH_VERSINFO[1] >= 501))'") != 0)
    {
        GTEST_SKIP() << "bash before 5.1 runs only the first element";
    }
    IntegratedBash bash(std::string("PROMPT_COMMAND=('echo first-hook' 'echo second-hook')\n"));
    const std::string expected = "first-hook\r\nsecond-hook\r\n" + raw_message_start(bash.token_hex(), "prompt;n=1;");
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
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token, std::string(kTrueColor));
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
            marked_bashrc(locale, "PS1='u$ '\n"), ben::shell::testing::deliver_token, std::string(kTrueColor));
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
    IntegratedBash bash(marked_bashrc("C", "PS1='user$ '\n"), ben::shell::testing::deliver_token, "90");
    EXPECT_TRUE(bash.wait_for(printed_mark("90", "-B") + "user$ ")) << "shown: " << bash.shown();
    EXPECT_EQ(bash.shown().find(kBeta), std::string::npos);
}

TEST(PromptMark, ChangingTheLocaleSwapsTheMarkWithoutRepeatingIt)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token, std::string(kTrueColor));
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
        std::string(kTrueColor));
    EXPECT_TRUE(bash.wait_for(printed_mark(kTrueColor, kBeta) + "rebuilt-1$ ")) << "shown: " << bash.shown();
    bash.type("true\r");
    EXPECT_TRUE(bash.wait_for(printed_mark(kTrueColor, kBeta) + "rebuilt-2$ ")) << "shown: " << bash.shown();
    bash.type("count_marks\r");
    EXPECT_TRUE(bash.wait_for("marks beta=1 ascii=0\r\n")) << "shown: " << bash.shown();
}

TEST(PromptMark, LeadingNewlinesStayFirstSoTheMarkIsOnThePromptsLine)
{
    IntegratedBash bash(marked_bashrc("C.UTF-8", "PS1='\\n\\nuser$ '\n"), ben::shell::testing::deliver_token, "");
    // Readline prints the newlines of a prompt its own way, so only the last is matched.
    EXPECT_TRUE(bash.wait_for("\n" + printed_mark("", kBeta) + "user$ ")) << "shown: " << bash.shown();
    bash.type("[[ $PS1 == '\\n\\n'$'\\xce\\xb2'' user$ ' ]] && echo lead-kept-$((1 + 1))\r");
    EXPECT_TRUE(bash.wait_for("lead-kept-2\r\n")) << "shown: " << bash.shown();
}

TEST(PromptMark, AStyleThatIsNotSgrParametersIsIgnoredAndNeverExpanded)
{
    IntegratedBash bash(
        marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token,
        "1m$(touch ~/expanded)`touch ~/expanded`");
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

    IntegratedBash marked(marked_bashrc("C.UTF-8", "PS1='user$ '\n"), ben::shell::testing::deliver_token, "90");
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

// Report fields, authenticated with a fresh token, then parsed with `parse`.
template <typename Parse> auto parsed(std::string_view fields, Parse parse)
{
    const SessionToken token = SessionToken::generate().value();
    const auto payload = token.authenticate("token=" + std::string(token.as_hex()) + ";" + std::string(fields));
    EXPECT_TRUE(payload.has_value());
    return parse(*payload);
}

std::optional<PromptReport> prompt_report(std::string_view fields)
{
    return parsed(fields, ben::shell::readline::parse_prompt_report);
}

std::optional<StartReport> start_report(std::string_view fields)
{
    return parsed(fields, ben::shell::readline::parse_start_report);
}

std::optional<SubmittedLine> submitted_line(std::string_view fields)
{
    return parsed(fields, ben::shell::readline::parse_submitted_line);
}

// `bytes` as the integration script encodes them: two lowercase hex digits a byte.
std::string hex(std::string_view bytes)
{
    std::string encoded;
    for (const char byte : bytes)
    {
        encoded += std::format("{:02x}", static_cast<unsigned char>(byte));
    }
    return encoded;
}

TEST(PromptReport, CarriesThePromptNumberStatusHooksJobsAndHistory)
{
    const std::string state =
        hex("/home/user") + "," + hex("ignoreboth") + ",," + hex("   42  for x in 1; do\n  echo $x\ndone\n");
    EXPECT_EQ(
        prompt_report("prompt;n=7;status=1;pipe=0,1;last=1;hooks=0;jobs=2;on=1;state=" + state),
        (PromptReport{
            .prompt = 7,
            .status = 1,
            .pipe_status = {0, 1},
            .hook_last = true,
            .hooks_before = false,
            .jobs = 2,
            .working_directory = "/home/user",
            .history =
                HistoryState{
                    .on = true,
                    .control = "ignoreboth",
                    .ignore = "",
                    .last_known = true,
                    .last = HistoryEntry{.number = 42, .text = "for x in 1; do\n  echo $x\ndone"},
                },
        }));
}

TEST(PromptReport, AnUnknownStatusTooLongPartsAndAnEmptyHistoryAreReportedAsSuch)
{
    const std::optional<PromptReport> unknown =
        prompt_report("prompt;n=1;status=-;pipe=-;last=0;hooks=1;jobs=0;on=0;state=-,-,-,-");
    ASSERT_TRUE(unknown.has_value());
    EXPECT_EQ(unknown->status, std::nullopt);
    EXPECT_TRUE(unknown->pipe_status.empty());
    EXPECT_FALSE(unknown->hook_last);
    EXPECT_TRUE(unknown->hooks_before);
    EXPECT_EQ(unknown->working_directory, std::nullopt);
    EXPECT_EQ(unknown->history, (HistoryState{.on = false, .control = std::nullopt, .ignore = std::nullopt}));
    EXPECT_FALSE(unknown->history.last_known) << "an entry too long to report cannot be compared";

    const std::optional<PromptReport> empty =
        prompt_report("prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=" + hex("/") + ",,,");
    ASSERT_TRUE(empty.has_value());
    EXPECT_TRUE(empty->history.last_known);
    EXPECT_EQ(empty->history.last, std::nullopt) << "the history is empty";

    // An edited entry is marked with `*`.
    const std::optional<PromptReport> edited =
        prompt_report("prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=,,," + hex("    3* ls\n"));
    ASSERT_TRUE(edited.has_value());
    EXPECT_EQ(edited->history.last, (HistoryEntry{.number = 3, .text = "ls"}));
}

TEST(PromptReport, AnythingMalformedIsNoReport)
{
    const std::string good_state = "on=1;state=,,,";
    for (const std::string& fields : std::vector<std::string>{
             "prompt",
             "prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0",
             "prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;" + good_state + ";x=1",
             "prompt;status=0;n=1;pipe=0;last=1;hooks=0;jobs=0;" + good_state,
             "prompt;n=1;status=1;pipe=-;last=1;hooks=0;jobs=0;" + good_state,
             "prompt;n=1;status=-;pipe=1;last=1;hooks=0;jobs=0;" + good_state,
             "prompt;n=1;status=256;pipe=0;last=1;hooks=0;jobs=0;" + good_state,
             "prompt;n=1;status=0;pipe=0,;last=1;hooks=0;jobs=0;" + good_state,
             "prompt;n=1;status=0;pipe=0;last=2;hooks=0;jobs=0;" + good_state,
             "prompt;n=-1;status=0;pipe=0;last=1;hooks=0;jobs=0;" + good_state,
             "prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=,,",
             "prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=,,,,",
             "prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=2,,,",
             "prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=zz,,,",
         })
    {
        EXPECT_EQ(prompt_report(fields), std::nullopt) << fields;
    }
    // An entry of another form is reported, but cannot be compared.
    const std::optional<PromptReport> odd =
        prompt_report("prompt;n=1;status=0;pipe=0;last=1;hooks=0;jobs=0;on=1;state=,,," + hex("ls\n"));
    ASSERT_TRUE(odd.has_value());
    EXPECT_FALSE(odd->history.last_known);
}

TEST(StartReport, CarriesThePromptNumberAndHistory)
{
    EXPECT_EQ(
        start_report("start;n=4;on=1;state=" + hex("/tmp") + ",-," + hex("ls*") + "," + hex("    9  ls\n")),
        (StartReport{
            .prompt = 4,
            .working_directory = "/tmp",
            .history =
                HistoryState{
                    .on = true,
                    .control = std::nullopt,
                    .ignore = "ls*",
                    .last_known = true,
                    .last = HistoryEntry{.number = 9, .text = "ls"},
                },
        }));
    EXPECT_EQ(start_report("start"), std::nullopt);
    EXPECT_EQ(start_report("start;n=4;state=,,,"), std::nullopt);
    EXPECT_EQ(start_report("start;n=4;on=1;state=,,,;x"), std::nullopt);
}

TEST(SubmittedLine, CarriesThePromptNumberAndTheLine)
{
    EXPECT_EQ(
        submitted_line("submitted;n=2;line=" + hex(" echo hi\nls")),
        (SubmittedLine{.prompt = 2, .line = " echo hi\nls"}));
    EXPECT_EQ(submitted_line("submitted;n=2;line="), (SubmittedLine{.prompt = 2, .line = ""}));
    EXPECT_EQ(submitted_line("submitted;n=2;line=-"), (SubmittedLine{.prompt = 2, .line = std::nullopt}));
    EXPECT_EQ(submitted_line("submitted;n=2"), std::nullopt);
    EXPECT_EQ(submitted_line("submitted;line=61;n=2"), std::nullopt);
    EXPECT_EQ(submitted_line("submitted;n=2;line=6"), std::nullopt);
}

// The fields of every authenticated report bash sends within `duration`.
std::vector<std::string> reports(IntegratedBash& bash, std::chrono::milliseconds duration)
{
    const ben::shell::testing::Collected collected = bash.collect(duration);
    std::vector<std::string> fields = collected.lines;
    fields.insert(fields.end(), collected.other.begin(), collected.other.end());
    return fields;
}

TEST(Prompt, ReportsCountPromptsAndCarryTheStatusPipeStatusAndHistory)
{
    IntegratedBash bash(std::string("HISTCONTROL=ignoredups\n"));
    ASSERT_TRUE(bash.wait_for("$ "));
    bash.collect(kSettle);
    bash.type("false | true\r");
    std::vector<std::string> fields;
    for (int count = 0; count < 3; ++count)
    {
        const std::optional<std::string> next = bash.next_fields(5s);
        ASSERT_TRUE(next.has_value()) << count;
        fields.push_back(*next);
    }
    EXPECT_EQ(fields[0], "submitted;n=1;line=" + hex("false | true"));
    EXPECT_TRUE(fields[1].starts_with("start;n=1;on=1;state=")) << fields[1];
    EXPECT_TRUE(fields[1].ends_with("," + hex("ignoredups") + ",," + hex("    1  false | true\n"))) << fields[1];
    EXPECT_TRUE(fields[2].starts_with("prompt;n=2;status=0;pipe=1,0;last=1;hooks=0;jobs=0;on=1;state=")) << fields[2];
}

TEST(Prompt, AnExportedStringPromptCommandStaysAnExportedStringAndItsStatusIsUnknown)
{
    IntegratedBash bash(
        std::string(
            "export PROMPT_COMMAND='echo \"user-hook last=$?\"'\n"
            "PS1='$ '\n"));
    bash.type("(exit 3)\r");
    // Ben's hook follows the user's in the same string, so it cannot see the command's status.
    ASSERT_TRUE(bash.wait_for_raw(raw_message_start(bash.token_hex(), "prompt;n=2;status=-;pipe=-;last=1;hooks=1;")))
        << "raw output: " << bash.raw();
    EXPECT_TRUE(contains_in_order(
        bash.raw(), {"\x07user-hook last=3\r\n",
                     raw_message_start(bash.token_hex(), "prompt;n=2;status=-;pipe=-;last=1;hooks=1;")}))
        << "raw output: " << bash.raw();
    // A nested bash inherits the string, and Ben's hook does nothing there.
    bash.type("declare -p PROMPT_COMMAND | grep -c '^declare -x '; bash --norc -i -c 'echo nested-$((1+1))'\r");
    EXPECT_TRUE(bash.wait_for("1\r\n")) << bash.shown();
    EXPECT_TRUE(bash.wait_for("nested-2")) << bash.shown();
}

TEST(Prompt, ReadlineInReadAndRedirectedOutputNeverReceiveAReportOrTheToken)
{
    IntegratedBash bash(std::string("PS1='$ '\n"));
    ASSERT_TRUE(bash.wait_for("$ "));
    bash.collect(kSettle);

    // `read -e` uses bash's readline and its bindings: Enter there reports nothing (HIST-16).
    bash.type("read -e answer\r");
    bash.collect(kSettle);
    bash.type("typed-in-read\r");
    const ben::shell::testing::Collected after_read = bash.collect(kSettle);
    EXPECT_TRUE(after_read.lines.empty()) << after_read.lines.front();

    // With standard output, then standard error, sent to a file or a pipe, the reports that
    // would go there are not sent at all (SEC-14).
    bash.type("exec 3>&1 >~/stdout.txt; echo to-file\r");
    bash.collect(kSettle);
    bash.type("echo still-file\r");
    bash.collect(kSettle);
    bash.type("exec 1>&3 3>&-\r");
    bash.collect(kSettle);
    bash.type("exec 3>&2 2>~/stderr.txt; echo with-stderr-in-file\r");
    bash.collect(kSettle);
    bash.type("exec 2>&3 3>&-\r");
    bash.collect(kSettle);
    bash.type("exec 3>&1 > >(cat >~/piped.txt); echo to-pipe\r");
    bash.collect(kSettle);
    bash.type("exec 1>&3 3>&-\r");
    bash.collect(kSettle);
    for (const char* name : {"stdout.txt", "stderr.txt", "piped.txt"})
    {
        const std::string text = bash.read_home_file(name);
        EXPECT_EQ(text.find(bash.token_hex()), std::string::npos) << name;
        EXPECT_EQ(text.find("7777"), std::string::npos) << name;
    }
    EXPECT_NE(bash.read_home_file("stdout.txt").find("still-file"), std::string::npos);
    EXPECT_NE(bash.read_home_file("piped.txt").find("to-pipe"), std::string::npos);
    bash.type("echo back-on-the-terminal\r");
    EXPECT_TRUE(bash.wait_for("back-on-the-terminal\r\n"));
    EXPECT_FALSE(reports(bash, kSettle).empty()) << "reports resume at the terminal";
}

TEST(Prompt, TheExecutionKeysLeaveTheLastArgumentStatusAndPipeStatusAsTheCommandLeftThem)
{
    // The line report runs at every Enter, before the line runs. The user's hook and the next
    // command see what the last command left, as without Ben.
    IntegratedBash bash(std::string("PROMPT_COMMAND='echo \"hook ?=$? ps=${PIPESTATUS[*]} _=$_\"'\nPS1='$ '\n"));
    bash.type("echo one tw\"\"o\r");
    EXPECT_TRUE(bash.wait_for("hook ?=0 ps=0 _=two\r\n")) << bash.shown();
    bash.type("echo \"last=$_\"\r");
    EXPECT_TRUE(bash.wait_for("last=two\r\n")) << bash.shown();
    bash.type("false | (exit 3)\r");
    EXPECT_TRUE(bash.wait_for("hook ?=3 ps=1 3 _=")) << bash.shown();
    bash.type("echo \"status=$? ps=${PIPESTATUS[*]}\"\r");
    EXPECT_TRUE(bash.wait_for("status=3 ps=1 3\r\n")) << bash.shown();
}

} // namespace
