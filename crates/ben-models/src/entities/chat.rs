use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

use crate::enums::ChatStatus;

/// A conversation between the user and Ben, made of one or more `Message` exchanges.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Chat {
    pub id: i64,
    pub uid: Uuid,
    /// The `ShellInteraction` this chat belongs to.
    pub interaction_id: i64,
    /// The shell command line that was on screen when the chat was opened.
    pub original_command: String,
    /// Cursor position within `original_command`, so the command line can be restored exactly.
    pub original_cursor_position: usize,
    pub started_at: DateTime<Utc>,
    /// `None` while the chat is still active.
    pub completed_at: Option<DateTime<Utc>>,
    pub status: ChatStatus,
}
