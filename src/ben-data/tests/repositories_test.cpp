#include "ben/data/repositories.hpp"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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
    return shell_interaction_repository::create(
               database, insert_session(database), InteractionType::BashExecution, now())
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
        shell_interaction_repository::create(database, session_id, InteractionType::Message, now()).value();

    const std::string sql = "SELECT sequence_number FROM shell_interaction WHERE id = ?1";
    EXPECT_EQ(number_column(database, sql, first), 1);
    EXPECT_EQ(number_column(database, sql, second), 2);
}

TEST(ShellInteractionRepository, CreateStoresInteractionTypeAsText)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);

    const std::int64_t id =
        shell_interaction_repository::create(database, session_id, InteractionType::Message, now()).value();

    EXPECT_EQ(text_column(database, "SELECT interaction_type FROM shell_interaction WHERE id = ?1", id), "Message");
}

TEST(ShellInteractionRepository, EachSessionNumbersItsOwnInteractions)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t first_session = insert_session(database);
    const std::int64_t second_session = insert_session(database);

    ASSERT_TRUE(
        shell_interaction_repository::create(database, first_session, InteractionType::Message, now()).has_value());
    const std::int64_t other =
        shell_interaction_repository::create(database, second_session, InteractionType::Message, now()).value();

    EXPECT_EQ(number_column(database, "SELECT sequence_number FROM shell_interaction WHERE id = ?1", other), 1);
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

using ben::models::MessageStatus;
using ben::models::OutputAttribution;
using ben::models::RequestClassification;

std::int64_t count(Database& database, const std::string& sql, std::int64_t id)
{
    return number_column(database, sql, id);
}

std::int64_t add_message(Database& database, std::int64_t session_id, std::string_view request)
{
    return message_repository::create(
               database, {.session_id = session_id,
                          .request = request,
                          .provider = "Anthropic",
                          .model = "claude-haiku-5-5",
                          .created_at = now()})
        .value();
}

bash_execution_repository::NewExecution execution(std::int64_t session_id, std::string_view command)
{
    return {
        .session_id = session_id,
        .command = command,
        .working_directory = "/home/user",
        .user_name = "user",
        .host_name = "host",
        .started_at = now(),
    };
}

TEST(MessageRepository, CreateStoresAPendingRequestOnTheTimeline)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);

    const std::int64_t id = add_message(database, session_id, "list files by size  ");

    const std::string row = "FROM message WHERE id = ?1";
    EXPECT_EQ(text_column(database, "SELECT request " + row, id), "list files by size  ");
    EXPECT_EQ(text_column(database, "SELECT status " + row, id), "Pending");
    EXPECT_EQ(text_column(database, "SELECT provider " + row, id), "Anthropic");
    EXPECT_EQ(text_column(database, "SELECT model " + row, id), "claude-haiku-5-5");
    EXPECT_EQ(text_column(database, "SELECT classification " + row, id), std::nullopt);
    EXPECT_EQ(text_column(database, "SELECT completed_at " + row, id), std::nullopt);
    EXPECT_EQ(
        text_column(
            database,
            "SELECT si.interaction_type FROM message m JOIN shell_interaction si ON si.id = m.interaction_id "
            "WHERE m.id = ?1",
            id),
        "Message");
}

TEST(MessageRepository, ClassificationAndCompletionAreStored)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t id = add_message(database, insert_session(database), "why did make fail");

    ASSERT_TRUE(
        message_repository::set_classification(database, id, RequestClassification::SessionTroubleshootingWithHistory)
            .has_value());
    ASSERT_TRUE(
        message_repository::complete(database, id, MessageStatus::Failed, now(), "Anthropic took too long to reply")
            .has_value());

    const std::string row = "FROM message WHERE id = ?1";
    EXPECT_EQ(text_column(database, "SELECT classification " + row, id), "SessionTroubleshootingWithHistory");
    EXPECT_EQ(text_column(database, "SELECT status " + row, id), "Failed");
    EXPECT_EQ(text_column(database, "SELECT error_message " + row, id), "Anthropic took too long to reply");
    EXPECT_TRUE(text_column(database, "SELECT completed_at " + row, id).has_value());
}

