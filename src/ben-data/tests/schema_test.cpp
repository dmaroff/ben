#include "ben/data/schema.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <string_view>
#include <utility>

#include "ben/data/database.hpp"
#include "ben/models/enums.hpp"

namespace
{

using namespace ben::data;
using ben::models::kAllInteractionTypes;
using ben::models::to_string;

using InsertResult = std::expected<std::int64_t, DataError>;

Database open_database()
{
    return Database::open_in_memory().value();
}

// Runs an INSERT that is already bound, and returns the new row's id.
InsertResult insert(Connection& connection, Statement statement)
{
    std::expected<bool, DataError> stepped = statement.step();
    if (!stepped)
    {
        return std::unexpected(stepped.error());
    }
    return connection.last_insert_rowid();
}

std::int64_t insert_session(Connection& connection, std::string_view uid)
{
    Statement statement = connection
                              .prepare(
                                  "INSERT INTO session (uid, started_at) VALUES (?1, "
                                  "'2026-01-01T00:00:00Z')")
                              .value();
    statement.bind(1, uid).value();
    return insert(connection, std::move(statement)).value();
}

InsertResult insert_interaction(
    Connection& connection,
    std::string_view uid,
    std::int64_t session_id,
    std::int64_t sequence_number)
{
    Statement statement = connection
                              .prepare(
                                  "INSERT INTO shell_interaction (uid, session_id, sequence_number, "
                                  "interaction_type, created_at) VALUES (?1, ?2, ?3, 'BashExecution', "
                                  "'2026-01-01T00:00:00Z')")
                              .value();
    statement.bind(1, uid).value();
    statement.bind(2, session_id).value();
    statement.bind(3, sequence_number).value();
    return insert(connection, std::move(statement));
}

InsertResult insert_execution(Connection& connection, std::string_view uid, std::int64_t interaction_id)
{
    Statement statement = connection
                              .prepare(
                                  "INSERT INTO bash_execution (uid, interaction_id, command, "
                                  "working_directory, started_at) VALUES (?1, ?2, 'ls', '/tmp', "
                                  "'2026-01-01T00:00:00Z')")
                              .value();
    statement.bind(1, uid).value();
    statement.bind(2, interaction_id).value();
    return insert(connection, std::move(statement));
}

void expect_constraint_violation(const InsertResult& result)
{
    ASSERT_FALSE(result.has_value()) << "expected a constraint violation, got row " << result.value();
    EXPECT_TRUE(result.error().is_constraint_violation())
        << "expected a constraint violation, got: " << result.error().message;
}

TEST(Schema, InitializeCreatesAllTables)
{
    Connection connection = Connection::open_in_memory().value();
    schema::initialize(connection).value();

    Statement count = connection
                          .prepare(
                              "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' "
                              "AND name IN ('session', 'shell_interaction', "
                              "'bash_execution', 'bash_output', 'chat', 'message', "
                              "'ai_response', 'embedding')")
                          .value();
    ASSERT_TRUE(count.step().value());

    EXPECT_EQ(count.column_int64(0), 8);
}

TEST(Schema, ValidChainOfRowsIsAccepted)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    const std::int64_t interaction_id = insert_interaction(connection, "interaction-1", session_id, 1).value();

    EXPECT_TRUE(insert_execution(connection, "execution-1", interaction_id).has_value());
}

TEST(Schema, ShellInteractionRejectsMissingSession)
{
    Database database = open_database();

    expect_constraint_violation(insert_interaction(database.connection(), "interaction-1", 999, 1));
}

TEST(Schema, ShellInteractionSequenceIsUniquePerSession)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    insert_interaction(connection, "interaction-1", session_id, 1).value();

    expect_constraint_violation(insert_interaction(connection, "interaction-2", session_id, 1));
}

TEST(Schema, ShellInteractionAcceptsEveryInteractionType)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");

    for (std::size_t index = 0; index < kAllInteractionTypes.size(); ++index)
    {
        Statement statement = connection
                                  .prepare(
                                      "INSERT INTO shell_interaction (uid, session_id, sequence_number, "
                                      "interaction_type, created_at) VALUES (?1, ?2, ?3, ?4, "
                                      "'2026-01-01T00:00:00Z')")
                                  .value();
        statement.bind(1, std::format("interaction-{}", index)).value();
        statement.bind(2, session_id).value();
        statement.bind(3, static_cast<std::int64_t>(index) + 1).value();
        statement.bind(4, to_string(kAllInteractionTypes[index])).value();

        EXPECT_TRUE(insert(connection, std::move(statement)).has_value())
            << "every interaction type should be accepted: " << to_string(kAllInteractionTypes[index]);
    }
}

TEST(Schema, ShellInteractionRejectsUnknownInteractionType)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    Statement statement = connection
                              .prepare(
                                  "INSERT INTO shell_interaction (uid, session_id, sequence_number, "
                                  "interaction_type, created_at) VALUES ('interaction-1', ?1, 1, 'Bogus', "
                                  "'2026-01-01T00:00:00Z')")
                              .value();
    statement.bind(1, session_id).value();

    expect_constraint_violation(insert(connection, std::move(statement)));
}

TEST(Schema, BashExecutionIsUniquePerInteraction)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    const std::int64_t interaction_id = insert_interaction(connection, "interaction-1", session_id, 1).value();
    insert_execution(connection, "execution-1", interaction_id).value();

    expect_constraint_violation(insert_execution(connection, "execution-2", interaction_id));
}

TEST(Schema, ChatStatusRejectsUnknownValue)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    const std::int64_t interaction_id = insert_interaction(connection, "interaction-1", session_id, 1).value();
    Statement statement = connection
                              .prepare(
                                  "INSERT INTO chat (uid, interaction_id, original_command, "
                                  "original_cursor_position, started_at, status) VALUES ('chat-1', ?1, '', "
                                  "0, '2026-01-01T00:00:00Z', 'Bogus')")
                              .value();
    statement.bind(1, interaction_id).value();

    expect_constraint_violation(insert(connection, std::move(statement)));
}

} // namespace
