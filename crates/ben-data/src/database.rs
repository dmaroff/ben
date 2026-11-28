use rusqlite::Connection;

use crate::schema;

/// An in-memory SQLite database owned by a single Ben process.
pub struct Database {
    connection: Connection,
}

impl Database {
    /// Opens a new empty database. Foreign key enforcement is enabled because SQLite leaves it off by default.
    pub fn open_in_memory() -> rusqlite::Result<Self> {
        let connection = Connection::open_in_memory()?;
        connection.pragma_update(None, "foreign_keys", true)?;
        schema::initialize(&connection)?;
        Ok(Self { connection })
    }

    pub fn connection(&self) -> &Connection {
        &self.connection
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn open_in_memory_enables_foreign_keys() {
        let database = Database::open_in_memory().expect("in-memory database should open");

        let enabled: bool = database
            .connection()
            .pragma_query_value(None, "foreign_keys", |row| row.get(0))
            .expect("foreign_keys pragma should be readable");

        assert!(enabled);
    }
}