TEST(MessageRepository, CompleteRefusesPendingAndUnknownRequests)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t id = add_message(database, insert_session(database), "list files");

    EXPECT_FALSE(message_repository::complete(database, id, MessageStatus::Pending, now()).has_value());
    const auto unknown = message_repository::complete(database, 999, MessageStatus::Cancelled, now());
    ASSERT_FALSE(unknown.has_value());
    EXPECT_TRUE(unknown.error().not_found);
    EXPECT_TRUE(
        message_repository::set_classification(database, 999, RequestClassification::CommandAssistance)
            .error()
            .not_found);
}

TEST(AiResponseRepository, StoresTextAndSuggestionsInOrder)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t message_id = add_message(database, insert_session(database), "largest files");
    const std::array<ai_response_repository::Suggestion, 3> suggestions{{
        {.command = "ls -lS", .description = "Largest first", .placeable = true},
        {.command = "du -ah . | sort -h", .description = "By disk use", .placeable = true},
        {.command = "find .\nls", .description = "Split", .placeable = false},
    }};

    const std::int64_t id = ai_response_repository::create(database, message_id, "", suggestions, now()).value();

    EXPECT_EQ(text_column(database, "SELECT text FROM ai_response WHERE id = ?1", id), "");
    Statement statement = database.connection()
                              .prepare(
                                  "SELECT position, command, description, placeable FROM ai_suggestion "
                                  "WHERE response_id = ?1 ORDER BY position")
                              .value();
    statement.bind(1, id).value();
    for (std::size_t index = 0; index < suggestions.size(); ++index)
    {
        ASSERT_TRUE(statement.step().value());
        EXPECT_EQ(statement.column_int64(0), static_cast<std::int64_t>(index) + 1);
        EXPECT_EQ(statement.column_text(1), std::string(suggestions[index].command));
        EXPECT_EQ(statement.column_text(2), std::string(suggestions[index].description));
        EXPECT_EQ(statement.column_int64(3), suggestions[index].placeable ? 1 : 0);
    }
    EXPECT_FALSE(statement.step().value());
}

TEST(AiResponseRepository, AFourthSuggestionWritesNothing)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t message_id = add_message(database, insert_session(database), "largest files");
    const std::array<ai_response_repository::Suggestion, 4> suggestions{{
        {.command = "a", .description = "a"},
        {.command = "b", .description = "b"},
        {.command = "c", .description = "c"},
        {.command = "d", .description = "d"},
    }};

    const auto result = ai_response_repository::create(database, message_id, "", suggestions, now());

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().is_constraint_violation());
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM ai_response WHERE message_id = ?1", message_id), 0);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM ai_suggestion WHERE ?1 > 0", 1), 0);
}

// Every submission is stored, even a repeat; recall shows each distinct text once, at its
// most recent occurrence, newest first, and only exact equality counts (AIH-3, AIH-7).
TEST(MessageRepository, RecallListsExactlyDistinctRequestsNewestFirst)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    for (std::string_view request :
         {"list files", "List files", "list files", "list files.", "list  files", "show disk use", "list files"})
    {
        add_message(database, session_id, request);
    }
    // Executions share the timeline but never appear in recall.
    ASSERT_TRUE(bash_execution_repository::create(database, execution(session_id, "ls")).has_value());
    const std::int64_t other_session = insert_session(database);
    add_message(database, other_session, "elsewhere");

    EXPECT_EQ(
        count(
            database,
            "SELECT COUNT(*) FROM message m JOIN shell_interaction si ON si.id = m.interaction_id "
            "WHERE si.session_id = ?1",
            session_id),
        7);
    EXPECT_EQ(
        message_repository::recall(database, session_id).value(),
        (std::vector<std::string>{"list files", "show disk use", "list  files", "list files.", "List files"}));
}

