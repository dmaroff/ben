//! Reading and replacing bash's readline command line from outside bash.
//!
//! Bash's line editor runs inside bash, so Ben can only see or change the command line
//! through the terminal. The integration script (`shell/readline-integration.bash`)
//! binds two keys for this: one makes bash send Ben a bash line message containing the
//! current line and cursor, and the other replaces them from a named pipe. Output from
//! bash is passed through `filter`, which strips the messages before anything is
//! displayed.
//!
//! This module holds no state of its own. Its submodules are:
//! - `filter`: the output filter that removes messages from the byte stream.
//! - `message`: `BashLineMessage`, the data carried by a bash line message. Tests only.
//! - `line_access`: reads and replaces the line through the key bindings, matching replies
//!   by request number. Tests only.
//! - `init_script`: tests for the startup order of the integration script. Tests only.
//! - `test_support`: helpers shared by the tests. Tests only.

pub(crate) mod filter;
#[cfg(test)]
mod init_script;
#[cfg(test)]
mod line_access;
#[cfg(test)]
mod message;
#[cfg(test)]
mod test_support;
