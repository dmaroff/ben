use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

/// One request from the user and its processing within a `Chat`.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Message {
    pub id: i64,
    pub uid: Uuid,
    /// The `Chat` this message belongs to.
    pub chat_id: i64,
    /// Position of this message within its chat.
    pub sequence_number: i64,
    pub request: String,
    pub created_at: DateTime<Utc>,
    /// `None` until Ben has finished processing the request.
    pub completed_at: Option<DateTime<Utc>>,
}
