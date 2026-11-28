use serde::{Deserialize, Serialize};
use uuid::Uuid;

/// The retained output of a `BashExecution`. Kept separate from the execution so old output can be purged without losing the execution record.
#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct BashOutput {
    pub id: i64,
    pub uid: Uuid,
    /// The `BashExecution` that produced this output.
    pub execution_id: i64,
    pub output: String,
    /// `true` when `output` holds only part of what the command produced.
    pub is_truncated: bool,
    /// Size in bytes of the full output before any truncation.
    pub original_size: u64,
    /// Size in bytes of the output actually stored in `output`.
    pub retained_size: u64,
}
