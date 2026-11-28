use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

/// One run of the Ben application. Each instance owns its own isolated session.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Session {
    pub id: i64,
    pub uid: Uuid,
    pub started_at: DateTime<Utc>,
    /// `None` while the application is still running.
    pub completed_at: Option<DateTime<Utc>>,
}
