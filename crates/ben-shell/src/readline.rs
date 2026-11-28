use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::mpsc::{self, Receiver};
use std::thread;
use std::time::{Duration, Instant};

use portable_pty::{CommandBuilder, PtySize};

use crate::ShellSession;

const INTEGRATION_SCRIPT: &str = concat!(
    env!("CARGO_MANIFEST_DIR"),
    "/shell/readline-integration.bash"
);
const READ_TRIGGER: &[u8] = b"\x18\x01";
const REPLACE_TRIGGER: &[u8] = b"\x18\x02";
const REPORT_PREFIX: &str = "\x1b]7777;line=";

fn size() -> PtySize {
    PtySize {
        rows: 24,
        cols: 80,
        pixel_width: 0,
        pixel_height: 0,
    }
}

fn spawn_integrated_bash(fifo: &Path) -> ShellSession {
    let mut command = CommandBuilder::new("bash");
    command.arg("--init-file");
    command.arg(INTEGRATION_SCRIPT);
    command.env("BEN_REPLACE_FIFO", fifo);
    ShellSession::spawn_command(size(), command).expect("bash should start")
}

fn create_fifo(name: &str) -> PathBuf {
    let path = std::env::temp_dir().join(format!("ben-spike-{}-{name}", std::process::id()));
    let status = Command::new("mkfifo")
        .arg(&path)
        .status()
        .expect("mkfifo should run");
    assert!(status.success(), "mkfifo should succeed");
    path
}

fn start_reader(mut reader: Box<dyn Read + Send>) -> Receiver<Vec<u8>> {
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

fn wait_until<T>(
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

fn parse_report(bytes: &[u8]) -> Option<(String, usize)> {
    let text = String::from_utf8_lossy(bytes);
    let start = text.find(REPORT_PREFIX)? + REPORT_PREFIX.len();
    let (hex, rest) = text[start..].split_once(";point=")?;
    let (point, _) = rest.split_once('\x07')?;
    Some((decode_hex(hex), point.parse().ok()?))
}

fn decode_hex(hex: &str) -> String {
    let bytes: Vec<u8> = (0..hex.len())
        .step_by(2)
        .map(|index| u8::from_str_radix(&hex[index..index + 2], 16).expect("hex should be valid"))
        .collect();
    String::from_utf8(bytes).expect("line should be UTF-8")
}

fn encode_hex(text: &str) -> String {
    text.bytes().map(|byte| format!("{byte:02x}")).collect()
}

fn send_line(fifo: PathBuf, line: &str) {
    let hex = encode_hex(line);
    thread::spawn(move || {
        let mut pipe = File::create(&fifo).expect("pipe should open");
        writeln!(pipe, "{hex}").expect("line should be written");
    });
}

#[test]
fn reads_the_current_line_and_cursor() {
    let fifo = create_fifo("read");
    let mut session = spawn_integrated_bash(&fifo);
    let mut writer = session.writer().expect("writer should be available");
    let receiver = start_reader(session.reader().expect("reader should be available"));
    let mut output = Vec::new();

    writer.write_all(b"ls -l").expect("input should be written");
    let echoed = wait_until(&receiver, &mut output, 0, |bytes| {
        String::from_utf8_lossy(bytes)
            .contains("ls -l")
            .then_some(())
    });
    assert!(echoed.is_some(), "typed text should be echoed");

    writer
        .write_all(READ_TRIGGER)
        .expect("trigger should be written");
    let report = wait_until(&receiver, &mut output, 0, parse_report);

    let _ = session.kill();
    let _ = fs::remove_file(&fifo);
    assert_eq!(report, Some(("ls -l".to_string(), 5)));
}

#[test]
fn replaces_the_current_line() {
    let fifo = create_fifo("replace");
    let mut session = spawn_integrated_bash(&fifo);
    let mut writer = session.writer().expect("writer should be available");
    let receiver = start_reader(session.reader().expect("reader should be available"));
    let mut output = Vec::new();

    writer.write_all(b"ls -l").expect("input should be written");
    let echoed = wait_until(&receiver, &mut output, 0, |bytes| {
        String::from_utf8_lossy(bytes)
            .contains("ls -l")
            .then_some(())
    });
    assert!(echoed.is_some(), "typed text should be echoed");

    writer
        .write_all(REPLACE_TRIGGER)
        .expect("trigger should be written");
    send_line(fifo.clone(), "cat notes.txt");

    let start = output.len();
    writer
        .write_all(READ_TRIGGER)
        .expect("trigger should be written");
    let report = wait_until(&receiver, &mut output, start, parse_report);

    let _ = session.kill();
    let _ = fs::remove_file(&fifo);
    assert_eq!(report, Some(("cat notes.txt".to_string(), 13)));
}
