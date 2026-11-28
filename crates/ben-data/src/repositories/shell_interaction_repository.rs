use chrono::{DateTime, Utc};
use rusqlite::{Connection, params};
use uuid::Uuid;

use ben_models::enums::InteractionType;

use super::timestamp_text;

pub fn create(
    connection: &Connection,
    session_id: i64,
    interaction_type: InteractionType,
    created_at: DateTime<Utc>,
) -> rusqlite::Result<i64> {
    connection.execute(
        "INSERT INTO shell_interaction (uid, session_id, sequence_number, interaction_type, created_at)
         VALUES (
             ?1,
             ?2,
             (SELECT COALESCE(MAX(sequence_number), 0) + 1 FROM shell_interaction WHERE session_id = ?2),
             ?3,
             ?4
         )",
        params![
            Uuid::now_v7().to_string(),
            session_id,
            <&str>::from(interaction_type),
            timestamp_text(created_at),
        ],
    )?;
    Ok(connection.last_insert_rowid())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::database::Database;
    use crate::repositories::session_repository;

    #[test]
    fn create_numbers_interactions_within_a_session() {
        let database = Database::open_in_memory().expect("database should open");
        let connection = database.connection();
        let session_id = session_repository::create(connection, Uuid::now_v7(), Utc::now())
            .expect("session should insert");

        let first = create(
            connection,
            session_id,
            InteractionType::BashExecution,
            Utc::now(),
        )
        .expect("first interaction should insert");
        let second = create(connection, session_id, InteractionType::Chat, Utc::now())
            .expect("second interaction should insert");

        let first_number: i64 = sequence_number(connection, first);
        let second_number: i64 = sequence_number(connection, second);
        assert_eq!((first_number, second_number), (1, 2));
    }

    #[test]
    fn create_stores_interaction_type_as_text() {
        let database = Database::open_in_memory().expect("database should open");
        let connection = database.connection();
        let session_id = session_repository::create(connection, Uuid::now_v7(), Utc::now())
            .expect("session should insert");

        let id = create(connection, session_id, InteractionType::Chat, Utc::now())
            .expect("interaction should insert");

        let stored: String = connection
            .query_row(
                "SELECT interaction_type FROM shell_interaction WHERE id = ?1",
                [id],
                |row| row.get(0),
            )
            .expect("interaction should exist");
        assert_eq!(stored, "Chat");
    }

    fn sequence_number(connection: &Connection, id: i64) -> i64 {
        connection
            .query_row(
                "SELECT sequence_number FROM shell_interaction WHERE id = ?1",
                [id],
                |row| row.get(0),
            )
            .expect("interaction should exist")
    }
}
