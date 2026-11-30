use std::io::{self, Read, Write};
use std::sync::{Arc, Mutex};
use std::thread;

use portable_pty::{Child, CommandBuilder, MasterPty, PtySize, native_pty_system};

mod platform;
mod readline;
#[cfg(unix)]
mod signals;
mod terminal;

use platform::SessionDir;
use readline::filter::MessageFilter;
use terminal::RawModeGuard;

pub type Result<T> = std::result::Result<T, Box<dyn std::error::Error + Send + Sync>>;

/// Bash's side of the readline integration. It is compiled into the binary and written
/// to the session directory when Ben starts.
const INTEGRATION_SCRIPT: &str = include_str!("../shell/readline-integration.bash");

pub struct ShellSession {
    master: Box<dyn MasterPty + Send>,
    child: Box<dyn Child + Send + Sync>,
}

impl ShellSession {
    pub fn spawn(size: PtySize, command: CommandBuilder) -> Result<Self> {
        let pair = native_pty_system().openpty(size)?;
        let child = pair.slave.spawn_command(command)?;
        Ok(Self {
            master: pair.master,
            child,
        })
    }

    pub fn reader(&self) -> Result<Box<dyn Read + Send>> {
        Ok(self.master.try_clone_reader()?)
    }

    pub fn writer(&self) -> Result<Box<dyn Write + Send>> {
        Ok(self.master.take_writer()?)
    }

    pub fn resize(&self, size: PtySize) -> Result<()> {
        Ok(self.master.resize(size)?)
    }

    pub fn kill(&mut self) -> Result<()> {
        Ok(self.child.kill()?)
    }
}

#[cfg(unix)]
fn handle_signals(session: &Arc<Mutex<ShellSession>>) {
    if let Err(error) = signals::start(Arc::clone(session)) {
        eprintln!("ben: window resizing is unavailable: {error}");
    }
}

#[cfg(not(unix))]
fn handle_signals(_session: &Arc<Mutex<ShellSession>>) {}

pub fn run() -> Result<()> {
    let (cols, rows) = crossterm::terminal::size()?;

    // Holds the integration script and the command pipe. Removed when this function returns,
    // which is after bash has been killed.
    let session_dir = SessionDir::create()?;
    let script = session_dir.write_file("readline-integration.bash", INTEGRATION_SCRIPT)?;
    let pipe = session_dir.create_pipe()?;

    let mut command = CommandBuilder::new("bash");
    command.arg("--init-file");
    command.arg(&script);
    command.env("BEN_COMMAND_FIFO", &pipe);

    let session = ShellSession::spawn(
        PtySize {
            rows,
            cols,
            pixel_width: 0,
            pixel_height: 0,
        },
        command,
    )?;
    let mut reader = session.reader()?;
    let mut writer = session.writer()?;
    let session = Arc::new(Mutex::new(session));

    // Held until the end of this function, so the terminal is restored on return.
    let _raw_mode = RawModeGuard::enable()?;

    handle_signals(&session);

    thread::spawn(move || {
        let mut keyboard = io::stdin();
        let mut buffer = [0u8; 1024];
        loop {
            match keyboard.read(&mut buffer) {
                Ok(0) | Err(_) => break,
                Ok(count) => {
                    if writer.write_all(&buffer[..count]).is_err() {
                        break;
                    }
                }
            }
        }
    });

    let mut screen = io::stdout();
    let mut filter = MessageFilter::default();
    let mut buffer = [0u8; 4096];
    loop {
        match reader.read(&mut buffer) {
            Ok(0) | Err(_) => break,
            Ok(count) => {
                // Payloads are not used yet; the read and replace steps will consume them.
                let filtered = filter.push(&buffer[..count]);
                screen.write_all(&filtered.display)?;
                screen.flush()?;
            }
        }
    }
    screen.write_all(&filter.finish())?;
    screen.flush()?;

    if let Ok(mut session) = session.lock() {
        let _ = session.kill();
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::sync::mpsc;
    use std::thread;
    use std::time::{Duration, Instant};

    fn size(rows: u16, cols: u16) -> PtySize {
        PtySize {
            rows,
            cols,
            pixel_width: 0,
            pixel_height: 0,
        }
    }

    fn start_reader(mut reader: Box<dyn Read + Send>) -> mpsc::Receiver<Vec<u8>> {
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

    fn wait_for(receiver: &mpsc::Receiver<Vec<u8>>, expected: &str) -> bool {
        let mut output = Vec::new();
        let deadline = Instant::now() + Duration::from_secs(10);
        while !String::from_utf8_lossy(&output).contains(expected) {
            let remaining = deadline.saturating_duration_since(Instant::now());
            match receiver.recv_timeout(remaining) {
                Ok(chunk) => output.extend(chunk),
                Err(_) => return false,
            }
        }
        true
    }

    #[test]
    fn bash_output_reaches_the_reader() {
        let mut session = ShellSession::spawn(size(24, 80), CommandBuilder::new("bash"))
            .expect("bash should start");
        let mut writer = session.writer().expect("writer should be available");
        let receiver = start_reader(session.reader().expect("reader should be available"));

        // The typed text is echoed back, so the expected output is built by bash itself.
        writer
            .write_all(b"echo ready-$((40+2))\n")
            .expect("input should be written");

        let found = wait_for(&receiver, "ready-42");
        let _ = session.kill();
        assert!(found, "expected bash output was not received");
    }

    #[test]
    fn resize_is_reported_by_bash() {
        let mut session = ShellSession::spawn(size(24, 80), CommandBuilder::new("bash"))
            .expect("bash should start");
        let mut writer = session.writer().expect("writer should be available");
        let receiver = start_reader(session.reader().expect("reader should be available"));

        session
            .resize(size(30, 100))
            .expect("resize should succeed");
        writer
            .write_all(b"stty size\n")
            .expect("input should be written");

        let found = wait_for(&receiver, "30 100");
        let _ = session.kill();
        assert!(found, "bash did not report the resized terminal");
    }
}
