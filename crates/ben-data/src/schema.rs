use rusqlite::Connection;
use strum::IntoEnumIterator;

use ben_models::enums::{ChatStatus, EmbeddingEntityType, InteractionType, ResponseType};

fn check_in<T>(column: &str) -> String
where
    T: IntoEnumIterator,
    &'static str: From<T>,
{
    let values = T::iter()
        .map(|value| format!("'{}'", <&str>::from(value)))
        .collect::<Vec<_>>()
        .join(", ");
    format!("CHECK ({column} IN ({values}))")
}

fn create_statements() -> Vec<String> {
    vec![
        "CREATE TABLE session (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        started_at TEXT NOT NULL,
        completed_at TEXT
    )"
        .to_owned(),
        format!(
            "CREATE TABLE shell_interaction (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        session_id INTEGER NOT NULL REFERENCES session(id),
        sequence_number INTEGER NOT NULL,
        interaction_type TEXT NOT NULL {},
        created_at TEXT NOT NULL,
        UNIQUE (session_id, sequence_number)
    )",
            check_in::<InteractionType>("interaction_type")
        ),
        format!(
            "CREATE TABLE chat (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        interaction_id INTEGER NOT NULL UNIQUE REFERENCES shell_interaction(id),
        original_command TEXT NOT NULL,
        original_cursor_position INTEGER NOT NULL,
        started_at TEXT NOT NULL,
        completed_at TEXT,
        status TEXT NOT NULL {}
    )",
            check_in::<ChatStatus>("status")
        ),
        "CREATE TABLE message (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        chat_id INTEGER NOT NULL REFERENCES chat(id),
        sequence_number INTEGER NOT NULL,
        request TEXT NOT NULL,
        created_at TEXT NOT NULL,
        completed_at TEXT,
        UNIQUE (chat_id, sequence_number)
    )"
        .to_owned(),
        "CREATE TABLE bash_execution (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        interaction_id INTEGER NOT NULL UNIQUE REFERENCES shell_interaction(id),
        originating_message_id INTEGER REFERENCES message(id),
        command TEXT NOT NULL,
        working_directory TEXT NOT NULL,
        started_at TEXT NOT NULL,
        completed_at TEXT,
        exit_code INTEGER
    )"
        .to_owned(),
        "CREATE INDEX idx_bash_execution_originating_message_id ON bash_execution(originating_message_id)"
            .to_owned(),
        "CREATE TABLE bash_output (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        execution_id INTEGER NOT NULL UNIQUE REFERENCES bash_execution(id),
        output TEXT NOT NULL,
        is_truncated INTEGER NOT NULL CHECK (is_truncated IN (0, 1)),
        original_size INTEGER NOT NULL,
        retained_size INTEGER NOT NULL
    )"
        .to_owned(),
        format!(
            "CREATE TABLE ai_response (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        message_id INTEGER NOT NULL UNIQUE REFERENCES message(id),
        response_type TEXT NOT NULL {},
        text TEXT NOT NULL,
        recommended_command TEXT,
        created_at TEXT NOT NULL
    )",
            check_in::<ResponseType>("response_type")
        ),
        format!(
            "CREATE TABLE embedding (
        id INTEGER PRIMARY KEY,
        uid TEXT NOT NULL UNIQUE,
        entity_id INTEGER NOT NULL,
        entity_type TEXT NOT NULL {},
        model_id TEXT NOT NULL,
        vector BLOB NOT NULL,
        created_at TEXT NOT NULL
    )",
            check_in::<EmbeddingEntityType>("entity_type")
        ),
        "CREATE INDEX idx_embedding_entity ON embedding(entity_type, entity_id)".to_owned(),
    ]
}

