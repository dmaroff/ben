#include "ben/data/repositories.hpp"

#include <cstddef>
#include <initializer_list>
#include <string>
#include <utility>
#include <variant>

#include "timestamp.hpp"

namespace ben::data
{

namespace
{

// One SQL parameter. `std::nullopt` binds NULL.
using Parameter = std::variant<std::int64_t, std::string_view, std::nullopt_t>;

// Prepares `sql`, binds `parameters` to ?1, ?2 and so on, and runs it. Text parameters are copied by SQLite when bound,
// so they need only last for this call.
std::expected<void, DataError> execute(Connection& connection, std::string_view sql,
                                       std::initializer_list<Parameter> parameters)
{
    std::expected<Statement, DataError> statement = connection.prepare(sql);
    if (!statement)
    {
        return std::unexpected(std::move(statement.error()));
    }
    int index = 1;
    for (const Parameter& parameter : parameters)
    {
        std::expected<void, DataError> bound;
        if (const auto* number = std::get_if<std::int64_t>(&parameter))
        {
            bound = statement->bind(index, *number);
        }
        else if (const auto* text = std::get_if<std::string_view>(&parameter))
        {
            bound = statement->bind(index, *text);
        }
        else
        {
            bound = statement->bind_null(index);
        }
        if (!bound)
        {
            return bound;
        }
        ++index;
    }
    std::expected<bool, DataError> row = statement->step();
    if (!row)
    {
        return std::unexpected(std::move(row.error()));
    }
    return {};
}

// The error for an update that found no row.
DataError not_found()
{
    return DataError{.message = "Query returned no rows", .not_found = true};
}

} // namespace

namespace session_repository
{

std::expected<std::int64_t, DataError> create(Database& database, std::string_view uid, Timestamp started_at)
{
    Connection& connection = database.connection();
    const std::expected<void, DataError> inserted =
        execute(connection, "INSERT INTO session (uid, started_at) VALUES (?1, ?2)", {uid, timestamp_text(started_at)});
    if (!inserted)
    {
        return std::unexpected(inserted.error());
    }
    return connection.last_insert_rowid();
}

std::expected<void, DataError> complete(Database& database, std::int64_t id, Timestamp completed_at)
{
    Connection& connection = database.connection();
    const std::expected<void, DataError> updated =
        execute(connection, "UPDATE session SET completed_at = ?1 WHERE id = ?2", {timestamp_text(completed_at), id});
    if (!updated)
    {
        return updated;
    }
    if (connection.changes() == 0)
    {
        return std::unexpected(not_found());
    }
    return {};
}

} // namespace session_repository

namespace shell_interaction_repository
{

std::expected<std::int64_t, DataError> create(Database& database, std::int64_t session_id,
                                              models::InteractionType interaction_type, Timestamp created_at)
{
    Connection& connection = database.connection();
    const std::expected<void, DataError> inserted = execute(
        connection,
        "INSERT INTO shell_interaction (uid, session_id, sequence_number, interaction_type, created_at)\n"
        "         VALUES (\n"
        "             ?1,\n"
        "             ?2,\n"
        "             (SELECT COALESCE(MAX(sequence_number), 0) + 1 FROM shell_interaction WHERE session_id = ?2),\n"
        "             ?3,\n"
        "             ?4\n"
        "         )",
        {database.next_uid(), session_id, models::to_string(interaction_type), timestamp_text(created_at)});
    if (!inserted)
    {
        return std::unexpected(inserted.error());
    }
    return connection.last_insert_rowid();
}

} // namespace shell_interaction_repository

namespace bash_execution_repository
{

std::expected<std::int64_t, DataError> record_start(Database& database, std::int64_t interaction_id,
                                                    std::optional<std::int64_t> originating_message_id,
                                                    std::string_view command, std::string_view working_directory,
                                                    Timestamp started_at)
{
    Connection& connection = database.connection();
    const Parameter originating = originating_message_id ? Parameter(*originating_message_id) : Parameter(std::nullopt);
    const std::expected<void, DataError> inserted = execute(
        connection,
        "INSERT INTO bash_execution\n"
        "            (uid, interaction_id, originating_message_id, command, working_directory, started_at)\n"
        "         VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
        {database.next_uid(), interaction_id, originating, command, working_directory, timestamp_text(started_at)});
    if (!inserted)
    {
        return std::unexpected(inserted.error());
    }
    return connection.last_insert_rowid();
}

std::expected<void, DataError> complete(Database& database, std::int64_t id, Timestamp completed_at, int exit_code)
{
    Connection& connection = database.connection();
    const std::expected<void, DataError> updated =
        execute(connection, "UPDATE bash_execution SET completed_at = ?1, exit_code = ?2 WHERE id = ?3",
                {timestamp_text(completed_at), std::int64_t{exit_code}, id});
    if (!updated)
    {
        return updated;
    }
    if (connection.changes() == 0)
    {
        return std::unexpected(not_found());
    }
    return {};
}

} // namespace bash_execution_repository

} // namespace ben::data
