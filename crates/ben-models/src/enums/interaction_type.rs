use serde::{Deserialize, Serialize};
use strum::{EnumIter, IntoStaticStr};

/// The kind of work a `ShellInteraction` represents. An interaction is exactly one of these.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, EnumIter, IntoStaticStr)]
pub enum InteractionType {
    BashExecution,
    Chat,
}
