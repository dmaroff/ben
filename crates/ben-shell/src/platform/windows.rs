//! Windows placeholder for `SessionDir`. Named pipes and access control on Windows are
//! not implemented yet, so every operation returns an "unsupported" error.

use std::io;
use std::path::PathBuf;

pub struct SessionDir;

impl SessionDir {
    pub fn create() -> io::Result<Self> {
        Err(unsupported())
    }

    pub fn write_file(&self, _name: &str, _contents: &str) -> io::Result<PathBuf> {
        Err(unsupported())
    }

    pub fn create_pipe(&self) -> io::Result<PathBuf> {
        Err(unsupported())
    }
}

fn unsupported() -> io::Error {
    io::Error::new(
        io::ErrorKind::Unsupported,
        "the readline integration is not yet available on this platform",
    )
}
