use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

/// A Bash command that was run, whether typed by the user or recommended by Ben.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct BashExecution {
    pub id: i64,
    pub uid: Uuid,
    /// The `ShellInteraction` this execution belongs to.
    pub interaction_id: i64,
    /// The `Message` whose recommendation produced this command. `None` when the user typed it themselves.
    pub originating_message_id: Option<i64>,
    pub command: String,
    pub working_directory: String,
    pub started_at: DateTime<Utc>,
    /// `None` while the command is still running.
    pub completed_at: Option<DateTime<Utc>>,
    /// `None` while the command is still running.
    pub exit_code: Option<i32>,
}
