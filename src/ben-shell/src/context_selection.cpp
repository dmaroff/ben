#include "context_selection.hpp"

#include "sensitive_data.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>

namespace ben::shell
{

namespace
{

// Words that say nothing about which command is meant: question words, the words of asking for
// help, and the words every troubleshooting request has (failing, error, broken).
constexpr std::string_view kStopWords[]{
    "the",     "and",   "for",      "why",     "what",    "how",       "did",      "does",    "not",      "with",
    "this",    "that",  "from",     "have",    "has",     "was",       "were",     "are",     "can",      "you",
    "please",  "help",  "show",     "tell",    "about",   "when",      "where",    "which",   "who",      "its",
    "just",    "now",   "run",      "ran",     "running", "again",     "still",    "get",     "got",      "fail",
    "failed",  "fails", "failing",  "failure", "error",   "errors",    "broken",   "wrong",   "issue",    "problem",
    "doesn",   "didn",  "isn",      "won",     "couldn",  "cant",      "terminal", "command", "commands", "output",
    "session", "last",  "previous", "recent",  "earlier", "something", "anything", "working", "work",     "works",
    "need",    "want",  "there",    "then",    "than",    "but",       "any",      "all",     "out",      "into"};

bool is_word_byte(unsigned char c)
{
    return std::isalnum(c) != 0 || c == '_' || c == '.' || c == '/' || c == '-' || c == '~' || c >= 0x80;
}

char lower_ascii(char c)
{
    return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
}

std::string lowered(std::string_view text)
{
    std::string result(text);
    for (char& c : result)
    {
        c = lower_ascii(c);
    }
    return result;
}

bool is_stop_word(std::string_view word)
{
    return std::ranges::find(kStopWords, word) != std::end(kStopWords);
}

// A word that looks like a name of something specific rather than an ordinary word.
bool looks_like_identifier(std::string_view word)
{
    if (word.size() < 4)
    {
        return false;
    }
    return std::ranges::any_of(
        word,
        [](char c)
        {
            return (c >= '0' && c <= '9') || c == '_' || c == '/' || c == '.' || (c >= 'A' && c <= 'Z');
        });
}

struct Term
{
    std::string text;
    bool identifier = false;
};

void add_term(std::vector<Term>& terms, std::string_view word)
{
    // A word is cut of the dots and dashes around it: the end of a sentence, an option's dashes.
    while (!word.empty() && (word.front() == '.' || word.front() == '-'))
    {
        word.remove_prefix(1);
    }
    while (!word.empty() && (word.back() == '.' || word.back() == '-'))
    {
        word.remove_suffix(1);
    }
    if (word.size() < 3)
    {
        return;
    }
    Term term{.text = lowered(word), .identifier = looks_like_identifier(word)};
    if (is_stop_word(term.text) || std::ranges::any_of(
                                       terms,
                                       [&term](const Term& known)
                                       {
                                           return known.text == term.text;
                                       }))
    {
        return;
    }
    terms.push_back(std::move(term));
}

std::vector<Term> terms_of(std::string_view request)
{
    std::vector<Term> terms;
    std::size_t start = 0;
    while (start < request.size())
    {
        if (!is_word_byte(static_cast<unsigned char>(request[start])))
        {
            ++start;
            continue;
        }
        std::size_t end = start;
        while (end < request.size() && is_word_byte(static_cast<unsigned char>(request[end])))
        {
            ++end;
        }
        const std::string_view word = request.substr(start, end - start);
        add_term(terms, word);
        // A path also names its last component: `/etc/nginx/nginx.conf` is about `nginx.conf`.
        if (const std::size_t slash = word.rfind('/'); slash != std::string_view::npos && slash + 1 < word.size())
        {
            add_term(terms, word.substr(slash + 1));
        }
        start = end;
    }
    return terms;
}

constexpr int kCommandHit = 4;
constexpr int kOutputHit = 2;
constexpr int kFailureBonus = 3;

int score_of(const std::vector<Term>& terms, const SelectableExecution& execution)
{
    const std::string command = lowered(execution.command);
    std::string output;
    // The output of a command whose output is withheld is not read either: it would steer what is chosen.
    if (execution.output && !execution.output_evicted && !withholds_output(execution.command))
    {
        const std::string_view text = execution.output->text;
        output =
            lowered(text.size() > kContextSearchedOutput ? text.substr(text.size() - kContextSearchedOutput) : text);
    }
    int score = 0;
    for (const Term& term : terms)
    {
        int hit = 0;
        if (command.find(term.text) != std::string::npos)
        {
            hit += kCommandHit;
        }
        if (output.find(term.text) != std::string::npos)
        {
            hit += kOutputHit;
        }
        score += term.identifier ? 2 * hit : hit;
    }
    if (score > 0 && execution.exit_code && *execution.exit_code != 0)
    {
        score += kFailureBonus;
    }
    return score;
}

} // namespace

std::vector<std::string> context_terms(std::string_view request)
{
    std::vector<std::string> result;
    for (Term& term : terms_of(request))
    {
        result.push_back(std::move(term.text));
    }
    return result;
}

Ranking rank_executions(std::span<const SelectableExecution> executions, std::string_view request)
{
    Ranking ranking;
    const std::vector<Term> terms = terms_of(request);
    std::vector<Candidate> related;
    if (!terms.empty())
    {
        for (std::size_t index = 0; index < executions.size(); ++index)
        {
            if (const int score = score_of(terms, executions[index]); score > 0)
            {
                related.push_back({.index = index, .reason = CandidateReason::Related, .score = score});
            }
        }
    }
    if (related.empty())
    {
        for (std::size_t index = executions.size(); index > 0; --index)
        {
            ranking.candidates.push_back({.index = index - 1, .reason = CandidateReason::Recent, .score = 0});
        }
        return ranking;
    }
    ranking.relevance_found = true;
    // Best first, and the newest of equals: the later command is likelier to be what is asked about.
    std::ranges::sort(
        related,
        [](const Candidate& left, const Candidate& right)
        {
            return left.score != right.score ? left.score > right.score : left.index > right.index;
        });
    ranking.candidates = related;
    const auto known = [&ranking](std::size_t index)
    {
        return std::ranges::any_of(
            ranking.candidates,
            [index](const Candidate& candidate)
            {
                return candidate.index == index;
            });
    };
    const std::size_t seeds = std::min(related.size(), kContextNeighbourSeeds);
    for (std::size_t seed = 0; seed < seeds; ++seed)
    {
        const std::size_t index = related[seed].index;
        // The command before, which may have caused it, then the one after, which may have tried to mend it.
        if (index > 0 && !known(index - 1))
        {
            ranking.candidates.push_back({.index = index - 1, .reason = CandidateReason::Neighbour, .score = 0});
        }
        if (index + 1 < executions.size() && !known(index + 1))
        {
            ranking.candidates.push_back({.index = index + 1, .reason = CandidateReason::Neighbour, .score = 0});
        }
    }
    return ranking;
}

} // namespace ben::shell
