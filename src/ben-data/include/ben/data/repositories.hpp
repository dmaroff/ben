// Writing and reading Ben's session history. Plain functions, one namespace per table.
//
// Each returns the new row's id, or nothing, or the `DataError` SQLite gave. An update of
// an id that does not exist is an error with `not_found` set. Functions that write several
// rows do so inside a `Savepoint`, so either every row is written or none is.
//
// AI History (messages, responses, suggestions) and Execution History (executions and their
// output) share the session timeline for order only: neither refers to the other (D-45).

#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ben/data/database.hpp"
#include "ben/models/enums.hpp"

namespace ben::data
{

// An instant in UTC, stored as RFC 3339 text.
using Timestamp = std::chrono::system_clock::time_point;

namespace session_repository
{

// A new session with the given UUID, for example one from `Database::next_uid`.
[[nodiscard]] std::expected<std::int64_t, DataError> create(
    Database& database,
    std::string_view uid,
    Timestamp started_at);

[[nodiscard]] std::expected<void, DataError> complete(Database& database, std::int64_t id, Timestamp completed_at);

} // namespace session_repository

namespace shell_interaction_repository
{

// A new interaction, numbered one after the session's last.
[[nodiscard]] std::expected<std::int64_t, DataError> create(
    Database& database,
    std::int64_t session_id,
    models::InteractionType interaction_type,
    Timestamp created_at);

} // namespace shell_interaction_repository

namespace message_repository
{

// AI History keeps at most this many requests per session (AIH-4, D-46).
inline constexpr std::int64_t kMaxMessages = 1000;

struct NewMessage
{
    std::int64_t session_id = 0;
    // Exactly as submitted.
    std::string_view request;
    std::string_view provider;
    std::string_view model;
    Timestamp created_at;
};

// A new `Pending` request with its timeline entry. Returns the message's id.
[[nodiscard]] std::expected<std::int64_t, DataError> create(Database& database, const NewMessage& message);

[[nodiscard]] std::expected<void, DataError> set_classification(
    Database& database,
    std::int64_t id,
    models::RequestClassification classification);

// Ends a request with any status but `Pending`. `error_message` is Ben's own description
// of a failure, never the reply's text.
[[nodiscard]] std::expected<void, DataError> complete(
    Database& database,
    std::int64_t id,
    models::MessageStatus status,
    Timestamp completed_at,
    std::optional<std::string_view> error_message = std::nullopt);

// Deletes the session's oldest requests beyond `keep`, with their timeline entries,
// responses, suggestions and embeddings.
[[nodiscard]] std::expected<void, DataError> evict(
    Database& database,
    std::int64_t session_id,
    std::int64_t keep = kMaxMessages);

// The session's distinct requests for recall, newest first. Two requests are the same
// only when exactly equal; each appears once, at its most recent occurrence (AIH-7).
[[nodiscard]] std::expected<std::vector<std::string>, DataError> recall(Database& database, std::int64_t session_id);

} // namespace message_repository

namespace ai_response_repository
{

struct Suggestion
{
    std::string_view command;
    std::string_view description;
    // Whether it passed `CommandLine` validation.
    bool placeable = false;
};

// The response to a request: its text (an `unable` reason, an explanation, or empty) and
// at most three suggestions, stored in order from position 1.
[[nodiscard]] std::expected<std::int64_t, DataError> create(
    Database& database,
    std::int64_t message_id,
    std::string_view text,
    std::span<const Suggestion> suggestions,
    Timestamp created_at);

} // namespace ai_response_repository

namespace bash_execution_repository
{

// Execution History's limits (HIST-4, D-49). The per-execution output limit is applied
// while output is captured, before anything is stored.
struct Limits
{
    std::int64_t max_executions = 100;
    std::int64_t max_total_output = std::int64_t{16} * 1024 * 1024;
};

struct Output
{
    // Sanitized text, already cut to its limit.
    std::string_view text;
    bool is_truncated = false;
    // The number of bytes the command produced, before any cut.
    std::int64_t original_size = 0;
    models::OutputAttribution attribution = models::OutputAttribution::Unattributable;
};

struct NewExecution
{
    std::int64_t session_id = 0;
    // As Bash added it to its history.
    std::string_view command;
    std::string_view working_directory;
    std::optional<std::string_view> final_working_directory = std::nullopt;
    std::string_view user_name;
    std::string_view host_name;
    Timestamp started_at;
    std::optional<Timestamp> completed_at = std::nullopt;
    std::optional<int> exit_code = std::nullopt;
    // `PIPESTATUS`, its numbers separated by spaces.
    std::optional<std::string_view> pipe_status = std::nullopt;
    bool used_full_screen = false;
    // None when the command produced no output.
    std::optional<Output> output = std::nullopt;
};

// A finished execution with its timeline entry and output, written once (HIST-17).
// Returns the execution's id.
[[nodiscard]] std::expected<std::int64_t, DataError> create(Database& database, const NewExecution& execution);

// Deletes the session's oldest executions beyond `limits.max_executions`, with their
// timeline entries, output and embeddings. Then, while the session's output is larger than
// `limits.max_total_output`, deletes the oldest output and marks its execution
// `output_evicted`.
[[nodiscard]] std::expected<void, DataError> evict(Database& database, std::int64_t session_id, Limits limits = {});

// One recorded execution as read back for troubleshooting context (S6a). It has no user name,
// host name or time: they are never part of what Ben prepares to send (D-56). Output is the
// text as stored, which is already sanitized and bounded.
struct StoredExecution
{
    std::string command{};
    std::string working_directory{};
    // Empty when Bash did not report it.
    std::string final_working_directory{};
    // Nothing when the exit status is unknown (HIST-19).
    std::optional<int> exit_code{};
    // `PIPESTATUS`, its numbers separated by spaces; empty when unknown.
    std::string pipe_status{};
    bool used_full_screen = false;
    // Set when the output was removed to keep memory bounded (HIST-4).
    bool output_evicted = false;

    struct StoredOutput
    {
        std::string text{};
        bool is_truncated = false;
        std::int64_t original_size = 0;
        models::OutputAttribution attribution = models::OutputAttribution::Unattributable;
    };
    // Nothing when the command produced none, or when it was evicted.
    std::optional<StoredOutput> output{};
};

// The session's newest `limit` executions, oldest first. Never more than HIST-4's 100 are
// stored, so `limit` only narrows. Reads; changes nothing (HIST-11).
[[nodiscard]] std::expected<std::vector<StoredExecution>, DataError> recent(
    Database& database,
    std::int64_t session_id,
    std::int64_t limit = Limits{}.max_executions);

} // namespace bash_execution_repository

} // namespace ben::data
