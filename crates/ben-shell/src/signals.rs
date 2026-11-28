use std::io;
use std::sync::{Arc, Mutex};
use std::thread;

use portable_pty::PtySize;
use signal_hook::consts::{SIGHUP, SIGTERM, SIGWINCH};
use signal_hook::iterator::Signals;

use crate::ShellSession;

pub fn start(session: Arc<Mutex<ShellSession>>) -> io::Result<()> {
    let mut signals = Signals::new([SIGWINCH, SIGTERM, SIGHUP])?;
    thread::spawn(move || {
        for signal in signals.forever() {
            match signal {
                SIGWINCH => resize_to_terminal(&session),
                _ => {
                    if let Ok(mut session) = session.lock() {
                        let _ = session.kill();
                    }
                    break;
                }
            }
        }
    });
    Ok(())
}

fn resize_to_terminal(session: &Mutex<ShellSession>) {
    if let (Ok((cols, rows)), Ok(session)) = (crossterm::terminal::size(), session.lock()) {
        let _ = session.resize(PtySize {
            rows,
            cols,
            pixel_width: 0,
            pixel_height: 0,
        });
    }
}