pub fn initialize(connection: &Connection) -> rusqlite::Result<()> {
    for statement in create_statements() {
        connection.execute_batch(&statement)?;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::database::Database;

    #[test]
    fn initialize_creates_all_tables() {
        let connection = Connection::open_in_memory().expect("in-memory connection should open");
        initialize(&connection).expect("schema should initialize");

        let table_count: i64 = connection
            .query_row(
                "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name IN (
                    'session', 'shell_interaction', 'bash_execution', 'bash_output',
                    'chat', 'message', 'ai_response', 'embedding'
                )",
                [],
                |row| row.get(0),
            )
            .expect("sqlite_master should be queryable");

        assert_eq!(table_count, 8);
    }

    fn open_database() -> Database {
        Database::open_in_memory().expect("database should open")
    }

    fn insert_session(connection: &Connection, uid: &str) -> i64 {
        connection
            .execute(
                "INSERT INTO session (uid, started_at) VALUES (?1, '2026-01-01T00:00:00Z')",
                [uid],
            )
            .expect("session should insert");
        connection.last_insert_rowid()
    }

    fn insert_interaction(
        connection: &Connection,
        uid: &str,
        session_id: i64,
        sequence_number: i64,
    ) -> rusqlite::Result<i64> {
        connection.execute(
            "INSERT INTO shell_interaction (uid, session_id, sequence_number, interaction_type, created_at)
             VALUES (?1, ?2, ?3, 'BashExecution', '2026-01-01T00:00:00Z')",
            rusqlite::params![uid, session_id, sequence_number],
        )?;
        Ok(connection.last_insert_rowid())
    }

    fn insert_execution(
        connection: &Connection,
        uid: &str,
        interaction_id: i64,
    ) -> rusqlite::Result<usize> {
        connection.execute(
            "INSERT INTO bash_execution (uid, interaction_id, command, working_directory, started_at)
             VALUES (?1, ?2, 'ls', '/tmp', '2026-01-01T00:00:00Z')",
            rusqlite::params![uid, interaction_id],
        )
    }

    fn assert_constraint_violation<T: std::fmt::Debug>(result: rusqlite::Result<T>) {
        match result {
            Err(rusqlite::Error::SqliteFailure(error, _)) => {
                assert_eq!(error.code, rusqlite::ErrorCode::ConstraintViolation);
            }
            other => panic!("expected a constraint violation, got {other:?}"),
        }
    }

    #[test]
    fn valid_chain_of_rows_is_accepted() {
        let database = open_database();
        let connection = database.connection();
        let session_id = insert_session(connection, "session-1");
        let interaction_id = insert_interaction(connection, "interaction-1", session_id, 1)
            .expect("interaction should insert");
        insert_execution(connection, "execution-1", interaction_id)
            .expect("execution should insert");
    }

    #[test]
    fn shell_interaction_rejects_missing_session() {
        let database = open_database();
        let result = insert_interaction(database.connection(), "interaction-1", 999, 1);
        assert_constraint_violation(result);
    }

    #[test]
    fn shell_interaction_sequence_is_unique_per_session() {
        let database = open_database();
        let connection = database.connection();
        let session_id = insert_session(connection, "session-1");
        insert_interaction(connection, "interaction-1", session_id, 1)
            .expect("first interaction should insert");
        assert_constraint_violation(insert_interaction(
            connection,
            "interaction-2",
            session_id,
            1,
        ));
    }

    #[test]
    fn shell_interaction_accepts_every_interaction_type() {
        let database = open_database();
        let connection = database.connection();
        let session_id = insert_session(connection, "session-1");
        for (index, interaction_type) in InteractionType::iter().enumerate() {
            connection
                .execute(
                    "INSERT INTO shell_interaction (uid, session_id, sequence_number, interaction_type, created_at)
                     VALUES (?1, ?2, ?3, ?4, '2026-01-01T00:00:00Z')",
                    rusqlite::params![
                        format!("interaction-{index}"),
                        session_id,
                        index as i64 + 1,
                        <&str>::from(interaction_type),
                    ],
                )
                .expect("every interaction type should be accepted");
        }
    }

    #[test]
    fn shell_interaction_rejects_unknown_interaction_type() {
        let database = open_database();
        let connection = database.connection();
        let session_id = insert_session(connection, "session-1");
        let result = connection.execute(
            "INSERT INTO shell_interaction (uid, session_id, sequence_number, interaction_type, created_at)
             VALUES ('interaction-1', ?1, 1, 'Bogus', '2026-01-01T00:00:00Z')",
            [session_id],
        );
        assert_constraint_violation(result);
    }

    #[test]
    fn bash_execution_is_unique_per_interaction() {
        let database = open_database();
        let connection = database.connection();
        let session_id = insert_session(connection, "session-1");
        let interaction_id = insert_interaction(connection, "interaction-1", session_id, 1)
            .expect("interaction should insert");
        insert_execution(connection, "execution-1", interaction_id)
            .expect("first execution should insert");
        assert_constraint_violation(insert_execution(connection, "execution-2", interaction_id));
    }

    #[test]
    fn chat_status_rejects_unknown_value() {
        let database = open_database();
        let connection = database.connection();
        let session_id = insert_session(connection, "session-1");
        let interaction_id = insert_interaction(connection, "interaction-1", session_id, 1)
            .expect("interaction should insert");
        let result = connection.execute(
            "INSERT INTO chat (uid, interaction_id, original_command, original_cursor_position, started_at, status)
             VALUES ('chat-1', ?1, '', 0, '2026-01-01T00:00:00Z', 'Bogus')",
            [interaction_id],
        );
        assert_constraint_violation(result);
    }
}
