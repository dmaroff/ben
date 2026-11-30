//! Platform-specific pieces of the readline integration: the private session directory,
//! the integration script written into it, and the named pipe that carries commands to
//! bash.
//!
//! Each platform provides the same `SessionDir` type, selected at compile time. On Unix
//! the directory and pipe are real. On other platforms `SessionDir::create` returns an
//! "unsupported" error until the Windows design is done.
//!
//! This module holds no state of its own. `SessionDir` holds the path of its directory.

#[cfg(unix)]
mod unix;

#[cfg(not(unix))]
mod windows;

#[cfg(unix)]
pub use unix::SessionDir;

#[cfg(not(unix))]
pub use windows::SessionDir;
