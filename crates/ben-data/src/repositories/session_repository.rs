use chrono::{DateTime, Utc};
use rusqlite::{Connection, params};
use uuid::Uuid;

use super::timestamp_text;

pub fn create(
    connection: &Connection,
    uid: Uuid,
    started_at: DateTime<Utc>,
) -> rusqlite::Result<i64> {
    connection.execute(
        "INSERT INTO session (uid, started_at) VALUES (?1, ?2)",
        params![uid.to_string(), timestamp_text(started_at)],
    )?;
    Ok(connection.last_insert_rowid())
}

pub fn complete(
    connection: &Connection,
    id: i64,
    completed_at: DateTime<Utc>,
) -> rusqlite::Result<()> {
    let rows = connection.execute(
        "UPDATE session SET completed_at = ?1 WHERE id = ?2",
        params![timestamp_text(completed_at), id],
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

    #[test]
    fn create_returns_id_of_new_session() {
        let database = Database::open_in_memory().expect("database should open");
        let connection = database.connection();
        let started_at = Utc::now();

        let id = create(connection, Uuid::now_v7(), started_at).expect("session should insert");

        let stored: String = connection
            .query_row(
                "SELECT started_at FROM session WHERE id = ?1",
                [id],
                |row| row.get(0),
            )
            .expect("session should exist");
        assert_eq!(stored, timestamp_text(started_at));
    }

    #[test]
    fn complete_sets_completed_at() {
        let database = Database::open_in_memory().expect("database should open");
        let connection = database.connection();
        let id = create(connection, Uuid::now_v7(), Utc::now()).expect("session should insert");

        complete(connection, id, Utc::now()).expect("session should complete");

        let completed_at: Option<String> = connection
            .query_row(
                "SELECT completed_at FROM session WHERE id = ?1",
                [id],
                |row| row.get(0),
            )
            .expect("session should exist");
        assert!(completed_at.is_some());
    }

    #[test]
    fn complete_rejects_unknown_session() {
        let database = Database::open_in_memory().expect("database should open");

        let result = complete(database.connection(), 999, Utc::now());

        assert!(matches!(result, Err(rusqlite::Error::QueryReturnedNoRows)));
    }
}
