// Writing Ben's session history. Plain functions, one namespace per table.
//
// Each returns the new row's id, or nothing, or the `DataError` SQLite gave. An update of
// an id that does not exist is an error with `not_found` set.

#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

#include "ben/data/database.hpp"
#include "ben/models/enums.hpp"

namespace ben::data
{

// An instant in UTC, stored as RFC 3339 text.
using Timestamp = std::chrono::system_clock::time_point;

namespace session_repository
{

// A new session with the given UUID, for example one from `Database::next_uid`.
[[nodiscard]] std::expected<std::int64_t, DataError> create(Database& database, std::string_view uid,
                                                            Timestamp started_at);

[[nodiscard]] std::expected<void, DataError> complete(Database& database, std::int64_t id, Timestamp completed_at);

} // namespace session_repository

namespace shell_interaction_repository
{

// A new interaction, numbered one after the session's last.
[[nodiscard]] std::expected<std::int64_t, DataError>
create(Database& database, std::int64_t session_id, models::InteractionType interaction_type, Timestamp created_at);

} // namespace shell_interaction_repository

namespace bash_execution_repository
{

[[nodiscard]] std::expected<std::int64_t, DataError>
record_start(Database& database, std::int64_t interaction_id, std::optional<std::int64_t> originating_message_id,
             std::string_view command, std::string_view working_directory, Timestamp started_at);

[[nodiscard]] std::expected<void, DataError> complete(Database& database, std::int64_t id, Timestamp completed_at,
                                                      int exit_code);

} // namespace bash_execution_repository

} // namespace ben::data
