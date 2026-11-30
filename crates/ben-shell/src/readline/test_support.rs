//! Helpers shared by the readline tests: spawning bash with the integration script,
//! temporary home directories and named pipes, and reading output with a timeout.
//! Test-only. The helpers hold no state of their own.

use std::fs;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::mpsc::{self, Receiver};
use std::thread;
use std::time::{Duration, Instant};

use portable_pty::{CommandBuilder, PtySize};

use super::filter::MessageFilter;
use crate::ShellSession;

pub const INTEGRATION_SCRIPT: &str = concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/shell/readline-integration.bash"
);

pub fn size() -> PtySize {
    PtySize {
        rows: 24,
        cols: 80,
        pixel_width: 0,
        pixel_height: 0,
    }
}

/// Creates an empty temporary home directory, with a `.bashrc` if `bashrc` is given.
pub fn home_dir(name: &str, bashrc: Option<&str>) -> PathBuf {
    let home = std::env::temp_dir().join(format!("ben-test-home-{}-{name}", std::process::id()));
    let _ = fs::remove_dir_all(&home);
    fs::create_dir_all(&home).expect("home directory should be created");
    if let Some(contents) = bashrc {
        fs::write(home.join(".bashrc"), contents).expect(".bashrc should be written");
    }
    home
}

pub fn create_fifo(name: &str) -> PathBuf {
    let path = std::env::temp_dir().join(format!("ben-test-fifo-{}-{name}", std::process::id()));
    let _ = fs::remove_file(&path);
    let status = Command::new("mkfifo")
        .arg(&path)
        .status()
        .expect("mkfifo should run");
    assert!(status.success(), "mkfifo should succeed");
    path
}

pub fn spawn_integrated_bash(fifo: &Path, home: &Path) -> ShellSession {
    let mut command = CommandBuilder::new("bash");
    command.arg("--init-file");
    command.arg(INTEGRATION_SCRIPT);
    command.env("HOME", home);
    command.env("BEN_COMMAND_FIFO", fifo);
    ShellSession::spawn(size(), command).expect("bash should start")
}

pub fn start_reader(mut reader: Box<dyn Read + Send>) -> Receiver<Vec<u8>> {
    let (sender, receiver) = mpsc::channel();
    thread::spawn(move || {
        let mut buffer = [0u8; 1024];
        while let Ok(count) = reader.read(&mut buffer) {
            if count == 0 || sender.send(buffer[..count].to_vec()).is_err() {
                break;
            }
        }
    });
    receiver
}

/// Passes bash's output through the message filter and forwards only the payloads.
pub fn payloads_from(output: Receiver<Vec<u8>>) -> Receiver<Vec<u8>> {
    let (sender, payloads) = mpsc::channel();
    thread::spawn(move || {
        let mut filter = MessageFilter::default();
        for chunk in output {
            for payload in filter.push(&chunk).payloads {
                if sender.send(payload).is_err() {
                    return;
                }
            }
        }
    });
    payloads
}

/// Collects output from `start` onwards until `found` returns a value, or 10 seconds pass.
pub fn wait_until<T>(
    receiver: &Receiver<Vec<u8>>,
    output: &mut Vec<u8>,
    start: usize,
    mut found: impl FnMut(&[u8]) -> Option<T>,
) -> Option<T> {
    let deadline = Instant::now() + Duration::from_secs(10);
    loop {
        if let Some(value) = found(&output[start..]) {
            return Some(value);
        }
        let remaining = deadline.saturating_duration_since(Instant::now());
        match receiver.recv_timeout(remaining) {
            Ok(chunk) => output.extend(chunk),
            Err(_) => return None,
        }
    }
}

pub fn wait_for_text(
    receiver: &Receiver<Vec<u8>>,
    output: &mut Vec<u8>,
    start: usize,
    text: &str,
) -> bool {
    wait_until(receiver, output, start, |bytes| {
        String::from_utf8_lossy(bytes).contains(text).then_some(())
    })
    .is_some()
}

pub fn cleanup(session: &mut ShellSession, fifo: &Path, home: &Path) {
    let _ = session.kill();
    let _ = fs::remove_file(fifo);
    let _ = fs::remove_dir_all(home);
}
