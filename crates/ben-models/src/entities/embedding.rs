use chrono::{DateTime, Utc};
use serde::{Deserialize, Serialize};
use uuid::Uuid;

use crate::enums::EmbeddingEntityType;

/// A semantic vector for a `BashExecution` or `Message`.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct Embedding {
    pub id: i64,
    pub uid: Uuid,
    /// Identifier of the entity named by `entity_type`. Not enforced by the type system.
    pub entity_id: i64,
    pub entity_type: EmbeddingEntityType,
    /// Identifies the model that generated `vector`, so embeddings from different models are not compared.
    pub model_id: String,
    pub vector: Vec<f32>,
    pub created_at: DateTime<Utc>,
}
