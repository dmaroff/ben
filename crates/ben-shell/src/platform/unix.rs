//! Unix implementation of `SessionDir`.
//!
//! `SessionDir` holds the path of a directory that only the current user can read,
//! created with mode `0700` under the system temporary directory. `create_pipe` adds a
//! named pipe to it with mode `0600`. Dropping the value removes the directory and
//! everything in it.

use std::ffi::CString;
use std::fs;
use std::io;
use std::os::unix::ffi::OsStrExt;
use std::os::unix::fs::DirBuilderExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::{SystemTime, UNIX_EPOCH};

static NEXT_ID: AtomicU64 = AtomicU64::new(0);

pub struct SessionDir {
    path: PathBuf,
}

impl SessionDir {
    /// Creates a new directory with a name unique to this process and call.
    pub fn create() -> io::Result<Self> {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_or(0, |elapsed| elapsed.as_nanos());

        let id = NEXT_ID.fetch_add(1, Ordering::Relaxed);

        let path = std::env::temp_dir().join(format!("ben-{}-{nanos}-{id}", std::process::id()));

        fs::DirBuilder::new().mode(0o700).create(&path)?;

        Ok(Self { path })
    }

    /// Writes `contents` to a file with the given name inside the directory and returns its
    /// path.
    pub fn write_file(&self, name: &str, contents: &str) -> io::Result<PathBuf> {
        let file = self.path.join(name);
        fs::write(&file, contents)?;
        Ok(file)
    }

    /// Creates the named pipe inside the directory and returns its path.
    pub fn create_pipe(&self) -> io::Result<PathBuf> {
        let pipe = self.path.join("commands.fifo");
        make_fifo(&pipe, 0o600)?;
        Ok(pipe)
    }
}

impl Drop for SessionDir {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.path);
    }
}

fn make_fifo(path: &Path, mode: libc::mode_t) -> io::Result<()> {
    let c_path = CString::new(path.as_os_str().as_bytes())
        .map_err(|error| io::Error::new(io::ErrorKind::InvalidInput, error))?;
    // SAFETY: `c_path` is a valid, NUL-terminated string that lives for the whole call.
    let result = unsafe { libc::mkfifo(c_path.as_ptr(), mode) };
    if result == 0 {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::os::unix::fs::{FileTypeExt, PermissionsExt};

    #[test]
    fn directory_is_private_to_the_owner() {
        let dir = SessionDir::create().expect("directory should be created");
        let mode = fs::metadata(&dir.path).unwrap().permissions().mode();
        assert_eq!(mode & 0o777, 0o700);
    }

    #[test]
    fn pipe_is_a_fifo_readable_only_by_the_owner() {
        let dir = SessionDir::create().expect("directory should be created");
        let pipe = dir.create_pipe().expect("pipe should be created");
        let metadata = fs::metadata(&pipe).unwrap();
        assert!(metadata.file_type().is_fifo());
        assert_eq!(metadata.permissions().mode() & 0o777, 0o600);
    }

    #[test]
    fn sessions_get_different_directories() {
        let first = SessionDir::create().expect("first directory should be created");
        let second = SessionDir::create().expect("second directory should be created");
        assert_ne!(first.path, second.path);
    }

    #[test]
    fn dropping_removes_the_directory_and_pipe() {
        let dir = SessionDir::create().expect("directory should be created");
        let pipe = dir.create_pipe().expect("pipe should be created");
        let path = dir.path.clone();
        drop(dir);
        assert!(!pipe.exists());
        assert!(!path.exists());
    }

    #[test]
    fn creating_the_same_pipe_twice_fails() {
        let dir = SessionDir::create().expect("directory should be created");
        dir.create_pipe().expect("first pipe should be created");
        let error = dir.create_pipe().expect_err("second pipe should fail");
        assert_eq!(error.kind(), io::ErrorKind::AlreadyExists);
    }
}
