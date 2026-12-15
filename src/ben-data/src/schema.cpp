#include "ben/data/schema.hpp"

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "ben/models/enums.hpp"

namespace ben::data::schema
{

namespace
{

// A CHECK constraint allowing exactly the stored names of `values`, so the schema follows
// the enum: CHECK (status IN ('Active', 'Completed', ...)).
template <typename Enum, std::size_t Count>
std::string check_in(std::string_view column, const std::array<Enum, Count>& values)
{
    std::string names;
    for (Enum value : values)
    {
        if (!names.empty())
        {
            names += ", ";
        }
        names += std::format("'{}'", models::to_string(value));
    }
    return std::format("CHECK ({} IN ({}))", column, names);
}

// The statements' exact text, including the line breaks and indentation inside each one,
// is part of the schema, because SQLite keeps it in sqlite_master.
std::vector<std::string> create_statements()
{
    return {
        R"sql(CREATE TABLE session (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        started_at TEXT NOT NULL,
        completed_at TEXT
    ))sql",
        R"sql(CREATE TABLE shell_interaction (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        session_id INTEGER NOT NULL REFERENCES session(id),
        sequence_number INTEGER NOT NULL,
        interaction_type TEXT NOT NULL )sql" +
            check_in("interaction_type", models::kAllInteractionTypes) + R"sql(,
        created_at TEXT NOT NULL,
        UNIQUE (session_id, sequence_number)
    ))sql",
        R"sql(CREATE TABLE message (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        interaction_id INTEGER NOT NULL UNIQUE REFERENCES shell_interaction(id) ON DELETE CASCADE,
        request TEXT NOT NULL,
        classification TEXT )sql" +
            check_in("classification", models::kAllRequestClassifications) + R"sql(,
        status TEXT NOT NULL )sql" +
            check_in("status", models::kAllMessageStatuses) + R"sql(,
        provider TEXT NOT NULL,
        model TEXT NOT NULL,
        created_at TEXT NOT NULL,
        completed_at TEXT,
        error_message TEXT
    ))sql",
        R"sql(CREATE TABLE ai_response (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        message_id INTEGER NOT NULL UNIQUE REFERENCES message(id) ON DELETE CASCADE,
        text TEXT NOT NULL,
        created_at TEXT NOT NULL
    ))sql",
        R"sql(CREATE TABLE ai_suggestion (
        id INTEGER PRIMARY KEY,
        response_id INTEGER NOT NULL REFERENCES ai_response(id) ON DELETE CASCADE,
        position INTEGER NOT NULL CHECK (position BETWEEN 1 AND 3),
        command TEXT NOT NULL,
        description TEXT NOT NULL,
        placeable INTEGER NOT NULL CHECK (placeable IN (0, 1)),
        UNIQUE (response_id, position)
    ))sql",
        R"sql(CREATE TABLE bash_execution (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        interaction_id INTEGER NOT NULL UNIQUE REFERENCES shell_interaction(id) ON DELETE CASCADE,
        command TEXT NOT NULL,
        working_directory TEXT NOT NULL,
        final_working_directory TEXT,
        user_name TEXT NOT NULL,
        host_name TEXT NOT NULL,
        started_at TEXT NOT NULL,
        completed_at TEXT,
        exit_code INTEGER,
        pipe_status TEXT,
        used_full_screen INTEGER NOT NULL CHECK (used_full_screen IN (0, 1)),
        output_evicted INTEGER NOT NULL DEFAULT 0 CHECK (output_evicted IN (0, 1))
    ))sql",
        R"sql(CREATE TABLE bash_output (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        execution_id INTEGER NOT NULL UNIQUE REFERENCES bash_execution(id) ON DELETE CASCADE,
        output TEXT NOT NULL,
        is_truncated INTEGER NOT NULL CHECK (is_truncated IN (0, 1)),
        original_size INTEGER NOT NULL,
        retained_size INTEGER NOT NULL,
        attribution TEXT NOT NULL )sql" +
            check_in("attribution", models::kAllOutputAttributions) + R"sql(
    ))sql",
        R"sql(CREATE TABLE embedding (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        entity_id INTEGER NOT NULL,
        entity_type TEXT NOT NULL )sql" +
            check_in("entity_type", models::kAllEmbeddingEntityTypes) + R"sql(,
        model_id TEXT NOT NULL,
        vector BLOB NOT NULL,
        created_at TEXT NOT NULL
    ))sql",
        R"sql(CREATE INDEX idx_embedding_entity ON embedding(entity_type, entity_id))sql",
    };
}

} // namespace

std::expected<void, DataError> initialize(Connection& connection)
{
    for (const std::string& statement : create_statements())
    {
        if (auto executed = connection.execute_batch(statement); !executed)
        {
            return executed;
        }
    }
    return {};
}

} // namespace ben::data::schema
