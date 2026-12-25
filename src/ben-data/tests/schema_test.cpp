#include "ben/data/schema.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <optional>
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
                                  "working_directory, user_name, host_name, started_at, used_full_screen) "
                                  "VALUES (?1, ?2, 'ls', '/tmp', 'user', 'host', '2026-01-01T00:00:00Z', 0)")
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
                              "'bash_execution', 'bash_output', 'message', "
                              "'ai_response', 'ai_suggestion', 'embedding')")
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
    ASSERT_TRUE(insert_interaction(connection, "interaction-1", session_id, 1).has_value());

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
    ASSERT_TRUE(insert_execution(connection, "execution-1", interaction_id).has_value());

    expect_constraint_violation(insert_execution(connection, "execution-2", interaction_id));
}

// Inserts a message for a new Message interaction, with the given status and classification.
InsertResult insert_message(
    Connection& connection,
    std::int64_t session_id,
    std::int64_t sequence_number,
    std::string_view status,
    std::optional<std::string_view> classification)
{
    Statement interaction = connection
                                .prepare(
                                    "INSERT INTO shell_interaction (uid, session_id, sequence_number, "
                                    "interaction_type, created_at) VALUES (?1, ?2, ?3, 'Message', "
                                    "'2026-01-01T00:00:00Z')")
                                .value();
    interaction.bind(1, std::format("interaction-{}", sequence_number)).value();
    interaction.bind(2, session_id).value();
    interaction.bind(3, sequence_number).value();
    const std::int64_t interaction_id = insert(connection, std::move(interaction)).value();
    Statement statement = connection
                              .prepare(
                                  "INSERT INTO message (uid, interaction_id, request, classification, status, "
                                  "provider, model, created_at) VALUES (?1, ?2, 'list files', ?3, ?4, 'Anthropic', "
                                  "'claude-haiku-5-5', '2026-01-01T00:00:00Z')")
                              .value();
    statement.bind(1, std::format("message-{}", sequence_number)).value();
    statement.bind(2, interaction_id).value();
    if (classification)
    {
        statement.bind(3, *classification).value();
    }
    else
    {
        statement.bind_null(3).value();
    }
    statement.bind(4, status).value();
    return insert(connection, std::move(statement));
}

std::int64_t count(Connection& connection, std::string_view sql)
{
    Statement statement = connection.prepare(sql).value();
    EXPECT_TRUE(statement.step().value());
    return statement.column_int64(0);
}

TEST(Schema, MessageAcceptsEveryStatusAndClassification)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    std::int64_t sequence = 0;
    for (ben::models::MessageStatus status : ben::models::kAllMessageStatuses)
    {
        EXPECT_TRUE(insert_message(connection, session_id, ++sequence, to_string(status), std::nullopt).has_value())
            << to_string(status);
    }
    for (ben::models::RequestClassification kind : ben::models::kAllRequestClassifications)
    {
        EXPECT_TRUE(insert_message(connection, session_id, ++sequence, "Pending", to_string(kind)).has_value())
            << to_string(kind);
    }
}

TEST(Schema, MessageRejectsUnknownStatusOrClassification)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");

    expect_constraint_violation(insert_message(connection, session_id, 1, "Bogus", std::nullopt));
    expect_constraint_violation(insert_message(connection, session_id, 2, "Pending", "history_required"));
}

TEST(Schema, ASuggestionPositionIsOneToThreeAndUniquePerResponse)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    const std::int64_t message_id = insert_message(connection, session_id, 1, "Succeeded", std::nullopt).value();
    Statement response =
        connection
            .prepare(
                "INSERT INTO ai_response (uid, message_id, text, created_at) VALUES ('response-1', ?1, "
                "'', '2026-01-01T00:00:00Z')")
            .value();
    response.bind(1, message_id).value();
    const std::int64_t response_id = insert(connection, std::move(response)).value();
    const auto add = [&](std::int64_t position)
    {
        Statement statement = connection
                                  .prepare(
                                      "INSERT INTO ai_suggestion (response_id, position, command, description, "
                                      "placeable) VALUES (?1, ?2, 'ls', 'List', 1)")
                                  .value();
        statement.bind(1, response_id).value();
        statement.bind(2, position).value();
        return insert(connection, std::move(statement));
    };

    EXPECT_TRUE(add(1).has_value());
    EXPECT_TRUE(add(3).has_value());
    expect_constraint_violation(add(1));
    expect_constraint_violation(add(0));
    expect_constraint_violation(add(4));
}

// AI History and Execution History are independent (D-45): no column links an execution
// to a request, and there is no chat table.
TEST(Schema, NothingLinksExecutionsAndRequests)
{
    Database database = open_database();
    Connection& connection = database.connection();

    EXPECT_EQ(count(connection, "SELECT COUNT(*) FROM sqlite_master WHERE name = 'chat'"), 0);
    EXPECT_EQ(
        count(connection, "SELECT COUNT(*) FROM pragma_table_info('bash_execution') WHERE name LIKE '%message%'"), 0);
    EXPECT_EQ(
        count(
            connection, "SELECT COUNT(*) FROM pragma_foreign_key_list('bash_execution') WHERE \"table\" "
                        "IN ('message', 'ai_response', 'ai_suggestion')"),
        0);
    EXPECT_EQ(
        count(
            connection, "SELECT COUNT(*) FROM pragma_foreign_key_list('message') WHERE \"table\" IN "
                        "('bash_execution', 'bash_output')"),
        0);
}

TEST(Schema, SecureDeleteIsOn)
{
    Database database = open_database();

    EXPECT_EQ(count(database.connection(), "PRAGMA secure_delete"), 1);
}

TEST(Schema, DeletingATimelineEntryRemovesWhatHangsFromIt)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    const std::int64_t interaction_id = insert_interaction(connection, "interaction-1", session_id, 1).value();
    const std::int64_t execution_id = insert_execution(connection, "execution-1", interaction_id).value();
    Statement output = connection
                           .prepare(
                               "INSERT INTO bash_output (uid, execution_id, output, is_truncated, original_size, "
                               "retained_size, attribution) VALUES ('output-1', ?1, 'hi', 0, 2, 2, 'Certain')")
                           .value();
    output.bind(1, execution_id).value();
    ASSERT_TRUE(insert(connection, std::move(output)).has_value());

    connection.execute_batch("DELETE FROM shell_interaction").value();

    EXPECT_EQ(count(connection, "SELECT COUNT(*) FROM bash_execution"), 0);
    EXPECT_EQ(count(connection, "SELECT COUNT(*) FROM bash_output"), 0);
}

TEST(Schema, OutputAttributionRejectsUnknownValue)
{
    Database database = open_database();
    Connection& connection = database.connection();
    const std::int64_t session_id = insert_session(connection, "session-1");
    const std::int64_t interaction_id = insert_interaction(connection, "interaction-1", session_id, 1).value();
    const std::int64_t execution_id = insert_execution(connection, "execution-1", interaction_id).value();
    Statement output = connection
                           .prepare(
                               "INSERT INTO bash_output (uid, execution_id, output, is_truncated, original_size, "
                               "retained_size, attribution) VALUES ('output-1', ?1, 'hi', 0, 2, 2, 'Probably')")
                           .value();
    output.bind(1, execution_id).value();

    expect_constraint_violation(insert(connection, std::move(output)));
}

} // namespace
