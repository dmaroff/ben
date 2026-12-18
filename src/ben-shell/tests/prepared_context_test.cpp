#include "prepared_context.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <gtest/gtest.h>

#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Every command, output and secret here is made up. A failing comparison prints both texts, so
// no test may be given text that is real.
namespace
{

using ben::models::OutputAttribution;
using ben::shell::Candidate;
using ben::shell::CandidateReason;
using ben::shell::PreparedContext;
using ben::shell::Ranking;
using ben::shell::SelectableExecution;

SelectableExecution run(
    std::string command,
    std::optional<int> exit_code = 0,
    std::string output = "",
    std::string directory = "/home/alice/app")
{
    SelectableExecution execution{
        .command = std::move(command), .working_directory = std::move(directory), .exit_code = exit_code};
    if (!output.empty())
    {
        execution.output = SelectableExecution::StoredOutput{
            .text = std::move(output), .is_truncated = false, .original_size = 0, .attribution = OutputAttribution::Certain};
    }
    return execution;
}

// A ranking of the executions in the order given (most important first).
Ranking ranking_of(std::vector<std::size_t> indexes, bool relevance = true)
{
    Ranking ranking{.relevance_found = relevance};
    for (const std::size_t index : indexes)
    {
        ranking.candidates.push_back({.index = index, .reason = CandidateReason::Related, .score = 1});
    }
    return ranking;
}

PreparedContext prepare(const std::vector<SelectableExecution>& executions, const Ranking& ranking, std::size_t max_bytes = ben::shell::kMaxPreparedContextBytes)
{
    return ben::shell::prepare_context(executions, ranking, "/home/alice", max_bytes);
}

constexpr std::string_view kPreamble =
    "Recent commands in this terminal session, oldest first.\n"
    "Output is standard output and standard error together, as text.\n"
    "Notes in [square brackets] were added by Ben: they mark text that was left out, redacted or withheld.\n"
    "\n";

// Whether `text` is valid UTF-8 with nothing in it but newlines for control.
bool is_clean(std::string_view text)
{
    for (std::size_t offset = 0; offset < text.size();)
    {
        const auto character = ben::shell::decode_utf8(text, offset);
        if (!character || (character->character != U'\n' && ben::shell::is_prohibited(character->character)))
        {
            return false;
        }
        offset += character->size;
    }
    return true;
}

TEST(PreparedContext, NothingToSendIsAnEmptyText)
{
    EXPECT_TRUE(prepare({}, Ranking{}).text.empty());
    const std::vector<SelectableExecution> executions{run("ls")};
    EXPECT_TRUE(prepare(executions, Ranking{}).text.empty());
    EXPECT_EQ(prepare(executions, Ranking{}).executions, 0U);
    // No room for even the preamble.
    EXPECT_TRUE(prepare(executions, ranking_of({0}), 100).text.empty());
}

TEST(PreparedContext, OneExecutionIsWrittenAsADocument)
{
    const std::vector<SelectableExecution> executions{
        run("make", 2, "cc -o app main.c\nmain.c:3: error: 'x' undeclared\n")};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_EQ(
        context.text,
        std::string(kPreamble) +
            "[1] $ make\n"
            "    directory: ~/app\n"
            "    exit status: 2\n"
            "    output (2 lines):\n"
            "      cc -o app main.c\n"
            "      main.c:3: error: 'x' undeclared\n");
    EXPECT_EQ(context.executions, 1U);
    EXPECT_EQ(context.left_out, 0U);
    EXPECT_EQ(context.redactions, 0U);
    EXPECT_EQ(context.withheld, 0U);
    EXPECT_TRUE(context.relevance_found);
}

TEST(PreparedContext, ExecutionsAreWrittenOldestFirstWhateverTheirRank)
{
    const std::vector<SelectableExecution> executions{run("first"), run("second"), run("third")};
    const PreparedContext context = prepare(executions, ranking_of({2, 0, 1}));
    const std::size_t first = context.text.find("[1] $ first");
    const std::size_t second = context.text.find("[2] $ second");
    const std::size_t third = context.text.find("[3] $ third");
    ASSERT_NE(first, std::string::npos);
    ASSERT_NE(second, std::string::npos);
    ASSERT_NE(third, std::string::npos);
    EXPECT_LT(first, second);
    EXPECT_LT(second, third);
}

TEST(PreparedContext, WhenNothingMatchedTheTextSaysItIsTheMostRecent)
{
    const std::vector<SelectableExecution> executions{run("ls")};
    const PreparedContext context = prepare(executions, ranking_of({0}, false));
    EXPECT_NE(context.text.find("No command matched the request, so these are the most recent ones.\n"), std::string::npos);
    EXPECT_FALSE(context.relevance_found);
    EXPECT_EQ(prepare(executions, ranking_of({0}, true)).text.find("No command matched"), std::string::npos);
}

TEST(PreparedContext, EachStateOfAnExecutionIsSaidInTheText)
{
    SelectableExecution unknown = run("a", std::nullopt);
    SelectableExecution pipeline = run("b | c", 1);
    pipeline.pipe_status = "0 1";
    SelectableExecution quiet_pipeline = run("d | e", 0);
    quiet_pipeline.pipe_status = "0 0";
    SelectableExecution full_screen = run("vim x", 0);
    full_screen.used_full_screen = true;
    SelectableExecution evicted = run("make", 0);
    evicted.output_evicted = true;
    SelectableExecution moved = run("cd /srv", 0, "", "/home/alice");
    moved.final_working_directory = "/srv";
    SelectableExecution uncertain = run("sleep 1 &", 0, "[1] 99\n");
    uncertain.output->attribution = OutputAttribution::Uncertain;
    SelectableExecution unattributable = run("exit", std::nullopt, "bye\n");
    unattributable.output->attribution = OutputAttribution::Unattributable;
    SelectableExecution cut = run("big", 0, "start\n");
    cut.output->is_truncated = true;
    cut.output->original_size = 9000000;
    const std::vector<SelectableExecution> executions{
        unknown, pipeline, quiet_pipeline, full_screen, evicted, moved, uncertain, unattributable, cut};
    const PreparedContext context = prepare(executions, ranking_of({0, 1, 2, 3, 4, 5, 6, 7, 8}));
    const std::string& text = context.text;
    EXPECT_NE(text.find("$ a\n    directory: ~/app\n    exit status: unknown\n    no output\n"), std::string::npos) << text;
    EXPECT_NE(text.find("exit status: 1 (pipe status: 0 1)\n"), std::string::npos);
    EXPECT_NE(text.find("$ d | e\n    directory: ~/app\n    exit status: 0\n    no output\n"), std::string::npos);
    EXPECT_EQ(text.find("pipe status: 0 0"), std::string::npos) << "a pipeline that all succeeded needs no list";
    EXPECT_NE(text.find("$ vim x\n    directory: ~/app\n    exit status: 0\n    [full-screen program: its screen is not included]\n"), std::string::npos);
    EXPECT_NE(text.find("    [output removed to save memory]\n"), std::string::npos);
    EXPECT_NE(text.find("    directory: ~\n    directory afterwards: /srv\n"), std::string::npos);
    EXPECT_NE(text.find("    [output may include other output: a background job or a prompt hook]\n"), std::string::npos);
    EXPECT_NE(text.find("    [output not attributable: the command did not end normally]\n"), std::string::npos);
    EXPECT_NE(text.find("    output (1 line; recorded in part: 9000000 bytes were written):\n      start\n"), std::string::npos);
}

TEST(PreparedContext, TheHomeDirectoryIsShownAsATildeOnlyForItsOwnPaths)
{
    const std::vector<SelectableExecution> executions{
        run("a", 0, "", "/home/alice"), run("b", 0, "", "/home/alice/x"), run("c", 0, "", "/home/alicex"), run("d", 0, "", "/srv")};
    const std::string text = prepare(executions, ranking_of({0, 1, 2, 3})).text;
    EXPECT_NE(text.find("    directory: ~\n"), std::string::npos);
    EXPECT_NE(text.find("    directory: ~/x\n"), std::string::npos);
    EXPECT_NE(text.find("    directory: /home/alicex\n"), std::string::npos);
    EXPECT_NE(text.find("    directory: /srv\n"), std::string::npos);
    EXPECT_EQ(text.find("alice\n"), std::string::npos);
}

TEST(PreparedContext, AMultiLineCommandKeepsItsLines)
{
    const std::vector<SelectableExecution> executions{run("for i in 1 2\ndo echo $i\ndone")};
    EXPECT_NE(
        prepare(executions, ranking_of({0})).text.find("[1] $ for i in 1 2\n        do echo $i\n        done\n"),
        std::string::npos);
}

// ---- Untrusted text

TEST(PreparedContext, ControlAndInvisibleCharactersAreRemovedAndCounted)
{
    const std::vector<SelectableExecution> executions{
        run("echo \x1b[31mred\x1b[0m", 0, "a\tb\r\nbidi\xe2\x80\xae" "text\x07\n")};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_TRUE(is_clean(context.text));
    EXPECT_NE(context.text.find("$ echo [31mred[0m\n"), std::string::npos) << "the escapes are gone, their text is not";
    EXPECT_NE(context.text.find("      a    b\n      biditext\n"), std::string::npos);
    // Two escapes, one return, the override and the bell.
    EXPECT_EQ(context.removed_characters, 5U);
    EXPECT_NE(context.text.find("[5 control or invisible characters were removed]\n"), std::string::npos);
}

TEST(PreparedContext, InvalidUtf8BecomesAReplacementCharacter)
{
    const std::vector<SelectableExecution> executions{run("ls", 0, "caf\xe9\n")};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_TRUE(is_clean(context.text));
    EXPECT_NE(context.text.find("caf\xef\xbf\xbd\n"), std::string::npos);
}

TEST(PreparedContext, CleaningText)
{
    std::size_t removed = 0;
    EXPECT_EQ(ben::shell::clean_for_context("a\tb\nc\r\x1b[0m\x7f", removed), "a    b\nc[0m");
    EXPECT_EQ(removed, 3U);
    removed = 10;
    EXPECT_EQ(ben::shell::clean_for_context("plain 日本語", removed), "plain 日本語");
    EXPECT_EQ(removed, 10U);
}

// ---- Secrets

TEST(PreparedContext, SecretsInCommandsAndOutputAreReplacedAndSaid)
{
    const std::vector<SelectableExecution> executions{
        run("curl -u admin:hunter2 https://x", 22, "401\nAuthorization: Bearer abcdef0123456789\nok\n")};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_EQ(context.text.find("hunter2"), std::string::npos);
    EXPECT_EQ(context.text.find("abcdef0123456789"), std::string::npos);
    EXPECT_NE(context.text.find("$ curl -u admin:[redacted: password] https://x\n"), std::string::npos);
    EXPECT_NE(context.text.find("      Authorization: Bearer [redacted: token]\n"), std::string::npos);
    EXPECT_EQ(context.redactions, 2U);
    EXPECT_NE(context.text.find("[2 values were redacted as possible secrets]\n"), std::string::npos);
}

TEST(PreparedContext, TheOutputOfACommandThatPrintsSecretsIsWithheldWhole)
{
    const std::vector<SelectableExecution> executions{
        run("cat .env", 0, "SENTINEL-OUTPUT\nplain line with no pattern\n"), run("printenv", 0, "SENTINEL-TWO\n"),
        run("ls", 0, "SENTINEL-THREE\n")};
    const PreparedContext context = prepare(executions, ranking_of({0, 1, 2}));
    EXPECT_EQ(context.text.find("SENTINEL-OUTPUT"), std::string::npos);
    EXPECT_EQ(context.text.find("SENTINEL-TWO"), std::string::npos);
    EXPECT_NE(context.text.find("SENTINEL-THREE"), std::string::npos);
    EXPECT_EQ(context.withheld, 2U);
    EXPECT_NE(context.text.find("$ cat .env\n    directory: ~/app\n    exit status: 0\n    [output withheld: the command may print credentials]\n"), std::string::npos);
}

TEST(PreparedContext, ACommandThatPrintsNothingIsNotSaidToWithholdAnything)
{
    const std::vector<SelectableExecution> executions{run("cat .env", 1)};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_EQ(context.withheld, 0U);
    EXPECT_NE(context.text.find("    no output\n"), std::string::npos);
}

TEST(PreparedContext, ASecretIsRedactedBeforeTheOutputIsCutNotAfter)
{
    // Every line holds the same token, so whichever lines the cut keeps, none may show a piece of it.
    const std::string token = "ghp_" + std::string(8, 'a') + "XyZ123" + std::string(22, 'q');
    std::string output;
    for (int line = 0; line < 3000; ++line)
    {
        output += std::format("line {} {} end\n", line, token);
    }
    const std::vector<SelectableExecution> executions{run("make", 1, output)};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_NE(context.text.find("shown in part"), std::string::npos);
    EXPECT_EQ(context.text.find("XyZ123"), std::string::npos);
    EXPECT_EQ(context.text.find("ghp_"), std::string::npos);
    EXPECT_EQ(context.text.find(std::string(8, 'q')), std::string::npos);
    EXPECT_NE(context.text.find("[redacted: token]"), std::string::npos);
    EXPECT_EQ(context.redactions, 3000U) << "every value in the output is counted, kept in view or not";
}

// ---- Size, truncation and omission

TEST(PreparedContext, ALongOutputKeepsItsStartAndMostOfItsEndWithAnOmissionNote)
{
    std::string output;
    for (int line = 1; line <= 5000; ++line)
    {
        output += std::format("output line {:05}\n", line);
    }
    const std::vector<SelectableExecution> executions{run("make", 1, output)};
    const PreparedContext context = prepare(executions, ranking_of({0}));
    EXPECT_LE(context.text.size(), ben::shell::kMaxPreparedContextBytes);
    EXPECT_NE(context.text.find("output line 00001\n"), std::string::npos);
    EXPECT_NE(context.text.find("output line 05000\n"), std::string::npos);
    EXPECT_EQ(context.text.find("output line 02500\n"), std::string::npos);
    EXPECT_NE(context.text.find("5000 lines; shown in part):\n"), std::string::npos);
    EXPECT_NE(context.text.find("      [... "), std::string::npos);
    EXPECT_NE(context.text.find(" bytes omitted ...]\n"), std::string::npos);
    // The output is shown within its share: 16 KiB, with the indent of each line.
    EXPECT_LE(context.text.size(), ben::shell::kMaxContextOutputPerExecution + 8192);
    // About a quarter of it comes before the omission, and the rest after.
    const std::size_t omission = context.text.find("[... ");
    const std::size_t before = omission - context.text.find("output line 00001");
    const std::size_t after = context.text.size() - omission;
    EXPECT_LT(before, after / 2);
}

TEST(PreparedContext, TheCutIsAtACharacterBoundary)
{
    std::string output;
    for (int line = 0; line < 4000; ++line)
    {
        output += "日本語のテキスト日本語のテキスト\n";
    }
    output += std::string(30000, 'x');
    const PreparedContext context = prepare({run("cat x", 0, output)}, ranking_of({0}));
    EXPECT_TRUE(is_clean(context.text));
    EXPECT_NE(context.text.find("shown in part"), std::string::npos);
}

TEST(PreparedContext, TheTextNeverExceedsTheLimitAtAnySize)
{
    std::vector<SelectableExecution> executions;
    std::vector<std::size_t> order;
    for (std::size_t index = 0; index < 40; ++index)
    {
        std::string output;
        for (std::size_t line = 0; line < 300 + index * 9; ++line)
        {
            output += std::format("{} line {} of output with some words\n", index, line);
        }
        executions.push_back(run(std::format("command number {} with an argument", index), index % 3 == 0 ? 1 : 0, output));
        order.push_back(39 - index);
    }
    const Ranking ranking = ranking_of(order);
    for (const std::size_t limit : {300UL, 700UL, 1500UL, 4096UL, 10000UL, 30000UL, 64UL * 1024, 100000UL})
    {
        const PreparedContext context = prepare(executions, ranking, limit);
        EXPECT_LE(context.text.size(), limit) << limit;
        EXPECT_TRUE(is_clean(context.text)) << limit;
        if (!context.text.empty())
        {
            EXPECT_EQ(context.executions + context.left_out, 40U) << limit;
            EXPECT_GE(context.executions, 1U);
        }
    }
    const PreparedContext full = prepare(executions, ranking);
    EXPECT_LE(full.text.size(), ben::shell::kMaxPreparedContextBytes);
    EXPECT_GT(full.text.size(), ben::shell::kMaxPreparedContextBytes / 2) << "the room is used";
    EXPECT_GT(full.left_out, 0U);
    EXPECT_NE(full.text.find(std::format("[{} more commands were left out to keep this short]\n", full.left_out)), std::string::npos);
}

TEST(PreparedContext, TheMostImportantExecutionsGetTheRoomAndAnOverflowingOneIsSkipped)
{
    // The best one fills most of a small budget; the next cannot fit its minimum, a small third can.
    const std::vector<SelectableExecution> executions{
        run("small", 0, "ok\n"), run("huge", 0, std::string(50000, 'y') + "\n"), run("best", 1, std::string(5000, 'z') + "\n")};
    const PreparedContext context = prepare(executions, ranking_of({2, 1, 0}), 6000);
    EXPECT_LE(context.text.size(), 6000U);
    EXPECT_NE(context.text.find("$ best\n"), std::string::npos);
    EXPECT_NE(context.text.find("$ small\n"), std::string::npos);
    EXPECT_EQ(context.text.find("$ huge\n"), std::string::npos);
    EXPECT_EQ(context.left_out, 1U);
}

TEST(PreparedContext, RankingEntriesThatAreOutOfRangeOrRepeatedAreIgnored)
{
    const std::vector<SelectableExecution> executions{run("only")};
    const PreparedContext context = prepare(executions, ranking_of({7, 0, 0, 3}));
    EXPECT_EQ(context.executions, 1U);
    EXPECT_NE(context.text.find("[1] $ only\n"), std::string::npos);
    EXPECT_EQ(context.text.find("[2]"), std::string::npos);
}

TEST(PreparedContext, TheSameInputGivesTheSameText)
{
    const std::vector<SelectableExecution> executions{
        run("make", 2, "cc x\nerror: y\n"), run("ls", 0, "a\nb\n"), run("curl -u a:b x", 22, "token=abc123\n")};
    const PreparedContext first = prepare(executions, ranking_of({0, 2, 1}));
    for (int repeat = 0; repeat < 3; ++repeat)
    {
        EXPECT_EQ(prepare(executions, ranking_of({0, 2, 1})).text, first.text);
    }
}

TEST(PreparedContext, TheTextHasNothingOfTheUserOrTheHost)
{
    // `StoredExecution` carries no user or host name, so there is nothing to leave out: this checks
    // the document names no field for one.
    const std::vector<SelectableExecution> executions{run("whoami", 0, "alice\n")};
    const std::string text = prepare(executions, ranking_of({0})).text;
    EXPECT_EQ(text.find("user:"), std::string::npos);
    EXPECT_EQ(text.find("host:"), std::string::npos);
}

} // namespace