TEST(MessageRepository, EvictKeepsTheNewestWithTheirResponses)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    std::vector<std::int64_t> ids;
    for (int index = 0; index < 5; ++index)
    {
        ids.push_back(add_message(database, session_id, std::format("request {}", index)));
        const std::array<ai_response_repository::Suggestion, 1> suggestion{{{.command = "ls", .description = "List"}}};
        ASSERT_TRUE(ai_response_repository::create(database, ids.back(), "", suggestion, now()).has_value());
    }
    database.connection()
        .execute_batch(
            std::format(
                "INSERT INTO embedding (uid, entity_id, entity_type, model_id, vector, created_at) VALUES "
                "('e1', {}, 'Message', 'm', x'00', '2026-01-01T00:00:00Z'), "
                "('e2', {}, 'Message', 'm', x'00', '2026-01-01T00:00:00Z')",
                ids[0], ids[4]))
        .value();
    const std::int64_t execution_id = bash_execution_repository::create(database, execution(session_id, "ls")).value();

    ASSERT_TRUE(message_repository::evict(database, session_id, 3).has_value());

    EXPECT_EQ(
        message_repository::recall(database, session_id).value(),
        (std::vector<std::string>{"request 4", "request 3", "request 2"}));
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM ai_response WHERE ?1 > 0", 1), 3);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM ai_suggestion WHERE ?1 > 0", 1), 3);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM shell_interaction WHERE session_id = ?1", session_id), 4);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM embedding WHERE entity_id = ?1", ids[0]), 0);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM embedding WHERE entity_id = ?1", ids[4]), 1);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM bash_execution WHERE id = ?1", execution_id), 1);
}

TEST(MessageRepository, TheDefaultLimitIsOneThousand)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    for (int index = 0; index < 1002; ++index)
    {
        add_message(database, session_id, std::format("request {}", index));
    }

    ASSERT_TRUE(message_repository::evict(database, session_id).has_value());

    const std::vector<std::string> requests = message_repository::recall(database, session_id).value();
    ASSERT_EQ(requests.size(), 1000U);
    EXPECT_EQ(requests.front(), "request 1001");
    EXPECT_EQ(requests.back(), "request 2");
}

TEST(BashExecutionRepository, CreateStoresAFinishedExecutionWithItsOutput)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    const Timestamp started_at = std::chrono::sys_days{std::chrono::year{2026} / 12 / 9} + std::chrono::hours{14};
    bash_execution_repository::NewExecution record = execution(session_id, "cd /tmp && echo 'h\xC3\xA9llo' | cat");
    record.started_at = started_at;
    record.completed_at = started_at + std::chrono::seconds{1};
    record.final_working_directory = "/tmp";
    record.exit_code = 1;
    record.pipe_status = "0 1";
    record.output = bash_execution_repository::Output{
        .text = "h\xC3\xA9llo\n", .is_truncated = false, .original_size = 7, .attribution = OutputAttribution::Certain};

    const std::int64_t id = bash_execution_repository::create(database, record).value();

    const std::string row = "FROM bash_execution WHERE id = ?1";
    EXPECT_EQ(text_column(database, "SELECT command " + row, id), "cd /tmp && echo 'h\xC3\xA9llo' | cat");
    EXPECT_EQ(text_column(database, "SELECT working_directory " + row, id), "/home/user");
    EXPECT_EQ(text_column(database, "SELECT final_working_directory " + row, id), "/tmp");
    EXPECT_EQ(text_column(database, "SELECT user_name " + row, id), "user");
    EXPECT_EQ(text_column(database, "SELECT host_name " + row, id), "host");
    EXPECT_EQ(text_column(database, "SELECT started_at " + row, id), "2026-12-09T14:00:00+00:00");
    EXPECT_EQ(text_column(database, "SELECT completed_at " + row, id), "2026-12-09T14:00:01+00:00");
    EXPECT_EQ(number_column(database, "SELECT exit_code " + row, id), 1);
    EXPECT_EQ(text_column(database, "SELECT pipe_status " + row, id), "0 1");
    EXPECT_EQ(number_column(database, "SELECT used_full_screen " + row, id), 0);
    EXPECT_EQ(number_column(database, "SELECT output_evicted " + row, id), 0);
    const std::string output = "FROM bash_output WHERE execution_id = ?1";
    EXPECT_EQ(text_column(database, "SELECT output " + output, id), "h\xC3\xA9llo\n");
    EXPECT_EQ(number_column(database, "SELECT retained_size " + output, id), 7);
    EXPECT_EQ(text_column(database, "SELECT attribution " + output, id), "Certain");
}

