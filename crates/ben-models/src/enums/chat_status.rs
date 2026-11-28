use serde::{Deserialize, Serialize};
use strum::{EnumIter, IntoStaticStr};

/// The lifecycle state of a `Chat`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, EnumIter, IntoStaticStr)]
pub enum ChatStatus {
    Active,
    Completed,
    Cancelled,
    Failed,
}
