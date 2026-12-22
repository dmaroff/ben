#include "ben/data/repositories.hpp"

#include <algorithm>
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
std::expected<void, DataError> execute(
    Connection& connection,
    std::string_view sql,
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

// A nullable text parameter.
Parameter optional_text(std::optional<std::string_view> text)
{
    return text ? Parameter(*text) : Parameter(std::nullopt);
}

// The error for an update that found no row.
DataError not_found()
{
    return DataError{.message = "Query returned no rows", .not_found = true};
}

// Runs an UPDATE that must change exactly one row.
std::expected<void, DataError> update_one(
    Connection& connection,
    std::string_view sql,
    std::initializer_list<Parameter> parameters)
{
    const std::expected<void, DataError> updated = execute(connection, sql, parameters);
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

std::expected<std::int64_t, DataError> create(
    Database& database,
    std::int64_t session_id,
    models::InteractionType interaction_type,
    Timestamp created_at)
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

namespace message_repository
{

std::expected<std::int64_t, DataError> create(Database& database, const NewMessage& message)
{
    Connection& connection = database.connection();
    std::expected<Savepoint, DataError> savepoint = Savepoint::begin(connection);
    if (!savepoint)
    {
        return std::unexpected(std::move(savepoint.error()));
    }
    const std::expected<std::int64_t, DataError> interaction_id = shell_interaction_repository::create(
        database, message.session_id, models::InteractionType::Message, message.created_at);
    if (!interaction_id)
    {
        return interaction_id;
    }
    const std::expected<void, DataError> inserted = execute(
        connection,
        "INSERT INTO message (uid, interaction_id, request, status, provider, model, created_at)\n"
        "         VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7)",
        {database.next_uid(), *interaction_id, message.request, models::to_string(models::MessageStatus::Pending),
         message.provider, message.model, timestamp_text(message.created_at)});
    if (!inserted)
    {
        return std::unexpected(inserted.error());
    }
    const std::int64_t id = connection.last_insert_rowid();
    if (auto committed = savepoint->commit(); !committed)
    {
        return std::unexpected(std::move(committed.error()));
    }
    return id;
}

std::expected<void, DataError> set_classification(
    Database& database,
    std::int64_t id,
    models::RequestClassification classification)
{
    return update_one(
        database.connection(), "UPDATE message SET classification = ?1 WHERE id = ?2",
        {models::to_string(classification), id});
}

std::expected<void, DataError> complete(
    Database& database,
    std::int64_t id,
    models::MessageStatus status,
    Timestamp completed_at,
    std::optional<std::string_view> error_message)
{
    if (status == models::MessageStatus::Pending)
    {
        return std::unexpected(DataError{.message = "a request cannot be completed as Pending"});
    }
    const Parameter error = error_message ? Parameter(*error_message) : Parameter(std::nullopt);
    return update_one(
        database.connection(), "UPDATE message SET status = ?1, completed_at = ?2, error_message = ?3 WHERE id = ?4",
        {models::to_string(status), timestamp_text(completed_at), error, id});
}

std::expected<void, DataError> evict(Database& database, std::int64_t session_id, std::int64_t keep)
{
    Connection& connection = database.connection();
    std::expected<Savepoint, DataError> savepoint = Savepoint::begin(connection);
    if (!savepoint)
    {
        return std::unexpected(std::move(savepoint.error()));
    }
    // The oldest messages beyond the newest `keep`, by their place on the timeline.
    const std::string_view oldest = "SELECT m.id FROM message m\n"
                                    "         JOIN shell_interaction si ON si.id = m.interaction_id\n"
                                    "         WHERE si.session_id = ?1\n"
                                    "         ORDER BY si.sequence_number DESC LIMIT -1 OFFSET ?2";
    // Embeddings have no foreign key, so they go first, explicitly.
    std::expected<void, DataError> deleted = execute(
        connection,
        std::string("DELETE FROM embedding WHERE entity_type = ?3 AND entity_id IN (") + std::string(oldest) + ")",
        {session_id, keep, models::to_string(models::EmbeddingEntityType::Message)});
    if (!deleted)
    {
        return deleted;
    }
    // Deleting the timeline entry removes the message, its response and its suggestions.
    deleted = execute(
        connection,
        std::string("DELETE FROM shell_interaction WHERE id IN (SELECT interaction_id FROM message WHERE id IN (") +
            std::string(oldest) + "))",
        {session_id, keep});
    if (!deleted)
    {
        return deleted;
    }
    return savepoint->commit();
}

std::expected<std::vector<std::string>, DataError> recall(Database& database, std::int64_t session_id)
{
    // TEXT compares with the BINARY collation unless told otherwise, so only exactly equal
    // requests share a partition.
    std::expected<Statement, DataError> statement = database.connection().prepare(
        "SELECT request FROM (\n"
        "    SELECT m.request, si.sequence_number,\n"
        "           ROW_NUMBER() OVER (PARTITION BY m.request ORDER BY si.sequence_number DESC) AS rn\n"
        "    FROM message m JOIN shell_interaction si ON si.id = m.interaction_id\n"
        "    WHERE si.session_id = ?1)\n"
        "WHERE rn = 1\n"
        "ORDER BY sequence_number DESC");
    if (!statement)
    {
        return std::unexpected(std::move(statement.error()));
    }
    if (auto bound = statement->bind(1, session_id); !bound)
    {
        return std::unexpected(std::move(bound.error()));
    }
    std::vector<std::string> requests;
    while (true)
    {
        std::expected<bool, DataError> row = statement->step();
        if (!row)
        {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row)
        {
            return requests;
        }
        requests.push_back(statement->column_text(0).value_or(""));
    }
}

} // namespace message_repository

namespace ai_response_repository
{

std::expected<std::int64_t, DataError> create(
    Database& database,
    std::int64_t message_id,
    std::string_view text,
    std::span<const Suggestion> suggestions,
    Timestamp created_at)
{
    Connection& connection = database.connection();
    std::expected<Savepoint, DataError> savepoint = Savepoint::begin(connection);
    if (!savepoint)
    {
        return std::unexpected(std::move(savepoint.error()));
    }
    const std::expected<void, DataError> inserted = execute(
        connection, "INSERT INTO ai_response (uid, message_id, text, created_at) VALUES (?1, ?2, ?3, ?4)",
        {database.next_uid(), message_id, text, timestamp_text(created_at)});
    if (!inserted)
    {
        return std::unexpected(inserted.error());
    }
    const std::int64_t response_id = connection.last_insert_rowid();
    std::int64_t position = 1;
    for (const Suggestion& suggestion : suggestions)
    {
        // The table's CHECK refuses a fourth.
        const std::expected<void, DataError> added = execute(
            connection,
            "INSERT INTO ai_suggestion (response_id, position, command, description, placeable)\n"
            "         VALUES (?1, ?2, ?3, ?4, ?5)",
            {response_id, position, suggestion.command, suggestion.description,
             std::int64_t{suggestion.placeable ? 1 : 0}});
        if (!added)
        {
            return std::unexpected(added.error());
        }
        ++position;
    }
    if (auto committed = savepoint->commit(); !committed)
    {
        return std::unexpected(std::move(committed.error()));
    }
    return response_id;
}

} // namespace ai_response_repository

namespace bash_execution_repository
{

std::expected<std::int64_t, DataError> create(Database& database, const NewExecution& execution)
{
    Connection& connection = database.connection();
    std::expected<Savepoint, DataError> savepoint = Savepoint::begin(connection);
    if (!savepoint)
    {
        return std::unexpected(std::move(savepoint.error()));
    }
    const std::expected<std::int64_t, DataError> interaction_id = shell_interaction_repository::create(
        database, execution.session_id, models::InteractionType::BashExecution, execution.started_at);
    if (!interaction_id)
    {
        return interaction_id;
    }
    const std::string completed_at = execution.completed_at ? timestamp_text(*execution.completed_at) : "";
    const std::expected<void, DataError> inserted = execute(
        connection,
        "INSERT INTO bash_execution\n"
        "            (uid, interaction_id, command, working_directory, final_working_directory, user_name,\n"
        "             host_name, started_at, completed_at, exit_code, pipe_status, used_full_screen)\n"
        "         VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12)",
        {database.next_uid(), *interaction_id, execution.command, execution.working_directory,
         optional_text(execution.final_working_directory), execution.user_name, execution.host_name,
         timestamp_text(execution.started_at),
         execution.completed_at ? Parameter(std::string_view(completed_at)) : Parameter(std::nullopt),
         execution.exit_code ? Parameter(std::int64_t{*execution.exit_code}) : Parameter(std::nullopt),
         optional_text(execution.pipe_status), std::int64_t{execution.used_full_screen ? 1 : 0}});
    if (!inserted)
    {
        return std::unexpected(inserted.error());
    }
    const std::int64_t id = connection.last_insert_rowid();
    if (execution.output)
    {
        const Output& output = *execution.output;
        const std::expected<void, DataError> stored = execute(
            connection,
            "INSERT INTO bash_output\n"
            "            (uid, execution_id, output, is_truncated, original_size, retained_size, attribution)\n"
            "         VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7)",
            {database.next_uid(), id, output.text, std::int64_t{output.is_truncated ? 1 : 0}, output.original_size,
             static_cast<std::int64_t>(output.text.size()), models::to_string(output.attribution)});
        if (!stored)
        {
            return std::unexpected(stored.error());
        }
    }
    if (auto committed = savepoint->commit(); !committed)
    {
        return std::unexpected(std::move(committed.error()));
    }
    return id;
}

std::expected<void, DataError> evict(Database& database, std::int64_t session_id, Limits limits)
{
    Connection& connection = database.connection();
    std::expected<Savepoint, DataError> savepoint = Savepoint::begin(connection);
    if (!savepoint)
    {
        return std::unexpected(std::move(savepoint.error()));
    }
    const std::string oldest = "SELECT e.id FROM bash_execution e\n"
                               "         JOIN shell_interaction si ON si.id = e.interaction_id\n"
                               "         WHERE si.session_id = ?1\n"
                               "         ORDER BY si.sequence_number DESC LIMIT -1 OFFSET ?2";
    std::expected<void, DataError> deleted = execute(
        connection, "DELETE FROM embedding WHERE entity_type = ?3 AND entity_id IN (" + oldest + ")",
        {session_id, limits.max_executions, models::to_string(models::EmbeddingEntityType::BashExecution)});
    if (!deleted)
    {
        return deleted;
    }
    deleted = execute(
        connection,
        "DELETE FROM shell_interaction WHERE id IN (SELECT interaction_id FROM bash_execution WHERE id IN (" + oldest +
            "))",
        {session_id, limits.max_executions});
    if (!deleted)
    {
        return deleted;
    }
    // Then the oldest output, one execution at a time, until the total fits. Each output
    // can be up to the per-execution limit, so this runs a few times at most.
    while (true)
    {
        std::expected<Statement, DataError> statement = connection.prepare(
            "SELECT o.id, o.execution_id, (SELECT SUM(o2.retained_size) FROM bash_output o2\n"
            "                                  JOIN bash_execution e2 ON e2.id = o2.execution_id\n"
            "                                  JOIN shell_interaction s2 ON s2.id = e2.interaction_id\n"
            "                                  WHERE s2.session_id = ?1)\n"
            "FROM bash_output o\n"
            "JOIN bash_execution e ON e.id = o.execution_id\n"
            "JOIN shell_interaction si ON si.id = e.interaction_id\n"
            "WHERE si.session_id = ?1\n"
            "ORDER BY si.sequence_number ASC LIMIT 1");
        if (!statement)
        {
            return std::unexpected(std::move(statement.error()));
        }
        if (auto bound = statement->bind(1, session_id); !bound)
        {
            return bound;
        }
        std::expected<bool, DataError> row = statement->step();
        if (!row)
        {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row || statement->column_int64(2) <= limits.max_total_output)
        {
            break;
        }
        const std::int64_t output_id = statement->column_int64(0);
        const std::int64_t execution_id = statement->column_int64(1);
        deleted = execute(connection, "DELETE FROM bash_output WHERE id = ?1", {output_id});
        if (!deleted)
        {
            return deleted;
        }
        deleted = execute(connection, "UPDATE bash_execution SET output_evicted = 1 WHERE id = ?1", {execution_id});
        if (!deleted)
        {
            return deleted;
        }
    }
    return savepoint->commit();
}

namespace
{

// The attribution `to_string` named, or the most cautious one if the text is not a known name.
models::OutputAttribution attribution_from_text(const std::optional<std::string>& text)
{
    for (const models::OutputAttribution attribution : models::kAllOutputAttributions)
    {
        if (text && *text == models::to_string(attribution))
        {
            return attribution;
        }
    }
    return models::OutputAttribution::Unattributable;
}

} // namespace

std::expected<std::vector<StoredExecution>, DataError> recent(
    Database& database,
    std::int64_t session_id,
    std::int64_t limit)
{
    std::expected<Statement, DataError> statement = database.connection().prepare(
        "SELECT e.command, e.working_directory, e.final_working_directory, e.exit_code, e.pipe_status,\n"
        "       e.used_full_screen, e.output_evicted,\n"
        "       o.output, o.is_truncated, o.original_size, o.attribution\n"
        "FROM bash_execution e\n"
        "JOIN shell_interaction si ON si.id = e.interaction_id\n"
        "LEFT JOIN bash_output o ON o.execution_id = e.id\n"
        "WHERE si.session_id = ?1\n"
        "ORDER BY si.sequence_number DESC\n"
        "LIMIT ?2");
    if (!statement)
    {
        return std::unexpected(std::move(statement.error()));
    }
    if (auto bound = statement->bind(1, session_id); !bound)
    {
        return std::unexpected(std::move(bound.error()));
    }
    if (auto bound = statement->bind(2, limit); !bound)
    {
        return std::unexpected(std::move(bound.error()));
    }
    std::vector<StoredExecution> executions;
    while (true)
    {
        std::expected<bool, DataError> row = statement->step();
        if (!row)
        {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row)
        {
            break;
        }
        StoredExecution execution{
            .command = statement->column_text(0).value_or(""),
            .working_directory = statement->column_text(1).value_or(""),
            .final_working_directory = statement->column_text(2).value_or(""),
            .exit_code = std::nullopt,
            .pipe_status = statement->column_text(4).value_or(""),
            .used_full_screen = statement->column_int64(5) != 0,
            .output_evicted = statement->column_int64(6) != 0,
            .output = std::nullopt,
        };
        // A NULL exit code reads as 0, so it is told apart by the text form.
        if (statement->column_text(3))
        {
            execution.exit_code = static_cast<int>(statement->column_int64(3));
        }
        if (const std::optional<std::string> text = statement->column_text(7); text)
        {
            execution.output = StoredExecution::StoredOutput{
                .text = *text,
                .is_truncated = statement->column_int64(8) != 0,
                .original_size = statement->column_int64(9),
                .attribution = attribution_from_text(statement->column_text(10))};
        }
        executions.push_back(std::move(execution));
    }
    // Newest first was needed for the limit; the context is read oldest first.
    std::ranges::reverse(executions);
    return executions;
}

} // namespace bash_execution_repository

} // namespace ben::data