TEST(BashExecutionRepository, RecentReadsTheNewestExecutionsOldestFirstWithTheirOutput)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    const std::int64_t other_session = insert_session(database);
    for (int number = 1; number <= 5; ++number)
    {
        // NewExecution holds string_views, so the text must outlive it.
        const std::string command = std::format("cmd {}", number);
        bash_execution_repository::NewExecution record = execution(session_id, command);
        const std::string output = std::format("out {}\n", number);
        if (number % 2 == 1)
        {
            record.exit_code = number == 3 ? 2 : 0;
            record.pipe_status = "0 1";
            record.output = bash_execution_repository::Output{
                .text = output,
                .is_truncated = number == 5,
                .original_size = 99,
                .attribution = OutputAttribution::Uncertain};
        }
        record.final_working_directory = "/tmp";
        ASSERT_TRUE(bash_execution_repository::create(database, record).has_value());
    }
    ASSERT_TRUE(bash_execution_repository::create(database, execution(other_session, "other session")).has_value());

    const std::vector<bash_execution_repository::StoredExecution> all =
        bash_execution_repository::recent(database, session_id).value();
    ASSERT_EQ(all.size(), 5U);
    EXPECT_EQ(all.front().command, "cmd 1");
    EXPECT_EQ(all.back().command, "cmd 5");
    EXPECT_EQ(all[0].working_directory, "/home/user");
    EXPECT_EQ(all[0].final_working_directory, "/tmp");
    EXPECT_EQ(all[0].exit_code, 0);
    EXPECT_EQ(all[1].exit_code, std::nullopt) << "an unknown status stays unknown";
    EXPECT_EQ(all[2].exit_code, 2);
    EXPECT_EQ(all[0].pipe_status, "0 1");
    ASSERT_TRUE(all[0].output.has_value());
    EXPECT_EQ(all[0].output->text, "out 1\n");
    EXPECT_EQ(all[0].output->attribution, OutputAttribution::Uncertain);
    EXPECT_FALSE(all[0].output->is_truncated);
    EXPECT_TRUE(all[4].output->is_truncated);
    EXPECT_EQ(all[4].output->original_size, 99);
    EXPECT_FALSE(all[1].output.has_value()) << "no output";

    // `limit` keeps the newest, still oldest first.
    const std::vector<bash_execution_repository::StoredExecution> two =
        bash_execution_repository::recent(database, session_id, 2).value();
    ASSERT_EQ(two.size(), 2U);
    EXPECT_EQ(two[0].command, "cmd 4");
    EXPECT_EQ(two[1].command, "cmd 5");
    EXPECT_TRUE(bash_execution_repository::recent(database, insert_session(database)).value().empty());
}

TEST(BashExecutionRepository, RecentChangesNothingAndLeavesEvictedOutputOut)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    bash_execution_repository::NewExecution record = execution(session_id, "make");
    const std::string text(100, 'x');
    record.output = bash_execution_repository::Output{
        .text = text, .is_truncated = false, .original_size = 100, .attribution = OutputAttribution::Certain};
    ASSERT_TRUE(bash_execution_repository::create(database, record).has_value());
    ASSERT_TRUE(bash_execution_repository::create(database, record).has_value());
    ASSERT_TRUE(
        bash_execution_repository::evict(database, session_id, {.max_executions = 100, .max_total_output = 150})
            .has_value());

    const auto before = number_column(database, "SELECT COUNT(*) FROM bash_execution WHERE ?1 > 0", 1);
    const std::vector<bash_execution_repository::StoredExecution> read =
        bash_execution_repository::recent(database, session_id).value();
    ASSERT_EQ(read.size(), 2U);
    EXPECT_TRUE(read[0].output_evicted);
    EXPECT_FALSE(read[0].output.has_value());
    EXPECT_TRUE(read[1].output.has_value());
    EXPECT_EQ(number_column(database, "SELECT COUNT(*) FROM bash_execution WHERE ?1 > 0", 1), before);
}

