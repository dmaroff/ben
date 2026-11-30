//! Reads and replaces bash's command line through the key bindings in
//! `shell/readline-integration.bash`. Test-only until the readline API is wired into `run`.
//!
//! To read or replace the line, Ben first writes a command to the command pipe, then
//! presses the key. Each command carries a request number, and bash puts that number in its
//! reply, so a reply to an earlier request is recognised and discarded.

use std::fs::{File, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{Receiver, RecvTimeoutError};
use std::time::{Duration, Instant};

use super::message::BashLineMessage;
use crate::Result;

/// The key that makes bash send the current line: `Ctrl+X Ctrl+A`.
pub const READ_TRIGGER: &[u8] = b"\x18\x01";
/// The key that makes bash replace the current line: `Ctrl+X Ctrl+B`.
pub const REPLACE_TRIGGER: &[u8] = b"\x18\x02";

pub struct LineAccess {
    /// Bash's output with the messages removed, as payloads.
    payloads: Receiver<Vec<u8>>,
    /// The named pipe that carries commands to bash.
    commands: PathBuf,
    last_request: u64,
}

impl LineAccess {
    pub fn new(payloads: Receiver<Vec<u8>>, commands: PathBuf) -> Self {
        Self {
            payloads,
            commands,
            last_request: 0,
        }
    }

    /// Asks bash for the current line. `keys` receives the read key. Returns `None` on
    /// timeout or if bash's output has ended.
    pub fn read_line(
        &mut self,
        keys: &mut dyn Write,
        timeout: Duration,
    ) -> Result<Option<BashLineMessage>> {
        let request = self.next_request();
        self.send_command(&format!("read {request}"))?;
        self.press(READ_TRIGGER, request, keys, timeout)
    }

    /// Replaces the current line with `line`. Returns bash's line after the replacement.
    pub fn replace_line(
        &mut self,
        line: &str,
        keys: &mut dyn Write,
        timeout: Duration,
    ) -> Result<Option<BashLineMessage>> {
        let request = self.next_request();
        self.send_command(&format!("replace {request} {}", encode_hex(line)))?;
        self.press(REPLACE_TRIGGER, request, keys, timeout)
    }

    fn next_request(&mut self) -> u64 {
        self.last_request += 1;
        self.last_request
    }

    fn send_command(&self, command: &str) -> Result<()> {
        let mut pipe = open_command_pipe(&self.commands)?;
        writeln!(pipe, "{command}")?;
        Ok(())
    }

    /// Presses `trigger` and waits for the reply to `request`. Replies to other requests
    /// and malformed replies are discarded.
    fn press(
        &mut self,
        trigger: &[u8],
        request: u64,
        keys: &mut dyn Write,
        timeout: Duration,
    ) -> Result<Option<BashLineMessage>> {
        keys.write_all(trigger)?;
        let deadline = Instant::now() + timeout;
        loop {
            let remaining = deadline.saturating_duration_since(Instant::now());
            match self.payloads.recv_timeout(remaining) {
                Ok(payload) => match BashLineMessage::parse(&payload) {
                    Some(message) if message.request == request => return Ok(Some(message)),
                    _ => {}
                },
                Err(RecvTimeoutError::Timeout | RecvTimeoutError::Disconnected) => {
                    return Ok(None);
                }
            }
        }
    }
}

/// Opens the command pipe for writing without blocking. If bash is not reading the pipe,
/// this fails with an error instead of waiting forever.
#[cfg(unix)]
fn open_command_pipe(path: &Path) -> std::io::Result<File> {
    use std::os::unix::fs::OpenOptionsExt;
    OpenOptions::new()
        .append(true)
        .custom_flags(libc::O_NONBLOCK)
        .open(path)
}

#[cfg(not(unix))]
fn open_command_pipe(path: &Path) -> std::io::Result<File> {
    OpenOptions::new().append(true).open(path)
}

fn encode_hex(text: &str) -> String {
    text.bytes().map(|byte| format!("{byte:02x}")).collect()
}

#[cfg(test)]
mod tests {
    use std::fs;
    use std::io::Write;
    use std::sync::mpsc;

    use super::*;
    use crate::readline::test_support::{
        cleanup, create_fifo, home_dir, payloads_from, spawn_integrated_bash, start_reader,
        wait_for_text,
    };

    const TIMEOUT: Duration = Duration::from_millis(50);

    /// A plain file stands in for the command pipe, so tests can read back what was written.
    fn command_file(name: &str) -> PathBuf {
        let path =
            std::env::temp_dir().join(format!("ben-test-commands-{}-{name}", std::process::id()));
        let _ = fs::remove_file(&path);
        fs::File::create(&path).expect("command file should be created");
        path
    }

    #[test]
    fn read_line_sends_the_command_and_the_key() {
        let (sender, receiver) = mpsc::channel();
        sender
            .send(b"request=1;line=6c73;point=2".to_vec())
            .unwrap();
        let path = command_file("read");
        let mut line_access = LineAccess::new(receiver, path.clone());
        let mut keys = Vec::new();

        let reply = line_access.read_line(&mut keys, TIMEOUT).unwrap();

        assert_eq!(keys, READ_TRIGGER);
        assert_eq!(fs::read_to_string(&path).unwrap(), "read 1\n");
        assert_eq!(
            reply,
            Some(BashLineMessage {
                request: 1,
                line: "ls".to_string(),
                cursor: 2,
            })
        );
        let _ = fs::remove_file(&path);
    }

    #[test]
    fn replace_line_sends_the_hex_line_and_the_key() {
        let (sender, receiver) = mpsc::channel();
        sender
            .send(b"request=1;line=6162;point=2".to_vec())
            .unwrap();
        let path = command_file("replace");
        let mut line_access = LineAccess::new(receiver, path.clone());
        let mut keys = Vec::new();

        let reply = line_access.replace_line("ab", &mut keys, TIMEOUT).unwrap();

        assert_eq!(keys, REPLACE_TRIGGER);
        assert_eq!(fs::read_to_string(&path).unwrap(), "replace 1 6162\n");
        assert_eq!(
            reply,
            Some(BashLineMessage {
                request: 1,
                line: "ab".to_string(),
                cursor: 2,
            })
        );
        let _ = fs::remove_file(&path);
    }

    #[test]
    fn ignores_replies_to_other_requests() {
        let (sender, receiver) = mpsc::channel();
        sender.send(b"request=7;line=61;point=1".to_vec()).unwrap();
        sender.send(b"request=1;line=62;point=1".to_vec()).unwrap();
        let path = command_file("other");
        let mut line_access = LineAccess::new(receiver, path.clone());

        let reply = line_access.read_line(&mut Vec::new(), TIMEOUT).unwrap();

        assert_eq!(
            reply,
            Some(BashLineMessage {
                request: 1,
                line: "b".to_string(),
                cursor: 1,
            })
        );
        let _ = fs::remove_file(&path);
    }

    #[test]
    fn times_out_without_a_reply() {
        let (_sender, receiver) = mpsc::channel();
        let path = command_file("timeout");
        let mut line_access = LineAccess::new(receiver, path.clone());

        let reply = line_access.read_line(&mut Vec::new(), TIMEOUT).unwrap();

        assert_eq!(reply, None);
        let _ = fs::remove_file(&path);
    }

    #[test]
    fn reads_the_line_from_bash() {
        let fifo = create_fifo("line-access-read");
        let home = home_dir("line-access-read", None);
        let mut session = spawn_integrated_bash(&fifo, &home);
        let mut writer = session.writer().expect("writer should be available");
        let output = start_reader(session.reader().expect("reader should be available"));
        let mut echoed = Vec::new();

        // The prompt appears only after bash has run the integration script, which opens the
        // command pipe. Typing before then would leave nothing reading the pipe.
        let ready = wait_for_text(&output, &mut echoed, 0, "$ ");
        assert!(ready, "bash should show its prompt");
        writer.write_all(b"ls -l").expect("input should be written");
        let typed = wait_for_text(&output, &mut echoed, 0, "ls -l");
        assert!(typed, "typed text should be echoed");

        let mut line_access = LineAccess::new(payloads_from(output), fifo.clone());
        let reply = line_access.read_line(&mut *writer, Duration::from_secs(5));

        cleanup(&mut session, &fifo, &home);
        assert_eq!(
            reply.expect("read should not fail"),
            Some(BashLineMessage {
                request: 1,
                line: "ls -l".to_string(),
                cursor: 5,
            })
        );
    }

    #[test]
    fn replaces_the_line_in_bash() {
        let fifo = create_fifo("line-access-replace");
        let home = home_dir("line-access-replace", None);
        let mut session = spawn_integrated_bash(&fifo, &home);
        let mut writer = session.writer().expect("writer should be available");
        let output = start_reader(session.reader().expect("reader should be available"));
        let mut echoed = Vec::new();

        // The prompt appears only after bash has run the integration script, which opens the
        // command pipe. Typing before then would leave nothing reading the pipe.
        let ready = wait_for_text(&output, &mut echoed, 0, "$ ");
        assert!(ready, "bash should show its prompt");
        writer.write_all(b"ls -l").expect("input should be written");
        let typed = wait_for_text(&output, &mut echoed, 0, "ls -l");
        assert!(typed, "typed text should be echoed");

        let mut line_access = LineAccess::new(payloads_from(output), fifo.clone());
        let reply = line_access.replace_line("cat notes.txt", &mut *writer, Duration::from_secs(5));

        cleanup(&mut session, &fifo, &home);
        assert_eq!(
            reply.expect("replace should not fail"),
            Some(BashLineMessage {
                request: 1,
                line: "cat notes.txt".to_string(),
                cursor: 13,
            })
        );
    }
}
