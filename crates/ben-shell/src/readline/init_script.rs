//! Tests for the integration script's startup order. The user's `~/.bashrc` is read first,
//! then Ben's bindings are installed, so they take precedence over conflicting bindings in
//! `~/.bashrc`. Test-only.

use std::io::Write;
use std::path::PathBuf;
use std::time::Duration;

use super::line_access::LineAccess;
use super::message::BashLineMessage;
use super::test_support::*;

/// Types `ls -l`, presses the read key through `LineAccess`, and returns bash's reply.
/// Removes the home directory when it's done.
fn read_key_reply(home: PathBuf, name: &str) -> Option<BashLineMessage> {
    let fifo = create_fifo(name);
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
    reply.expect("read should not fail")
}

/// The reply for `ls -l` with the cursor at byte 5, as the first request receives it.
fn ls_l_reply() -> Option<BashLineMessage> {
    Some(BashLineMessage {
        request: 1,
        line: "ls -l".to_string(),
        cursor: 5,
    })
}

#[test]
fn bashrc_aliases_are_available() {
    let home = home_dir("alias", Some("alias greet='echo hello-from-bashrc'\n"));
    let fifo = create_fifo("alias");
    let mut session = spawn_integrated_bash(&fifo, &home);
    let mut writer = session.writer().expect("writer should be available");
    let receiver = start_reader(session.reader().expect("reader should be available"));
    let mut output = Vec::new();

    writer
        .write_all(b"greet\n")
        .expect("input should be written");
    let ran = wait_for_text(&receiver, &mut output, 0, "hello-from-bashrc");

    cleanup(&mut session, &fifo, &home);
    assert!(ran, "alias from ~/.bashrc should run");
}

#[test]
fn bindings_work_after_bashrc_is_loaded() {
    let home = home_dir("loaded", Some("alias greet='echo hi'\n"));
    assert_eq!(read_key_reply(home, "loaded"), ls_l_reply());
}

#[test]
fn bindings_work_without_a_bashrc() {
    let home = home_dir("missing", None);
    assert_eq!(read_key_reply(home, "missing"), ls_l_reply());
}

#[test]
fn ben_bindings_take_precedence_over_bashrc_bindings() {
    let home = home_dir(
        "precedence",
        Some("bind -x '\"\\C-x\\C-a\": echo user-binding'\n"),
    );
    assert_eq!(read_key_reply(home, "precedence"), ls_l_reply());
}
