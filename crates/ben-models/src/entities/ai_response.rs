use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

use crate::enums::ResponseType;

/// The structured answer Ben returns for a `Message`.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AiResponse {
    pub id: i64,
    pub uid: Uuid,
    /// The `Message` this response answers.
    pub message_id: i64,
    pub response_type: ResponseType,
    pub text: String,
    /// Only set when `response_type` is `RecommendedCommand`.
    pub recommended_command: Option<String>,
    pub created_at: DateTime<Utc>,
}
