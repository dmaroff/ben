use serde::{Deserialize, Serialize};
use strum::{EnumIter, IntoStaticStr};

/// The kind of entity an `Embedding` vector belongs to.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, EnumIter, IntoStaticStr)]
pub enum EmbeddingEntityType {
    BashExecution,
    Message,
}
