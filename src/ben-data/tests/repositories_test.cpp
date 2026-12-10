#include "ben/data/repositories.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "timestamp.hpp"

namespace
{

using namespace ben::data;
using ben::models::InteractionType;

Timestamp now()
{
    return std::chrono::system_clock::now();
}

// One row's text column, or `std::nullopt` for NULL.
std::optional<std::string> text_column(Database& database, const std::string& sql, std::int64_t id)
{
    Statement statement = database.connection().prepare(sql).value();
    statement.bind(1, id).value();
    EXPECT_TRUE(statement.step().value()) << "the row should exist";
    return statement.column_text(0);
}

std::int64_t number_column(Database& database, const std::string& sql, std::int64_t id)
{
    Statement statement = database.connection().prepare(sql).value();
    statement.bind(1, id).value();
    EXPECT_TRUE(statement.step().value()) << "the row should exist";
    return statement.column_int64(0);
}

std::int64_t insert_session(Database& database)
{
    return session_repository::create(database, database.next_uid(), now()).value();
}

std::int64_t insert_interaction(Database& database)
{
    return shell_interaction_repository::create(database, insert_session(database), InteractionType::BashExecution,
                                                now())
        .value();
}

TEST(SessionRepository, CreateReturnsIdOfNewSession)
{
    Database database = Database::open_in_memory().value();
    const Timestamp started_at = now();

    const std::int64_t id = session_repository::create(database, database.next_uid(), started_at).value();

    EXPECT_EQ(text_column(database, "SELECT started_at FROM session WHERE id = ?1", id), timestamp_text(started_at));
}

TEST(SessionRepository, CompleteSetsCompletedAt)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t id = insert_session(database);

    ASSERT_TRUE(session_repository::complete(database, id, now()).has_value());

    EXPECT_TRUE(text_column(database, "SELECT completed_at FROM session WHERE id = ?1", id).has_value());
}

TEST(SessionRepository, CompleteRejectsUnknownSession)
{
    Database database = Database::open_in_memory().value();

    const auto result = session_repository::complete(database, 999, now());

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().not_found);
}

TEST(ShellInteractionRepository, CreateNumbersInteractionsWithinASession)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);

    const std::int64_t first =
        shell_interaction_repository::create(database, session_id, InteractionType::BashExecution, now()).value();
    const std::int64_t second =
        shell_interaction_repository::create(database, session_id, InteractionType::Chat, now()).value();

    const std::string sql = "SELECT sequence_number FROM shell_interaction WHERE id = ?1";
    EXPECT_EQ(number_column(database, sql, first), 1);
    EXPECT_EQ(number_column(database, sql, second), 2);
}

TEST(ShellInteractionRepository, CreateStoresInteractionTypeAsText)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);

    const std::int64_t id =
        shell_interaction_repository::create(database, session_id, InteractionType::Chat, now()).value();

    EXPECT_EQ(text_column(database, "SELECT interaction_type FROM shell_interaction WHERE id = ?1", id), "Chat");
}

TEST(BashExecutionRepository, CompleteStoresExitCodeAndEndTime)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t id = bash_execution_repository::record_start(database, insert_interaction(database),
                                                                    std::nullopt, "ls -la", "/tmp", now())
                                .value();

    ASSERT_TRUE(bash_execution_repository::complete(database, id, now(), 2).has_value());

    EXPECT_TRUE(text_column(database, "SELECT completed_at FROM bash_execution WHERE id = ?1", id).has_value());
    EXPECT_EQ(text_column(database, "SELECT typeof(exit_code) FROM bash_execution WHERE id = ?1", id), "integer");
    EXPECT_EQ(number_column(database, "SELECT exit_code FROM bash_execution WHERE id = ?1", id), 2);
}

TEST(BashExecutionRepository, CompleteRejectsUnknownExecution)
{
    Database database = Database::open_in_memory().value();

    const auto result = bash_execution_repository::complete(database, 999, now(), 0);

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().not_found);
}

TEST(ShellInteractionRepository, EachSessionNumbersItsOwnInteractions)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t first_session = insert_session(database);
    const std::int64_t second_session = insert_session(database);

    shell_interaction_repository::create(database, first_session, InteractionType::Chat, now()).value();
    const std::int64_t other =
        shell_interaction_repository::create(database, second_session, InteractionType::Chat, now()).value();

    EXPECT_EQ(number_column(database, "SELECT sequence_number FROM shell_interaction WHERE id = ?1", other), 1);
}

TEST(BashExecutionRepository, StoresWhatItIsGiven)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t interaction_id = insert_interaction(database);
    const Timestamp started_at = std::chrono::sys_days{std::chrono::year{2026} / 12 / 9} + std::chrono::hours{14};

    const std::int64_t id = bash_execution_repository::record_start(database, interaction_id, std::nullopt,
                                                                    "echo 'h\xC3\xA9llo'", "/home/user", started_at)
                                .value();

    const std::string row = "FROM bash_execution WHERE id = ?1";
    EXPECT_EQ(text_column(database, "SELECT command " + row, id), "echo 'h\xC3\xA9llo'");
    EXPECT_EQ(text_column(database, "SELECT working_directory " + row, id), "/home/user");
    EXPECT_EQ(text_column(database, "SELECT started_at " + row, id), "2026-12-09T14:00:00+00:00");
    EXPECT_EQ(text_column(database, "SELECT originating_message_id " + row, id), std::nullopt);
    EXPECT_EQ(number_column(database, "SELECT interaction_id " + row, id), interaction_id);
    EXPECT_EQ(text_column(database, "SELECT completed_at " + row, id), std::nullopt);
}

TEST(BashExecutionRepository, ReportsAnUnknownInteractionAsAConstraintViolation)
{
    Database database = Database::open_in_memory().value();

    const auto result = bash_execution_repository::record_start(database, 999, std::nullopt, "ls", "/", now());

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().is_constraint_violation()) << result.error().message;
    EXPECT_FALSE(result.error().not_found);
}

TEST(Repositories, RowsGetDistinctUuidsInCreationOrder)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t first = insert_interaction(database);
    const std::int64_t second = insert_interaction(database);

    const std::string sql = "SELECT uid FROM shell_interaction WHERE id = ?1";
    const std::string first_uid = text_column(database, sql, first).value();
    const std::string second_uid = text_column(database, sql, second).value();
    EXPECT_LT(first_uid, second_uid);
}

} // namespace
