use chrono::{DateTime, Utc};

pub mod bash_execution_repository;
pub mod session_repository;
pub mod shell_interaction_repository;

fn timestamp_text(value: DateTime<Utc>) -> String {
    value.to_rfc3339()
}
