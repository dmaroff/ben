#include "context_selection.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string>
#include <vector>

namespace
{

using ben::shell::Candidate;
using ben::shell::CandidateReason;
using ben::shell::Ranking;
using ben::shell::SelectableExecution;

SelectableExecution run(std::string command, std::optional<int> exit_code = 0, std::string output = "")
{
    SelectableExecution execution{.command = std::move(command), .exit_code = exit_code};
    if (!output.empty())
    {
        execution.output = SelectableExecution::StoredOutput{.text = std::move(output)};
    }
    return execution;
}

// A span cannot be made from a braced list, so these take one.
Ranking rank(std::initializer_list<SelectableExecution> executions, std::string_view request)
{
    const std::vector<SelectableExecution> list(executions);
    return ben::shell::rank_executions(list, request);
}

std::vector<std::size_t> indexes(const Ranking& ranking)
{
    std::vector<std::size_t> result;
    for (const Candidate& candidate : ranking.candidates)
    {
        result.push_back(candidate.index);
    }
    return result;
}

// Rule 1: the terms.
TEST(ContextTerms, AreLowerCasedWithoutStopWordsShortWordsOrRepeats)
{
    using ben::shell::context_terms;
    EXPECT_EQ(
        context_terms("Why did the Nginx build fail? nginx is broken"), (std::vector<std::string>{"nginx", "build"}));
    EXPECT_EQ(context_terms("is it ok to cd"), std::vector<std::string>{});
    EXPECT_EQ(context_terms(""), std::vector<std::string>{});
    EXPECT_EQ(context_terms("  \t\n "), std::vector<std::string>{});
}

TEST(ContextTerms, ASentencesDotsAndAnOptionsDashesAreNotPartOfTheWord)
{
    using ben::shell::context_terms;
    EXPECT_EQ(context_terms("make failed. Check gcc."), (std::vector<std::string>{"make", "check", "gcc"}));
    EXPECT_EQ(context_terms("what does --verbose do"), (std::vector<std::string>{"verbose"}));
}

TEST(ContextTerms, APathAlsoNamesItsLastComponent)
{
    using ben::shell::context_terms;
    EXPECT_EQ(
        context_terms("cannot read /etc/nginx/nginx.conf"),
        (std::vector<std::string>{"cannot", "read", "/etc/nginx/nginx.conf", "nginx.conf"}));
    EXPECT_EQ(context_terms("look in /var/log/"), (std::vector<std::string>{"look", "/var/log/"}));
}

TEST(ContextTerms, WordsInOtherScriptsAreKept)
{
    using ben::shell::context_terms;
    EXPECT_EQ(context_terms("ディスク is full"), (std::vector<std::string>{"ディスク", "full"}));
}

// Rule 2 and 3: the score.
TEST(RankExecutions, ACommandMatchOutranksAnOutputMatch)
{
    const std::vector<SelectableExecution> executions{
        run("echo hello", 0, "the docker daemon is down"), run("docker ps"), run("ls")};
    const Ranking ranking = ben::shell::rank_executions(executions, "is docker running");
    ASSERT_TRUE(ranking.relevance_found);
    ASSERT_GE(ranking.candidates.size(), 2U);
    EXPECT_EQ(ranking.candidates[0], (Candidate{.index = 1, .reason = CandidateReason::Related, .score = 4}));
    EXPECT_EQ(ranking.candidates[1], (Candidate{.index = 0, .reason = CandidateReason::Related, .score = 2}));
}

TEST(RankExecutions, MatchingIsCaseInsensitiveOnAsciiAndExactOtherwise)
{
    const std::vector<SelectableExecution> executions{run("Docker PS"), run("echo ディスク")};
    EXPECT_TRUE(ben::shell::rank_executions(executions, "docker").relevance_found);
    EXPECT_EQ(indexes(ben::shell::rank_executions(executions, "ディスク")).front(), 1U);
}

TEST(RankExecutions, AnIdentifierLikeTermScoresDouble)
{
    const std::vector<SelectableExecution> executions{run("cat main.c"), run("cat notes")};
    EXPECT_EQ(ben::shell::rank_executions(executions, "main.c").candidates[0].score, 8);
    EXPECT_EQ(ben::shell::rank_executions(executions, "notes").candidates[0].score, 4);
    // A capital letter in the request marks a name, and a short word is not one.
    EXPECT_EQ(rank({run("echo Zed")}, "Zed").candidates[0].score, 4);
    EXPECT_EQ(rank({run("echo ZedX")}, "ZedX").candidates[0].score, 8);
}

TEST(RankExecutions, EachTermCountsOncePerPlace)
{
    const Ranking ranking = rank({run("grep error error", 0, "error error error")}, "grep error log");
    // `grep` in the command (4), `log` nowhere, `error` is a stop word.
    EXPECT_EQ(ranking.candidates[0].score, 4);
    const Ranking twice = rank({run("make", 0, "make make")}, "make");
    EXPECT_EQ(twice.candidates[0].score, 6);
}

TEST(RankExecutions, OnlyTheEndOfALongOutputIsSearched)
{
    std::string output = "needle" + std::string(ben::shell::kContextSearchedOutput, '.');
    EXPECT_FALSE(rank({run("make", 0, output)}, "needle").relevance_found);
    output = std::string(ben::shell::kContextSearchedOutput, '.') + "needle";
    EXPECT_TRUE(rank({run("make", 0, output)}, "needle").relevance_found);
}

// Rule 3.
TEST(RankExecutions, AFailureGainsOnlyWhenItAlreadyMatched)
{
    const std::vector<SelectableExecution> executions{
        run("curl example.org", 7), run("ls"), run("ls"), run("make test", 2, "assertion failed"), run("make test", 0)};
    const Ranking ranking = ben::shell::rank_executions(executions, "why does make test fail");
    ASSERT_TRUE(ranking.relevance_found);
    EXPECT_EQ(ranking.candidates[0].index, 3U) << "the failure of the matching command first";
    EXPECT_EQ(ranking.candidates[0].score, 8 + 3) << "make (4) and test (4), and the failure";
    EXPECT_EQ(ranking.candidates[1].index, 4U);
    EXPECT_EQ(ranking.candidates[1].score, 8);
    for (const Candidate& candidate : ranking.candidates)
    {
        EXPECT_NE(candidate.index, 0U) << "an unrelated failure is not included for being a failure";
    }
}

TEST(RankExecutions, AnUnknownExitStatusIsNotAFailure)
{
    const std::vector<SelectableExecution> executions{run("make", std::nullopt), run("make", 1)};
    const Ranking ranking = ben::shell::rank_executions(executions, "make");
    EXPECT_EQ(ranking.candidates[0].index, 1U);
    EXPECT_EQ(ranking.candidates[0].score, 7);
    EXPECT_EQ(ranking.candidates[1].score, 4);
}

// Rule 4: the order, and the neighbours.
TEST(RankExecutions, EqualScoresPutTheNewestFirst)
{
    const std::vector<SelectableExecution> executions{
        run("ping a"), run("ls"), run("ping b"), run("ls"), run("ping c")};
    const Ranking ranking = ben::shell::rank_executions(executions, "ping");
    EXPECT_EQ(
        (std::vector<std::size_t>{indexes(ranking)[0], indexes(ranking)[1], indexes(ranking)[2]}),
        (std::vector<std::size_t>{4, 2, 0}));
}

TEST(RankExecutions, TheNeighboursOfTheBestFollowTheRelatedOnes)
{
    const std::vector<SelectableExecution> executions{run("cd /srv"), run("ls"),        run("git pull"),
                                                      run("make"),    run("echo done"), run("pwd")};
    const Ranking ranking = ben::shell::rank_executions(executions, "make");
    ASSERT_TRUE(ranking.relevance_found);
    ASSERT_EQ(ranking.candidates.size(), 3U);
    EXPECT_EQ(ranking.candidates[0], (Candidate{.index = 3, .reason = CandidateReason::Related, .score = 4}));
    // The command before, which may have caused it, then the one after.
    EXPECT_EQ(ranking.candidates[1], (Candidate{.index = 2, .reason = CandidateReason::Neighbour, .score = 0}));
    EXPECT_EQ(ranking.candidates[2], (Candidate{.index = 4, .reason = CandidateReason::Neighbour, .score = 0}));
}

TEST(RankExecutions, NeighboursAtTheEndsAndAlreadyRelatedOnesAreNotRepeated)
{
    const std::vector<SelectableExecution> executions{run("make a"), run("make b")};
    const Ranking ranking = ben::shell::rank_executions(executions, "make");
    EXPECT_EQ(indexes(ranking), (std::vector<std::size_t>{1, 0}));
    EXPECT_EQ(ranking.candidates[1].reason, CandidateReason::Related);

    const Ranking first = rank({run("make"), run("ls")}, "make");
    EXPECT_EQ(indexes(first), (std::vector<std::size_t>{0, 1}));
    const Ranking last = rank({run("ls"), run("make")}, "make");
    EXPECT_EQ(indexes(last), (std::vector<std::size_t>{1, 0}));
}

TEST(RankExecutions, OnlyTheFiveBestRelatedOnesGetNeighbours)
{
    std::vector<SelectableExecution> executions;
    for (int number = 0; number < 8; ++number)
    {
        executions.push_back(run("ping " + std::to_string(number)));
        executions.push_back(run("ls"));
    }
    const Ranking ranking = ben::shell::rank_executions(executions, "ping");
    std::size_t related = 0;
    std::size_t neighbours = 0;
    for (const Candidate& candidate : ranking.candidates)
    {
        related += candidate.reason == CandidateReason::Related ? 1U : 0U;
        neighbours += candidate.reason == CandidateReason::Neighbour ? 1U : 0U;
    }
    EXPECT_EQ(related, 8U);
    // The five newest `ping`s (at 6, 8, 10, 12 and 14) have neighbours: the `ls` before and after
    // each, shared where they meet. The older `ping`s have none.
    EXPECT_EQ(neighbours, 6U);
    const std::vector<std::size_t> all_indexes = indexes(ranking);
    EXPECT_EQ(std::ranges::count(all_indexes, 3U), 0);
    EXPECT_EQ(std::ranges::count(all_indexes, 1U), 0);
    EXPECT_EQ(std::ranges::count(all_indexes, 5U), 1);
    // Nothing is in the ranking twice.
    std::vector<std::size_t> all = indexes(ranking);
    std::ranges::sort(all);
    EXPECT_TRUE(std::ranges::adjacent_find(all) == all.end());
}

// Rule 5: no relevance.
TEST(RankExecutions, WithoutRelevanceEveryExecutionFollowsNewestFirst)
{
    const std::vector<SelectableExecution> executions{run("ls"), run("false", 1), run("pwd")};
    for (const std::string_view request : {"why did it fail", "nothing matches xyzzy", "", "ok"})
    {
        const Ranking ranking = ben::shell::rank_executions(executions, request);
        EXPECT_FALSE(ranking.relevance_found) << request;
        EXPECT_EQ(indexes(ranking), (std::vector<std::size_t>{2, 1, 0})) << request;
        for (const Candidate& candidate : ranking.candidates)
        {
            EXPECT_EQ(candidate.reason, CandidateReason::Recent);
            EXPECT_EQ(candidate.score, 0);
        }
    }
}

TEST(RankExecutions, NoExecutionsGiveNoCandidates)
{
    const Ranking ranking = rank({}, "anything at all");
    EXPECT_TRUE(ranking.candidates.empty());
    EXPECT_FALSE(ranking.relevance_found);
}

TEST(RankExecutions, TheSameInputAlwaysGivesTheSameRanking)
{
    std::vector<SelectableExecution> executions;
    for (int number = 0; number < 30; ++number)
    {
        executions.push_back(
            run("cmd " + std::to_string(number % 4), number % 3 == 0 ? 1 : 0, "out" + std::to_string(number % 5)));
    }
    const Ranking first = ben::shell::rank_executions(executions, "cmd 2 out3 broke");
    for (int repeat = 0; repeat < 3; ++repeat)
    {
        const Ranking again = ben::shell::rank_executions(executions, "cmd 2 out3 broke");
        EXPECT_EQ(again.candidates, first.candidates);
        EXPECT_EQ(again.relevance_found, first.relevance_found);
    }
}

TEST(RankExecutions, TheUsersHostAndNamesAreNotPartOfWhatIsRanked)
{
    // `StoredExecution` has no field for them, so a request naming one matches nothing.
    const std::vector<SelectableExecution> executions{run("ls")};
    EXPECT_FALSE(ben::shell::rank_executions(executions, "alice@workstation").relevance_found);
}

TEST(RankExecutions, TheOutputOfAWithheldCommandDoesNotSteerTheChoice)
{
    // A command that reads a secret store has its output withheld; reading it to rank would let it choose.
    const Ranking ranking = rank(
        {run("printenv", 0, "UNIQUEMARKER=1\n"), run("cat .env", 0, "UNIQUEMARKER=2\n"), run("ls", 0, "plain\n")},
        "where is uniquemarker");
    EXPECT_FALSE(ranking.relevance_found);
    // The same words in the output of an ordinary command do match.
    EXPECT_TRUE(rank({run("make", 0, "UNIQUEMARKER=1\n")}, "where is uniquemarker").relevance_found);
}

} // namespace
