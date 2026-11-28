use serde::{Deserialize, Serialize};
use strum::{EnumIter, IntoStaticStr};

/// The kind of structured answer an `AiResponse` contains.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, EnumIter, IntoStaticStr)]
pub enum ResponseType {
    Clarification,
    RecommendedCommand,
    Information,
}