TEST(BashExecutionRepository, UnknownValuesStayNull)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t id =
        bash_execution_repository::create(database, execution(insert_session(database), "ls")).value();

    const std::string row = "FROM bash_execution WHERE id = ?1";
    EXPECT_EQ(text_column(database, "SELECT typeof(exit_code) " + row, id), "null");
    EXPECT_EQ(text_column(database, "SELECT pipe_status " + row, id), std::nullopt);
    EXPECT_EQ(text_column(database, "SELECT completed_at " + row, id), std::nullopt);
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM bash_output WHERE execution_id = ?1", id), 0);
}

TEST(BashExecutionRepository, ARepeatedCommandIsANewRecord)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);

    const std::int64_t first = bash_execution_repository::create(database, execution(session_id, "make")).value();
    const std::int64_t second = bash_execution_repository::create(database, execution(session_id, "make")).value();

    EXPECT_NE(first, second);
}

TEST(BashExecutionRepository, AnUnknownSessionWritesNothing)
{
    Database database = Database::open_in_memory().value();

    const auto result = bash_execution_repository::create(database, execution(999, "ls"));

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().is_constraint_violation()) << result.error().message;
    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM shell_interaction WHERE ?1 > 0", 1), 0);
}

TEST(BashExecutionRepository, EvictDropsTheOldestExecutionsThenTheOldestOutput)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);
    const std::string text(10, 'x');
    std::vector<std::int64_t> ids;
    for (int index = 0; index < 5; ++index)
    {
        // NewExecution holds views: the command must outlive the call that reads it.
        const std::string command = std::format("echo {}", index);
        bash_execution_repository::NewExecution record = execution(session_id, command);
        record.output = bash_execution_repository::Output{
            .text = text, .original_size = 10, .attribution = OutputAttribution::Certain};
        ids.push_back(bash_execution_repository::create(database, record).value());
    }
    add_message(database, session_id, "list files");

    // Four executions fit; their 40 bytes of output do not fit in 25.
    ASSERT_TRUE(
        bash_execution_repository::evict(database, session_id, {.max_executions = 4, .max_total_output = 25})
            .has_value());

    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM bash_execution WHERE id = ?1", ids[0]), 0);
    for (std::size_t index = 1; index < ids.size(); ++index)
    {
        const bool evicted = index < 3;
        EXPECT_EQ(
            number_column(database, "SELECT output_evicted FROM bash_execution WHERE id = ?1", ids[index]),
            evicted ? 1 : 0)
            << index;
        EXPECT_EQ(
            count(database, "SELECT COUNT(*) FROM bash_output WHERE execution_id = ?1", ids[index]), evicted ? 0 : 1)
            << index;
    }
    EXPECT_EQ(message_repository::recall(database, session_id).value(), std::vector<std::string>{"list files"});
}

TEST(Repositories, AFailedMultiRowWriteLeavesNothing)
{
    Database database = Database::open_in_memory().value();
    const std::int64_t session_id = insert_session(database);

    // The response's message does not exist, so the whole write is undone.
    const std::array<ai_response_repository::Suggestion, 1> suggestion{{{.command = "ls", .description = "List"}}};
    EXPECT_FALSE(ai_response_repository::create(database, 999, "", suggestion, now()).has_value());

    EXPECT_EQ(count(database, "SELECT COUNT(*) FROM ai_suggestion WHERE ?1 > 0", 1), 0);
    // And the database still works afterwards, inside and outside a savepoint.
    EXPECT_GT(add_message(database, session_id, "list files"), 0);
}

} // namespace
