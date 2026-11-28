use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

use crate::enums::InteractionType;

/// A single entry in a session's timeline. Holds either a `BashExecution` or a `Chat`, as indicated by `interaction_type`.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ShellInteraction {
    pub id: i64,
    pub uid: Uuid,
    /// The `Session` this interaction belongs to.
    pub session_id: i64,
    /// Position of this interaction within its session, used to order the timeline.
    pub sequence_number: i64,
    pub interaction_type: InteractionType,
    pub created_at: DateTime<Utc>,
}
