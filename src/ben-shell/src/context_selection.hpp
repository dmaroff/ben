// Which recent executions matter to a troubleshooting request (S6a, D-56, TRB-1, TRB-2).
// Private to ben-shell.
//
// A pure function of the executions and the request: no AI, no clock, no I/O, so the same input
// always gives the same ranking and tests can state it exactly. It decides only what is relevant
// and in what order; how much of it fits in the context, and how it is written, is
// `prepare_context` (S6b).
//
// The rules, in order:
//   1. The request's words, lower-cased, without stop words and without words of under three
//      characters, are the terms. A path-like word also adds its last component.
//   2. Each term scores 4 if it is in the command, 2 if it is in the last 16 KiB of the output;
//      each once. A term that looks like an identifier (a digit, `_`, `/`, `.` or a capital in
//      the request, and four characters or more) scores double.
//   3. A failed execution (a non-zero exit status) gains 3, but only when it has scored already:
//      an unrelated failure is never included for being a failure.
//   4. Related executions come first, by score, then newest first. Then come the neighbours (the
//      execution before and the one after) of the five best, nearest to the best first.
//   5. When nothing scores, or the request has no terms, relevance cannot be established: every
//      execution follows, newest first, marked `Recent`.

#pragma once

#include "ben/data/repositories.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

using SelectableExecution = data::bash_execution_repository::StoredExecution;

// How many of the best related executions have their neighbours added.
inline constexpr std::size_t kContextNeighbourSeeds = 5;
// How much of the end of an execution's output is searched for the terms.
inline constexpr std::size_t kContextSearchedOutput = 16 * 1024;

// Why an execution is a candidate.
enum class CandidateReason
{
    // It matched the request's terms.
    Related,
    // It stands next to one that did.
    Neighbour,
    // Relevance could not be established, so it is there for being recent.
    Recent,
};

struct Candidate
{
    // Its place in the executions given, which are oldest first.
    std::size_t index = 0;
    CandidateReason reason = CandidateReason::Recent;
    // 0 unless `Related`.
    int score = 0;

    bool operator==(const Candidate&) const = default;
};

struct Ranking
{
    // Most important first.
    std::vector<Candidate> candidates{};
    // Whether any execution matched. False means the candidates are all `Recent`.
    bool relevance_found = false;
};

// The terms of `request` (rule 1), in the order of their first occurrence, without repeats.
[[nodiscard]] std::vector<std::string> context_terms(std::string_view request);

// `executions`, oldest first, ranked for `request`.
[[nodiscard]] Ranking rank_executions(std::span<const SelectableExecution> executions, std::string_view request);

} // namespace ben::shell
