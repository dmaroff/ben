use chrono::{DateTime, Utc};
use rusqlite::{Connection, params};
use uuid::Uuid;

use super::timestamp_text;

pub fn record_start(
    connection: &Connection,
    interaction_id: i64,
    originating_message_id: Option<i64>,
    command: &str,
    working_directory: &str,
    started_at: DateTime<Utc>,
) -> rusqlite::Result<i64> {
    connection.execute(
        "INSERT INTO bash_execution
            (uid, interaction_id, originating_message_id, command, working_directory, started_at)
         VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
        params![
            Uuid::now_v7().to_string(),
            interaction_id,
            originating_message_id,
            command,
            working_directory,
            timestamp_text(started_at),
        ],
    )?;
    Ok(connection.last_insert_rowid())
}

pub fn complete(
    connection: &Connection,
    id: i64,
    completed_at: DateTime<Utc>,
    exit_code: i32,
) -> rusqlite::Result<()> {
    let rows = connection.execute(
        "UPDATE bash_execution SET completed_at = ?1, exit_code = ?2 WHERE id = ?3",
        params![timestamp_text(completed_at), exit_code, id],
    )?;
    if rows == 0 {
        return Err(rusqlite::Error::QueryReturnedNoRows);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::database::Database;
    use crate::repositories::{session_repository, shell_interaction_repository};
    use ben_models::enums::InteractionType;

    fn insert_interaction(connection: &Connection) -> i64 {
        let session_id = session_repository::create(connection, Uuid::now_v7(), Utc::now())
            .expect("session should insert");
        shell_interaction_repository::create(
            connection,
            session_id,
            InteractionType::BashExecution,
            Utc::now(),
        )
        .expect("interaction should insert")
    }

    #[test]
    fn complete_stores_exit_code_and_end_time() {
        let database = Database::open_in_memory().expect("database should open");
        let connection = database.connection();
        let interaction_id = insert_interaction(connection);
        let id = record_start(
            connection,
            interaction_id,
            None,
            "ls -la",
            "/tmp",
            Utc::now(),
        )
        .expect("execution should record");

        complete(connection, id, Utc::now(), 2).expect("execution should complete");

        let (completed_at, exit_code): (Option<String>, Option<i32>) = connection
            .query_row(
                "SELECT completed_at, exit_code FROM bash_execution WHERE id = ?1",
                [id],
                |row| Ok((row.get(0)?, row.get(1)?)),
            )
            .expect("execution should exist");
        assert!(completed_at.is_some());
        assert_eq!(exit_code, Some(2));
    }

    #[test]
    fn complete_rejects_unknown_execution() {
        let database = Database::open_in_memory().expect("database should open");

        let result = complete(database.connection(), 999, Utc::now(), 0);

        assert!(matches!(result, Err(rusqlite::Error::QueryReturnedNoRows)));
    }
}
