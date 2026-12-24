# Ben Architecture

Status labels:

- **Decided** means agreed, and implemented or ready to implement.
- **Proposed** means the direction is recommended but not yet approved, or needs prototyping.
- **Under review** means an earlier decision that conflicts with the requirements. The conflict and a recommendation are given. The decision stays in force until the developer resolves it.
- **Open** means no decision yet. Open decisions are tracked in [ROADMAP.md](ROADMAP.md#open-decisions) as `D-n`.

**Implementation.** Ben is written in C++23 and built with CMake (D-22). Where a design is already implemented, this document says so and names the code; every other Decided item is ready to implement, and the tests it lists are the tests it needs. Where C++ cannot enforce a rule at compile time, this document says how Ben enforces it instead. Third-party libraries are listed in [C++ libraries](#c-libraries). Current progress is in [ROADMAP.md](ROADMAP.md#current-state).

Requirement identifiers, such as `SEC-3`, refer to [REQUIREMENTS.md](REQUIREMENTS.md). The product vision is in [README.md](README.md).

## Purpose

**Ben is an intelligent Bash shell, not a conversational AI application wrapped around Bash (D-32).** It runs the user's Bash inside a pseudo-terminal (PTY) and brings AI assistance into the normal command line. Bash stays the primary interface at all times:
- type a Bash command and press Enter to run it;
- type a plain-language request and press Ctrl+], the AI shortcut by default; the answer appears in the AI shelf, rows below Bash in the same terminal (see [AI shelf](#ai-shelf));
- move the focus to the shelf, choose a command, and have it placed on the Bash line; review or edit it, and press Enter in Bash to run it.

The AI helps build commands. It never operates the shell. Bash has the keyboard by default; the shelf takes it only when the user moves the focus there, never takes typed text, and never runs anything. Bash never writes into the shelf. Where the shelf cannot work, the earlier [inline assistance](#inline-assistance-d-23) on the command line is kept unchanged (inline mode). Dialogs and alternate-screen views are used only for configuration: Ben Setup, the model dialog, keys and settings. Revised 2026-12-15 (D-32 revised by D-58).

**Scope (D-32, D-44).** Current work is inline command generation, the machine fingerprint, and the configuration Ben already has. The Session History milestone (D-44 to D-52), decided 2026-12-14 and planned, adds AI History and recall, Execution History, request classification and troubleshooting with history the user sends (see [Session History](#session-history)). The AI shelf milestone (D-58 to D-63), decided 2026-12-15, moves answers and troubleshooting into the shelf, adds a bounded troubleshooting conversation, and replaces Session History P7 and P8 (see [AI shelf](#ai-shelf)). Withdrawn on 2026-12-14 and kept below only as history:
- the Chat Component, the opt-in Chat preview, conversation history and general-purpose AI discussion (D-44); their code is removed in Session History P2;
- the Context Editor and the two-step Approve and Send to AI authorization, replaced by Send, Review and Cancel (D-51).

Script recommendations with the Script Editor stay deferred (D-30).

## Security Model

This section explains how the SEC requirements are enforced by structure, not only by user interface behaviour.

### Trust boundaries

| Source | Trust | Handling |
|---|---|---|
| User keystrokes | Trusted | Relayed to the shell, or handled by Ben's own components. |
| Shell output (PTY) | Untrusted (SEC-10) | Displayed through the terminal as before. Stored only after sanitizing (HIST-9). Ben messages inside it are accepted only with the session token. |
| Captured history | Sensitive | Stays local, in memory (HIST-10, HIST-20). Leaves Ben only after the user's Send for one troubleshooting request (TRB-5, D-51). Commands Bash leaves out of its history are never captured (HIST-13). |
| AI History | Sensitive | Stays local, in memory. Never sent from the database. Command-assistance requests stand alone (ASK-3, CLS-2); a troubleshooting follow-up resends only its conversation's earlier requests and replies, held by the core, not read from AI History (TRB-14, D-59). |
| AI responses | Untrusted (SEC-11) | Rendered after sanitizing. Recommendations are validated before use and never executed. |
| Configuration file | Trusted data | Parsed as TOML, never executed (CFG-4). Security rules are not represented in it (CFG-7). |
| Machine facts (`uname`, `os-release`) | Local, not secret, but untrusted as text | Only the five fingerprint fields are read, cut and checked, and sent only with a request made with the AI shortcut (FP, D-33). |

### Enforcement points

1. **No execution path (Decided).** The only route from AI output to the shell is `CommandLine`, a validated type that rejects unsafe text instead of changing it (SH-7). Ben places a `CommandLine` through readline's line buffer (`READLINE_LINE`), never by typing it as keystrokes. Readline's line buffer cannot run anything until the user presses Enter (SEC-1, SEC-3).
2. **Single PTY writer (Decided).** One owner, on the core thread, writes to the shell's input. It forwards user keys, and sends only fixed keys of its own: the line-access trigger keys, and the private sequence that stands for the AI shortcut (D-23, D-37, planned). It sends those only while the shell is at its prompt (SH-8), and holds or discards user keys until the operation completes. It has no function that writes arbitrary bytes on Ben's behalf.
3. **Dependency boundary (Decided).** `ben-ai` does not depend on `ben-shell` or `ben-data`. Its CMake target does not link them and its headers do not include theirs, so it cannot read either history or the shell, and cannot bypass the Send step (TRB-5). The RequestClassifier lives there too (D-50). C++ does not stop a source file from including another library's header, so a build check fails if `ben-ai` includes a `ben-shell` or `ben-data` header or links either target.
4. **History only after Send (Decided, D-51; built in AI shelf S6, D-75).** An outgoing request can contain Execution History only as a prepared context the user sent with an explicit Send, for that one request. The type is `ai::AuthorizedContext` in `ben-ai`: it has no public constructor and no conversion from `std::string`; `from_approved_text` refuses text it would have to change (empty, over 64 KiB, not valid UTF-8, or holding a control character other than a line feed or tab) and keeps the bytes as given. C++ cannot stop another caller from making one, so the rule is by construction and by test: `Core::send_offer` is the only production caller, and a test scans the sources for any other. Only `TroubleshootingRequest::with_context` accepts one. Classification, command-assistance and refinement requests have no field that can hold history (CLS-2, ASK-3, SUG-14). The earlier typestate design ([Context authorization](#context-authorization)) is withdrawn; this single type replaced it.
5. **No AI tools (Decided).** Requests declare no tools of any kind, including provider-side tools such as web search, web fetch and code execution. Instructions planted in shell output could otherwise use them to send data out (SEC-4).
6. **Authenticated control channel (Decided).** Messages from bash to Ben carry a per-session token. See [Session token](#session-token).
7. **Not configurable (Decided).** The configuration types have no fields for the SEC rules (SEC-12, CFG-7).
8. **A fixed request shape for command generation (Decided, D-23; implemented, row 34).** A request made with the AI shortcut is built only from Ben's fixed instructions, an `ai::MachineFingerprint` with exactly its five fields, and the submitted line (a correction attempt adds only Ben's fixed text to the instructions, AIR-9). The type has no field for history, earlier turns or context, so nothing else can be attached by mistake (ASK-3, FP-2).
9. **A fixed request shape for classification (Decided, D-50; P6).** The classification request type holds the submitted line and nothing else: no fingerprint, no history (CLS-2).
10. **One owner of the session database (Decided, D-44; P3).** Only the core thread opens, reads and writes it. Workers report through events (see [Session History](#session-history)).
11. **A fixed request shape for follow-ups (Decided, D-59; AI shelf S5; revised D-75).** A troubleshooting request is built from Ben's fixed instructions, the fingerprint, the earlier turns, the new request and, only when the user sent one, the approved context (point 4). A turn holds a request's text, its explanation and the offered command with its description, with no field for context; a `static_assert` on its size stops the build if a field is added. A follow-up never carries an earlier context again: only a new Send can attach one.

Limits of enforcement: the type system controls how values are built and moved. In C++ a moved-from object still exists and can be used, so the authorization types also check at run time that they have not been moved from (see [Context authorization](#context-authorization)). Neither language can stop Ben's own code from copying captured text into an ordinary user message string. That remains a review and test responsibility (TEST-57). The dependency boundary in point 3 keeps the code where that mistake is possible small: only the binary sees both the history and the AI client.

## Process Model

- **Decided:** Ben runs as an application started from the user's login shell, not as the login shell itself. Bash stays the login shell, so profile loading and login behaviour are unchanged. Making Ben the login shell is deferred until it is stable enough to replace bash.
- **Decided:** Ben wraps a single, long-lived bash process. Environment variables, aliases, functions, history and the working directory persist across commands, exactly as they do in a normal bash session.
- **Decided:** Ben does not parse or execute shell syntax. Bash handles pipes, redirection, globbing, job control and expansion.
- **Decided:** Ben does not echo the command line. Bash echoes it, so Ben's output matches a normal bash session.
- **Decided:** Ctrl+C is forwarded to bash. It stops the running command and Ben stays open. Ben does not exit on Ctrl+C.
- **Decided:** Command output is streamed as it arrives, character by character. It is not buffered by line.
- **Decided:** Bash runs inside a PTY (POSIX `forkpty`), with the terminal in raw mode (`termios`). Window size changes are passed on (`SIGWINCH`). On `SIGTERM` or `SIGHUP`, bash is stopped and the terminal is restored. **Bash's own `exit` line (SH-13, 2026-12-22).** An interactive bash prints `exit` to its standard error, on a line of its own, when the `exit` builtin runs or Ctrl+D ends the shell; neither readline nor Ben writes it, and no bash option or hook can turn it off without changing `exit` itself (a function named `exit` would change `type`, `$_` and what hooks see). Ben therefore decides at display time, in the core: `Core::hold_exit_line` keeps back an output that ends with `exit` and a line ending when it starts a line (after a line feed, or where readline accepted the line, `ESC [?2004l CR`), for at most 200 ms. If the next event is the end of bash's output, `drop_exit_line` forgets it, and the cursor is treated as at the start of an empty line, so `Exiting Ben...` follows the typed command with no blank line; if anything else comes first, or the time passes, `release_exit_line` shows it unchanged and in order. The capture is not changed.
- **Decided:** Bash starts with `--init-file`, pointing at Ben's integration script. The script takes the session token first, then reads the user's `~/.bashrc`, then installs Ben's bindings.
- **Decided (D-41, implemented):** Ben does not run inside a shell Ben started (SH-12). `bash_command` sets `__BEN_SHELL_ACTIVE_SESSION__=1` (`kActiveSessionEnvVar`, `ben/shell/run.hpp`) in the child's copy of the environment, never with `setenv`, so Ben's own environment and the terminal's are unchanged and every program bash runs inherits it. In `main`, plain `ben` compares the variable with exactly `1` before anything else: inside Ben it prints `ben: Nested Ben sessions are not supported.` and exits with status 1, without reading the settings or the credential store, creating a provider, a PTY or bash. `--help`, `get`, `set` and `fingerprint` are not checked. It guards against accidental nesting, not against a user who sets or removes it, so it is separate from the session token. It needs nothing but an environment variable, which every platform Ben targets has: no lock, marker file, service or process-tree inspection, so separate terminals run separate sessions.
- **Proposed:** Ben reads execution metadata through hidden escape sequences emitted by bash. See [Execution Capture](#execution-capture).

## Sessions

- **Decided:** One Ben process owns one session, and the session's database lives only as long as that process. Sessions in separate terminals are independent and share nothing; a session inside a Ben session is refused (D-41, SH-12).
- **Withdrawn 2026-12-14 (D-44):** conversations. Every AI request stands alone.
- **Open:** Whether Ben will later manage several sessions at once, such as tabs or split shells. The design should not block it, but no registry is built yet.

## Runtime and Concurrency

- **Decided:** Ben uses standard library threads and channels, with no async runtime: `std::thread` (or `std::jthread`) and a small bounded queue guarded by `std::mutex` and `std::condition_variable`, not Asio. Ben has a handful of long-lived blocking sources (keyboard, PTY, signals) and at most one AI request at a time. Threads model that directly, with no runtime dependency.
- **Decided:** One core thread owns the application state: the SQLite connection, the conversation, the prompt state, the focus, the single PTY writer, and all writes to the real terminal. Other threads only produce events and send them to the core thread over one channel. This keeps the SQLite connection, which must not be shared between threads, on one thread, puts every security decision in one place, and keeps shell output and Ben's own drawing in order. In C# terms, it resembles one consumer reading a `Channel<T>`, or a UI thread with a `SynchronizationContext`.

  | Thread | Lifetime | Sends to the core thread |
  |---|---|---|
  | Keyboard reader | Session | Raw input bytes |
  | PTY reader | Session | Output chunks, with Ben messages already separated out |
  | Signal handler | Session | Resize and termination signals |
  | AI worker | One AI request | Progress, the final response, or an error |

- **Decided (Phase 1, task 5, step 1):** the main thread is the core. The keyboard reader and the PTY reader send it `Input`, `Output` (already filtered) and `OutputClosed` events over a bounded channel of 64 events, so a producer waits when the core falls behind. When bash's output ends, the PTY reader sends any bytes still held by the filter, then `OutputClosed`. At first the signal handler does not use the channel: it resizes the PTY and stops bash directly, which ends the output and so the core loop.
- **Decided: a core-owned PTY writer thread.** A write to the PTY blocks once about 17 KB of input is waiting unread (measured on Linux: 16,896 bytes in canonical mode, 20,480 in raw mode), which happens whenever the running program does not read its input. If the core wrote directly, a large paste while a program prints continuously would block the core, the bounded channel would fill, and the program would block on its output: Ben would freeze. So the core sends the bytes to a small writer thread instead. Only the core can do so: the handle, `PtyInput`, is move-only, is created only by `spawn_pty_writer`, and is moved into the core loop. The core still decides every write and their order, so it remains the single PTY writer. A blocked write stalls only the writer thread, and output keeps being displayed. Its queue is unbounded, but holds only what the user types or pastes.

- **Decided:** The core thread waits on its queue with a timeout, so it also wakes on a timer to follow the terminal's size while the thinking line, a toast or the model dialog is shown, to fade a toast, and to expire line-operation timeouts.
- **Decided (D-20): terminal input by focus.**
  - While the Shell Component has focus, keyboard input passes through as raw bytes, unchanged. Converting the bytes to key events and back would lose information, for example in bracketed paste and mouse reports.
  - Ben recognizes its own keys in that byte stream only while the prompt state is `AtPrompt`, that is, while bash is reading a command line. In every other state (`Executing`, `Unknown`) the key is forwarded to the program like any other byte. An interactive program that owns the terminal (`vim`, `less`, `python`, `ssh`, `tmux`) therefore always receives it (D-17). Only token-authenticated messages change the prompt state, so output cannot trick Ben into intercepting keys. Ben's keys are the AI shortcut (Ctrl+Space by default, D-37); Ctrl+Up and Ctrl+Down, Esc in emacs mode, and Up and Down with the restore in front, while a suggestion is shown (D-40); Alt+M (model dialog); and `Ctrl+]` in the legacy Chat preview.
  - Inside a bracketed paste, a key is never intercepted. SH-4 permits Ben's keys from shell focus only under these prompt-state and paste rules.
  - While Ben waits for an AI reply to a request made with the AI shortcut, it does not forward input at all: every key is discarded (see [Inline assistance](#inline-assistance-d-23)). This is the one state in which shell focus does not mean passthrough, and it ends when the reply has been placed or reported.
  - While one of Ben's own views has focus (the model dialog, the legacy Chat preview), Ben decodes the keys itself.
  - **Preview deviations (legacy Chat preview).** History: since D-42 (2026-12-14) no key opens the preview, and `Ctrl+]` is the default AI shortcut. While the preview could be turned on:
    - The activation key was `Ctrl+]`. `Ctrl+Space`, the earlier documented default, was no longer planned (superseded by D-23; see "Execution Capture" for the prototype history).
    - Readline, not Ben, recognizes the key at the prompt and reports it. Ben recognizes it in the byte stream only to start holding input, under the same rules (`AtPrompt`, outside a bracketed paste), and only after bash has said the key is bound.
    - The preview's input comes from the raw keyboard reader, and the preview decodes its few keys itself. A separate event reader that reads standard input on its own would compete with that single reader. Ben's own views decode the few keys they need themselves.

### AI requests never block the terminal

- **Decided:** Each AI request runs on its own worker thread. The core thread hands the worker the prepared request, a cancellation flag (a `std::stop_token`, or a shared `std::atomic<bool>`) and a channel sender, then returns to its event loop at once. Bash keeps running and its output keeps being displayed while the request runs; the terminal, the mouse and the system are never frozen.
- **Decided:** One AI request at a time. For a request made with the AI shortcut, keys typed while it runs are discarded, never buffered or replayed (ASK-6); Esc cancels it (UI-11, D-26), at once, without waiting for the provider. In the legacy Chat preview the user can keep typing the next message while a request runs.
- **Decided: streaming transport.** Requests use the Messages API's streaming mode (server-sent events). The worker reads the response body incrementally through the HTTP library (libcurl), and parses the event lines itself. No event-stream parsing library is needed: each event is one line with a `data:` prefix, holding a JSON value. Streaming is used for cancellation and for long responses, which would otherwise hit read timeouts. Ben still uses the response only once it is complete and validated (D-11): inline assistance places nothing until then, and the legacy Chat preview shows it then. Showing text while it arrives can be added later without changing the transport.
- **Decided: cancellation.** Cancelling takes effect for the user immediately. The core thread marks the request cancelled, returns the waiting view to idle (the Bash line under inline assistance, with the question kept), and from then on ignores any event carrying that request's identifier. Cancellation before transmission prevents the request from being sent. The worker checks the flag at the transmission boundary, before retry attempts, during retry waits and between stream events. Once transmission begins, cancellation is cooperative. The worker drops the response and closes the connection when it observes cancellation. The provider may already have received data or begun processing it (AUTH-10, TEST-13). The worst-case delay before the connection closes is the time to the next stream event, or the read timeout. The API sends periodic `ping` events, which keeps this delay short.
- **Decided: orderly shutdown.** When Ben exits, the core thread:
  1. sets every worker's cancellation flag;
  2. waits briefly (bounded, about one second) for workers to report;
  3. restores the terminal and removes the session directory, whether or not the workers have finished;
  4. exits.

  A worker that is still blocked in a read ends with the process. Results that arrive during shutdown are never stored: once the core thread has dropped its receiver, the worker's send fails and the worker stops.

## Shell Integration

### Readline line access

- **Decided:** Ben reads and replaces bash's command line through two key bindings in `shell/readline-integration.bash`. `Ctrl+X Ctrl+A` sends the current line. `Ctrl+X Ctrl+B` replaces it. Ben writes a command (`read <n>` or `replace <n> <hex>`) to a named pipe, then sends the key. Bash replies with an OSC 7777 message carrying the request number, the line as hex, and the cursor position.
- **Decided (Phase 1, task 5, step 2): non-blocking requests, owned by the core.** `LineAccess` never waits, and the core loop owns it. `start_read` and `start_replace` write the command and then the key, and record one pending request with a deadline. The key goes through `PtyInput`, the same queue as the user's keys, and is sent only if the command was written, so a key never reaches bash without its command. A closed writer queue is reported as a write error. A second request while one is pending is refused (`Busy`). `handle_payload` checks the deadline first, so an expired request cannot succeed. It then completes the request only with an authenticated, well-formed reply carrying its number. While a request is pending, the core waits for events no longer than its deadline, and checks the deadline after every event, so continuous output cannot postpone a timeout. If bash's output ends while a request is pending, the request ends at once as `ShellExited`. The first caller is the Chat Component.
- **Decided: suspension after a timeout.** Once a request's key has been handed off, Ben cannot take it back: it may wait in the writer queue, in a blocked write, or in the terminal's input buffer. So when a request times out, or its key cannot be handed off, line requests are suspended for the rest of the session. Every later request fails with `Suspended` and sends nothing. A late reply, even an authenticated one, does not resume them, and the command pipe is not drained.
- **Limitation (review before adding a live replacement caller):** bash can still act on a delayed key. If a replace request times out and its key reaches readline later, bash still finds the command in the pipe and replaces the line, possibly after the user has typed something else. An authenticated late reply would show that this happened, but nothing can undo the edit. The request number identifies the reply; it does not prevent the edit. `start_replace` therefore gets no caller until this is reviewed. Inline assistance (D-23) is the first live caller. It does not use `replace` as it stands: it uses the conditional `place` request (an expected line, an expiry and single-use request numbers, checked by bash), whose primitives were probed under D-21. See [Inline assistance](#inline-assistance-d-23). A delayed key that reaches a program instead of readline is a separate risk, handled by prompt-state tracking (task 6).
- **Decided (implemented in `ben-shell`, `src/readline/filter.hpp`):** The output filter removes well-formed OSC 7777 messages from the display. Anything malformed passes through unchanged, so no output is lost silently. A well-formed message with a wrong or missing token is still removed from the display, and its content is discarded.
- **Decided: vi mode.** Bindings are installed in the `emacs`, `vi-insert` and `vi-command` keymaps explicitly. `bind -x` without `-m` binds only the current keymap, so users with `set -o vi` would otherwise lose the bindings in command mode. Tests cover all three keymaps, including after switching modes at the prompt.
- **Decided: bash version check** (implemented in `ben-shell`, `src/bash_version.hpp`, and called first by `run`). The first thing `run` does is check the bash version. It runs `bash --norc --noprofile -c` to print `BASH_VERSINFO` and `BASH_VERSION`, with `BASH_VERSINFO` read for the comparison and `BASH_ENV` removed from its environment. Below the minimum, Ben exits with status 1 before it reads the terminal size, creates the session directory or token file, or enters raw mode (PLAT-3). The messages are `bash was not found. Ben needs bash 4.4 or later on PATH.` and `bash <version> is too old. Ben needs bash 4.4 or later. Install a newer bash and put it first on PATH.` The integration script checks the same minimum as a backstop, in case a different `bash` is started than the one checked. On an older bash it prints `ben: shell integration disabled: bash <version> is older than 4.4`, still reads `~/.bashrc`, and returns before the newer syntax is parsed, so nothing is opened or bound. The minimum is 4.4: `READLINE_LINE` needs 4.0, `{var}<>` file descriptor allocation needs 4.1, and `local -` and `PS0` need 4.4. Tested: the version boundary (3.2 and 4.3 rejected, 4.4 and 5.0 accepted, unparsable output rejected), both messages (a missing program and a stand-in old bash), programs that cannot run or do not answer, and the installed bash. The script's backstop can only be reviewed, unless a bash older than 4.4 is installed.
- **Decided: the cursor is a byte offset in the protocol.** Observed on bash 5.2.21 under `C.UTF-8`: `READLINE_POINT` counts characters in the active locale, not bytes. With the cursor before the `a` of `é€a`, bash reports 2, while the byte offset is 5. Only bash knows its locale, so the integration script converts, and the protocol and `BashLineMessage::cursor` stay in bytes:
  - when sending, the script takes the text before the cursor in the active locale (`${READLINE_LINE:0:READLINE_POINT}`), then measures it under a function-local `LC_ALL=C`, where `${#var}` counts bytes. Bash restores the locale when the function returns;
  - when replacing, it sets `READLINE_POINT` to the new line's length in characters (`${#line}`), which puts the cursor at the end.

  A test with `LC_ALL=C.UTF-8` must check both directions (5 mid-line, 6 at the end after replacing `é€a`), and fail if another bash version behaves differently. In the C locale, readline by default treats bytes above 0x7F as Meta keys, so non-ASCII text cannot be typed there.

### Prompt mark (SH-11, Implemented)

- **Decided:** a lowercase `β` and a space in front of the user's prompt, in a muted colour (`[appearance] hint_color`, by default `#788A9B`), show that the shell runs inside Ben. There is no status bar.
- **Colour.** `bash_command` turns the colour into SGR parameters for the terminal Ben was started in (`hint_style`, `src/bash_startup.hpp`): `38;2;R;G;B` when `COLORTERM` is `truecolor` or `24bit`; otherwise `38;5;N`, the nearest of the 256-colour palette's cube and greys (indices 16 to 255, by squared distance), when `TERM` contains `256color`; otherwise `90`, grey; and none when `NO_COLOR` is set and not empty, or `TERM` is unset, empty or `dumb`. It passes them in `BEN_HINT_SGR`, which replaces any inherited value. The integration script keeps the value only if it holds nothing but digits and `;`, since it is placed in `PS1`, where anything else could be expanded, and removes the variable before `~/.bashrc` runs, as it does Ben's other variables. Without the variable there is no mark.
- **Drawing.** Ben's prompt hook, which runs after the user's `PROMPT_COMMAND`, adds the mark to the front of `PS1` before each prompt, so a prompt that a framework rebuilds is marked too. A mark left from the previous prompt is replaced, never repeated. Leading newlines of `PS1`, written as `\n` or as newline characters, stay first, so the mark is on the prompt's line. The colour codes are inside `\[ \]`, so readline does not count them, and only the foreground colour is reset afterwards (`39`), so the user's prompt keeps its own attributes. `~/.bashrc` and the user's `PS1` setting are never changed on disk; the mark lives in the running bash only and ends with it. It is drawn only with prompts, so never inside full-screen programs.
- **Width.** Readline counts a prompt's columns in the active locale. In a UTF-8 locale, `β` is one character and one column. In another locale, readline counts its two bytes as two columns and places the cursor one column off, so there the mark is `-B`. The script checks at each prompt whether `${#beta}` is 1, so a locale changed by `~/.bashrc` or by the user takes effect at the next prompt.
- **Limitations.** A terminal set to draw ambiguous-width characters as two columns, an option of some terminals for CJK text, draws `β` two columns wide, and the cursor is then one column off; Ben cannot detect this. A blank line that a prompt program prints itself, through an expansion in `PS1`, is not seen as a leading newline, so the mark appears on that blank line. If the user exports `PS1`, a nested bash started inside Ben inherits the mark.
- **Tested:** in a pseudo-terminal with the integration script: `β` in a 24-bit colour before the prompt in `C.UTF-8`, and `-B` in `C`; readline wrapping at the 80th column with either mark, which shows it counts the mark's true width; a locale change swapping the marks; a prompt rebuilt by the user's hook marked once; leading newlines kept first; an invalid style ignored and never expanded; no mark without `BEN_HINT_SGR`, and the variable not inherited. The colour chosen for truecolor, 256-colour, 16-colour and colourless terminals, and the nearest palette entries, by unit test.

### Session token

**Threat model.** The attacker controls bytes that appear in the PTY's output, but cannot run code as the user. Examples include:

- a file shown with `cat`;
- a crafted commit message in `git log`;
- a malicious file name;
- an HTTP response printed by `curl`;
- output from a remote host reached through `ssh`.

Without authentication, such output could forge Ben's messages:

| Forged message | Effect |
|---|---|
| A reply to a read request | A false "current command line". It would appear in the Context Editor, where the user sees it. |
| A `prompt` message | Ben believes bash is at its prompt while a program runs. Ben would then send its trigger keys into that program, breaking SH-8. |
| Boundary messages | Output linked to the wrong execution, and false exit codes or working directories in the history. |

Request numbers are sequential, so they offer no protection.

**Out of scope.** Code running as the same user. Such code can read Ben's session directory, write to the terminal, or attach a debugger where the system allows it. The token does not and cannot defend against it. Ben is not a sandbox.

**Design (Decided).**

1. Ben generates 128 random bits for each session from the operating system's secure random source (`getrandom(2)` on Linux), encoded as 32 lowercase hex characters. If generation fails, Ben does not start bash.
2. **Delivery through a one-time file (D-16).** `SessionToken::deliver` writes the token and a newline to `session-token` in the session directory through `SessionDir::create_private_file`: exclusive creation (`O_CREAT | O_EXCL | O_NOFOLLOW`, so an existing file or symbolic link is never opened), mode `0600`, inside the `0700` directory. Bash receives only the file's path, in `BEN_SESSION_TOKEN_FILE`. The token is never in an environment variable or a command-line argument. If the file cannot be created, Ben does not start bash. The file is only a delivery mechanism: Ben and bash keep the token in memory for the whole session.
3. **Bash takes the token before anything else runs**, in `__ben_take_token`, before sourcing `~/.bashrc`:
   - tracing (`set -x`) and automatic export (`set -a`) are turned off for the function (`local -` restores them afterwards);
   - the path must name a regular file, not a symbolic link;
   - the token is read with a redirection (`read < file`), by bash itself, so no other program sees it;
   - it must be exactly 32 lowercase hex characters;
   - the file is deleted (`rm -f`), and the deletion is checked;
   - only then is the token stored in `__ben_session_token`.

   The variable is then made unexported (`export -n`, which also holds under `set -a`) and read-only (`readonly`), so `~/.bashrc` cannot change or unset it. `BEN_SESSION_TOKEN_FILE` and `BEN_COMMAND_FIFO` are unset, so Ben's variables do not enter the environment of external programs launched by bash. Bash subshell execution contexts can still retain unexported variables (limitation 2). All of Ben's names in bash start with `__ben_`, and none is exported, even when `set -a` is on. Bash exports functions under `set -a` too, so the script un-exports its functions as well (`export -nf`).
4. **Initialization fails closed.** If any step in point 3 fails, bash prints `ben: shell integration disabled: <reason>` (never the token or the file's contents), leaves the token empty and read-only, does not open the command pipe, and installs no bindings. Bash then neither sends nor accepts Ben messages. Ben's pipe writes are non-blocking, so with no reader they fail at once with an error instead of waiting, and every reply is authenticated, so nothing unauthenticated is ever accepted. A file that does not hold a valid token is left in place: bash deletes only what it has read successfully, and the session directory's removal takes the rest. When `LineAccess` is wired into `run` (Phase 1, task 5), such an error must be reported as "the shell integration is unavailable".
5. Every message bash sends starts with the token: `token=<hex>;request=<n>;line=<hex>;point=<n>`. The output filter removes every well-formed message from the display, whatever its token. `SessionToken::authenticate` checks the token, which must be the first field. It is the only way to create an `AuthenticatedPayload`, and `BashLineMessage::parse` accepts only that type. Forged, malformed and unauthenticated messages are therefore discarded before parsing, and cannot change any state. Request numbers still pair each reply with its request, and stale replies are discarded as before.
6. Pipe commands carry the token too (`<token> read <n>`), and bash ignores commands without it. The pipe is already private (`0600` in a `0700` directory), so this is defence in depth.
7. The token never leaves `SessionToken` except to bash. The type has no output of its contents (no `std::formatter`; its `operator<<` prints `SessionToken(<hidden>)`), and it cannot be copied (deleted copy constructor and copy assignment), so it cannot be logged, put in an error message or copied by accident. Errors from `deliver` come from the file system and name no contents. `SessionToken::redact` replaces the token with a placeholder. Execution capture is planned for Phase 5. It must redact tokens in the output stream before buffering history or storing it, including tokens spanning PTY chunks (TEST-16). The redaction helper alone does not provide this guarantee.
8. **The token is never printed outside a message.**
   - Bash expands the token only inside functions that turn off tracing first (`local -; set +x`), so `set -x` in `~/.bashrc` cannot print it. Top-level code, which may be traced, tests only its length (`${#__ben_session_token}`).
   - Bash sends no reply for a line over 8000 bytes. The hex-encoded message would exceed the filter's 16 KiB limit, and the filter displays oversized messages unchanged, token included.
   - Pipe fields are read straight from the pipe, not through a here-string, which bash may back with a temporary file.

**Verification (TEST-23).** The tests needed:
- Unit tests: generation, the hidden printed form, delivery (a `0600` file holding the token, only its path passed, the token in no variable or argument of the command, an existing file never replaced and the error free of the token), exclusive private file creation that never writes through an existing file or link, authentication against missing, empty, different, shortened, extended, uppercase and misplaced tokens, redaction, and `LineAccess` with forged, wrong-token, malformed, fragmented (one byte per chunk) and stale replies.
- Against real bash:
  - the token file is gone before `~/.bashrc` runs;
  - the variable is read-only and unexported, and `~/.bashrc` cannot replace or unset it;
  - external programs do not receive the token, Ben's variables or Ben's functions through the environment, whether started from `~/.bashrc` or from the prompt, with and without `set -a` (also turned on through `SHELLOPTS` before the script runs). This is checked with `env`, with `/proc/self/environ` on Linux, and with `${__ben_session_token-unset}` in a child bash;
  - the token is not in bash's arguments (`ps`, `/proc/<pid>/cmdline`) or initial environment (`/proc/<pid>/environ`);
  - setup fails closed, with a reason and without the token, when no file is given, the file is missing, it is a symbolic link, or its contents are not a valid token (empty, too short, too long, uppercase, extra text). Ben's read then fails with an error, and the key does nothing;
  - output that imitates replies (`cat` of a crafted file) is ignored and hidden;
  - pipe commands without the token, or with a wrong one, are ignored;
  - `set -x` does not reveal the token, including through top-level code such as `[ -n "$__ben_session_token" ]`, which would be traced;
  - an oversized line is not sent.
- A Linux test records the same-user exposures below. If they change, the test fails and this section must be updated.
- Observed on Linux (kernel 6.8, Yama `ptrace_scope` 1): a program started from the shell can open `/proc/<bash pid>/environ` but not `/proc/<bash pid>/mem`.

**Environment variable versus one-time file, compared on Linux.**

| | Environment variable | One-time file (chosen) |
|---|---|---|
| Inherited by programs started from the shell | No, after `unset` | No |
| Readable later by programs started from the shell | Yes, through `/proc/<bash pid>/environ` and `ps e`, for the whole session | No. The file is gone. Bash's memory needs ptrace access, which Yama (`ptrace_scope` 1, the default on Ubuntu and others) denies to programs that are not bash's ancestors |
| Readable by other processes of the same user | Yes, for the whole session | Only during the few milliseconds before bash deletes the file, or through ptrace where allowed |
| Readable by other users | No | No (`0600` in a `0700` directory) |
| Written to a file system | No | Yes, briefly. In the system temporary directory, which may be on disk (it is on the developer's machine), until bash deletes it. A crash before deletion can leave it behind |
| Held in bash's memory | Yes | Yes |
| Works where `/proc` and Unix environment semantics do not apply | The value must cross every process boundary | Only a path crosses. See the platform notes below |

The file trades a short-lived file for a session-long, readable environment entry. The remaining file-system exposure is reduced further once the session directory moves to `$XDG_RUNTIME_DIR` (in memory, per user) as already planned for TMP.

**Limitations.**

1. **A short window on the file system.** Between Ben writing the file and bash deleting it, which is the start of bash's initialization, the token is in a file that the same user can read. Where the session directory is on disk, the data may reach the disk before deletion. Deleting a file does not erase its blocks. Phase 8 plans to prefer `$XDG_RUNTIME_DIR` on Linux when available. This reduces disk exposure on systems where that directory is backed by memory.
2. **The shell itself can reveal it.** Subshells, command substitutions and pipelines are copies of bash, so they hold unexported variables too. `set` and `declare -p` print all shell variables, including the token, to the screen. These are actions the user takes inside the trusted shell. An attacker who can only produce output cannot read the screen. Phase 5 capture must redact the token before retaining output (design point 7). Raw terminal passthrough may still display shell output containing the token.
3. **No rotation.** The token is valid for the whole session.
4. **Inherited pipe descriptor (verified).** Programs started from the shell inherit bash's open command-pipe descriptor. Such a program could read a pending command, including its token. Commands are pending only for the moment between Ben writing one and bash reading it, and reading one consumes it, so Ben's request would time out. With the environment exposure gone, this is the main remaining path from a program started from the shell to the token. It needs code running as the user, which is out of scope. A possible later change: Ben holds the pipe open, and bash opens it only while handling a key, so nothing inherits it.
5. **Crash cleanup.** If Ben is killed (`SIGKILL`, power loss) before bash deletes the file, the file stays in the abandoned session directory. It is private to the user, and the token is useless once the session has ended. Startup cleanup of abandoned directories is planned for Phase 8 (TMP-8). In normal operation bash deletes the file before `~/.bashrc` runs, and the session directory is removed on exit (TMP-7).
6. **No protection for the terminal itself.** Hostile output can still send other escape sequences to the user's terminal, for example changing the window title. This is the terminal's responsibility, as it is without Ben. Sequences that disturb Ben's own layout are repaired (see [Terminal presentation](#terminal-presentation)).
7. **Nested shells lose the integration.** A separately launched `bash`, or a remote shell, does not receive the token through its environment or arguments, so any Ben messages it sends are ignored. This matches the documented limits of capture.
8. **Same-user processes are out of scope.** Ben is not a sandbox. A process running as the user can read the session directory, write to the command pipe, write to the terminal, or, where the system allows ptrace, read bash's or Ben's memory. The token protects the protocol only against output that imitates bash's messages.

**Platform notes (not implemented; to guide future work).** The delivery is designed so that only a file path crosses into the shell, and every platform-specific step stays in `SessionDir`.

| Platform | Token file | Path passed to bash | Remaining concerns |
|---|---|---|---|
| Linux | As designed. `$XDG_RUNTIME_DIR` once TMP is done | Native | None beyond the limitations above |
| macOS | Same Unix code. `$TMPDIR` is already per user (`/var/folders/...`, `0700`) | Native | There is no `/proc`, but `ps eww` shows a process's environment to the same user, so the file is a clearer gain than on Linux. The system bash (3.2) is below the minimum, so a newer bash is required, as already documented |
| WSL2 | Ben runs inside WSL as a Linux program: identical to Linux | Native | A Windows build of Ben starting `wsl.exe bash` is not supported by this design. Its paths would need translation (`wslpath`), a file on a Windows drive (`/mnt/c`, DrvFs) does not carry Unix permissions reliably, and named pipes cannot be created there. Running Ben inside WSL avoids all three |
| Git Bash (MSYS2) on Windows | Ben is a native Windows program. The file must be created with `CREATE_NEW` and an explicit access-control list granting only the current user, in a directory with the same restriction under `%LOCALAPPDATA%`. Unix mode bits are not meaningful there, and MSYS2 only emulates them | Translated. MSYS2 converts only some environment variables (such as `PATH`) to its own form. Ben should pass a mixed path (`C:/Users/...`), which MSYS2 bash opens without conversion and which needs no backslash escaping | `rm` works on the file once Ben has closed its handle, which `create_private_file` does before bash starts. Named pipes do not cross from native Windows into MSYS2, so the command channel needs another design. That is part of D-9, not of token delivery |

Assumptions kept out of the design so these remain possible:
- `SessionToken::deliver` knows nothing about permissions. File creation and its protection belong to `SessionDir`, which has one implementation per platform (TMP-10). A Windows placeholder has `create_private_file`, returning "unsupported".
- Only a path crosses the process boundary, never the token, so no platform needs to protect a secret in its environment.
- The script's checks are portable shell (`[ -f ]`, `[ -L ]`, `read`, `rm`, `[[ =~ ]]`). It does not check the file's owner (`[ -O ]`), because MSYS2 maps Windows owners imperfectly. The private directory provides that protection instead.
- Path conversion for bash, when needed, belongs in the platform module, next to `SessionDir`.

### Command placement

- **Decided (implemented in `ben-shell`, `include/ben/shell/command_line.hpp`):** A `CommandLine` type is the only input accepted by `replace_line`. Its constructor is private, so the only way to obtain one is the validating factory `CommandLine::create`, which returns `std::expected<CommandLine, CommandLineError>`.
- **Responsibility.** `CommandLine` guarantees that the text can be put into readline's editable line without executing anything and without looking different from what it is. It does **not** judge whether the command is safe or appropriate to run. That judgement is the user's, made by reading the placed command.
- **Rules.** The constructor rejects, and never cleans:
  - empty text, and text made only of whitespace (Unicode `White_Space`). There is nothing to review or run;
  - text longer than `kMaxCommandLineBytes` (4096 bytes of UTF-8), and text that is not valid UTF-8 (`InvalidUtf8`, with the offset of the first bad byte). Rationale: a recommendation must be short enough to read in full on the command line before running it, and longer work is a script (CMD-5). The limit also bounds the command Ben writes to the pipe (twice the size in hex) and bash's hex reply in an OSC 7777 message, which the filter limits to 16 KiB.;
  - the characters below.

  | Prohibited | Code points | Why |
  |---|---|---|
  | C0 controls | U+0000–U+001F (NUL, tab, newline, carriage return, escape, ...) | Newline and carriage return would make a multi-line command. Escape starts terminal sequences. Tab and others display differently from what they are. |
  | DEL | U+007F | Control character. |
  | C1 controls | U+0080–U+009F (including NEL U+0085 and the single-byte CSI U+009B) | Some terminals act on them as escape sequences. |
  | Bidirectional formatting | U+061C, U+200E, U+200F, U+202A–U+202E, U+2066–U+2069 | They reorder how text is displayed, so a command can look different from what runs ("Trojan Source", CVE-2021-42574). |
  | Line and paragraph separators | U+2028, U+2029 | Displayed as line breaks by some terminals. |
  | Byte order mark | U+FEFF | Invisible, and changes the bytes of the first word. |

  **Allowed**, deliberately: all other characters, including letters and marks in any script, right-to-left letters (Arabic, Hebrew) without formatting controls, CJK, emoji, zero-width joiner and non-joiner (U+200C, U+200D, needed by Persian, Indic scripts and emoji), non-breaking and other Unicode spaces, private-use characters (used by icon fonts in file names), and unassigned code points. Invisible characters outside the list cannot hide a command: bash splits words and recognizes operators only on ASCII characters, so at worst they make a visible word fail to match.

  Rejection, not cleaning, is deliberate (SH-7): silently changing a command changes what it does. The error names the rule, and for a character its code point and byte offset. A multiline recommendation is offered as a script instead (CMD-6).
- **Decided:** Placement requires the prompt state to be `AtPrompt` (see [Execution Capture](#execution-capture)). While a command is running, a recommendation waits until the prompt returns, or the user is told it cannot be placed yet (SH-8).
- **Decided:** During a line operation, the single PTY writer holds user keystrokes and releases them once bash replies or the request times out.
- **Decided (revised by D-23):** No key that places or cycles a recommendation is Enter. Under inline assistance, the first suggestion is placed when the reply arrives, without a key, and Enter typed while the question was being answered was discarded, never forwarded, so a double press or a held key cannot run a command placed later (CMD-7). An Enter pressed after placement is the user's own, ordinary Bash Enter. A new command is typed out (CFG-15) with Enter discarded meanwhile (SUG-12). Keys held behind the AI shortcut are replayed after bash's toggle, but when bash says `shown=command`, the keys that run the line outside a paste are dropped first, with the bell: they were typed before the restored command was on the screen. These are Enter (CR) and Ctrl+J (LF), and Ctrl+O in emacs mode, where it is `operate-and-get-next`; in vi insert mode it inserts itself, and in vi command mode it is unbound. A key the user binds to run the line is not known to Ben. After Esc in emacs mode, keys are discarded until bash answers the toggle Esc asked for. Cycling and the toggle add no delay (D-28). See [Keyboard](#keyboard).
- **Note:** Continuation prompts (`PS2`) are still "at prompt". Placing a command there replaces only the continuation line. This is unusual, but cannot execute anything. The AI shortcut is not offered at a continuation prompt (D-27): after a forwarded Enter, Ben does not recognize it until bash's next prompt, and bash's own binding of the handler is declined.

### Model dialog (Checkpoint 2, implemented)

**Interaction (decided 2026-12-11).**
- **Alt+M** at the Bash prompt opens a small dialog showing the current provider and model, with `E: Edit` and `Esc: Close`. The model list is not shown yet: the dialog is for checking the active model.
- **E** shows the models the key may use, in the family-and-version order of SET-5, with the current model highlighted. Up and Down move the highlight.
  - **Enter** saves the highlighted model as `default-model`, closes the dialog and returns straight to Bash.
  - **Esc** returns straight to Bash with nothing changed.
  - There is no confirmation screen.
- Opening and closing keeps the partly typed command, the cursor and the shell's state.
- A question already being answered finishes with its original model.
- If the list cannot be read or the model cannot be saved, the previous model stays in use and saved, and the dialog shows the error.

**Why not Ctrl+M.** Terminals send the same byte, `0x0D`, for `Ctrl+M` and Enter, and Ben relays keys to bash as raw bytes (D-20). Telling them apart needs the kitty keyboard protocol or xterm's modifyOtherKeys. Either re-encodes every key, which bash, readline and most programs do not understand. Alt+M (`ESC m`) has no default readline binding in bash 5.3.

**Design.** It follows the Chat preview: the core does all reading of keys and drawing, and slow work runs on a worker thread.

1. **Key and handoff.** The integration script binds `\em` to the `__ben_activate` handler, which `Ctrl+]` shared until D-42, in the emacs, vi-insert and vi-command keymaps.
   - The key is bound only when the user has no `\em` binding of their own in any keymap. Bash then reports `model-activation-available`.
   - `Handoff` starts a hold on Alt+M only when `ESC` and `m` arrive in one read, outside a paste, at the prompt. A terminal sends the chord in one write, while a person typing Esc and then `m` produces two reads.
     - Keeping the bytes together keeps Ben in step with readline. In vi mode, readline treats Esc then `m` as Alt+M only within its `keyseq-timeout`. A hold that bash never confirmed would drop the keys typed after it.
     - When bash reports an activation Ben did not hold for, Ben declines it, so nothing happens and nothing is lost.
   - The hold records its target, Chat or the model dialog. The rest of the handoff (hold, `focus`, `focused`, timeouts) is unchanged, and readline's line and cursor are never touched.
2. **Dialog** (`ModelDialog`, `src/ben-shell/src/model_dialog.hpp`). Plain state with no I/O, like `ChatPreview`: it decodes keys (Up, Down, Enter, `E`, Esc, with the same lone-Esc timeout) and renders on the alternate screen. The core shows it, keeps bash's output meanwhile under Chat's limit, and closes it the way Chat closes.
   - It shows the model ID, since Ben knows the saved ID without asking Anthropic.
   - With the `local` provider there are no models to list, so `E` says so.
   - Keys that arrive in the same read as `E` or Enter are dropped: they were typed for a view that is no longer there.
   - **Presentation (decided 2026-12-11).** Both views are a box centred on the alternate screen: a faint border with the title `Ben — AI Model`, two columns and one row of padding, and text at least 36 columns wide when the terminal allows. The box is sized to its text, and a list shows as many models as fit. In a smaller terminal the padding goes first, then the border; the last resort is plain text with the title first. Nothing is written in the last column. Outside UTF-8 locales (`LC_ALL`, then `LC_CTYPE`, then `LANG`), the border and the dash are ASCII. The cursor is hidden while the box is shown and shown again on closing.
   - **Why the shell's screen is not shown behind the box.** Ben passes bash's output through without recording what is on the screen, so it cannot draw the shell's screen behind the box or redraw what the box would cover on the main screen. The alternate screen is what restores the screen, line and cursor exactly on closing, so the box is drawn there, with nothing behind it. Showing the shell behind it would need a terminal emulator inside Ben (for example libvterm), which was considered and not chosen.
   - **Resizing.** Only the signal watcher's thread learns of a resize, and it does not write to the screen. While the dialog is shown, the core checks the terminal's size every 100 ms and draws the box again, centred, when the size changes.
3. **Listing.** On `E` the core starts a worker thread, which reads the models with the session's API key and posts the result to the event queue, so the core never waits. Esc stops it through its stop token.
4. **The `ben` program provides two functions to `run()`**, because ben-shell cannot depend on ben-app (`ModelEditing`, `include/ben/shell/run.hpp`):
   - `list(key, stop)`, on the worker: `list_anthropic_models`, then `model_menu` and `menu_label`, the setup code as it is. It returns the labels, the IDs and the default highlight.
   - `save(model)`, on the core: `ConfigFile::set(DefaultModel)`, which checks the ID and saves atomically, as `ben set default-model` does. The file is small and local, so the core does it in place.
5. **Selection.** Any model in the list may be chosen: it comes from the key's own model list, filtered to models that support structured outputs, and `save` checks the ID. No test request is sent, so Enter closes at once. If saving fails, nothing changes and the error is shown in the list.
6. **Switching the provider.** On a successful save, the core records the new model, and with Chat on asks `SessionProvider` for a provider for it. `SessionProvider` keeps every provider it replaces until the session ends, so a question being answered finishes with its own provider and model. Only the core starts questions and switches models, both on its own thread. Shutdown stops all of them, as now. Chat's title shows the new model.

**Tests.**
- `Handoff`: Alt+M as one read starts a hold; split reads and pastes do not; it needs `model-activation-available`; the hold's target.
- `ModelDialog`: keys, the default highlight, scrolling, errors, and display-safe text. The box: centred, its border and title, its size, the smaller frames, ASCII outside UTF-8, and, for every view at every size from 2×1 to 90×26, nothing written in the last column or off the screen.
- In a PTY, with the real script:
  - Alt+M with a partly typed line, then Esc, keeps the line and cursor; the box is centred, centred again after a resize, and the cursor is shown again on closing;
  - E then Esc changes nothing;
  - E, Down, Enter saves through `save`, closes, and keeps the line;
  - a failed save shows the error and changes nothing;
  - Alt+M while a program runs reaches the program.
- Unit test: a model switch while a question is pending leaves that question on the old provider.
- The `ben` program's `list` and `save` against a fake transport and a temporary settings file.

**New C++ features.** A second worker thread owned by the core (`std::jthread`, as for Chat's worker), and `std::function` members in `ModelEditing`, as `ShellStarter` uses. No new interfaces, templates or dependencies.

**Files.** New: `src/ben-shell/src/model_dialog.{hpp,cpp}` and `src/ben-shell/tests/model_dialog_test.cpp`. Changed:
- the integration script, `readline/activation.*` and `event_loop.*`;
- `run.{hpp,cpp}` and `run_test.cpp`;
- `src/ben/src/setup.*` and `main.cpp`, and their tests.

### Toast (implemented)

A toast is a brief message on the row below the Bash prompt. It fades and then goes by itself, without taking focus or touching the command line. The first use confirms a model chosen in the model dialog: `Now using Anthropic · claude-sonnet-5-5`, two columns in, under the prompt's text.

**Component** (`Toast`, `src/ben-shell/src/toast.{hpp,cpp}`). Plain state with no I/O, like `ModelDialog`; the core writes what it returns. `show(message, size, now, lifetime)` draws a toast, replacing the one shown, and `update(now, size)` draws the next shade or removes it. `deadline()` says when `update` next has something to do, and `dismiss()` removes it at once. Only one toast is shown at a time. It uses no thread or timer of its own: the core waits for its deadline as it does for the dialog's Esc.

**Timing (decided 2026-12-12).** Two seconds by default. The toast is fully visible for the first half of its lifetime, then each eighth is one step dimmer, through four steps: 75 %, 50 %, 25 % and very dim. At the end it is removed. The steps are foreground colours, greys 250, 247, 244, 241 and 238 of the 256-colour palette. On a light background they fade towards dark grey rather than towards the background, as Ben cannot know the background's colour without asking the terminal.

**Drawing without a screen model.** Ben passes bash's output through without recording the screen, so the toast is drawn relative to the cursor, and only where nothing else is:
- **Where.** The row below the cursor is free only when the cursor is at the end of the command line. Readline's `READLINE_POINT` is known only to bash, so `__ben_activate` adds `;at-end` to its `focused` message when the point is at the end of the line (`focused;id=n;at-end`). `Handoff` passes it on in `Granted::at_line_end`. The line cannot change while the dialog is open.
- **When.** Only after a successful Enter in the list, at the prompt, and when the last output displayed did not end a line. Readline clears and redraws the prompt and line after the handler returns, while the dialog is open. That redraw is displayed as the dialog closes and leaves the cursor where it was in the line. Esc, a failed save, the cursor inside the line, or Ben not knowing that bash is at its prompt each mean no toast.
- **How.**
  - Index (`ESC D`) then reverse index (`ESC M`) make sure a row exists below the cursor: on the last row, the screen scrolls up one row, as a new line would, and the cursor moves up with the prompt.
  - `ESC 7` saves the cursor and its colours. The toast is drawn on the row below, after clearing it, and `ESC 8` restores the cursor.
  - Removal does the same with "erase below", so a toast that a narrower terminal wrapped onto a second row also goes.
  - No key reaches bash, and readline's line, cursor and history are untouched.
- **Removal before anything else.** The cursor must not move between drawing and removal, so the core removes the toast before it displays any of bash's output, including the echo of a typed key. It is also removed before Chat or the dialog takes the alternate screen, when the terminal's size changes (checked every 100 ms while a toast is shown, as for the dialog), and when the core ends.
  - Messages from bash that display nothing leave it alone.
  - Typed keys are forwarded to bash as usual, neither held nor delayed. Keys in the same read as Enter are still dropped by the dialog.
- **Safety.** The message is made safe like the dialog's text: no characters that could move the cursor, invalid UTF-8 replaced. It is cut one column short of the width, so it never wraps or writes in the last column. With fewer than 2 rows, or no room for any of the message, nothing is shown.

**Limits.** Output that a background job writes while the dialog is open, without ending its line, could leave the cursor elsewhere; bash's own display has the same problem then. A terminal that reflows lines on resize may move the toast before the core sees the new size. The removal then still starts at the row below the cursor, which, with the cursor at the end of the line, holds only the toast.

**Tests.**
- `Toast`: the shades and their deadlines, proportions for another lifetime, a late update, replacement, dismissal, resize, safe text, cutting by characters, and small terminals. A small screen model checks that the toast appears below the prompt in mid-screen and on the last row, and that the screen and cursor are as they were after removal.
- Core: a chosen model shows the toast after the shell's screen is back; it fades through each shade and goes after about two seconds. Keys typed right after Enter reach bash unchanged, and their echo removes the toast first. Esc, a failed save, the cursor inside the line, and output ending a line give no toast. The toast is removed before the alternate screen and when the core ends.
- `Handoff` and the message parser: `;at-end` only on `focused`, and passed on in the grant. With bash 5.2: `Ctrl+B` before Alt+M gives `focused` without it, and `Ctrl+E` gives `;at-end`.
- In a PTY, with the real script: the toast after Enter, removed before the echo of the next key, with the line run as typed. With the cursor inside the line, there is no toast.

### Inline assistance (D-23)

**Revised 2026-12-16 (D-64), built in R1:** one command in place of three, and no cycling. Refinement is built in R2 ([AI interaction model](#ai-interaction-model-d-64)). The history of the decisions below (D-25, D-40, D-43) describes what was decided then.

**The AI shelf (D-64).** Command assistance is inline in every terminal; the [AI shelf](#ai-shelf) never opens for it. Recall (D-47) and placement through `place` are used as before.

**Status.** Decided 2026-12-13, refined the same day. Implemented: the machine fingerprint (row 33), command generation in `ben-ai` (row 34), the AI shortcut with its request (row 29), the thinking line (row 30), placement with the status (row 31), the shortcut list (row 36, D-42), the toggle between the question and its command with the typing effect (row 37, D-43, approved 2026-12-14), the indicator with cycling (row 32, approved 2026-12-14), and the reason when no command can be placed (row 38, CMD-6, approved 2026-12-14). The suggestion keys are D-40; the toggle, which replaced D-40's return to the question with Up and Down, is D-43. Ben is an intelligent Bash shell (D-32): the AI shortcut, Ctrl+] by default (D-42), turns a plain-language request typed at the Bash prompt into a recommended Bash command, placed on that same line. It is command generation, not a conversation. Each request stands alone. It replaces the separate Chat Component, which is deferred. The keys passed the key verification below (D-24) on 2026-12-13. Requirements: ASK, FP, AIR and SUG in REQUIREMENTS.md.

**Interaction.**

```
β ~/projects $ list files by modification date▌                   ← Ctrl+]
β ~/projects $ list files by modification date
  Thinking, please wait...                                         ← Esc cancels
β ~/projects $ ls -lt▌                                             ← typed out, 15 ms a character
  Ctrl+] shows your request · or add a correction, then Ctrl+]     ← Ctrl+]
β ~/projects $ list files by modification date▌                   ← Ctrl+] again: ls -lt; Enter runs it
```

1. The user types at the Bash prompt. Enter submits the line to Bash, as always. The AI shortcut, Ctrl+] by default, sends the line to the AI provider as a request for a command instead (ASK-1).
2. While the request runs, the request stays on Bash's line, `Thinking, please wait...` is shown on the row below the prompt, and every key typed is discarded, Enter included. Esc or the AI shortcut cancels, in every editing mode, and leaves the line as it was (ASK-8, D-26, D-43). Bash and its jobs keep running, and their output keeps being displayed (ASK-5 to ASK-7).
3. The reply holds the one best command, with a short description, or a reason why no command can be given (AIR-1). Bash replaces the request with it, and runs nothing; the command appears as if typed (SUG-12). Ben shows the line of SUG-2 beneath the prompt (SUG-1, D-66).
4. The AI shortcut over the unedited command puts the question back, and over the unedited question the command again, at once and with no request (SUG-10, D-43). Up and Down are Bash's history, unchanged. In emacs mode, Esc cancels and puts the question back (SUG-11). See [Suggestion mode and the original question](#inline-assistance-d-23) below (D-43).
5. The line is ordinary Bash input, which the user edits as usual. Enter removes the indicator at once, and Bash runs the line as the user's own command (SUG-5, SUG-6). Ben never executes it.
6. If no command can be placed, the line is left as it was and a status is shown below the prompt instead (SUG-7). That covers a reply of `unable`, whose reason is wrapped onto at most three rows; a command that fails validation, with what was wrong in Ben's own words (CMD-6); a malformed, refused or cut-off reply; and an error. The cursor is left at the end of the request, where bash moved it for the thinking line (ROADMAP.md, Risks).

**Input routing.** The core owns a small state machine, beside the existing `Handoff` hold. Its decisions are plain state with no I/O, like `Handoff`, `ModelDialog` and `Toast`, so each can be unit-tested; the core does the writes.

| State | Entered on | Keys from the user | Bash output | Left on |
|---|---|---|---|---|
| `Shell` | start; the end of any state below | Forwarded unchanged. The AI shortcut is recognized only at `AtPrompt`, outside a paste, once bash has reported its ask key bound | Displayed | the AI shortcut → `Asking` |
| `Asking` | the AI shortcut, translated and forwarded | Held; for a request, discarded, an Esc or the shortcut among them cancelling it; after a toggle, given back as if just typed; never forwarded otherwise | Displayed | bash's confirmation with the line → `Thinking`; `toggled` → `Shell` (D-43); a decline, a timeout, `start`, or a line that cannot be sent → `Shell`, with a status if the line was refused |
| `Thinking` | a request started on a worker thread | Discarded, Enter included; Esc or the AI shortcut cancels (D-26, D-43) | Displayed, with the thinking line removed first and drawn again after | a reply → `Placing`, or `Shell` with a status; Esc or the shortcut → `Shell` |
| `Placing` | a conditional `place` request sent to bash | Discarded | Displayed; readline's redraw of the new command is typed out (SUG-12) | bash's acknowledgement → `Suggesting`; a refusal or no reply in time → `Shell`, with a status |
| `Suggesting` | the command acknowledged, or a toggle back to it | While the command is still being typed out, a key first shows the rest, and a read holding Enter is discarded (SUG-12). Movement keys, and Esc in vi modes: the line beneath removed and the key forwarded, suggestion mode kept. Esc alone in emacs mode: the ask sequence in its place, so bash toggles back to the question (→ `Shell`). The AI shortcut: translated; bash toggles, or asks about an edited line (→ `Shell` or `Asking`). Up, Down, Enter and any other key: the line beneath is removed and the key forwarded (→ `Shell`) (D-43) | Displayed, after the rest of a command being typed; the line beneath is removed first and drawn again after it while the cursor is at the end of the line | any key but movement keys, `start`, `prompt`, or the AI shortcut → `Shell`; a toggle back to the command → `Suggesting` |

Every path out of `Asking`, `Thinking` and `Placing` ends in `Shell` or `Suggesting`. None of them releases a discarded key, so nothing typed while waiting reaches Bash later (ASK-6, SUG-8).

**The AI shortcut never reaches Bash (D-37, D-42).** Ben recognizes the configured shortcut itself, at `AtPrompt`, outside a paste, once bash has reported its ask binding installed, and never forwards it. It forwards a private multi-byte key sequence instead, bound with `bind -x` to the ask handler in the emacs, vi-insert and vi-command keymaps.
- **The supported shortcuts (D-42)** are `Ctrl+]` (the default, byte `0x1d`), `Ctrl+Space` (NUL), `Ctrl+^` (`0x1e`), and `F2` to `F9` (`ESC O Q` to `ESC O S`, `ESC [15~`, `ESC [17~` to `ESC [20~`). Each arrives whole in one read in every terminal measured, and none contains `CR` or `LF`. Ben recognizes the configured one only whole within a read, and an F key only when it does not follow another `ESC`. Bash binds the same key to the ask handler, so an F key whose bytes arrive apart, within `keyseq-timeout`, reaches the handler, which Ben declines because it holds nothing; the line stays. The measurements and exclusions are under [The shortcut list](#inline-assistance-d-23) below.
- **Ctrl+Space** arrives as one byte, NUL, so it cannot be split across reads. Ben translates it rather than forwarding it because readline loses a NUL typed straight after text (the Ctrl+Space prototype below). No encoding of Ctrl+Space contains `CR` or `LF`, so even one Ben does not recognize cannot run the line (verified, below). In emacs, Ben's binding replaces readline's default `set-mark`. A binding of the user's own for `\C-@`, in any keymap, keeps Ben's off.
- **Alt+Enter, removed by D-42** (history; it was available when configured), arrives as `ESC CR` and is recognized only in one read, then translated the same way. Readline has no binding for that pair, but in vi-insert `ESC` alone is `vi-movement-mode` and `CR` is `accept-line`, so the pair reaching Bash could run the request. Bash therefore also binds `\e\C-m` to the handler, as a safety net. When `ESC` and `CR` arrive in separate reads but within readline's `keyseq-timeout`, readline joins them and calls the handler, which Ben declines because it holds nothing, so the line stays. Reads further apart are a person pressing Escape and then Enter, forwarded as typed, as Bash would see them without Ben. Because some cases could still run the line, D-42 removed it from the supported values.
- **The translation was prototyped** for `Ctrl+Space` (2026-12-12, test-only, bash 5.3.9). Ben replaced the key with `\C-x\C-f` and bash confirmed through `__ben_activate`: 200 of 200 confirmations in each keymap with text typed in the same read, and 800 of 800 under parallel load, with a median of 0.4 ms from the key to the confirmation.
- The same prototype found and fixed one hazard: if Enter and the key arrive in the same read, the command that starts receives the private sequence. So after forwarding a `CR` or `LF` outside a paste, Ben stops translating until bash's next `prompt` message, and the shortcut passes through unchanged. Bash sends no `prompt` message at a continuation prompt, so the AI shortcut is not available there (D-27).
- **The handshake** is the activation handshake (`activate`, `focus`, `focused`), with one change: bash's confirmation carries the line, `line=<hex>;point=<n>`, encoded as `__ben_print_line` encodes it. The D-21 probe showed this reports the exact line with nothing queued behind the key. The handler sends it only after Ben's `focus` answer and only when `read -t 0` finds no queued input. It then moves readline's cursor to the end of the line, so the row below the prompt is free for the thinking line, and returns. Bash is left at its prompt, reading input that Ben no longer forwards.
- **What may be sent.** The line is sent only if it is not empty or only whitespace, is valid UTF-8, is at most 2,000 characters, and holds no control characters, escape sequences or bidirectional formatting (the characters `CommandLine` rejects). Otherwise nothing is sent, the line is kept, and a status says why.

**What is sent, and why it is allowed (ASK-3, SEC-6).** Each request is stateless and holds exactly three things:
1. Ben's fixed command-generation instructions, in `system`;
2. the machine fingerprint (see [Machine fingerprint](#machine-fingerprint-d-33)), as a delimited block in the user message;
3. the submitted line, unchanged, as the request.

It holds nothing else: no earlier requests or replies, no history, output, working directory, environment, or text from any other line. Pressing the AI shortcut on a line the user can see is the explicit authorization to send exactly that line and the documented fingerprint, for that one request. This is the one exception to SEC-6. It revises CHAT-10 and D-10, which made the current command line captured context that only the Context Editor could send. The request type is built only from those three parts, so no other text can be added to it. Conversation memory (D-7) is not used.

**The reply (AIR-1 to AIR-7, AIR-9, D-34; revised 2026-12-16).** One command since R1 (D-64). A structured-output schema, required through `output_config.format`. `result` is one of two objects, told apart by `status`, so neither can carry the other's field:

```json
{ "result": { "status": "success", "commands": [ { "command": "ls -lt", "description": "List files newest first" } ] } }
{ "result": { "status": "unable", "reason": "The request does not contain enough information to generate a command." } }
```

The union is an `anyOf` below the root, as the API documents `anyOf` but not a union at the root. The first schema was one flat object with an optional `reason`, which the API let a success carry; the first real request was refused for it.

Ben validates every reply itself, because the content is untrusted and a schema guarantees neither correctness nor safety:
- `status` is `success` or `unable`, compared exactly.
- On `success`, `commands` holds one to three entries, best first, each with a non-empty `command` and a short `description`, and `reason` is absent.
- On `unable`, `commands` is absent and `reason` is non-empty.
- Anything else is refused whole as a malformed reply. That includes a fourth command and blank or long text, which the schema cannot enforce.
- The stop reason is checked first, as now: `refusal` and `max_tokens` replies are reported, never parsed.
- Each command is then checked as a `CommandLine` (SH-7). A command that fails is not offered and does not count in `<n>`.
- Descriptions and the reason are shown only after the same sanitizing as all AI text, cut to the screen's width.

**One correction attempt (AIR-9).** `AnthropicProvider::generate_commands` answers a malformed reply with one more request: the same user message, with the broken rule and the expected form added to the fixed instructions. The rejected reply is not sent. It is not a loop, and no other failure is retried. The same stop token covers both attempts, so cancelling ends either, and each has the request timeout of its own. A command that fails `CommandLine` is not a broken form and is not retried.

**The thinking line and the indicator** use the Toast's drawing technique, through one class, `LineBelow` (`toast.hpp`): the row below the cursor, saved and restored with `ESC 7` and `ESC 8`, removed before any of Bash's output is displayed, and drawn again afterwards. Both are steady: no animation. The indicator is drawn only while the cursor is where bash left it, at the end of the line, so the row below is free: every forwarded key removes it first, while the cursor is still there, and after a key that moves the cursor it stays away until a cycle or a toggle puts the cursor at the end again. It is not drawn while a command is typed out, a placement is pending, or a toast or status uses the row. The same limits apply: a background job that prints without ending its line can leave the cursor elsewhere. A suggestion's description is not shown, for now (D-25).

**Placement: Bash performs and acknowledges it.** This is the central safety boundary. Ben never types a command and never edits a line that Bash has not confirmed. Placement uses the conditional `place` request designed and probed under D-21:
- Ben writes `place <n> <expiry> <expected line> <command>` to the command pipe and sends the replace trigger key (`\C-x\C-b`). Both texts are hex-encoded; the expiry is the request's deadline in microseconds since the epoch, on the system clock, since bash has no other (`EPOCHREALTIME`; before bash 5.0, whole seconds).
- The handler checks the token; that request `<n>` has not been served (each number is served once, whatever the outcome); the expiry; that no input is queued; and that the line still equals the expected text. The expected text is the request when the first suggestion is placed, and the suggestion being replaced when cycling. Only then does it set `READLINE_LINE` and put the cursor at the end.
- It always replies with the outcome and the line as it leaves it: `placement;request=<n>;outcome=<o>;mode=<emacs|vi>;line=<hex>;point=<n>`, where the outcome is `placed`, `used`, `invalid`, `expired`, `typing` or `changed`. Ben shows the indicator only after an acknowledgement that the command was placed.
- Before sending, Ben requires `AtPrompt`, no `start` since the request was confirmed, no line request pending, and line requests not suspended.
- No reply in time is reported as `Placement not confirmed`, nothing is retried, and line requests are suspended for the session, as they are today.
- **Recall (P4, implemented).** `recall <n> <expiry> <expected line> <request>` is the same request for recall (AIH-12): the same handler, checks and reply, except that `-` stands for an empty expected line or an empty result, and that a placed recall forgets the question and the suggestion instead of recording them, so the AI shortcut over a recalled request is a new request, never a toggle. `place` still refuses `-`, so no suggestion is placed over or as an empty line. Ben builds the request only from a `CommandLine`, or from nothing for the empty line (`LineAccess::start_recall`).

This answers the late-edit limitation of [Readline line access](#readline-line-access): a late trigger finds an expired request, a served number or a different line, and changes nothing.

**Suggestion mode and the original question (D-40, approved 2026-12-13, refined the same day; the return to the question implemented in row 31 and replaced by D-43's toggle; the rest implemented in row 32).** Ctrl+Down and Ctrl+Up cycle, cursor movement keeps the suggestions, editing ends them, the AI shortcut toggles back to the question (D-43), Up and Down are Bash's history, and Esc cancels where the editing mode allows it.
- **Suggestion mode** starts with bash's acknowledgement of the placement, and the line beneath shows it once the command is fully shown (SUG-2). A toggle back to the command resumes it (D-43). Ctrl+Up and Ctrl+Down are not Ben's here: they are forwarded, and end it. Only recall takes them (D-47).
- **Cursor movement keeps suggestion mode; editing ends it.** Movement keys are forwarded unchanged and suggestion mode stays. The movement keys Ben knows (`only_cursor_movement`, `suggestions.hpp`) are Left, Right, Ctrl+Left, Ctrl+Right, Home and End, in their `ESC [` and `ESC O` forms and the `ESC [ n ~` forms of Home and End, in every mode, and in emacs mode also `C-a`, `C-e`, `C-b`, `C-f`, `M-b` and `M-f`; a read of several of them counts too. Any other key may edit the line: Ben forwards it, removes the line beneath and ends suggestion mode. Once the line has changed, it is the user's, and Ben never replaces it.
- **Bash decides what was edited.** Every toggle is conditional on the line still being exactly the command, or for a toggle back, the question; that check, not Ben's list of keys, is what protects an edited line.
- **Output and resizing keep suggestion mode.** Bash's output and a resize remove the line beneath, which is drawn again afterwards, as the thinking line is (D-27), while the cursor is at the end of the line.
- **Up and Down** are Bash's history, unchanged: coming back down to the unfinished line shows it as the user left it, the suggestion, which the AI shortcut still toggles while it is unedited (D-43).
- **Esc after placement differs from Esc while thinking.** While a request is pending, Esc always cancels it, whatever the editing mode (D-26). After placement, in emacs mode, a read of `ESC` alone cancels suggestion mode: Ben forwards the ask sequence in its place, without holding anything, so bash's toggle puts the question back over the unedited suggestion (D-43). Had the line been edited after all, the ask handler's handshake finds no hold and Ben declines it: no request is made. In vi modes Esc keeps its meaning: Ben forwards it, readline leaves insert mode, and suggestion mode stays, since moving to command mode edits nothing, and the AI shortcut puts the question back. Vi motions such as `h`, `w` and `0` cannot be told from typed text, so they end suggestion mode. Bash reports the editing mode (`[[ -o vi ]]`) with each placement acknowledgement.
- Enter, `start`, the next prompt and the AI shortcut end suggestion mode. Nothing is executed, and no toggle sends Enter.

**What readline does.** Investigated 2026-12-13, test-only, for D-40's return to the question, since replaced by D-43; it still describes readline, with bash 5.3.9 in a pseudo-terminal, a temporary home and two history entries, in emacs and vi. A `bind -x` handler replaced `READLINE_LINE` as the `place` handler will.
- Readline keeps the unfinished line only when the user first leaves it. `previous-history` saves the line as it is at that moment, and returning restores that copy. After a placement the copy is the suggestion. So `show me the largest files`, placed as `ls -lS`, then Up and Down, shows `ls -lS` again, in emacs and vi, after one or two steps, and after cycling. Bash does not restore the question by itself.
- Bash makes each replacement of `READLINE_LINE` one undo group. In emacs, `undo` (`C-_`, `C-x C-u`) restores the question, also after Up and Down, one step for each suggestion placed. In vi command mode, `u` did not restore it.
- `M-<` and `M->`, `C-r` cancelled with `C-g`, and vi `k` and `j` behave like the arrows: the suggestion comes back.
- The question never entered the history list, as nothing was executed.
- Not bound, `ESC [1;5A` and `ESC [1;5B` left the line unchanged in emacs and vi.
- In emacs a lone `ESC` is a prefix: another key within `keyseq-timeout` makes it a Meta key.
- Cursor movement versus editing (verified 2026-12-13, the same way, before placement is built). With a suggestion placed, Left, Right, Ctrl+Left, Ctrl+Right, Home and End in every mode, emacs `C-a`, `C-f`, `M-f` and `M-b`, and vi `h`, `0` and `w` after Esc left the line equal to the suggestion; a conditional cycle then replaced the whole command and put the cursor at its end (on its last character in vi command mode). After typing a character, a deletion, or vi `x`, the cycle was refused and the edited line kept.

**D-40's return to the question, replaced (history).** From 2026-12-13 to 2026-12-14 a handler, `__ben_restore`, bound to a private sequence, `\C-x\C-n`, put the question back over the unedited suggestion, and Ben sent that sequence in front of the first Up or Down after a placement, so readline's history showed the question on the way back. D-43 removed the handler, its binding and Ben's restore window: Up and Down are Bash's own again, and the AI shortcut toggles instead.

**The toggle (SUG-10, D-43; row 37).** The AI shortcut moves between the question and its command, without a request.
- The `place` handler keeps, in bash, the line it first replaced (the question), the command it placed last, and which of the two the shortcut last left on the line (`__ben_shown`). Nothing else is stored, nothing is added to history, and bash forgets all three at every prompt.
- The ask handler looks first. If the command is shown and `READLINE_LINE` is exactly the command, it puts the question back; if the question is shown and the line is exactly the question, the command. It puts the cursor at the end, sends `toggled;id=<n>;shown=<question|command>` with the token, and returns without the handshake: nothing is asked of Ben, which has the line only from bash. Any other line, including an edited command or question, makes bash forget all three and start the usual handshake: the line is a new request, whose reply replaces the suggestions.
- So bash's comparison, not Ben's state, decides what is unchanged, whatever was typed. Cursor movement changes nothing, in any mode.
- Ben translates the shortcut and holds the keys typed after it, as for any request. On `toggled`, `Handoff` ends the hold with `resolution::Toggled`, which gives back the held keys and the paste state at the start of the hold. The core handles those keys as if just typed: a second shortcut among them is the shortcut again, and a paste that began among them is still a paste. A `toggled` with no hold of the shortcut ends nothing in `Handoff`. Whichever key caused it, the core takes `shown` from it, before handling any held key: the command resumes suggestion mode, with the indicator, and the question suspends it, so Ctrl+Up and Ctrl+Down are bash's over the question. Bash keeps the command placed last, so after cycling the toggle brings back the one selected (row 32).
- Verified with real bash in every keymap (`line_access_test`, `event_loop_test`): question, command, question, at once and with one request in all; after cursor movement; an edited command sent as a new request; an edited question sent as a new request whose reply then toggles with it; Up and Down unchanged.

**The typing effect (SUG-12, D-43; row 37).** A newly placed command appears as if typed. Animating the line itself was rejected: each prefix would be a line bash holds and could run, and Enter during the effect would run a command not yet seen. Instead:
- Bash places the whole validated command in one acknowledged step, as before. Readline then redraws the line: with bash 5.2 and 5.3, as `\r\e[K`, movement up to the prompt's row where the old line wrapped, the prompt, and the command.
- `TypingEffect` (`toast.hpp`) finds the last copy of the command in that output, writes everything before it at once (which clears the old line and draws the prompt), then the command's characters, a few at a time every 16 ms, then the rest. Each character takes `command-insert-delay-ms`, 15 ms by default (CFG-15); several come in one frame when the delay is shorter than a frame, and 0 means no effect. Characters are never split. The terminal receives exactly readline's bytes, in their order, so readline's state, the cursor and the line are as they would be without the effect, in every editing mode.
- The core expects the redraw from the moment it sends `place` until a key is forwarded, bash refuses or does not confirm the placement, a prompt or `start` arrives, or half a second after the acknowledgement. Output that arrives while the command is being typed is kept and written after it: readline may finish a redraw in a second write.
- A key, a status, a toast, a change of the terminal's size, more than 4 KiB of output waiting or the end of the session first writes the rest at once. The key then acts as usual on the whole command, except that a read holding Enter is discarded with the bell, so a command never runs before it is fully shown.
- No effect for a toggle, for a command of more than 160 characters, or when the command is not in the output in one piece, as when readline wraps it: the output is then written as it comes.

**Limitations (D-40, D-43).**
- An edited suggestion is never replaced: it is the user's line. The shortcut then sends it as a new request.
- The question and its command are kept for the current command line only. After Enter, or at the next prompt, another request is needed.
- After placement, Esc does not cancel in vi modes; the AI shortcut puts the question back. In emacs, an `ESC` typed by hand as a Meta prefix during suggestion mode is taken as the cancel; Alt combinations arrive in one read and are not affected.
- Vi command-mode motions, and emacs movement keys the user has rebound, end suggestion mode, because Ben cannot tell them from editing keys. The line is kept either way, and the toggle still works, since bash compares the line itself.
- While a command is typed out, other output waits for it: at the default delay at most about 2.4 s for the longest command typed out, and at the largest delay up to 160 s, unless a key, a resize or 4 KiB of output ends it.
- Output that a background job prints while a request is pending, such as `(sleep 2; echo hi) &`, can disappear from the screen when the thinking line is drawn again or the placed command is drawn: readline does not know the output moved the cursor, as in Bash without Ben. The output never reaches the line buffer, so the line, the placed command and Bash's state are unaffected. Observed in the row 24 manual check (R7, 2026-12-14) and accepted as a known display limitation; no fix is planned.
- Ctrl+Up and Ctrl+Down, measured 2026-12-13: `ESC [1;5A` and `ESC [1;5B`, each in one read, in xterm 407 (also with `modifyOtherKeys: 2`), Konsole 25.12, `tmux` 3.6 and GNU screen 4.09. `tmux` turns rxvt's `ESC Oa` into that form; `screen` passes it unchanged, and Ben does not accept it. Ctrl+Left and Ctrl+Right were `ESC [1;5D` and `ESC [1;5C`, and Up and Down `ESC [A` and `ESC [B`. On macOS, Ctrl+Up and Ctrl+Down are Mission Control and App Exposé by default, so Ben never receives them: documented, not worked around. In the Visual Studio Code integrated terminal they do nothing in Ben (observed in hands-on testing, 2026-12-14), though they work in another terminal on the same machine; the cause was not measured, and VS Code binds these keys to commands of its own by default. VTE, kitty, Alacritty and WezTerm are unverified.

**Reused.**
- `AnthropicProvider` with its transport, streaming, limits, errors and `stop()`; `SessionProvider` and the worker thread.
- The structured-output machinery and the stop-reason handling; `CommandLine`.
- `LineAccess` and the command pipe; the hold, `PasteTracker` and prompt state; the `Toast` drawing.
- The integration script's token, handshake and keymaps.

What is new in `ben-ai`: a command-generation request and reply, a fixed system prompt, and the schema. They sit beside the deferred chat request as a separate `Provider` method with its own types, stateless, reusing the transport and authentication; the chat path is kept unchanged (D-35, approved).

**Implemented (row 34).**
- `Provider::generate_commands(CommandRequest)` returns a `CommandReplyResult`. `CommandRequest` holds only the line and an `ai::MachineFingerprint`, so nothing else can be attached. `CommandReply` holds the `ReplySource` and a `CommandOutcome`, a `std::variant` of `command_reply::Success` (the commands, each a `CommandSuggestion` of `command` and `description`) and `command_reply::Unable` (the `reason`), so a reply cannot carry both.
- `AnthropicProvider` sends one streaming Messages request through the same private `exchange` as Chat: the key check, `stop`, the transport, the stream limits, the stop-reason check and the key hidden in every error. The body is the model, the limit, `system` with Ben's fixed command-generation instructions, the command schema in `output_config.format`, and one user message of two text blocks: the fingerprint's block from `format_fingerprint`, then the line exactly as given. Two blocks, rather than one delimited text, keep the line from ever being read as part of the fingerprint. A blank line sends nothing. Nothing of an earlier request or reply is kept.
- The reply is checked whole as listed above. In addition, a field the schema does not name, at the top or in a command, is refused, and so is a `reason` on success, even an empty one, and so is a description longer than `kMaxCommandDescriptionCharacters` (256) characters, which the schema's description asks for but cannot enforce.
- `ben-ai` does not judge the commands: `CommandLine` is ben-shell's, and ben-ai never depends on ben-shell. `placeable_suggestions` (`src/ben-shell/src/suggestions.hpp`) checks each command of a success with `CommandLine::create`, in order, and keeps only those that pass, with their descriptions. It places nothing and runs nothing.
- `LocalStandIn` returns two fixed commands, `ls -la` and `pwd`, and sends nothing.
- Tested with a fake transport (TEST-42): the exact request body; the description limit, counted in characters; the line in every form, sent unchanged; the fingerprint, also with unknown facts; requests that keep nothing of earlier ones; nothing sent for a blank line, without a key, or after `stop`; one to three commands accepted in order, and `unable`; every schema violation refused; refused and cut-off replies never parsed; errors without the key; and the `CommandLine` filter.

**Implemented (row 29): the AI shortcut and the request.** Placement and the status came with row 31.
- **Recognition.** `Handoff` (`readline/activation.hpp`) recognizes the configured shortcut as above, by its bytes from the shared list (since D-42; at first NUL for Ctrl+Space and `ESC CR` for Alt+Enter), at `AtPrompt`, outside a paste, after bash's `ask-available`, and not between a forwarded Enter and the next `prompt`. It forwards `kAskSequence` (`\x18\x06`, `\C-x\C-f`) in its place and holds what follows, as for Alt+M. A confirmation for the shortcut must carry the line, and only it may: anything else is discarded as ambiguous.
- **Bash.** `BEN_AI_SHORTCUT`, the key in readline's notation, and `BEN_AI_SHORTCUT_NAME`, its name for the conflict message (since D-42; at first `ctrl-space` or `alt-enter`), are always set by Ben, so an inherited value never chooses, and are read, checked against the forms of the supported keys, and removed before `~/.bashrc` runs. `__ben_install_ask` checks every keymap for a binding of the key, or of `\C-x\C-f` (readline's defaults for the key, `set-mark`, `character-search` and `self-insert`, excepted), binds both to `__ben_ask` in emacs, vi-insert and vi-command, and sends `ask-available`. (From row 31 until D-43 it also checked and bound the restore sequence `\C-x\C-n`.) On a conflict it binds nothing, prints once to the terminal, before the first prompt, `ben: the AI shortcut Ctrl+] is unavailable: your Bash configuration binds \C-] or \C-x\C-f, which it needs. Your bindings are kept. The ai-shortcut setting can choose another key.`, and sends `ask-conflict`. `__ben_ask` first toggles an unedited question or command (D-43, below); otherwise it runs the activation handshake; on `focus`, with nothing queued and a line short enough for a message (8,000 bytes), it moves the cursor to the end of the line and sends `focused;id=n;line=<hex>;point=<n>`, and otherwise `declined`. It never runs anything, and changes the line only for a toggle.
- **The core.** On the confirmation, the held keys are dropped and the line is checked by `check_request_line` (`src/ben-shell/src/request_line.hpp`): not blank, valid UTF-8, at most 2,000 characters, none of the characters `CommandLine` rejects. A line that fails rings the bell and sends nothing. Otherwise `CommandRequest(line, fingerprint)` goes to `Provider::generate_commands` on the core's ask worker, a `std::jthread` of its own; the reply comes back as `event::CommandReply`. Until it does, every key typed is discarded, Enter included, never forwarded or replayed (ASK-6); the paste state still follows the input. The reply's commands that pass `CommandLine` are kept as the outcome (`placeable_suggestions`), and the first is placed (row 31). The provider is always created now, for the shortcut. Since D-42 no key opens the Chat preview.
- **Since rows 30, 31 and 32:** the thinking line and Esc, placement and the status, and the indicator with cycling; see below.
- **Tested.** `Handoff`: translation, every supported shortcut and only the configured one (Alt+Enter only when configured, until D-42), the Enter guard, pastes, split and doubled escapes, a second shortcut while one is held, confirmations that do not match, declines and timeouts. `check_request_line`. The core with a recording provider: the exact line and the session's fingerprint sent, the shortcut never forwarded, keys discarded while pending, each refused line, each outcome and its bell, a conflict. Real bash in a PTY through the core: emacs, vi-insert and vi-command with the text and the key in one read, the line never run and still the user's to run with Enter, Enter right after the key discarded, repeated shortcuts, refused lines kept, a running program and a paste receiving the key unchanged, a user's binding of the key or of the sequence kept and reported, the handler bound in every keymap, a split F key running nothing (Alt+Enter with its safety net until D-42). The script: an unknown `BEN_AI_SHORTCUT` binds nothing, and nothing of the shortcut is exported under `set -a`.

**The shortcut list (D-42), implemented 2026-12-14 (row 36), approved 2026-12-14.**
- **One list.** `kAiShortcuts` in `ben/shell/chat_settings.hpp` holds, for each supported key, its `AiShortcut` value, its name, its bytes and its readline notation, in the order the menu shows them, the default first. Parsing a name (`ai_shortcut_from_name`), the error's list (`ai_shortcut_names`), the menu, the environment passed to Bash and `Handoff`'s recognition all read it. Bash checks `BEN_AI_SHORTCUT` against the same forms before using it in `bind`, so a value that is not one of them binds nothing. There is no general key-mapping framework.
- **Measured** 2026-12-14 (test-only) in xterm, Konsole, `tmux` and `screen` under a virtual X server, with keys sent by key code. Each supported key arrived whole in one read, with the same bytes in every terminal:

| Key | Bytes | Readline default |
|---|---|---|
| `Ctrl+]` | `1d` | emacs `character-search`; vi-insert `self-insert` |
| `Ctrl+Space` | `00` | emacs `set-mark` |
| `Ctrl+^` | `1e` | vi-insert `self-insert` |
| `F2`, `F3`, `F4` | `ESC O Q`, `ESC O R`, `ESC O S` | none |
| `F5` to `F9` | `ESC [15~`, `ESC [17~`, `ESC [18~`, `ESC [19~`, `ESC [20~` | none |

- **VS Code integrated terminal, measured 2026-12-22 (S7, by the developer).** `Ctrl+]` is received: with the `local` provider, a typed request was replaced by its command, the toggle returned the request and the command in turn, and nothing was run. The terminal was identified by `TERM_PROGRAM=vscode`. VS Code 1.151.1 (commit `5333c1dd678257d8b3d71cbd683e0923ad2d3d0d`), as read from the installation that was running; the earlier focus-key measurement below used 1.150. The other keys in the table were not pressed in VS Code.
- **Excluded.** F1 (help in many terminals), F10 (the menu bar), F11 (full screen; Konsole sent nothing), F12 (drop-down terminals), Alt+Enter (`ESC CR` runs the line in vi modes), `Ctrl+\` (SIGQUIT), `Ctrl+_` (readline's undo), Alt with a letter (readline's defaults, and vi splits `ESC` from the letter), and Ctrl+Enter and Shift+Enter (the same bytes as Enter). Unit tests check that no listed key contains Enter, a line feed, or a key that interrupts, suspends or ends input, overlaps Ben's other keys (Alt+M, the arrows, Ctrl+Up and Ctrl+Down, the private sequences) or another listed key, or ends with `ESC`.
- **`ben set ai-shortcut`.** With a value, the value is checked against the list. Without one, on a terminal, the settings file is read first, so a broken file is reported before anything is shown; then a menu titled `AI shortcut (currently <name>)` offers `Use default (Ctrl+])` and `Choose another shortcut...`. The second lists the supported keys, the current one highlighted and marked `(current)`. It reuses Ben Setup's menu (`terminal_menu.hpp`): Up and Down move, Enter chooses and saves, Esc in the list goes back to the first menu (`Esc: back`), and Esc there (`Esc: cancel`) or Ctrl+C saves nothing. Without a terminal, the value is read from standard input, as for the other settings.
- **The Chat preview unhooked.** `Ctrl+]` is no longer bound for Chat, `BEN_CHAT_PREVIEW` and `BEN_ACTIVATION` are gone, and the core no longer creates `ChatPreview` or its question worker. The class, its unit tests and conversation memory in `ben-ai` were removed in Session History P2 (D-44).

**Implemented (row 30): the thinking line and cancelling, approved 2026-12-14.**
- **The thinking line.** `ThinkingLine` (`src/ben-shell/src/toast.hpp`) draws `Thinking, please wait...` on the row below the cursor, steady, with the Toast's technique, cut before the last column, and not at all on a one-row terminal. The core draws it when the request starts. Bash erases the line before the ask handler runs and redraws the prompt and the whole line after it, and that redraw is ordinary output: like all output, it is preceded by removing the thinking line and followed by drawing it again, so the line ends up below the redrawn command line, whichever arrives first. While a request is pending the core reads the terminal's size every 100 ms and draws the line again at a new width; readline's own redraw after the resize is then followed by it again. A reply, an error or a cancel removes it, and so does the end of the session.
- **Esc cancels (D-26).** While a request is pending, a read that ends with `ESC`, outside a paste once the read is taken into account, cancels it in every editing mode: an arrow's or Alt key's bytes do not end with `ESC`, so they are still discarded. Escape is never forwarded. An Escape held with the keys after the shortcut, while bash confirms, cancels the request before anything is sent. The outcome is `Cancelled`; no bell rings; the line is left as it was, with the cursor at its end, where the handler put it; keys reach Bash again at once, and the shortcut works again.
- **Late replies.** Cancelling is immediate. The worker, a `std::jthread`, is asked to stop and moved aside, so the core never waits for it. Its `std::stop_token` goes to `Provider::generate_commands`, which stops the transfer: `AnthropicProvider` combines it with its own `stop` for the transport, which checks it while connecting and waiting, usually within a second; `LocalStandIn` stops waiting at once. A provider that cannot be interrupted still returns eventually: its reply does not match the pending request, so it is ignored, and the worker, which sends its reply last, is joined then. A new request can start meanwhile. When Esc and a reply arrive together, the core handles whichever it receives first: a reply first ends the request, and Esc is then an ordinary key for Bash; Esc first cancels, and the reply is ignored.
- **Tested.** `ThinkingLine`: its drawing, cutting, one-row terminals, removal and redrawing, on a screen model at the middle and the bottom of the screen. ben-ai: a request's own stop sends nothing when stopped first, ends a waiting transfer, and leaves the provider working for the next request; the local stand-in stops waiting. The core with a recording provider: the thinking line shown and removed on success, an error and a timeout; Esc cancelling, stopping the provider, keys forwarded again, no bell; a late reply ignored; a second request started at once while a cancelled one has not returned; repeated cancelling; Esc and a reply queued in each order, and raced 25 times against a real reply, always with one consistent outcome; Esc held while bash confirms; arrows, Alt keys and a paste not cancelling; output removing and redrawing the line; resizes, a one-row terminal and back. Real bash: Esc in emacs, vi-insert and vi-command, nothing run, the shortcut working again on the unchanged line and Enter running it; a resize redrawn by readline with the thinking line after it.

**Implemented (row 31): placement, the status and the return to the question, approved 2026-12-14; the return replaced by the toggle (D-43, row 37).**
- **Placement.** When the reply has a placeable command, the core sends a conditional placement of the first (`LineAccess::start_place`, `src/ben-shell/src/readline/line_access.hpp`) over the line bash confirmed, as above, with a deadline of 2 seconds. It sends it only at `AtPrompt` and only if bash has sent no `prompt` or `start` since it confirmed the request; otherwise nothing is sent and the status says so. Until bash replies, the thinking line stays and every key is still discarded, Escape included, as the placement cannot be taken back. The core never sends Enter, and never another key that submits the line.
- **Bash.** `__ben_place`, reached through the replace key's handler, checks the token, then: the request number is higher than any served (each is served once, whatever the outcome); the fields are well formed; the expiry has not passed; `read -t 0` finds no input queued; and `READLINE_LINE` is exactly the expected text. Only then does it set the line and put the cursor at its end. It keeps the question (`__ben_question`, unless the line it replaced was the last suggestion, as when cycling) and the suggestion (`__ben_suggestion`), and always replies, as above. Readline redraws the line after the handler; the core follows that redraw as output. `__ben_prompt` and `__ben_ask` forget both, and the handlers that assign them turn off automatic export (`set +a`) locally, so nothing of Ben's is exported.
- **Acknowledged.** `placed` removes the thinking line (until D-43 it also opened the restore window). Any other outcome, or no reply within the deadline, removes it, rings the bell and shows the reason; no reply also suspends line requests for the session, as any line request does, and nothing is retried. The core reports how each placement ended (`placement_outcome`: `Placed`, `Refused`, `NotConfirmed` or `NotSent`).
- **The status (SUG-7).** A line that cannot be sent (ASK-4), an error, `unable` with its reason, no placeable command, and a placement that was refused, not confirmed or not sent ring the bell and show one short line beneath the prompt, with the Toast's technique, for 5 seconds. The provider's text is untrusted: what could move the cursor or disguise the text is dropped, and the line is cut to the width. Readline's redraw after bash's handler, and any other output at the prompt, is followed by the status again, until a key is typed or the status fades; a key's echo removes it for good.
- **The restore window (SUG-10 until D-43; removed).** From the acknowledgement until Enter (a read holding `CR` or `LF`), a `prompt` or `start` message, or the AI shortcut, the first Up or Down (`ESC [A`, `ESC OA`, `ESC [B`, `ESC OB`), alone in its read, at `AtPrompt`, outside a paste, is forwarded with `kRestoreSequence` in front, in one write, and closes the window. Every other key is forwarded unchanged and leaves the window open: bash's equality check, not Ben, decides whether the line was edited.
- **Tested.** The placement reply's parser, every outcome and malformed fields. `LineAccess`: the `place` command's fields and expiry, a placement reply ending only a placement and a line reply only a line request, a timeout suspending line requests. Real bash through `LineAccess`: placement in emacs and vi with the cursor at the end; a different line refused and kept; a served, earlier, expired or malformed request refused; queued input refused; a command without the token ignored; the question forgotten at the next prompt. The core with a recording provider: the exact `place` command, the keys sent (`\C-x\C-f`, then `\C-x\C-b`, never Enter); the thinking line kept and keys discarded until the acknowledgement; each status, an untrusted reason made safe; refusals; no acknowledgement reported, not retried, and placement then unavailable; nothing sent after a `prompt` or `start`; the status following output until a key. Real bash through the core, in emacs, vi-insert and vi-command: the first suggestion placed, never run, and Enter running it; keys typed while processing never replayed; the question never in the history. Until D-43 also the restore: its prefix on each arrow form, its window, and Up and Down showing the question; those tests were replaced by the toggle's (row 37).

**Implemented (row 38): why no command could be placed (CMD-6), approved 2026-12-14 with the D-28 safety fixes.**
- **The reason.** `first_rejection` (`suggestions.hpp`) gives the `CommandLineError` of the first command that fails `CommandLine`, and `rejection_reason` turns it into a few words of Ben's own: `is split over several lines` (line feed, carriage return, U+0085, U+2028, U+2029), `contains a control character` (other C0 and C1 controls and DEL), `contains an invisible formatting character` (the bidirectional controls and the byte-order mark), `is too long for the command line`, `is empty`, or `is not valid text`. The status reads `No suggested command could be placed: it …` for one command and `… the first …` for several. Offsets and code points are not shown, and neither is any text of the reply. A reply with no commands keeps the plain status.
- **Execution keys behind the toggle (D-28).** `resolution::Toggled` carries the line bash left (`shown`). Over a restored command, `Core::resolve` removes the execution keys outside a paste from the held keys (`without_execution_keys`, `suggestions.hpp`), rings the bell if any was removed, and handles the rest as typed. The typing effect discards a read with an execution key (`has_execution_key`). Which keys run the line depends on the editing mode bash reported with the last placement; before any, emacs, the wider set. A fresh Enter is forwarded as usual. Tested with a recording provider and with real bash in emacs, vi-insert and vi-command, including the exact Ctrl+] Enter sequence that ran the command before.
- **One toggle answer at a time (D-28).** Bash numbers its activations itself, so a `toggled` message cannot be matched to the key that caused it. Esc in emacs sends the ask sequence without a hold; until bash says `toggled` or `declined`, or a prompt, a command start or 1 second (`kActivationTimeout`) passes, `Core::waiting` is true and every key is discarded. So no AI shortcut reaches bash behind Esc, and its hold can only be ended by its own answer. The AI shortcut's own hold already keeps a second shortcut among its held keys. Tested: the core discarding the shortcut, Enter and text after Esc and replaying nothing, then working again after `toggled`, after `declined`, and after the timeout; real bash with Esc, the shortcut and Enter never running the command.
- **Unchanged.** A reply with some placeable commands offers only those, and says nothing of the rest. The line keeps the question, the bell rings, nothing is placed or run.
- **Tested.** Each error's reason and the first rejection kept; the core with a recording provider: the statuses, and neither the command nor its description on the screen. Real bash: a rejected reply saying why, with the question kept and Enter running only it; the AI shortcut at a continuation prompt in emacs and vi asking nothing (D-27).

**Implemented (row 32): the indicator and cycling, approved 2026-12-14.** Editing a suggestion ending suggestion mode was confirmed as intended.
- **Decisions without I/O** (`suggestions.hpp`): `placeable_suggestion` checks the reply's command as a `CommandLine`; `only_cursor_movement` knows the movement keys above for the editing mode bash reported; `indicator_text` gives the line of SUG-2 with the configured shortcut; `cycle_direction` takes Ctrl+Down and Ctrl+Up, for recall.
- **The core** keeps the command from the reply until a new request, a prompt or a command start, or a placement bash did not make or confirm: whether suggestion mode is on, whether the cursor is still at the end of the line, and the editing mode from the acknowledgement.
- **The line beneath** is a `LineBelow`, updated after every event: drawn when suggestion mode is on, the cursor is at the end of the line, nothing is pending or being typed out, no toast or status is shown, no dialog is open and bash is at its prompt; drawn again at a new width; removed otherwise. A status of more than one row is a `Toast` given a number of lines, wrapped between words.
- **Bash** changes only in the `toggled` message, which now names the line it left.
- **Tested.** The decisions and the core with a recording provider (TEST-38), and real bash in emacs, vi-insert and vi-command: the command placed with its line beneath, never run, the toggle, an edited command, and Esc in emacs. With the AI shelf available: nothing opens it, its keys work while the request is pending, and the reply is placed inline.

**Key verification (D-24), complete 2026-12-13.** No particular terminal is the target: the aim is standard terminal behaviour. The method, planned before the shortcut was chosen, assumed Alt+Enter arrives as `ESC CR`, and Alt+Up and Alt+Down as `ESC [ 1 ; 3 A` and `ESC [ 1 ; 3 B` (xterm's modifier encoding; some terminals send `ESC ESC [ A`). Nothing of this is assumed until it is tested:
- **Terminals.** For each terminal available, record what it sends for each key, in one read or several, with `cat -v` and a recorded PTY session. Note whether the terminal, the desktop or an input method takes the key first: some terminals use Alt+Enter for full screen. Candidates are xterm, GNOME Terminal (VTE), Konsole, kitty, Alacritty and WezTerm, and inside `tmux` and `screen`, as practical. macOS needs "Use Option as Meta" and comes later.
- **Bash and readline.** A test-only PTY probe like the Ctrl+Space prototype, for each encoding found:
  - in emacs, vi-insert and vi-command, alone and after text in the same read;
  - split across reads;
  - inside a paste;
  - while a program runs, where the key must pass through unchanged;
  - with the user's own bindings for the sequences, which must be kept.
  - Above all: in no keymap, split or whole, may the AI shortcut submit the line to Bash.

**Key verification results (Checkpoint 1 and the shortcut comparison, 2026-12-13, test-only).** Measured with bash 5.3.9 in a pseudo-terminal, using a copy of the integration script plus prototype bindings and a model of `Handoff`. Each terminal ran in a private virtual X server with synthetic keys, or headlessly in a pseudo-terminal for the multiplexers. Every run used a temporary home. A line counted as executed if Bash started a command. These results led to D-37: Ctrl+Space is the default AI shortcut, and Alt+Enter is an optional, configured choice.

*What terminals send.* Each key arrived in one read in every measurement.

| Terminal, configuration | Alt+Enter | Alt+Up / Alt+Down | Ctrl+Space |
|---|---|---|---|
| Konsole 25.12, new profile | `ESC CR` | `ESC [1;3A` / `ESC [1;3B` | NUL |
| xterm 407, defaults | nothing: xterm toggles full screen | `ESC [1;3A` / `ESC [1;3B` | NUL |
| xterm, `omitTranslation: fullscreen`, `metaSendsEscape` | `ESC CR` | as above | NUL |
| xterm, `omitTranslation: fullscreen`, 8-bit meta (its built-in default) | `C2 8D` (UTF-8) or `8D` | as above | NUL |
| xterm, `modifyOtherKeys: 2` | `ESC [27;3;13~` | as above | `ESC [27;5;32~` |
| xterm, `formatOtherKeys: 1` (CSI u) | not measured (full screen) | as above | `ESC [32;5u` |
| tmux 3.6 (default, `extended-keys`, `escape-time 0`) | `ESC CR`; CSI u and `modifyOtherKeys` forms become `ESC CR` | unchanged | NUL; CSI u and `modifyOtherKeys` forms become NUL |
| GNU screen 4.09 | `ESC CR`; other forms passed unchanged | unchanged | NUL; other forms passed unchanged |

- In xterm, Alt+keypad-Enter sends a plain `CR`, the same as Enter. Ctrl+Shift+A sends Ctrl+A's byte, and Konsole delivers nothing for it.
- Not measured, because they were not available: GNOME Terminal (VTE), kitty, Alacritty, WezTerm, foot and macOS terminals. To check one by hand: run `od -c`, press the key, then Enter and `Ctrl+D`.

*Readline, with each key forwarded unchanged (no recognition by Ben).*
- `ESC CR` (and `ESC LF`) does nothing in emacs and **executes the line** in vi-insert and vi-command. So does an `ESC` and a `CR` in separate reads, at any gap.
- `8D` in a non-UTF-8 locale executes the line in vi modes: readline's `convert-meta` turns it into `ESC CR`.
- A plain `CR`, such as xterm's Alt+keypad-Enter, executes in every keymap.
- NUL is `set-mark` in emacs and harmless in vi. Its CSI u and `modifyOtherKeys` forms insert stray characters or act as vi commands; the CSI u form ends in vi `u` (undo), which can clear the line. None of them executed the line in any keymap.
- `ESC [1;3A` and `ESC [1;3B` are ignored in emacs. In vi modes they act as vi commands: Alt+Down moves the cursor to the start of the line and leaves vi-command mode. `ESC ESC [A` inserts `[A` in emacs.

*Recognized by Ben.*

| Design | One read, every keymap | Split across reads | After a pending prefix (`C-x`, `ESC`, `C-v`, vi `d` or `f`) | Paste, running program, Enter guard, user bindings |
|---|---|---|---|---|
| Ctrl+Space: NUL translated to the private `\C-x\C-f` | 200 of 200 per keymap, never executed, median 0.4 ms | cannot split: one byte | not confirmed, held keys discarded after 1 s, never executed | as below |
| Alt+Enter translated to `\C-x\C-f` | 200 of 200 per keymap, never executed | **executes in vi modes**, at 2 ms to 600 ms | not confirmed after 1 s, never executed | as below |
| Alt+Enter forwarded, bash binding `\e\C-m` directly (as Alt+M) | 200 of 200 per keymap, never executed | not executed within `keyseq-timeout` (500 ms by default); **executes in vi modes** beyond it, or beyond a user's lower timeout | **executes in emacs** after `C-x`, `ESC` or `C-v` | as below |
| Alt+Enter translated, and bash also binding `\e\C-m` to the handler, which Ben declines when it holds nothing | 100 of 100 per keymap, never executed | not executed within `keyseq-timeout`; **executes in vi modes** beyond it | not confirmed after 1 s, never executed; **executes** when a prefix is followed by a split `ESC` and `CR` | as below |

For every design, a key inside a bracketed paste is inserted as text, not recognized and not executed. A paste followed by the key in the same read is recognized. A running program receives the key's bytes unchanged. With the Enter guard, Enter and the key in one read reach the new program unchanged; without it, the program receives the private sequence. A user's own binding of the key, in `.bashrc` or `.inputrc`, keeps Ben's binding from being installed and still works. Nothing is recognized at a continuation prompt, and nothing is executed there.

*The user's binding in one keymap only.* With a user binding of the key in emacs only, Ben installs nothing. A vi user's Alt+Enter then executes the line, as it does in Bash without Ben. The same Ctrl+Space case does not.

*Conclusions.*
- Ctrl+Space is a single byte, so it cannot be split. No encoding of it contains `CR` or `LF`, so an unrecognized Ctrl+Space never executed the line in any test.
- Alt+Enter has no design that is safe in every case. The best one, translation plus the bash safety binding, still executes after a split longer than `keyseq-timeout`, after a prefix followed by a split, for an unrecognized encoding in vi modes, and for xterm's Alt+keypad-Enter.
- Where a terminal, the desktop or an input method takes a key first, Ben receives nothing and nothing happens; that is documented, not worked around.

Alt+Up and Alt+Down sent `ESC [1;3A` and `ESC [1;3B` in every terminal measured. D-40 replaced them with Ctrl+Up and Ctrl+Down, measured the same way (see [Suggestion mode and the original question](#inline-assistance-d-23)); Alt+Up and Alt+Down are not used.

The probes are test-only and are not part of the repository.

**Safety boundaries.**
- Ben never executes a command and never sends Enter or another key that submits the line (SEC-1, SEC-3). Enter after placement is the user's.
- The AI shortcut, once recognized, is never forwarded to Bash, so the request cannot run as a command; no supported shortcut contains `CR` or `LF`, so no form of it can run the line even unrecognized (ASK-2, D-42).
- A key typed while a request is pending is discarded, never forwarded later (ASK-6).
- Bash performs and acknowledges every replacement, only at its own prompt and only over the line it was expected to replace (SUG-9, SH-8).
- Only the line, the documented fingerprint and fixed instructions are sent (ASK-3, FP).
- AI output stays untrusted: the reply is validated against the schema, commands are `CommandLine`s, and descriptions, reasons and statuses are sanitized (SEC-11, AIR-4 to AIR-6).
- The keys are recognized only at `AtPrompt` outside a paste, so a running program receives them unchanged (SH-4, D-17).

**Tests (planned, with each checkpoint).**
- **Unit tests.**
  - The state machine: every transition; discarded keys never forwarded; a late reply, a late confirmation and a late acknowledgement ignored.
  - The translation and the Enter guard, in `Handoff`.
  - The reply parser against every schema violation.
  - The fingerprint's fields and limits.
- **The `place` handler against real bash** in all three keymaps: each refusal, the acknowledgement, and replayed and expired requests.
- **PTY runs of the core with a recording provider:**
  - the exact request holds only the instructions, the fingerprint and the line, the same on a second request;
  - Enter typed while thinking never runs anything;
  - the line is replaced without running, and cycling wraps;
  - after a placement, the AI shortcut toggles between the question and the unedited command in every keymap, with no request, also after cycling and after cursor movement; an edited command or question is a new request; Up and Down are Bash's history; a new command is typed out, and Enter meanwhile is discarded; an edited suggestion is kept; Esc cancels in emacs and is forwarded in vi; the question never enters history; Ctrl+Up and Ctrl+Down outside suggestion mode, and Ctrl+Left and Ctrl+Right always, reach Bash unchanged (D-40);
  - Enter removes the indicator before Bash's output;
  - the AI shortcut while a program runs reaches the program.

### Machine fingerprint (D-33)

**Purpose.** The AI should write commands for the user's system: the right package manager, the right flags for GNU or BSD tools, the user's Bash features. A small, fixed fingerprint gives it that, and nothing more. It is sent only with a request made with the AI shortcut (ASK-3).

**Fields, exactly** (FP-1). Each is a short string, or `unknown` when it cannot be read.

| Field | Source on Linux | Example |
|---|---|---|
| Operating system | `uname(2)` `sysname`, shown as `Linux` (`Darwin` as `macOS`) | `Linux` |
| Distribution and version | `/etc/os-release`, or `/usr/lib/os-release` if it is missing: `NAME` and `VERSION_ID` only | `Ubuntu 24.04` |
| Kernel version | `uname(2)` `release` | `6.8.0-48-generic` |
| CPU architecture | `uname(2)` `machine` | `x86_64` |
| Bash version | `$BASH_VERSION` of the Bash running inside Ben, reported by the integration script through the authenticated channel | `5.3.9(1)-release` |

CPU model is **not** included: no command Ben generates depends on it, and the architecture covers instruction-set differences. It can be added later only with a stated reason (D-33).

**Never collected or sent** (FP-2): the user name, the host name (`uname`'s `nodename` is never copied out of the structure the call fills), IP addresses or other network details, environment variables, command history, shell output, the working directory, directory contents, and any other `os-release` key.

**Collection** (FP-3, FP-4).
- One `uname(2)` call and one read of a small, fixed file, with no new subprocess.
- The Bash version is the one the user's commands actually run under: the integration script sends `$BASH_VERSION` once, when it starts, in a message carrying the session token (`version=<value>`), and Ben rejects any such message without the token, and any second one. It is not taken from the startup version check, which runs a separate `bash --norc --noprofile` that could differ from the Bash in the session. Until the message arrives, or if it never does, the field is `unknown`; a request is possible only after the first prompt, and the message is sent before it.
- Collected once per Ben session, when the session starts, and reused for every request. None of the fields changes while a session runs, apart from a distribution upgrade or a reboot, after which Ben is restarted anyway.
- `os-release` is parsed as data, never executed. Only the two keys are read, with their shell-style quoting removed; a malformed value (an unterminated quote, text after the closing quote, an unquoted space, quote, backslash, `$` or `` ` ``) leaves its key unread. Only a regular file of at most 64 KiB is read, opened without blocking; the fallback file is read only when the first does not exist.
- Every value is checked the same way, whatever its source. Surrounding spaces and tabs are removed. A value holding any byte outside printable ASCII (0x20 to 0x7E), or nothing at all, becomes `unknown`. A longer value is cut to 64 characters. This is stricter than `CommandLine`, which allows UTF-8 and tabs: none of the five facts needs them. So the block has a bounded size and cannot carry escape sequences or line breaks.
- The integration script sends the version only if it matches `^[[:alnum:]._()+-]{1,64}$`, and before `~/.bashrc` runs, so the user's startup files cannot change it first. Ben checks it again like every other value.

**Form.** Collection, validation and formatting are kept apart:
- Collection, in `ben-shell` (`collect_platform_facts`), fills `ai::MachineFacts`: the raw, unchecked values, each possibly missing. The core receives the Bash version from the integration script.
- Validation is `ai::MachineFingerprint`, a value type in `ben-ai` with exactly the five fields and no free-form map. Its constructor and `set_bash_version` check every value (`ai::fact_value`), so a fingerprint never holds an unchecked one.
- Formatting is `ai::format_fingerprint`, which writes each field by name into the fixed block below. Unit tests check that the block holds exactly the five labelled fields in this order and nothing else, so a sixth field cannot appear without a test failing; the structure's size is not used as a check.

`ben-ai` only validates and formats, so it still depends on neither `ben-shell` nor `ben-data`. The block:

```
System:
OS: Linux
Distribution: Ubuntu 24.04
Kernel: 6.8.0-48-generic
Architecture: x86_64
Bash: 5.3.9(1)-release
```

**Inspectable** (FP-5). The fields are documented here and in README.md, so the user knows what is sent. `ben fingerprint` prints the exact block for the user's machine, through the same `format_fingerprint` a request uses, reading no settings and sending nothing (D-36). Outside a session no Bash is running to report its version, and no Bash is started to ask, so that command shows `Bash: unknown`.

**Status.** Collected, checked and formatted; the core keeps the session's fingerprint and records the Bash version from the first authenticated report. Not yet sent anywhere: the request that carries it is row 34 and the shortcut row 29 in ROADMAP.md.

### Superseded: Ask from Bash and Enter executes (D-21)

**Status: Superseded 2026-12-13 by D-23.** Its two proposals were settled as follows:
- **Ask from Bash: adopted, in a revised form.** The AI shortcut (Ctrl+Space by default under D-37, Ctrl+] since D-42) sends the line, as a request for a command, not a question in a conversation. It is not an opt-in setting, and no Chat screen opens: the request stays on the Bash line.
- **Enter executes: rejected.** Ben never submits a line. Enter remains Bash's own key, pressed by the user on a command placed on the line.

Its Readline primitives are kept: the line reported with the handshake, and the conditional, acknowledged `place` request with its probe results. The text below is kept as the record of that proposal and its probe. Its rules for Ben submitting the line do not apply.

**Original status: Proposed, not Decided.** Nothing here is implemented, and REQUIREMENTS.md and CLAUDE.md are unchanged until the rule changes below are approved. This supersedes the earlier proposal that Space in the chooser places a command. Sending from Bash stays off until its design is approved, and so does execution. The Readline primitives both designs need were probed (below).

**Rules that would change.** Both changes are deliberate, and each needs approval before it becomes Decided:

- **Ask from Bash: a narrow, opt-in authorization exception.** CHAT-3 and CHAT-10 make the current command line captured shell context, sent only through the Context Editor (SEC-6, SEC-7). The exception covers one thing: with `ask-from-bash` turned on in the settings file (off by default), pressing `Ctrl+]` at the Bash prompt sends exactly the editable line, as the user's question, with Ben's fixed instructions, for that one request. Pressing the key on a line the user can see is the authorization. Shell history, output, the working directory and the environment are not included, and all other captured context keeps the review workflow: the Context Editor and the two-step authorization. Affected: CHAT-3, CHAT-10, SEC-6, SEC-12 and CFG-7 (one named opt-in), security principle 4 (type-level authorization), "Opening the Chat Component sends nothing" in [AI Integration](#ai-integration), and the matching CLAUDE.md rule.
- **Enter executes the exact, reviewed command.** SEC-1, SEC-3, SEC-11, SH-5, CMD-2, CMD-3 and CMD-7 say Ben never executes an AI-generated command and never submits the line. Proposed: Ben never executes one on its own; Enter in the focused chooser on a fully reviewed, valid `CommandLine` authorizes running exactly that command once. Scripts (SEC-2) are unchanged. Affected: those requirements, SH-8 (execution as well as placement), security principle 1 (it would become a single, one-use execution path), "The key that accepts a recommendation is not Enter" above, "Ben never runs an AI-suggested command" in [User Interface](#user-interface), the Chat key map, TEST-17 (still true for Ctrl+E), and the matching CLAUDE.md rules. New requirement groups (ASK, EXE) and tests would follow approval.

**Ask from Bash.**
- With `ask-from-bash` on, `Ctrl+]` at the prompt sends the editable line immediately and opens Chat with the request in progress, showing `you: <line>`. No Enter in Chat is needed. An empty or whitespace-only line just opens Chat. Enter in Bash is unchanged. While a foreground program owns the terminal, `Ctrl+]` passes through (D-20).
- **Reading the line without racing.** The activation handler already runs only when Readline reads the key, which proves Bash is at its prompt, and it already sends `focused` only after `read -t 0` finds nothing queued behind the key. With the setting on, `focused` would also carry `line=<hex>;point=<n>`, encoded as `__ben_print_line` encodes them. No separate read request is needed. Ben forwards bytes up to and including the key and holds the rest, which go to Chat's draft on `focused` and are discarded otherwise. They never reach Bash. With the setting off, the handler does not read the line.
- The line is sent only if it can be sent exactly: valid UTF-8, at most 2,000 characters, and no character Chat refuses to show. Otherwise Chat opens, sends nothing and says why.
- Bash receives nothing while Chat is open, so the line and cursor stay as they were if the request fails or the user leaves Chat without choosing. While the question is still on Bash's line, Chat notes that Enter in Bash would run it as a command.

**The chooser.**
- Up/Down and the number keys change the highlight, as now. A command is reviewed when it is entirely visible in the list (label and command, no `(n more lines)`), or once the whole-command view has been scrolled to its last line. Right Arrow shows the whole command and Left Arrow returns to the list, so Enter never switches views.
- The hint reads `Enter executes · Ctrl+E edits.` while the highlighted command is reviewed, and `→ shows the whole command · Ctrl+E edits.` otherwise. Enter on a command not yet reviewed does nothing but say so.
- **Enter** executes the highlighted command once and returns to Bash, so its output shows. **Ctrl+E** puts it on the editable Bash line, runs nothing, and returns to Bash. Space places nothing. `Ctrl+P` stays with Bash and other programs. The three-choice cap, the layout and Page Up/Down stay.
- **Existing text on the line.** If the line still equals the question that was sent, or is empty, either action may replace it. Otherwise Chat shows the text, with control characters made visible, and asks: `r` replaces it, Tab keeps it. The request then replaces the line only if it still equals the confirmed text.

**Executing once.**
- Enter creates an `ExecutionGrant`, a move-only, non-copyable value like `AuthorizedContext`, used up when its request is sent. Ben sends only if: Chat was opened by a confirmed handshake; nothing has been forwarded to Bash since; no `prompt` or `start` message has arrived since; the state is `AtPrompt`; no line request is pending and line requests are not suspended. Ben writes `run <n> <expected line> <command> <expiry>` to the pipe, then sends one trigger key bound to a Readline macro: a `bind -x` handler, then an internal submit key.
- The handler checks the token, that the request number has not been served (each number is served once, whatever the outcome), the expiry, that no input is queued (`read -t 0`) and that the line equals the expected text. Only then does it put the command on the line and bind the internal submit key to `accept-line`; otherwise that key runs a no-op. Either way it replies with the outcome and the line as it leaves it. The key is set back to the no-op at the start of every check and at every prompt. The macro runs from Readline's own buffer, so no typed key can come between the check and the submit.
- **Held or doubled Enter, and extra bytes in the same read.** The first Enter is consumed and the rest of its read dropped. Every key typed while a run or an edit is pending is discarded, never released, which also covers an Enter still queued when Bash confirms. The grant is used up and Bash refuses a request number already served, so nothing runs twice. After `accept-line` the line is empty, so a later Enter submits an empty line, not the command again.
- **Stale prompt.** Any failed check refuses before sending, with `Bash is not at its prompt; nothing ran.` Bash checks again in the handler.
- **Timeout (1 s after the trigger).** Execution may already have happened, so Chat reports `Execution not confirmed. The command may have run; check the terminal before running it again.` Ben never retries. Line requests stay suspended for the session. Ben writes a cancel to the pipe, and the expiry stops a late trigger acting; both are best effort. A late reply or `start` message only updates what Chat reports.
- **Delayed AI reply.** Only the latest question's reply has choices. Choices that arrive after the user left Chat wait until it reopens; running one needs a fresh handshake and a fresh check of the line.
- **Ctrl+E** uses the same handoff with a `place` request and no submit key. A timeout reports `Placement not confirmed`, and line requests stay suspended.

**Open for review.**
- Whether to discard Enter, `Ctrl+J` and `Ctrl+O` for 500 ms after an execution starts, so a held Enter cannot answer the command's own prompt (for example `[Y/n]`). The timer would only end the filtering, never authorize anything.
- If a prompt framework replaces Ben's prompt hook (a known limit of the prompt state), the internal submit key would stay armed after a run until the next check. The design should disarm it as part of the submit itself, and test that case.
- The trigger is sent only at a confirmed prompt. Keys sent while a command runs meet the terminal's own line editing, where `Ctrl+U` erases and `Ctrl+R` reprints (observed in the probe), so keys chosen for the protocol must never be sent outside Readline.

**Probed (bash 5.2.21).** Two `.bashrc` snippets implemented the primitives, using the integration script's token check and command pipe. No network calls.
- **Asking**, in emacs and vi-insert: `focused` carries the exact line (quotes, `$HOME`, `é`, doubled and trailing spaces) and the byte offset of the cursor; a key typed afterwards goes in at the same cursor, so line and cursor were left intact; an empty line reports empty; text queued behind the key is declined; under `cat -v` the key reaches the program and nothing is reported.
- **Conditional submit**, in emacs, vi-insert and vi-command, with a harmless marker command: refused for a different line, another token, an expired request, a cancelled request, a replayed request number and no request, each leaving the line and cursor as typed and running nothing; the trigger with two Enters in the same write refused as queued, with nothing run; success running the marker exactly once; the internal submit key alone afterwards doing nothing; a replay of the served request refused; ten fresh requests giving ten runs. The submit probe passed 20 consecutive runs, and the asking probe 13.
- **Found:** unbinding the internal submit key does not make it inert in vi-insert, where Readline then inserts the prefix's `Ctrl+X` into the line, so disarmed means bound to a no-op. Mutation checks: removing the queued-input, replay, expiry or line check, the disarm at the prompt, or the no-op binding each fails the probe; removing the disarm at the start of each check does not, because the prompt hook already covers it (see the open point above).

## Session History

**Decided 2026-12-14 (D-44 to D-52); planned, not implemented.** Requirements HIST, AIH, CLS and TRB; phases P2 to P8 in [ROADMAP.md](ROADMAP.md#session-history--ai-question-recall-and-shell-execution-tracking-decided-2026-12-14). Two independent histories live in the session's in-memory database: AI History, the requests made with the AI shortcut, and Execution History, the commands the user ran. Neither refers to the other (D-45).

### Components and ownership

- **The core thread (`ben-shell`)** opens the in-memory database at startup (P3) and is its only runtime user, so the database needs no locking and no shared connection. Worker threads (the AI request, the classifier) never touch it: they report results as events, and the core records them. The core writes a request when it is submitted and its outcome when it ends; an execution and its output when the execution ends, in one transaction. `ben-shell` links `ben-data` for this (P3).
- **`ben-data`** holds the schema, the connection and the repositories (free functions taking `Database&`), including eviction and the recall query. It has no threads.
- **`ben-ai`** holds the providers, command generation, the RequestClassifier and the troubleshooting request. It has no SQLite and links neither `ben-shell` nor `ben-data` (enforcement point 3). It sees history only as an `AuthorizedContext`, the text the user was shown and sent (TRB-5, TRB-32).
- **The integration script** reports the submitted line, the start of an execution and its end, each with the session token (see [Execution Capture](#execution-capture)).

### A request made with the AI shortcut

1. On an exactly empty line the shortcut starts recall, and nothing is sent (AIH-5).
2. Otherwise the line is checked as today (ASK-4). The core records the request as `Pending` with the provider and model, and starts the classification worker.
3. The classifier sends its instructions and the line (CLS-2) and returns the classification, or a failure, as an event. On a failure the request is recorded as `Failed` with Ben's message, the line stays, and the status shows the error (CLS-5).
4. The core records the classification and starts the answer:
   - `command_assistance`: `generate_commands`, unchanged (ASK-3); its outcome and suggestions are recorded.
   - `session_troubleshooting`: a troubleshooting request with the line and the fingerprint, and no history.
   - `session_troubleshooting_with_history`: after the Continue/Start new choice where a conversation is active, the core prepares the context from Execution History and shows it with Send, Review and Cancel, Cancel selected (TRB-4, TRB-30). Only Send starts the request, and Start new takes effect then (TRB-33). See [Session history context](#session-history-context-d-75).
5. The thinking line, the discarded keys and cancellation span every step (CLS-8).

From S5, TRB-23 is applied first: a follow-up from shelf focus or from a corrected step skips classification, and while a conversation is active both troubleshooting results continue it. Cancelling records `Cancelled`.

The worker does one step at a time and the core decides the next one, because only the core may read the history (enforcement point 10).

### AI History (D-46)

- **Status.** `Pending`, then exactly one of `Succeeded` (a placeable suggestion, or a troubleshooting explanation), `Unable`, `Failed` or `Cancelled`. `error_message` holds Ben's own words for a failure, as shown in the status, never the reply's text or the key.
- **Response.** `ai_response.text` is the `unable` reason, the troubleshooting explanation, or empty. `ai_suggestion` holds the commands in the reply's order (`position` 1 to 3), with their descriptions and whether each could be placed as a `CommandLine`.
- **Limits.** At most 1,000 requests. After each new request the oldest beyond the limit are deleted, with their timeline entries; responses and suggestions follow by cascade.
- **Recording (P3, implemented).** `SessionHistory` (`src/ben-shell/src/session_history.hpp`) owns the `Database` on the core thread. `Core::start_ask` records the request as `Pending` once the line has passed its checks and a provider is configured, just before the worker starts; a refused line, or a request with no provider, is not recorded. The outcome is recorded when the reply arrives (`Succeeded` when at least one command can be placed; `Failed`, with Ben's message, when none can or the provider failed; `Unable` with its reason), when Esc cancels it (`Cancelled`) or when the worker cannot start (`Failed`). Every suggestion is stored with whether it can be placed. The reply's text is stored with characters `CommandLine` rejects and invalid UTF-8 replaced by U+FFFD. Provider and model are `Anthropic` and the model id, or `Local` and `stand-in`. A database that cannot be opened, or whose read or write fails, makes session history unavailable for the rest of the session (HIST-21, approved 2026-12-14): `SessionHistory::stopped()` turns true and stays true, nothing more is recorded, and recall shows `Session history is unavailable.` A request and the shell never stop for it (SH-9). P5's capture and P7's troubleshooting must check the same state: troubleshooting never uses the part recorded before the failure (TRB-12).
- **Recall query.** Exact duplicates are removed in SQL, keeping each text's most recent occurrence. SQLite compares `TEXT` with the `BINARY` collation by default, so case, punctuation and whitespace all count (AIH-7):

  ```sql
  SELECT request FROM (
      SELECT m.request, si.sequence_number,
             ROW_NUMBER() OVER (PARTITION BY m.request ORDER BY si.sequence_number DESC) AS rn
      FROM message m JOIN shell_interaction si ON si.id = m.interaction_id
      WHERE si.session_id = ?1)
  WHERE rn = 1
  ORDER BY sequence_number DESC;
  ```

  Window functions need SQLite 3.25; the build's SQLite is 3.46. The core reads the list once when recall starts (at most 1,000 requests of at most 2,000 characters) and keeps it until recall ends; no request can be made meanwhile.

### Recall (D-47)

- **Start.** The AI shortcut, recognized whole at the prompt outside a paste, reaches bash's ask handler as today. With `READLINE_LINE` exactly empty, the handler answers that the line is empty instead of sending a request, and the core starts recall by placing the newest request through the acknowledged `place`, conditional on the line still being empty (SUG-9).
- **Browsing.** Ctrl+Up and Ctrl+Down place the next older or newer request, each conditional on the line still being exactly the one shown, as cycling is (D-40). Ctrl+Down on the newest places the empty line and ends recall.
- **Leaving.** Cursor movement keeps recall; any other forwarded key ends it, keeping the text, as an edit ends suggestion mode (SUG-5). The AI shortcut submits the line as a new request.
- **Execution keys (D-54).** Enter, Ctrl+J and, in emacs, Ctrl+O are discarded during recall, as D-28 treats them, with a reminder beneath the prompt naming the AI shortcut (`Press Ctrl+] to ask Ben`).
- **Esc (D-54).** In emacs mode Esc ends recall and restores the line that existed before recall began, which is empty; nothing typed is lost. In vi modes Esc keeps its meaning.
- Recalled text is placed as a `CommandLine`, so a stored request that is not one (it was refused at submission) is skipped. Nothing is added to Bash's history.
- **Implemented (P4).** In `Core` (`src/ben-shell/src/event_loop.hpp`), through the `recall` request above. Choices made in implementation:
  - With no request to recall, the shortcut on an empty line rings the bell and shows `No requests to recall yet.` With the history unavailable (HIST-21), it shows `Session history is unavailable.`
  - Ctrl+Up on the oldest request rings the bell and keeps the line, as Bash's own Up does at the start of its history.
  - The reminder is drawn only while the cursor is still at the end of the line, where bash left it; once a movement key has been forwarded, the row below may be part of the line, so only the bell rings. A read holding an execution key outside a paste is discarded whole, as D-28 discards it.
  - Keys typed while a recall placement awaits bash are discarded with the bell, never silently (AIH-11).
  - The bytes typed behind the shortcut while bash confirms it are dropped, as for a request (ASK-6).
  - Recall, its keys and the placements write nothing to AI History; the shortcut over a recalled request records a new request, as any request.
  - Tests (TEST-51): real bash in emacs, vi insert and vi command mode, with a recording provider; `tmux` and terminals that take Ctrl+Up and Ctrl+Down are left to the manual checks of P8.

### RequestClassifier (D-50)

- A class in `ben-ai` that holds a reference to the session's `Provider` and asks it for a classification through a new `Provider` method beside `generate_commands`, so `AnthropicProvider`'s transport, key, model, streaming and stop are reused, and a recording fake can stand in for tests.
- The request type holds only the line. The structured-outputs schema is an object with one required property, `classification`, an enum of the three names, and no other properties. Ben's own parser accepts exactly that, and maps the name to `enum class RequestKind { CommandAssistance, SessionTroubleshooting, SessionTroubleshootingWithHistory }`. Anything else is a failure naming the rule it broke, never quoting the reply (as AIR-5).
- **Decided (D-55):** a fixed instruction text with one example per class; at most 512 reply tokens (revised 2026-12-15 from 64, which a model's thinking could use up); the least thinking the configured model allows, without changing the model; the local stand-in answers `command_assistance`; strict validation of the three values.
- **Ben Setup (D-53):** once the classifier exists, Setup tests the model with a classification request of a fixed text, and `Provider::reply` is removed.
- **Implemented (P6, 2026-12-14).**
  - `ben-ai` (`ai.hpp`): `enum class RequestKind`, with `to_string` giving the reply's names; `ClassificationRequest`, which holds only the line (a `static_assert` on its size stops the build if a field is added); `ClassificationResult`; the pure virtual `Provider::classify(ClassificationRequest, std::stop_token)` beside `generate_commands`; and `RequestClassifier`, which borrows the session's provider, refuses a blank line with nothing sent, and asks once. `LocalStandIn::classify` answers `command_assistance` at once (D-55).
  - `AnthropicProvider::classify` (`anthropic.cpp`) sends the model, `max_tokens` `kClassificationMaxTokens` (512, D-55), the least thinking the model allows (below), `stream`, the fixed instructions (`kClassificationInstructions`: the three classes, one example each, and `command_assistance` when it is unclear whether the user wants a command or help with a problem), the schema, and one user message holding the line as one text block (CLS-2). It reuses `exchange`: the transport, key handling, limits, errors, `stop` and the provider's `stop()`. The parser accepts exactly an object with the one field `classification` holding one of the three names, compared byte for byte; a field named twice in one object is refused too, because the JSON parser would otherwise keep the last. Each refusal names the rule (`not a JSON object`, `an unknown field`, `no classification`, `an unknown classification`) and never quotes the reply. A refusal, a cut-off and every transport or API error are failures. Nothing is retried.
  - **The core.** `start_ask` records the request and starts a worker that runs only the classification and pushes `event::Classified`. `handle_classified` ignores a cancelled request's result, as `handle_command_reply` does. On a failure it removes the thinking line and shows `The request could not be classified: <reason>` with the bell; the line stays, nothing more is sent, and the request is recorded as `Failed` with that message (CLS-5). Otherwise it records the classification (`SessionHistory::request_classified`, `message.classification`) and starts command generation on a new worker for the same request id, so the thinking line, the discarded keys and Esc or the shortcut cancelling span both steps (CLS-8).
  - **Since AI shelf S5** the two troubleshooting classes are answered in the shelf (CLS-6); before it, every classification was answered with a command (D-66).
  - **Ben Setup** classifies `kTestRequest` (`list the files in this directory`) with `RequestClassifier`; any classification passes (SET-6). `Provider::reply`, `ChatRequest`, `Reply`, `CommandChoice`, `kMaxChoices`, the Chat system prompt, the reply schema and its parser are removed.
  - **Tested:** the exact request bytes, the three names mapped, every malformed, repeated-key, refused and cut-off reply a failure, the stream split at every byte, a blank line sending nothing, no retry, both stops; in the core with a recording provider, classification first with only the line, each class recorded and answered, a failure keeping the line and the shortcut asking again, Esc during classification, and keys discarded across both steps; Setup's exact request.
- **Implemented (D-55, revised 2026-12-15): the least thinking.** `max_tokens` counts the model's thinking as well as the reply, so a classification asks for the least thinking the configured model allows. The table (`kLeastThinking`) matches whole model IDs, after a trailing date such as `-20251101`, so `claude-opus-5` never matches `claude-opus-5-5`. It follows Anthropic's documentation of each model (checked December 15, 2026):
  - `thinking: {"type": "disabled"}`: Claude Haiku 5.5, Claude Opus 5 and Claude Sonnet 5 (accepted at their default effort), and Claude Opus 4.5 to 4.8, Claude Sonnet 4.6 and Claude Haiku 4.5 (which do not think unless asked).
  - `thinking: {"type": "between_tools"}`: Claude Sonnet 5.5, which refuses `disabled`; this is its setting without thinking.
  - `output_config.effort: "low"`: Claude Opus 5.5 and every Claude Fable and Claude Mythos model, whose thinking cannot be turned off. They may still think within the 512 tokens.
  - Any other model gets neither, and thinks as it does by default.
  Command requests are unchanged. Nothing is retried and no other model is used: a classification cut off at the limit fails with `the reply was cut off at its length limit`, and the AI shortcut asks again. Not yet checked against the real API (Ben's tests never contact Anthropic): Ben Setup's model test sends the same request, so a model that refuses a setting, or cannot classify within the limit, shows it there.

### Troubleshooting (D-51)

**The interaction design was settled on 2026-12-15 (D-58, D-59, D-61, D-62), revised by D-64 to D-74, and built in AI shelf S5R and S6 (D-75).** Troubleshooting is shown in the [AI shelf](#ai-shelf) as a bounded conversation. What is decided and built:

- Selection is deterministic, lexical and bounded (D-56, D-75 b): no AI call, no embeddings, at most 64 KiB. An unrelated failure is not included automatically. User and host names are never in the prepared context. With too little history, Ben says so and sends none. Its limits are in [Session history context](#session-history-context-d-75).
- What is shown is exactly what is sent, byte for byte, including after Review. Review works on a copy; the stored history never changes.
- Send, Review and Cancel are one line below the Bash line, with Cancel selected first; the text is read in the viewer. Review opens the user's own editor. Saving never sends.
- The reply is an explanation and at most one proposed step, a command with its description (AIR-8, revised by D-64). Commands go through `CommandLine` and are placed on the Bash line; none is executed.
- No automatic retries; one Send, one request. The one correction attempt resends the same text.

### Security (D-52)

- `PRAGMA secure_delete = ON` when the database opens, so SQLite overwrites deleted content. The database stays in memory and is never written to a file.
- Ben is not made non-dumpable: it keeps the process defaults, as bash does.
- No environment variables are captured, so there is no allowlist.
- Neither classification nor command assistance carries history.

## Execution Capture

### Boundaries (HIST-7)

- **Decided (D-48; P5), revised from the first proposal below:** see [Capture design (D-48)](#capture-design-d-48). The first proposal: Bash emits three token-carrying OSC 7777 messages, similar in spirit to the semantic prompt sequences used by other terminals (OSC 133):

  | Message | Emitted by | Carries | Meaning |
  |---|---|---|---|
  | `prompt` | End of `PROMPT_COMMAND`, appended after the user's own hooks (Phase 1, without fields) | Exit code, working directory (Phase 5) | The previous execution has finished. The shell is at its prompt. |
  | `command` | The Enter key, rebound through a readline macro that first emits `READLINE_LINE` and then runs `accept-line` | Command text | The text the user submitted. |
  | `start` | End of `PS0` (Phase 1) | Start marker | Execution begins. Output from here belongs to the execution. |

- **Settled (D-4, by D-48):** Where the command text comes from. The Enter rebinding records exactly what was typed. It misses history expansion such as `!!`, and has to accumulate continuation lines. The alternative, `history 1` in `PS0`, records the expanded text but gives the wrong command when `HISTCONTROL=ignorespace` drops a command from history. The prototypes combined them.
- **Decided: prompt state.** The core thread tracks `AtPrompt`, `Executing(id)` and `Unknown` (before the first prompt, or after an unexpected sequence). Prompt-only Chat activation, command placement and capture depend on it. Phase 1 must leave the prompt state when Bash accepts a command, without waiting for Phase 5 execution capture. Only token-authenticated messages change it.
- **Decided (Phase 1, task 6, step 1):** a `readline` prompt module holds `PromptState` (`Unknown`, `AtPrompt`, `Executing`; the execution id arrives with Phase 5) and `ShellMessage` (`prompt`, `start`). The core owns the session token, authenticates each payload once, and gives prompt messages to the prompt state and everything else to `LineAccess`. `LineAccess` borrows the token for each request (a `const SessionToken&` that does not outlive the call). Each message sets the state outright, so a missed message is corrected by the next one.
  - The script appends Ben's hook to `PROMPT_COMMAND`: to the array with bash 5.1 and later when the user's is an array, otherwise to the string after a newline, because a `;` join breaks a value that already ends in `;`. The user's hooks run first, in order, and bash restores `$?` afterwards, so `PS1` still sees the last command's status. `PS0` keeps the user's text and adds the `start` hook after it. The tests must check both forms, the ordering and the status.
  - `PasteTracker` follows the bracketed-paste markers (`ESC[200~`, `ESC[201~`) in the user's input, one byte at a time, so a marker split across reads is still recognized. The core feeds it every input chunk and forwards the chunk unchanged. The activation decision is open (SH-4, SH-8).
  - Both hooks start with `declare -F`, so a nested bash that inherits an exported `PROMPT_COMMAND` or `PS0` without Ben's functions does nothing and prints no error.
- **Timing limits of the prompt state:**
  - The state lags bash. After the user presses Enter, `start` arrives slightly later, and until then the state still says `AtPrompt`. Before the first prompt it is `Unknown`. Code that acts on the state must allow for the lag (task 6, later steps).
  - If the user's configuration later replaces `PROMPT_COMMAND` or `PS0`, for example a prompt framework that resets them on each prompt, the messages stop. The state then stays where it was, so gates on `AtPrompt` must fail closed: refuse a placement or activation rather than act on a stale state. Detecting a lost hook is not planned yet.
  - Output that imitates a message changes nothing: it fails authentication (TEST-23).
- **Prototype finding: Readline can recognize the activation key.** (History. `Ctrl+Space` was then the documented default for opening Chat; D-23 superseded it on 2026-12-13, and it is no longer planned.) A `.bashrc` snippet bound the key with `bind -x` to a function that sends an authenticated `activate` message. Because bash decides when it reads the key, the stale-prompt problem (typeahead) does not arise: a key typed ahead during a command is reported at the next prompt, and a key read by a program is never reported.
  - **First with `Ctrl+Space` (NUL),** bound where `\C-@` is unbound or has emacs's default `set-mark`. Observed on bash 5.2.21: NUL at the prompt gives exactly one `activate`, a running program reads NUL itself, NUL inside a bracketed paste gives no `activate`, and a user's own `\C-@` binding is kept. But a NUL that arrives in the same read as text before it is dropped by readline and never reaches the handler, with or without bracketed paste (0 of 10 in a scratch probe, against 10 of 10 for NUL alone or after an arrow key or `Ctrl+A`). The likely cause, inferred from readline's design and not confirmed in its source, is that readline batches typed text and pushes the next key back as pending input, where 0 means "none". Ben cannot avoid this without a timing-dependent wait, and when it happens Ben's hold times out and discards the input that followed.
  - **A second `Ctrl+Space` prototype (2026-12-12, test-only, bash 5.3.9)** found the exact pattern: readline loses the first NUL typed straight after text on each new command line (5 of 5 fresh sessions), and later ones on the same line arrive. Ben recognizing NUL itself and forwarding a private sequence (`\C-x\C-f`) bound to the handler made it reliable in every keymap, with a running program, a paste and the user's own bindings all handled. The work stopped there when D-23 replaced `Ctrl+Space` with inline assistance. The translation technique was reused, and Ctrl+Space became the AI shortcut (D-37; see [Inline assistance](#inline-assistance-d-23)).
  - **Then with `Ctrl+]` (byte `0x1d`),** as an experiment; it is the preview's key. A non-zero byte survives the batching. It replaces only default bindings: `character-search` in emacs and `self-insert` in vi-insert (vi-command leaves it unbound). A binding of the user's own is kept. Tested on bash 5.2.21: the key at the prompt gives exactly one `activate`, `cat -v` receives it as `^]`, it gives no `activate` inside a bracketed paste, a user's macro still runs, and text followed by the key in the same write activates.
- **Prototype finding: focus handoff after `activate`.** Bash keeps reading input as soon as the handler returns, so an `activate` message alone cannot show that bash is still at its prompt when Chat takes focus: probed by hand, `␀echo hi⏎` in one write ran the command right after the activation. A handshake solves this; the design below adopts it.
- **Decided (Phase 1, task 6, preview steps 1 and 2): the activation key, its handoff and a local Chat preview, opt-in.** **Removed in Session History P2 (D-44):** the Chat preview and its conversation memory; the handoff stays, used by inline assistance. **Legacy and experimental since 2026-12-13 (D-23):** the full-screen Chat preview is kept, unchanged and behind `BEN_CHAT_PREVIEW=1`, until D-29 decides what to retain or remove. **Unhooked 2026-12-14 (D-42):** `BEN_CHAT_PREVIEW` and `BEN_ACTIVATION` are removed and no key opens the preview; `Ctrl+]` is the default AI shortcut. The class and its tests are kept. The rest of this entry is its history. Its handoff and handshake are reused by inline assistance. D-20 is unchanged, apart from the preview deviations recorded with it. Only `BEN_CHAT_PREVIEW=1` turns it on: `run` then passes `BEN_ACTIVATION=1` to bash. Otherwise `run` removes any inherited `BEN_ACTIVATION`, so an ordinary launch does not bind the key. Neither variable reaches bash's programs.
  - **Binding.** When Ben passes `BEN_ACTIVATION=1`, the integration script binds `Ctrl+]` with `bind -x` in all three keymaps. It does so only if every keymap has the default binding (`character-search` in emacs, `self-insert` in vi-insert) or none. A binding of the user's own in any keymap keeps the key unbound everywhere. Once bound, the script sends one authenticated `activation-available` message; Ben holds input after the key only once it has received it. `BEN_ACTIVATION` is removed before `~/.bashrc` runs, like Ben's other variables.
  - **Handshake, for activation `n`:**
    1. Ben forwards input up to and including the key and holds everything after it.
    2. The handler sends `activate;id=n` and waits up to 0.5 seconds on the command pipe for `<token> focus n` or `<token> decline n`, skipping lines whose id does not match, such as an answer that came too late for an earlier activation.
    3. On `focus`, the handler checks with `read -t 0` that no input is queued behind the key and sends `focused;id=n`, with `;at-end` added when readline's cursor is at the end of the line (see [Toast](#toast-implemented)). Otherwise, or with no answer in time, it sends `declined;id=n`. It always sends exactly one of the two, then returns.
  - **Where held input goes (`Handoff`).** A pure state machine; the core does the I/O. Held input goes to Chat only on `focused` with the id Ben answered, within one second of the answer. It is discarded, and never forwarded to bash, on:
    - `declined`;
    - no `activate` within one second, or no `focused` within one second of the answer, including a confirmation that arrives after the deadline but before the timeout is checked;
    - `start` before any `activate` (the key went past the prompt);
    - more than 4,096 held bytes. Input is then dropped until the hold would have ended, so the rest of a long paste cannot reach bash either;
    - an ambiguous confirmation: `focused` for another id or with no answer sent, or a second `activate` while one is answered (which is also declined);
    - an answer the core could not write.

    An `activate` while Ben is not holding is declined. Input already forwarded to bash follows normal terminal behaviour.
  - **Tests, on bash 5.2.21,** against the integration script:
    - Text and the key in one write activate, and a confirmed handoff leaves readline at its prompt with the line unchanged. Nothing held runs.
    - With input queued behind the key, `focus` is answered with `declined`, and bash runs the queued input.
    - `start` before `activate` (Enter, then the key) means the key went past the prompt. It stays queued, the next prompt reports it, and Ben, no longer holding, declines.
    - An answer that arrives after bash gave up stays in the pipe, and the next activation skips it.
    - A running program reads the key itself (`cat -v` shows `^]`), and the key inside a bracketed paste gives no `activate`.
    - With bracketed paste disabled, readline does not emit `\e[?2004h`, so a paste arrives as plain keys and `PasteTracker` sees no paste. A pasted `Ctrl+]` after text starts the handoff like a typed one: the text before it stays on the line, and Chat takes the rest of the paste, so nothing pasted after the key runs.
    - A user's own binding is kept, and the key is bound only on request, which programs do not inherit.

    Unit tests of `Handoff` cover each way a hold ends, including a late confirmation, which a bash-level test (bash stopped with `SIGSTOP`) could only reach with a longer answer timeout in bash.
  - **Limits.** That the handler's `read -t 0` sees input queued behind the key was observed on the installed bash; it is not documented, so other versions may differ. A binding the user changes during the session is not detected: Ben would then hold input that no `activate` follows, and discard it after one second. The handler reads the command pipe, so the core must not start a line request while it holds input; the preview starts none.
  - **The core** sends typed bytes through `Handoff` while the shell has focus, writes its answers to the command pipe (`LineAccess::send_answer`), and resolves each hold. Discarded input rings the terminal's bell. On confirmation the Chat preview takes focus with no further keypress, and the held bytes are its first input.
  - **The Chat preview (temporary, opt-in).** Shown on the terminal's alternate screen, so leaving it restores the shell's screen and cursor exactly, and readline's line is untouched because bash received nothing meanwhile. Enter submits the input as a question (see the next item). `Ctrl+]` or Escape returns to the shell, and keys typed after either go to the shell. Other escape sequences, such as Up and Down in the input, are skipped.
  - **Input editing.** The input has a cursor. Typed and pasted text goes in at the cursor; Left and Right move one character, Home and End to either end; Backspace (`0x7f` or `0x08`) deletes the character before the cursor and Delete the one at it. The keys are recognized in the forms terminals send: Left and Right as `ESC [ D`/`C` or `ESC O D`/`C`; Home as `ESC [ H`, `ESC O H`, `ESC [ 1 ~` or `ESC [ 7 ~`; End as `ESC [ F`, `ESC O F`, `ESC [ 4 ~` or `ESC [ 8 ~`; Delete as `ESC [ 3 ~`. With modifiers, or inside a bracketed paste, they do nothing. A character is one code point and takes one column. The cursor is a byte offset into the UTF-8 text; `std::string` does not stop it from landing inside a character, so it only ever moves by whole characters and only whole encoded characters are inserted, and the draft never holds a broken character. The draft and its cursor are kept while the choices have focus. A line longer than the screen scrolls sideways only as far as needed to keep the cursor in view; with the cursor at the end, the line is drawn exactly as before editing existed. Tests: movement past characters of 1 to 4 bytes, deletion at both ends, the keys split across reads, with modifiers and inside a paste, the draft and cursor kept across the list, the 2,000-character limit with the cursor in the middle, sideways scrolling, and, against real bash, a question edited with every key reaching the provider exactly and never reaching bash. An arrow key starts with the same byte as Escape (ESC), so an ESC at the end of a read becomes the Escape key only if nothing follows within 100 ms; until then, the next read continues the sequence, so one split across reads is still recognized. Inside a bracketed paste, ESC never closes Chat. The conversation and an unsent draft are kept when Chat closes. Tests: Escape alone closes Chat and returns to the same line and cursor; an arrow key split across two reads leaves Chat open; an ESC that arrives at the end of a read inside a paste does not close it; and the conversation and draft are there when Chat is reopened. Only characters `CommandLine` accepts are kept, so typed or pasted text cannot carry control characters, escape sequences or bidirectional formatting onto the screen. Inside a bracketed paste, line breaks and tabs become spaces, so a paste never submits. Questions and replies are kept for the session; at most 200 lines, each question up to 2,000 characters. Bash's output while the preview is shown is kept, up to 1 MiB, and displayed when it closes; beyond that the preview closes. The screen is redrawn only on input, so a resize shows on the next key. Wide characters are counted as one column.
  - **Questions and a local stand-in provider (preview step 3).** Enter submits one question. Chat keeps the text as `you: …`, shows `Waiting for a reply...`, and stays open and editable; Enter does not submit again until the reply arrives. The core sends the question to a provider on its own worker thread, which sends the reply back as an event, so the core never waits. A reply is matched to the pending question by number, and Chat keeps it while hidden, so a reply that arrives after returning to the shell is shown when Chat is opened again. In the preview the provider is `ben::ai::LocalStandIn` (implemented): after about a second it answers `You asked: …`, labelled `ben (local stand-in, nothing was sent)`. The label comes from the reply's `ReplySource`, not from its text. Replies are untrusted: each line break starts a new line, characters `CommandLine` rejects are dropped, long lines wrap to the screen's width, and at most 16,000 characters are shown.
    - **Only the submitted text is sent (CHAT-2, CHAT-3).** `ben::ai::ChatRequest` (implemented) has a single field, the message, so shell history, the command line, the working directory and the environment cannot be added. Earlier questions and replies are not sent either. No network, credentials or API calls are involved.
    - **Tests** run the core and bash in a PTY with a provider that records each request and holds its reply until released: while it waits, Chat shows the waiting line and takes typing, and Enter sends nothing more; after release the labelled reply appears; the provider received exactly one request holding exactly the submitted text, not the shell line; and the shell line and cursor are unchanged afterwards.
  - **A first Anthropic reply (preview step 4).** `ben::ai::AnthropicProvider` (`src/ben-ai/include/ben/anthropic.hpp`, implemented) answers, unless `provider = "local"` is saved in the settings file, which selects the stand-in for testing. The provider, model and key come from the settings checked at launch (see "Configuration"). Each `Provider` reports its `ReplySource`, so Chat's title names the provider and model before anything is submitted (`questions are sent to Anthropic (claude-haiku-5-5).`), the waiting line reads `Sending your question to Anthropic...`, and the reply is labelled `claude (Anthropic, <model>)`.
    - **The request** is one streaming `POST` to `/v1/messages` with `x-api-key`, `anthropic-version: 2026-10-21` and a body of `model`, `max_tokens`, `stream: true`, `system` and `messages`: the conversation's earlier turns, then one user message holding exactly the submitted text (see [Conversation history and retransmission](#conversation-history-and-retransmission-d-7-deferred)). `system` is Ben's fixed prompt (`kSystemPrompt` in `ben-ai`), the same for every request and not a setting. There is no shell context or `tools` field (CHAT-2, CHAT-3, SEC-4). Fake-transport tests check the whole body, with and without earlier turns, the prompt word for word, and the question unchanged. The event stream is read line by line: `text_delta` text is collected, thinking and `ping` events are skipped, `error` events become an error, and the stop reason decides the result (`refusal` is reported as declined; `max_tokens` is reported as cut off, and none of the incomplete text is kept). Nothing is retried. The body is serialized with its keys in byte order and without spaces; text that is not UTF-8 is sent with replacement characters. Event and reply JSON is refused when it starts with a byte order mark or nests arrays and objects more than 127 deep.
    - **Credentials.** The key comes from the OS credential store (see "Configuration"). With Anthropic selected, bash does not inherit `ANTHROPIC_API_KEY` from Ben's environment. `ApiKey`'s printed form (`ApiKey(hidden)`, implemented) hides it, and it is replaced by `[API key]` in every error message. The provider still refuses to send without a key (`ANTHROPIC_API_KEY is not set; nothing was sent`), although a launch requires one.
    - **Limits (D-12, decided 2026-12-09).** The model saved as `default-model` (letters, digits, `-`, `.` and `_` only, since it is shown; there is no built-in default); replies of at most 2,048 tokens; 10 s to connect, 60 s without data, and 120 s for the whole request. libcurl enforces the connect and overall limits (`CURLOPT_CONNECTTIMEOUT_MS`, `CURLOPT_TIMEOUT_MS`). The 60 s limit is a per-read limit, not a minimum speed: the transfer's progress callback ends it once nothing has been sent or received for 60 s. libcurl calls it about once a second while idle, so the limit can be reached up to about a second late. The stream reader also checks the overall deadline on every piece of data and before every line, so neither keep-alive events nor a line that never ends keep a request open; whichever check sees the deadline first reports it (`Anthropic took too long to reply`, or `the reply from Anthropic was interrupted: timeout: global`). Stream lines are limited to 1 MiB, with their line feed, and reply text to 256 KiB. An error response is read up to 1 MiB. API messages are cut to 200 characters.
    - **Errors** are shown as `ben: no reply (…)`: a rejected key (401, 403), rate limiting or overload (429, 5xx), a refused request with the API's short message (other statuses), a connection failure, an error event, a refusal, or a stream that ended early. Connection failures name their cause in fixed words: `timeout: connect`, `timeout: per read`, `timeout: global`, `host not found`, `Peer disconnected` (during the body; `io: Peer disconnected` before any response), or an operating system error as `io: <description> (os error <number>)`. Other failures, such as a malformed response or a TLS error, use libcurl's description.
    - **Transport.** `ben-ai`'s private `Transport` interface (`src/transport.hpp`) is the HTTP seam: `CurlTransport` is the real one, and tests use a recording fake. Each request has its own libcurl handle, owned by `std::unique_ptr` with a custom deleter, so concurrent requests share nothing and every path releases it; `curl_global_init` runs once (`std::call_once`). HTTPS only (`CURLOPT_PROTOCOLS_STR`), HTTP/1.1, no redirects, no compression, no `Expect: 100-continue`, `CURLOPT_NOSIGNAL` for worker threads, and certificates checked against the system's store. libcurl's verbose output stays off, so headers and bodies are never logged. A request prints without its header values or body. Proxies from the environment (`https_proxy`, `no_proxy`) are honoured.
    - **Shutdown (Decided in the Chat milestone).** `reply` can block for up to 120 s, and the core joins Chat's worker thread when it ends. `AnthropicProvider::stop()` ends that wait: it owns a `std::stop_source`, and each transfer gets its own copy of the `std::stop_token` through the private `Transport::post`, so nothing borrowed from the provider can dangle. `CurlTransport` checks the token before connecting, in libcurl's progress callback (about once a second, while connecting and while waiting) and as data arrives. A stop is permanent and safe from any thread, a second call does nothing more, and a later `reply` returns an error without touching the transport. The `Provider` interface is unchanged: `run` holds the concrete provider in `SessionProvider` (none without the preview; the stand-in or Anthropic, as the settings say). In `relay`, the provider, the event queue, the core, a `ProviderShutdown` guard, the reader threads and the guard that closes the queue are declared in that order, so destruction runs in reverse on every path: the queue closes and the readers stop, `stop()` runs, the core restores the shell's screen and joins a worker that is already returning, and the queue and then the provider are destroyed. C++ enforces none of this; the declaration order does, and a comment in `relay` records it. The local stand-in is not stopped and finishes its one-second pause. Tests: loopback stops before connecting, while connecting, while waiting and while streaming, each ending within about a second; `stop()` twice on a server that never answers, after which nothing more is sent; and `SIGTERM` and `SIGHUP` with a reply pending, ending with status 0, the terminal restored and no files left.
    - **Tests** use a fake transport, never the network: the exact URL, headers and body for a question holding quotes, a line break and a backslash; collected text with thinking and keep-alive events skipped; a cut-off reply; each error, none showing the key; keep-alive events past the deadline; and no request without a key.
  - **Command chooser (preview step 5, Phase 4 first step).** A reply's `choices` are listed below its explanation, numbered, each label with its command beneath. The local stand-in offers two fixed choices (`pwd`, `ls -la`) so the chooser can be tried without the API. Tab moves between the input and the list, only when there are choices. In the list, Up and Down (`ESC [ A`/`B`, or `ESC O A`/`B`; not with modifiers) move the highlight, and `1` to `3` jump to a choice. Labels wrap at spaces, lined up under their first words. Commands are shown as their exact `CommandLine` text, broken only at the screen's edge, so no character, space included, is added, dropped or moved; in the list a command shows at most three lines, the last replaced by `(<n> more lines)` when it is longer. A command that fails validation is listed as `(cannot be placed: <reason>)` (CMD-6). The key hints always show in full, wrapped onto as many rows as they need, leaving at least one row for content. While the list has focus, the input line is hidden and its draft kept, the hints read `Up/Down or 1-3 highlight, Enter shows the whole command, Tab returns to the input.`, the cursor sits on the highlighted choice's label, and the screen shows the newest lines unless that label would be above them, when it shows from the label on. That rule is applied at every redraw, so Up, Down and number keys all bring the choice into view.
  - **Command view.** Enter in the list shows the highlighted choice whole: `Choice <n> of <m>: <label>`, `Exact command:`, the command broken only at the edge, and `Bash placement is off in this preview.`, or for an invalid choice `Cannot be placed: <reason>.` The heading is kept short so the command starts in view on a small screen. Up and Down scroll a line at a time; when it does not fit, the last row reads `Lines <a>-<b> of <n>.` `render` is non-const only to keep the scroll position within the command's lines, which depend on the width, so Down past the end does not need extra Up presses. Enter returns to the list and Tab to the input with its draft. Page Up and Page Down do nothing here.
  - **Page Up and Page Down** (`ESC [ 5 ~`, `ESC [ 6 ~`; not with modifiers, and not F5's `ESC [ 15 ~`) scroll the conversation, in the input and the list, by a screen less one line kept for context. They never change the highlighted choice or the draft. While paged, the last content row reads `Lines <a>-<b> of <n>.`, and in the list the cursor sits on the highlighted choice if it is in view, otherwise on the first row. Up, Down or a number key in the list, Tab into the list, a new question and a reply return to the usual view: the newest lines, or from the highlighted choice. Page Down at the newest lines does nothing. They only work when the conversation does not fit. Several presses in one read, as when the key is held, each move a page. The key hints mention them and stay visible. Words that end exactly at the screen's edge stay on that line when wrapped.
  - Tab brings back the input with its draft. In the input, numbers, arrows and Enter behave as before. Other keys, including `Ctrl+P`, do nothing in the list. A new question clears the choices. Nothing is ever sent to Bash from the list.
    - **Tests:** the reply schema in the exact request; a reply's JSON streamed in pieces becoming the explanation and the choices; a command in the explanation, even in a code block, never becoming a choice; the choice guidance in the schema's descriptions; at most three choices, kept by the reply parser and again by Chat whichever provider sent them; malformed, incomplete or cut-off replies refused whole. In Chat: Tab with no choices; numbers as text in the input and as jumps in the list; Up and Down within bounds, application-mode Up, and a modified arrow ignored; `Ctrl+P` and text ignored in the list; the prompt hidden in the list and the draft back after Tab; the highlighted choice kept in view on an 8-row screen, with the cursor on it; Enter on a valid choice showing its command and submitting nothing; an invalid choice showing its reason. On a 30 by 12 screen with three long choices: every hint row shown, in the input and the list; Down, Up and `3` each bringing the highlighted label into view with the cursor on it; the last label wrapped under its first words; a long command listed as two lines and `(5 more lines)`, with a doubled space kept at the edge; Enter opening the command with its start in view; the command's lines, read in order, exactly the command; Down scrolling a line at a time with the position row correct, stopping at the end, and Up moving back at once; Tab returning to the untouched draft with nothing submitted. On a 40 by 12 screen with a 20-line answer and three choices: Page Down at the newest lines doing nothing; Page Up in the input showing the position row with the draft kept; Tab opening the list on its choice; ten Page Ups in one read reaching the question, with the highlight unchanged and out of view and the cursor on the first row; Page Down a screen less one line at a time, stopping at the end; `3`, Up and Down each bringing the choice back after paging; modified Page keys and F5 ignored; Page keys ignored in the command view; the draft back after Tab; a new question and a reply returning to the newest lines; the hints shown on every screen.
  - **Restoring the terminal.** If the core ends while the preview is shown (bash exits, `SIGTERM`, `SIGHUP`, an error, or an exception that unwinds), the core's destructor leaves the alternate screen; `run` then restores the terminal's mode.
  - **Known limits of the preview.** It had to be turned on with `BEN_CHAT_PREVIEW=1`, and its key was `Ctrl+]`; since D-42 nothing opens it. Placing a command in Bash is off. Earlier questions and replies are sent with each question (Checkpoint 1, below), kept in memory only: nothing is stored, and there is no key yet for a new conversation or to clear it. There is no key to cancel a request; leaving Chat does not cancel it. The waiting line does not animate. The screen is redrawn only on input or a reply, so a resize shows on the next key. Wide characters, such as CJK and emoji, are counted as one column, so lines holding them can be drawn too long and the input's cursor can drift. A failed connection names its cause in libcurl's words (`host not found`).
  - **Tests:** with the core and bash in a PTY, a key, text and Enter in one read become a Chat message, a message typed in Chat stays there, `Ctrl+]` returns to the same line and cursor, nothing typed for Chat runs in bash, and ending while Chat is shown restores the screen. With bash stopped, the hold times out, the bell rings, held input never reaches bash, and Chat never opens. With the real executable in a PTY: the screen and terminal mode restored on `SIGTERM`, and the key unbound without `BEN_CHAT_PREVIEW=1`.
- **Settled (D-48):** Phase 5's `prompt` message carries the exit code, but the appended hook runs after the user's hooks have changed `$?`. A small status hook placed first in `PROMPT_COMMAND` saves `$?` and `PIPESTATUS` (P1: correct with string and array forms and with user hooks that change `$?`). Placing it first is superseded by the P5 findings below, which place the capture last.
- **Decided (P5, 2026-12-15): what the user's hooks see after the status hook.** P1 checked what Ben records, not what the user's hooks see after it. Run first as P1 wrote it, the hook gives them `$?` 0 and `PIPESTATUS` 0. Approved 2026-12-15: an array `PROMPT_COMMAND` with Ben's capture as its last element (Option A); the alias replay (Option B) is rejected; an exported string stays an exported string, and bash 4.4 and 5.0 keep the string form, with the status recorded as unknown. Implemented as described in [Capture design (D-48)](#capture-design-d-48). Findings, all test-only:
  - **Why it works.** Bash runs each element of an array `PROMPT_COMMAND` on its own (`execute_array_command`, from bash 5.1), and saves and restores `$?`, `PIPESTATUS` and `$_` around each one (`execute_variable_command`). Every element therefore sees the values the command left, wherever it stands. Read in the sources of bash 5.1.16 and 5.2.37, and measured. Bash copies the array before running it, so a change made during a prompt applies from the next one, and empty elements are skipped. Any command, function or `eval` that runs leaves `PIPESTATUS` with one value, so the capture is read while bash expands its element's first command: `__ben_raw_status=$? __ben_raw_pipestatus=${PIPESTATUS[*]}; …`.
  - **Measured.** Bash 5.1.16 and 5.2.37 (built from GNU's signed sources with their patches) and 5.3.9, each in a PTY, in four forms (a string, an exported string, an array, unset), with Ben's element first and last, each compared line by line with the same session without Ben. 38 prompts of statuses: single commands, pipelines of up to ten, `!`, `pipefail`, Ctrl+C on a command and at an empty prompt, Ctrl+Z, background jobs, `while`, command substitution, an ERR trap with and without `set -E`, `set -u`, `expand_aliases` off. Then later changes: string appends (`+=$'\n'…`, `"$PROMPT_COMMAND; …"`), a prepend (`"…; $PROMPT_COMMAND"`), replacing the string, appending an element, replacing the whole array, `unset`, `export` after start, a child process and a nested interactive bash. In all 24 runs with Ben, Ben's record equalled the user's hook's view at every prompt.
  - **Placement: last, not first.** As element 0, Ben's element is what the common string idioms change, because a scalar reference or assignment to an array means element 0: text appended with `+=` or `"$PROMPT_COMMAND; …"` joins Ben's element, after the capture, and sees `$?` and `$_` changed by it; a prepended command runs before the capture, so Ben records its status; and `PROMPT_COMMAND=…` deletes the capture. As the last element, with the user's string kept as element 0, every one of those idioms changes only the user's own element, and the user's hooks saw exactly what they saw without Ben in every case above: their output, `$?`, `PIPESTATUS`, `$_`, and `$PROMPT_COMMAND` read as a string. Revised proposal: Ben's capture and its `prompt` report as the last element. An unset `PROMPT_COMMAND` becomes an empty element 0, so a later `PROMPT_COMMAND=…` still fills element 0. Ben's element already sits last for users with an array today.
  - **Limits, accepted 2026-12-15 (the export and bash 4.4 and 5.0 resolved as below):**
    - *Export.* Bash cannot export an array. An exported string `PROMPT_COMMAND` would keep its export attribute but leave the environment, so it is not converted: it stays an exported string, with Ben's hook joined to it, and Ben records the status as unknown. An `export PROMPT_COMMAND` after Ben started with an array has no effect. Measured in all three versions.
    - *Visible as an array.* `${#PROMPT_COMMAND[@]}` counts one more element (two for an unset `PROMPT_COMMAND`), `declare -p` shows `declare -a`, and `${PROMPT_COMMAND+set}` is true where it was unset.
    - *Removed by replacement.* `PROMPT_COMMAND=(…)` or `unset PROMPT_COMMAND` removes Ben's element, as it already removes the `prompt` hook today. Ben then records nothing more (fail closed, as "A framework that rebuilds `PROMPT_COMMAND`" below).
    - *Bash 4.4 and 5.0.* They run only element 0 of an array, so `PROMPT_COMMAND` stays a string, with Ben's hook joined to it. The status is known only when Ben's hook is all of `PROMPT_COMMAND`; after the user's hooks it is recorded as unknown.
    - *Read-only.* A `PROMPT_COMMAND` the user made read-only cannot be converted (not measured).
  - Cost: the capture itself is two assignments; the history state in the `prompt` and `start` reports costs one `od` pipeline each (below). No alias, trap or change to `PS1` beyond Ben's mark.
  - **Rejected (2026-12-15): the replay (Option B)**, which kept a string but approximated `PIPESTATUS` after Ctrl+Z and with `expand_aliases` off, left an alias in the session and forked once per pipeline element.
- **Known limits (HIST-8), documented and accepted:**
  - Nested shells, `ssh` and `sudo -s` do not run Ben's integration. Everything inside them is one long execution of the outer command.
  - Output from background jobs that arrives while the shell is at its prompt belongs to no execution. It is displayed and not stored. Output while a command runs and a background job exists may be mixed in: the output is marked uncertain (HIST-18).
  - Commands run with `source` or from a script are part of the execution that ran them.
  - Standard output and standard error arrive merged through the PTY.

### Capture design (D-48)

**Decided 2026-12-14 after the P1 and P1b prototypes (test-only, bash 5.2 and 5.3); built in P5 under the mandatory safeguards below.**

- **The command text is Bash's own history entry.** `PS0` runs `history 1` and sends the entry number and text with `start`. Ben compares them with the last entry it knows, taken as a baseline at the first prompt, because the first `history 1` may return the last line of `HISTFILE`. Measured to work: ordinary commands, `!!` (expanded), multiline commands (joined by `;` under `cmdhist`, with newlines under `lithist`), builtins such as `cd` (working directory before and after), the exit status and `PIPESTATUS` with the status hook first, user hooks in string and array form that change `$?`, empty lines and Ctrl+C (no `start`), and a full `HISTSIZE` (numbers keep increasing). `history 1` alone fails under `ignoredups` and `ignoreboth`, where a repeat cannot be told from an `ignorespace` exclusion, and under `erasedups`, where the number can go back. No other source of the line exists: `BASH_COMMAND` in `PS0` is the hook itself, and `\!` and `\#` give numbers only.
- **The execution keys report the submitted line (R3).** Enter and Ctrl+J in every keymap, and Ctrl+O in emacs, are bound to a macro (in P5, `"\C-x\C-n\C-x\C-p"`; see Implemented, below): a `bind -x` handler that reports `READLINE_LINE` with the session token, then the key's own command (`accept-line` or `operate-and-get-next`). Each is installed only where `bind -m <map> -p` shows readline's default binding; a key the user has bound is left alone, and executions run with it are decided from history alone. Each Enter redraws the line once, identically.
- **Decision rule.** Bash's history advanced (the entry number or text differs from the last known): record the entry. Otherwise, if the reported line equals the last entry, history is on (`[[ -o history ]]`), `HISTCONTROL` holds `ignoredups`, `ignoreboth` or `erasedups`, and `HISTCONTROL` and `HISTIGNORE` are unchanged since the last recorded execution: record a repeat. Otherwise: omit the execution entirely (HIST-13, HIST-14). The last two conditions close a hole the first prototype had: a private `set +o history` or a `HISTIGNORE` change followed by a repeat.
- **Measured with R3:** Enter, Ctrl+J and Ctrl+O; emacs, vi-insert and vi-command; repeats under `ignoreboth` recorded; private commands omitted, including a private line equal to the last entry; `HISTIGNORE`; history off; `erasedups`; multiline commands; pastes; typeahead; reverse search; a custom binding skipped. Ctrl+C with a line in the same read is discarded by bash itself, as without Ben.
- **Rejected:** the DEBUG trap: it sees each simple command, not the line; it loses the leading space that `ignorespace` depends on; and it conflicts with users' own traps.
- **Mandatory safeguards (D-48), resolved in P5 before anything else:**
  - The report must never fire in a program that uses readline (`read -e`), where redirected output could carry the token into a file. The prototype's guard compares the command number (`\#`, expanded with `${n@P}`) with the value saved at the prompt; it is off by one at a session's first prompt, which must be fixed (HIST-16). Resolved in P5 with a flag instead, and every report is sent only to Ben's terminal (see Implemented, below).
  - User bindings of the execution keys are kept; D-28's handling of execution keys is unchanged.
  - Capture fails closed whenever eligibility cannot be determined.
  - Tests cover Enter, Ctrl+J, Ctrl+O, emacs and vi, multiline commands, pastes, exclusions and readline programs (TEST-52 to TEST-54).
  - A security or behaviour regression found in production that the prototypes did not show stops the work and is reported; these requirements are never weakened to proceed.
- **Rare omissions, accepted (fail closed):** `!!` repeating the previous command under `ignoredups`; a duplicate multiline command that bash drops; a duplicate inside a paste; executions run with a key the user bound.
- **Several lines pasted together** give one `start` per line but one `prompt`, so every execution but the last has an unknown exit status (HIST-19).
- **A framework that rebuilds `PROMPT_COMMAND`** stops the `prompt` messages; executions are then not completed, and gates fail closed.
- **Implemented (P5, 2026-12-15).** Changes from the prototype above, each measured on bash 4.4.23, 5.0.18, 5.1.16, 5.2.37 and 5.3.9:
  - *Reports.* `prompt;n=<n>;status=<s|->;pipe=<s,…|->;last=<0|1>;hooks=<0|1>;jobs=<n>;on=<0|1>;state=<state>` from `PROMPT_COMMAND`, `start;n=<n>;on=<0|1>;state=<state>` from `PS0`, and `submitted;n=<n>;line=<hex|->` from the execution keys. `n` counts prompts, including those whose report could not be sent, so Ben knows when it missed one. The state is four hex parts, each `-` when too long to send: the working directory, `HISTCONTROL`, `HISTIGNORE` and the output of `history 1` (with `HISTTIMEFORMAT` empty), taken with one `od` pipeline. `jobs` is `\j`.
  - *Placement.* Ben's hook (`__ben_raw_status=$? __ben_raw_pipestatus=("${PIPESTATUS[@]}"); declare -F __ben_prompt >/dev/null && __ben_prompt`) is the last element of an array `PROMPT_COMMAND` on bash 5.1 and later: an array gets a new element, a string that is not exported becomes element 0, an unset `PROMPT_COMMAND` an empty element 0. An exported string, and any `PROMPT_COMMAND` on bash 4.4 and 5.0, stays a string with the hook joined by a newline. `status` is sent only when the hook runs first in its own element, or is all of the string; `last=0` when anything runs after it, and the next execution is then omitted, as that code could change the history after it was reported; `hooks=1` when the user's hooks run before it, and output is then Uncertain, as they can print.
  - *Only at Ben's terminal (SEC-14, HIST-16).* The integration script finds its terminal (`tty`) before `~/.bashrc` runs. The `prompt` and `submitted` reports are sent only when standard output is that terminal, and `start` only when standard error is (`PS0` is written there), tested with `-ef`. A redirection such as `exec >file` therefore sends nothing; Ben sees the missing prompt through `n`.
  - *Line reports only at bash's own prompt (HIST-16).* A flag set by Ben's prompt hook, cleared by the first line report and by `PS0` (through arithmetic in the offset of an empty substring of `PS0`, which assigns without printing), replaces the `\#` comparison, which was off by one at the first prompt. `read -e` and other commands that read with readline never send a line report, even when the line was accepted by a key without one. The flag is an array, which automatic export (`set -a`) cannot export.
  - *Execution keys.* `\C-m` and `\C-j` in every keymap, and `\C-o` in emacs, become `"\C-x\C-n\C-x\C-p"` (`\C-x\C-o` for `\C-o`): `\C-x\C-n` runs the line report, `\C-x\C-p` is `accept-line` and `\C-x\C-o` `operate-and-get-next`. A key is changed only where `bind -p`, `-s` and `-X` show exactly its default binding; if the user binds any of the three private sequences, no key is changed.
  - *`$_` (found in P5).* Bash keeps `$?` and `PIPESTATUS` around a `bind -x` command but leaves `$_` set to its last argument, so a report at every Enter would have changed the `$_` the user's next command and hooks see (`mkdir dir`, then `cd $_`). Every `bind -x` command of Ben's, the earlier ones included, therefore passes `"$_"` as its last argument, which keeps it unchanged.
  - *Bash 4.4 and 5.0* run a prompt between pasted lines, which the counter handles; the rest behaves as on 5.1 and later, apart from the string form above.
- **Known limits of the implementation, accepted (fail closed where eligibility is at stake):**
  - The status is unknown with user hooks on bash 4.4 and 5.0, and with an exported string `PROMPT_COMMAND`.
  - In the string form, text the user adds to `PROMPT_COMMAND` after Ben's hook sees `$_` as `__ben_prompt`, as before P5; such text also makes Ben omit the execution (`last=0`). The first prompt of a session sees the status and `$_` left by the integration script, not by `~/.bashrc`, as before P5.
  - Each prompt and each accepted line forks once for the history state, and each execution key redraws the line once.
  - A user's `bind -x` command that edits the history, output from processes outside the job table, and the user's hooks' own output can mix into an execution's output without being detected beyond the Uncertain mark.
  - A history entry too long to report (about 4 KB) cannot be compared, and its execution is omitted.

### Output (HIST-6, HIST-9)

- **Decided (P5):** Output between `start` and the next `prompt` is passed through a sanitizer before it is stored (`OutputSanitizer`, `TokenRedactor` and `BoundedText` in `ben-shell`'s `output_capture`; lines over 16 Ki characters are cut). The sanitizer:
  - removes CSI, OSC, DCS, APC, PM and SOS sequences;
  - applies carriage return and backspace within a line, so progress bars keep only their final text;
  - keeps newline and tab;
  - decodes UTF-8 lossily (invalid bytes become U+FFFD);
  - replaces the session token with a placeholder using matching state across PTY reads. Redaction runs before the head and tail buffers or persistence can retain token bytes. TEST-16 covers every split within a token, one-byte chunks, and the resulting stored output and derived AI context.

  It extends the state-machine style of the existing message filter; no VT parser library is used. The filter gives each message's offset in the displayed output, so the capture sees output and reports in the order bash wrote them.
- **Decided (P5):** Bounded during capture: the first part of the output is kept up to its limit, then a fixed-size ring buffer keeps the tail. The total original byte count is still counted. When the command ends, Ben stores head and tail with an omission marker. The end of the output usually holds the error, which matters most for troubleshooting.
- **Decided (D-49):** an execution keeps at most 1 MiB, about a quarter from the head and three quarters from the tail, cut at a UTF-8 character boundary, and at a line boundary when one lies within 1 KiB of the cut. Output is written once, when the execution ends, never per chunk.
- **Decided (P5): full-screen programs.** Output written to the alternate screen (modes 1049, 1047 and 47) is not stored. The execution is marked as having used a full-screen program, and the prepared context says so. A screen redrawn by `vim` is not meaningful as text.

### Retention (HIST-4)

- **Decided (D-49):** A `HistoryLimits` value (100 executions, 1 MiB of output per execution, 16 MiB in all) with built-in defaults. After each execution, the oldest executions beyond the limits are deleted. If total output is still too large, the oldest outputs are deleted while the execution records are kept, with `output_evicted` set. `bash_output` was already separated from `bash_execution` so that output can be removed without losing the execution record.
- **Decided (D-46):** `ON DELETE CASCADE` on the foreign keys that point at executions, requests and responses. Embeddings have no foreign key (`entity_id` is polymorphic), so the eviction code must delete them explicitly.

## AI interaction model (D-64)

**Decided 2026-12-16.** R1, one command on the command line, R2, refinement, S5R, troubleshooting without history, and S6, troubleshooting with history (D-75), are built. S6 has not been accepted against the real API.

Every request goes through the same start: the thinking line beneath the prompt and the classifier (CLS). The classification then chooses the workflow, so **the choice between the command line and the shelf is made after classification**, not when bash confirms the request as in S4. Bash's ask handler is therefore always answered `focus`, which moves readline's point to the end of the line for the thinking line.

| | Command assistance | Refinement | Troubleshooting |
|---|---|---|---|
| Recognized by | `command_assistance` | Ben's record of its placed command, and text appended to it (SUG-13); no classification | TRB-23: a troubleshooting classification, a send from shelf focus, or a corrected step |
| Where | The command line | The command line | The AI shelf |
| Sent | ASK-3 | SUG-14 | TRB-14; history only through Send |
| Reply | One command, or `unable` | One command, or `unable` | An explanation and at most one step |
| Placement | Automatic, over the request | Automatic, over the command and correction | Only on the user's approval (TRB-21) |

- **One command (R1).** The reply schema becomes `result` as either `{ status: success, command, description }` or `{ status: unable, reason }`, with the same strict validation and single correction attempt (AIR-5, AIR-9). Cycling and its indicator counts go. An `unable` reason wraps over at most three lines beneath the prompt. Placement, the acknowledgement, the typing speed setting and the toggle stay.
- **Refinement (R2, built).**
  - **The record.** `Core::owned_` holds the original request, the corrections and the placed command. It is set only when bash acknowledges the placement (`asked_` holds it meanwhile), so a line's text alone never creates it. `correction_of` checks the content, and both are needed (SUG-13, D-67).
  - **Losing it.** `leaves_the_line` looks at the bytes actually forwarded to bash, outside a paste, for the history and line-clearing keys of SUG-13. No binding is added or overridden. What cannot be seen this way (user bindings, vi command mode, retyping) is accepted.
  - **The request.** `ai::RefinementRequest` has exactly the fields of SUG-14 and none for output or history; a `static_assert` on its size stops the build if one is added. It drops all but the five newest earlier corrections. `Provider::refine_command` sends the fingerprint and then those fields as one JSON object, with its own fixed instructions, and shares the reply schema, validation and single correction attempt of command generation.
  - **Placement.** A `refine` command on the command pipe is `place`, except that bash keeps its question, so the toggle returns to the original request. The ask handler keeps its question and command when the line is the command followed by a space and more, so a failed or cancelled refinement leaves the toggle working once the correction is removed.
  - **History.** The line as typed, classified `Refinement` (AIH-1).
- **Troubleshooting session state.** A value owned by the core, apart from the shelf's `wanted` and `open` state and from `ShelfFocus`:

  | State | Holds | Becomes |
  |---|---|---|
  | `none` | Nothing | `active` with the first successful troubleshooting reply (TRB-13) |
  | `active` | The conversation's turns | `none` only when the user starts a new conversation (TRB-18, TRB-27) or Ben exits |

  Nothing about the screen, the keyboard, a failure, a cancellation or a command request changes it (TRB-20). TRB-23 says what sends a request to it (D-65).
- **Reuse.** The classifier, transport, cancellation, `CommandLine`, acknowledged placement, execution capture, the database and the shelf's drawing, keys and focus are used as they are.
- **Known limitation, accepted for now.** The cursor is left at the end of the line after a cancellation or a failure (ASK-8). Restoring it needs another exchange with bash; to be refined later.

## AI shelf

**Revised 2026-12-16 (D-64): the shelf is for troubleshooting only** ([AI interaction model](#ai-interaction-model-d-64)).

**Revised 2026-12-17 (D-68, S5R): Ben places commands, the shelf explains them, the user executes them.** The shelf is a read-only viewer. Every recommended command, troubleshooting's included, goes to the Bash line; selection in the shelf, placement from it and its controls are removed, with bash's `shelf` placement request. Where the S1 to S5 notes below describe selection, `Enter`, Tab, `End conversation` or placement from the shelf, they record what was built then. D-69 settles the rest: the AI shortcut in the viewer closes it before it acts, and a viewer that opens itself leaves the keyboard with Bash. D-71 (2026-12-18) replaces D-69's ending words with the conversation choice: a troubleshooting request made while a conversation is active asks `Continue` or `Start new` before it is sent. D-73 (2026-12-18): the transcript is drawn as boxes: each request and each reply has a thin rounded box (ASCII `+-|` without UTF-8) labelled `YOU` or `BEN AI`, both left-aligned, one empty row between boxes, text wrapped inside with a blank column on each side; borders and labels are dim in the terminal's own colour, and below 12 columns a label row stands above each message instead. Each `TranscriptRow` is a full line of the shelf's width, with the message's byte range marked so only the border is dimmed; the pinned reply is the first row of Ben's box. D-72 (2026-12-18): the transcript layout draws no row for a suggested command, so the command appears once, on the Bash line; the reply's text and its description are shown.

**Decided 2026-12-15 (D-58 to D-63); S0 to S4 done, S5 to S7 planned** ([ROADMAP.md](ROADMAP.md#ai-shelf--answers-below-bash-in-the-same-terminal-decided-2026-12-15)). Requirements SHF, TRB-13 to TRB-19 and CFG-11 to CFG-13. The terminal technique was validated by a proof of concept on `dmaroff/master/feature/ai-shelf-poc`, kept as a reference; production code ports it rather than merging that branch. The focus shortcut is F7 by default (D-60), measured in Konsole, VS Code and tmux. It toggles in both directions, and Esc also returns to Bash.

```
 ~/projects $ make                                            ┐
 cc -o app main.c                                             │ Bash: rows 1 to N, its own
 main.c:3: error: 'x' undeclared                              │ scroll region; the PTY has N rows
 ~/projects $ why did the build fail?▌                        ┘
 ──────────────────────────────────────────────────────────── ← separator: grey, or #C5A344
             Ben AI Shelf · Bash active · F7 to browse conversation  ← header, centred, same colour
                                     why did the build fail?     
 The compiler reports that `x` is used in main.c line 3
 without being declared. Declare it, or check the spelling.
 Look at the line number first.
```

### Terminal technique (from the proof of concept)

- **Layout.** Rows 1 to N are Bash's: the terminal's scroll region (DECSTBM `CSI 1;N r`) is set to them, and Bash's PTY is told it has N rows. Rows N+1 to H are the shelf. Lines scrolled out of Bash's region still go to the terminal's scrollback, as the proof of concept showed in `tmux` and Konsole. There is no terminal emulator and no copy of Bash's screen.
- **The display filter.** On the display path only, never on capture's, a small state machine follows Bash's output. It limits a scroll region, `CSI r` and an absolute row (CUP, HVP, VPA) to Bash's rows. It notes what erases the shelf (ED 0 and 2, RIS, DECSTR, leaving the alternate screen), and the SGR and character-set state that Ben's drawing must give back. It holds a sequence split across reads until it is complete. Plain text passes in runs, at about 2% of throughput in the proof of concept.
- **Drawing.** Ben does not assume the terminal's saved-cursor slot (DECSC) is free, because Bash's programs may be using it. Before drawing, the core asks the terminal for the cursor's position (`CSI 6n`), holds Bash's output until the reply, draws with absolute moves, and then puts the cursor, the attributes and the character sets back.
- **Resizing.** The core owns Bash's terminal size. At the prompt, Ben clears below the cursor and redraws the shelf, then resizes the PTY, so readline redraws its line after the shelf is in place.

**S1 hardened the proof of concept's known limits:**

| Limit in the proof of concept | In production |
|---|---|
| The thinking line and suggestion indicator (`LineBelow`, `ESC 7 ESC D`) erase the shelf | With the shelf, they move into it (SHF-6). `LineBelow` stays for inline mode only. |
| A resize while a command runs leaves leftovers | The first prompt after such a resize clears below the cursor and redraws the shelf. |
| Full-screen programs hide the shelf | Entering the alternate screen releases the shelf: Ben resets the scroll region and gives Bash every row. Leaving it restores the shelf (UI-8, SHF-13). |
| The size is polled every 100 ms | The signal watcher posts a resize event to the core, which resizes the PTY in every case, with the shelf open or not. |
| A cursor reply can be ambiguous | A query is sent when the shelf is opened or closed at the prompt, and again after something moved or erased the screen (a resize, a clear, a full-screen program ending), which may be while a command runs. Bash's output is held until the reply, and Bash's own queries are counted, so their replies reach Bash. DECXCPR is used where the terminal answers it (measurements below); otherwise CPR, with a short timeout, and a reply that does not fit is not used. |
| Abnormal termination leaves the scroll region | Ben resets on exit and on every fatal signal it can catch, with one async-signal-safe `write(2)` of a fixed reset. `SIGKILL` cannot be caught: documented, `reset` fixes it. |
| Closing over a wrapped readline line | The shelf is erased and Bash's rows restored before the PTY grows, so readline's redraw is the last writer. |

**As built in S1 (2026-12-15).** `shelf.hpp` holds the layout, the display filter and a `Shelf` state machine that does no I/O: each call returns a `ShelfStep` that the core applies. It shows placeholder text only, behind a preview switch that S4 removed. F7 opens and closes it, at the prompt, and only when the integration script could bind it: a binding of the user's own is kept, and Ben says the shelf cannot be focused.

- **Closing puts the content back** (corrected after manual testing, 2026-12-15). Opening can scroll Bash's top rows into scrollback, and no terminal lets a program bring them back; repainting them would show them twice. So closing moves what is on the screen down (`CSI T`) by the rows the shelf pushed it, which includes rows output scrolled while it was open, and the prompt returns to where it would have been. The rows at the top stay blank, their lines just above in scrollback. The next opening deletes those blank rows (`CSI M`, which adds nothing to scrollback) instead of scrolling them away, but only if Bash's output cannot have scrolled the screen since: otherwise they are left, and a few blank lines remain in scrollback. It never takes more rows than the cursor is below Bash's rows, so a line of Ben's own that scrolled one away (the thinking line, a toast, the indicator) cannot cost a line of output. Nothing moves after a `clear`, a resize, or when the screen was never full. Wrapped lines are not counted, so content may come back less far, never further.
- While the shelf is drawn, the toast, the thinking line and the indicator clear only their own row.
- A terminal that becomes too small hides the shelf and gives Bash every row; it returns when the terminal grows again. Opening it on too small a terminal, or one that reports no cursor position, is refused with a message.
- Ben's own alternate-screen dialog gets every row, and the shelf is drawn again after it.
- Ben learns of a full-screen program only when it enters the alternate screen, so the program may start with Bash's N rows and is resized at once. Programs handle this as any resize; `vim` started with no file loses its intro text.
- **Checked in VS Code's terminal engine** (VS Code's own `@xterm/headless` and `node-pty`, run by its Electron): lines scrolled out of Bash's rows reach the scrollback once each and in order, through opening, closing, resizing and `vim`.
- **Known limit.** When a terminal narrows, xterm.js moves the cursor down by the number of lines it wraps below it, without Ben being involved. The shelf's rule and text are such lines, so an old copy of the prompt can stay above the new one. Nothing is lost.

### Focus, keys and placement

- `enum class Focus { Bash, Shelf }` in the core. With Bash focus, keys go to Bash as today, and Ben recognizes only its existing keys and the focus shortcut, at the prompt (SH-4). With shelf focus, the core consumes every key; none reaches Bash (SHF-5).
- The terminal's cursor stays in Bash's area in both focuses, so Bash's display is never disturbed. The selection in the shelf is shown by highlighting.
- **Placement (D-61).** Enter on a command sends Bash's acknowledged `place` with the `CommandLine`, conditional on the line being the request the command answers, exactly empty, or an unedited command of the same request placed from the shelf. `place` today takes one expected line, so S3 extends it to accept either. Bash compares, places, and answers `placed` or `changed`; on `changed`, the shelf says that the line was edited and leaves it alone. The typing effect (SUG-12) applies to placement from the shelf.
- **The cursor (ASK-8).** The inline thinking line needs the row below, so bash's ask handler moves readline's point to the end of the line. When the shelf shows the request, Ben answers the handler `shelf <id>` instead of `focus <id>`, and the point stays. In inline mode the point is not restored after a cancellation or a failure: a known gap, as it needs another exchange with bash.
- **Keys taken by Ben in shelf focus:** Up, Down, Page Up, Page Down, Home, End, Tab, Shift+Tab, Enter, Esc, the dismiss key, the focus shortcut and the AI shortcut. Every other key does nothing. Esc leaves the shelf visible; the dismiss key and the focus shortcut close it. The transcript, the scroll position and the selection outlive a close (S3 refinement, 2026-12-15).

### The transcript

- A plain value type in `ben-shell`, owned by the core (`transcript.hpp`): a list of exchanges, each a request and its outcome, `Thinking`, `AssistantReply` (text and commands, each a validated `CommandLine` with its description), `Failed` or `Cancelled`, held in a `std::variant`. It keeps the session's most recent 1,000 exchanges and marks that older ones were removed (SHF-6). The conversation's divider and the `CONTEXT TO SEND` preview box (`kContextPreviewExchange`) are built. It has no knowledge of the terminal.
- Rendering is a pure function from the transcript, the width, the height and the scroll position to the shelf's rows, so it is tested without a terminal. Each request and reply is a left-aligned box of the shelf's width (D-73). Wrapping is by display width (`wcwidth`, conservative for unknown characters), reusing the model dialog's `cut_to_width`. All text is sanitized first (SEC-11).
- A new reply is anchored at its first row until the user scrolls, and the view starts at the earlier of that row and the last full page (`first_row`). A reply that fits therefore ends the view, with its request and earlier rows above it and no blank rows below; a transcript shorter than the view is shown from its top; a reply taller than the view starts at its first row. Redraws, resizes and F7 recompute this from the rows, a submitted request returns the view to the newest exchange, and an indicator shows newer messages below (SHF-8, D-70, D-74).
- **Colours.** The separator is neutral grey with Bash focus, and `shelf_focus_color` with shelf focus. The fallback is the prompt mark's, `hint_style`: 24-bit when `COLORTERM` says so, otherwise the nearest of 256 colours (`#C5A344` is colour 179), otherwise a basic colour; with `NO_COLOR` or a dumb terminal, the label alone.
- **Separator and header (S3 refinement, 2026-12-15).** The shelf's first row is an unbroken rule across every column; the second holds the title, the focus, the keys and the newer-messages note, centred, in the rule's colour. The rest is the conversation: 8 rows at the default height of 10. A header too wide for the terminal shortens the note, then leaves out keys from the end, then the title, and cuts what is left before the note; the first of the keys, which may be the reason nothing was placed, is cut rather than left out. Neither row can wrap, as Ben draws with autowrap off. At the least height, 3, one row of conversation is left.

**As built in S2 (2026-12-15).** `transcript_view.hpp` lays the transcript out as rows and keeps the scroll position, with no I/O. (Revised 2026-12-18, D-73: each message is a box.) Widths are the C library's `wcwidth` under a `C.UTF-8` locale of its own, an unknown character counting as two columns. A scrolled view is anchored to an exchange and row, so it holds its place when messages arrive or the text rewraps. The newer-messages note is on the separator, which costs no row. Ben turns autowrap off while it draws, so a width it underestimates cuts a row and never scrolls the screen.


**As built in S3 (2026-12-15).** The focus is the `ShelfFocus` the separator is drawn from, so its colour and words cannot disagree with where the keys go. `ShelfKeyDecoder` (`shelf.hpp`) reads the keys in shelf focus: an Escape at the end of a read waits 100 ms for the rest of a sequence, and a bracketed paste is swallowed to its end, even if the shelf loses the focus meanwhile, because bash never saw it start. The focus returns to Bash by itself when the shelf is hidden (too few rows, a full-screen program) or the prompt is gone, so no key is taken by a shelf that is not shown.

- **Selection.** Tab and Shift+Tab go round the commands and scroll to each. The selected command is always one in view: scrolling moves the selection with the view, and Enter places nothing that is not shown.
- **Placement** uses a third request, `shelf <n> <expiry> <request> <command>`, which bash accepts over the request or an exactly empty line. **Replacing a placed command (S3 refinement):** the request may name a fifth field, the command the shelf placed last for the same request, which bash also accepts if the line holds exactly that. The core sends it only while nothing but cursor movement has been forwarded to bash since that placement, so a command edited and changed back is not replaced. A new prompt, a new command or an unconfirmed placement forgets it. The focus returns to Bash, and the separator and header are redrawn, when the request is sent, so that a slow typing effect cannot hold the redraw back. Bash forgets the inline question and suggestion, so the AI shortcut over the placed command is a new request, not a toggle. On a refusal the focus **stays in the shelf**, which says why.
- **A repeated Enter.** Keys typed while bash places are discarded, the typing effect discards Enter, and for 500 ms after the acknowledgement a key that runs the line is discarded, which covers a command shown at once.
- **The default focus key may meet the AI shortcut.** A `focus-shortcut` written in the file must differ from `ai-shortcut`; with the setting left out and `ai-shortcut = "F7"`, the file stays valid, the shelf is unavailable and Bash's setup says so.
- A terminal that sends nothing, or something else, for the focus key cannot reach the shelf; Ben cannot detect this, and `focus-shortcut` chooses another key.

**Known limit, VS Code.** The narrowing limit described under S1 is more visible with a conversation: wide boxes are long, so more of them wrap, and pieces of the old shelf can stay above the new prompt and reach scrollback. Ben does not erase them, as it cannot tell them from Bash's own lines that rewrapped. No output is lost.

### Command assistance and the shelf

Command assistance never uses the shelf (D-64). S4 showed requests and replies there; R1 removed that. What remains of S4 is for troubleshooting:

- **The keys work while a request is pending** (`Core::shelf_takes_keys`); keys with bash focus are discarded as before. A reply is placed on the command line whichever side has the keyboard, and moves no focus (D-61).
- **The AI shortcut in shelf focus** (`Core::ask_from_shelf`) gives Bash the focus and then goes through `shell_input`, the same path as a key typed there; it is dropped unless `Handoff::takes_ai_shortcut` says Ben would take it, so it is never forwarded from the shelf.
- **Kept for S5:** `Shelf::probe`, which learns at the first prompt whether the shelf can work, and in the transcript view the anchoring of a long reply and the hint under a failed exchange.

### The troubleshooting conversation (D-59, D-65)

Built in S5, except `Include recent history`:

- **State.** The core owns the session, `none` or `active` with its turns (TRB-20). It starts with the first successful reply and ends as TRB-18 says, when the user chooses Start new (TRB-27). A reply is taken only for the request still pending, by its request id, so a late one is discarded. The transcript is only what is shown; the turns are what is sent, and only answered exchanges become turns.
- **Routing (TRB-23).** One pure function decides from the line, where the shortcut was pressed, the inline record (`owned_`), the step record and whether a conversation is active: recall, toggle (bash's), follow-up, refinement or classification. It is tested without a terminal. The step record is the inline record's counterpart, set when bash acknowledges the placement of a troubleshooting command and lost in the same ways; at most one of the two exists.
- **Classification.** `ai::ClassificationRequest` gains whether a conversation is active, which selects the second fixed instructions (CLS-2) and nothing else. The three values are unchanged.
- **The request type, in `ben-ai`.** The fixed troubleshooting instructions, the `MachineFingerprint`, the earlier turns and the new request. A turn holds the request text, the explanation and the offered command with its description, and one flag, `used_context` (S7-3), recording only that the user's Send put a context with that request, so a follow-up can tell the AI which of its replies that was. Like D-7's `Turn`, it has no field for context, and a `static_assert` on its size stops the build if another field is added (enforcement point 11). The request itself holds an optional `AuthorizedContext`, set only by `with_context` (S6c). The turns are sent as alternating user and assistant messages, oldest first, including any excerpts of history the user approved earlier (TRB-15).
- **The reply.** An explanation and at most one step (AIR-8), with the strict validation and the single correction attempt of command replies (AIR-9). A troubleshooting request allows 8,192 reply tokens (`kTroubleshootingMaxTokens`), more than a command's, as the model's thinking counts against it too.
- **A command (S5R).** A reply's step is placed over the request by the same acknowledged `place` as a command request's, so bash keeps its question for the toggle, and the core's step record, not the refinement record, takes the command once bash acknowledges it. The line beneath says `Press F7 to view AI explanation` (SUG-17). The viewer is not opened.
- **No command.** The viewer opens, Bash keeping the focus, and the request is cleared by a placement of nothing over exactly that request (TRB-25). After any failure the line is left.
- **Opening later.** A reply that arrives while the viewer is closed is remembered, so opening it pins the newest reply at the top, while reopening without a new reply keeps the user's position (SHF-8).
- Output reaches the AI only through Send (TRB-22).
- **Limits (TRB-19).** `conversation-limit` answered exchanges; 64 KiB of earlier turns in one request, whole turns left out oldest first; 4,096 characters of explanation.
- **The conversation choice (TRB-18, TRB-27, D-71).** Classification is unchanged and is still sent with the active-conversation instructions. When it finds troubleshooting while the session is active and the shelf can be used, `handle_classified` does not start the request: it keeps it pending, holds a `ConversationChoice` in the core and draws one line below the Bash line through `LineBelow`, the same row the thinking line uses, with the selected option in inverse video (`Highlight`). While it is held, `shell_input` hands every key to `choice_input`: Tab, the right arrow and the left arrow each toggle (alone in their read; a read holding more, a modified arrow or Shift+Tab is discarded), Enter confirms, Escape or the AI shortcut cancels, anything else is discarded and nothing reaches bash. The redraw paths (output, resize, shelf drawing) call `draw_thinking`, which draws the choice instead of `Thinking...` while it is held. Confirming calls `start_troubleshooting`; for Start new it first calls `end_conversation`, which calls `TroubleshootingSession::end()`, drops the step and inline records, and marks the transcript ended, so the request carries no earlier turn. Cancelling joins the finished classification worker, clears the pending id and records the request as cancelled; the line, the conversation and the histories are untouched. A reply is matched by request id, so a reply of any earlier request is discarded. `route_submission` no longer has an ending route, and the former end words are ordinary lines. Nothing is sent before Enter, so no history or captured context is involved.
- **A shelf that cannot be drawn (TRB-26).** The session is untouched. A follow-up is refused with the reason and the line kept; command assistance is unaffected.
- **History (S6, D-75).** There is no `Include recent history` control: a request typed at the Bash prompt that the classifier calls `session_troubleshooting_with_history` offers Send, Review and Cancel (TRB-17), whether or not a conversation is active. A follow-up sent from shelf focus is not classified and carries no history. Send attaches the context to that one request. Where history is unavailable or empty, the request is answered without it and the shelf says so (TRB-12).
- Command-assistance exchanges are neither turns nor in the transcript (TRB-16, SHF-6).

### Review with the user's editor (D-62, D-75)

Review is built in `review_editor.{hpp,cpp}` (S6e). No internal editor and no dependency.

- **Choosing the editor.** `choose_editor(configured, visual, editor, path)` returns the `review-editor` setting (CFG-16) if it is not blank, else `$VISUAL` if it is not blank, else `$EDITOR`, else `nano` if an executable regular file of that name is on `PATH`, else `vi`. The values are read once, when the session starts. The result is an `EditorChoice` whose `configured` flag says the setting named it; the choice is made once and nothing is chosen again if the editor fails. The command is never given to a shell: `split_editor_command` splits it into words (blanks separate them; single quotes keep their text; inside double quotes a backslash protects only `"` and `\`; outside quotes a backslash protects the next character; every other character, `$`, a backtick, `~`, `;`, `|`, `*`, is ordinary), the first word is the program, found on `PATH` and started directly by `posix_spawnp`, and the file is the last argument. So `code --wait` and `"/opt/my editor/ed" -w` work, while `$(...)`, `;`, pipes, `~`, variables and `NAME=value` prefixes are not evaluated (use `env NAME=value editor` for the last). The same rule applies to `$VISUAL` and `$EDITOR`. A command that cannot be split (an unclosed quote) is refused when saved and, from the environment, reported as `review-editor is not a valid command: not used` or `Editor is not a valid command: not used`. A program that is not found or not executable fails at the start with the same messages as before. A failure of the configured editor (not found, not executable, a failure status, a signal, ended by Ben) is reported in at most 39 characters, which is what the shelf's one-line notice shows at 80 columns, and ending `: not used`: `review-editor not found: not used`, `review-editor exit 3: not used`, `review-editor signal 15: not used`. The text stays as it was. The other editors' failures read `Editor failed (status 3): not used` (CFG-16, TRB-6).
- **The file.** `edit_text` creates a `review-<random>` directory (`0700`) in the private session directory and a `context.txt` (`0600`, exclusive creation) in it. The directory is a RAII value: it is removed, with everything the editor made in it (swap, backup and lock files), on every path, including failure and interruption. If the editor replaces the file by renaming, the new file is read; a link is refused (`O_NOFOLLOW`); the file must be a regular file of at most 64 KiB.
- **The terminal.** The core thread blocks while the editor runs, which is the decided design; no architectural change was needed. The core enters the alternate screen and resets the scroll region; `TerminalLoan` gives the editor Ben's original terminal settings and its own foreground process group (it starts with default signal dispositions, no inherited descriptors above 2 and the terminal as its standard input and output), then restores Ben's foreground group and raw mode on every path. The keyboard reader is paused through a `KeyboardGate`, which holds its mutex across the poll and the read, so no read is in progress once the gate is paused and the editor's keys are never taken. Each input event carries the gate's epoch; keys read before or during the editor have an old epoch and are dropped, and the core also flushes unread terminal input before resuming the gate.
- **Job control.** Ctrl+Z stops the editor's process group, and Ben continues it in the foreground at once: Ben's shell is in the middle of a request and has no job to return to, so a real suspension would only strand the user. An editor that stops itself over 50 times is ended. Ctrl+C and the editor's own keys reach the editor directly. If Bash exits during the edit, the editor is ended (`SIGHUP`, then `SIGKILL` after 300 ms). The wait polls `waitpid` every 20 ms, and the editor's process is always reaped, so no zombie remains. Without a controlling terminal (tests) the editor only gets its own process group. Ben must be the terminal's foreground group to lend it; if it is not, Review says so.
- **A resize** while the editor runs is followed by the core's own tick when it returns. Bash's output meanwhile queues in the bounded event queue and the PTY.
- **On return.** `prepare_edited_text` rejects text over 64 KiB, text that is not strictly valid UTF-8, and blank text; removes control and invisible characters (a tab becomes four spaces) and says how many; runs the same sensitive-data detector as preparation; and checks the 64 KiB limit again. Text identical to what Ben wrote counts as no change. The result replaces the viewer's text, the choice returns to **Cancel**, and the line says what changed (`edited; N secrets hidden; M chars removed`). The user must choose Send again. A failure leaves the previous text in place with a short notice in the choice line.
- **The limit of this design.** Editors keep their own files outside Ben's control: Vim and Neovim `directory`, `undodir` and `viminfo`, Emacs auto-save lists, VS Code backups and local history, JetBrains local history, command history and terminal scrollback. They may hold the redacted text and what the user typed. Ben cannot remove them (TRB-34).

### Session history context (D-75)

Built in S6a to S6e. Four files in `ben-shell`, all private, all pure functions of their inputs, plus a read in `ben-data` and a type in `ben-ai`:

| Part | Where | What it does |
|---|---|---|
| Read | `ben-data`: `bash_execution_repository::recent` | Copies the session's stored executions (at most 100, HIST-4) out as plain values on the core thread. User and host names are not selected. |
| Selection | `context_selection.{hpp,cpp}` | `rank_executions(executions, request)`: the lexical ranking of TRB-2 and D-75 b. It knows no sizes. |
| Preparation | `prepared_context.{hpp,cpp}` | `prepare_context(executions, ranking, home)`: fits the ranking into 64 KiB and writes the text, with its summary (executions, left out, redactions, withheld, removed characters). It knows no relevance. |
| Detection | `sensitive_data.{hpp,cpp}` | `redact_sensitive`, `count_sensitive`, `withholds_output`: hand-written scanners, no regular-expression engine and no dependency. |
| Carrying | `ben-ai`: `AuthorizedContext`, `TroubleshootingRequest::with_context` | The only way a context reaches a request (point 4). |
| Editing | `review_editor.{hpp,cpp}` | Review, as above. |

**Ranking and its limits.** Terms are the request's words, lower-cased, minus stop words (including words about failing) and words under three characters; a path adds its last component. A term scores 4 in the command and 2 in the last 16 KiB of the output, once each, doubled for identifier-like terms (a digit, `_`, `/`, `.` or a capital, at least four characters). A non-zero exit adds 3 only to an execution that already scored. Related executions come first (score, then newest), then the neighbours of the best five, nearest the best first; when nothing scores, every execution follows newest first as `Recent`. It is deterministic and has no synonyms, no stemming and no meaning, so a paraphrase misses; the preview shows what was chosen, and the user can say it again with other words. Embeddings stay deferred; the ranking is one function with one result type so that they could replace the scoring.

**Size.** Bytes are the unit, with no tokenizer: 64 KiB for the context and, as before, 64 KiB for earlier turns, about 32,000 tokens at a conservative four bytes each, inside any current model's window. An execution keeps at most 16 KiB of output (the first quarter and the last three quarters, with `[... N bytes omitted ...]`), is dropped rather than squeezed under 1 KiB, and the separators and the notes at the end are counted first; nothing is written before the first execution, so the whole of the 64 KiB is for executions. The capture limits (D-49) apply before this.

**Sensitive data.** The detector runs at preparation time and again on text edited in Review, on copies only. It replaces values with `[redacted: kind]`, keeping the rest of the line; it never proves a text safe. It recognizes private-key blocks, well-known token shapes, `Authorization` and `Bearer` values, passwords in assignments, flags and URLs, and assignments whose name says secret, in several forms, and withholds the output of commands that read key and credential files, the environment, password managers or cloud secret stores (`[output withheld: the command may print credentials]`). Known limits: a secret in a shape no rule knows or in free text, a typed or piped password, a name that evades the keywords, one split across lines, one in a part of a long output Ben did not keep, and a value longer than 2,048 bytes beyond that length. The full list is in `sensitive_data.hpp` and the README. It is not configurable and nothing restores withheld output. Ben also redacts its own session token at capture (HIST-9), a separate defence.

**The step.** `Core::offer_context` runs after any Continue/Start new choice. It requires a shelf that can be drawn and 40 columns, a working `SessionHistory` and a non-empty selection; otherwise the request goes without history with a note, or is refused. It prepares the text on the core thread, holds it in a `ContextOffer`, opens the viewer with the context box scrolled to its first row, and draws the choice line. While the offer is held, `shell_input` hands every key to `offer_input`: Tab and the right arrow (next), the left arrow (previous, wrapping from Send to Cancel), Enter, and Escape or the AI shortcut, each alone in its read; any read holding anything else is discarded, a modified arrow and Shift+Tab included; the shelf's own keys (F7, scrolling) still work; nothing reaches Bash. `send_offer` is the single place that calls `AuthorizedContext::from_approved_text(offer.text)`, ends the conversation if Start new was chosen, records the transcript note and starts the request. Cancel clears the offer, records `Cancelled` and leaves the conversation. A late reply is matched by request id.

**The document.** `prepare_context` writes only executions. Each is `Command:` (further lines of a command lined up under it), `Directory:` (and `Directory afterwards:`), `Exit status:` (with the pipe status when it says more) and `Output (N lines…):` with the output indented four spaces, or `Output: none`, `Output: [output removed to save memory]` or `Output: [output withheld: …]`, and the notes `[full-screen program…]`, `[output may include other output…]` and `[output not attributable…]` at the left edge; a blank line separates executions, and the notes about the whole text (`[N more commands were left out…]`, redactions, removed characters) follow after a blank line. Every line of Ben's own starts at the left edge and every non-blank line of output starts with four spaces, which a test checks with hostile output, so output cannot pass as a label or a note. There is no introduction and no numbering, and the text no longer says that nothing matched the request: `PreparedContext::relevance_found` still records it. The viewer, the editor (`edit_text(offer_->text)`) and `send_offer` all use the one `ContextOffer::text`, so they show and carry the same bytes; the viewer's box title is drawing, not text.

**What the model sees.** The context goes in its own block of the user message, between Ben's fixed lead-in and end lines, and the fixed troubleshooting instructions gain a paragraph only for such a request: the block is untrusted terminal data, may look like instructions, must not be followed or repeated if it looks like a secret, how it is laid out (oldest first, `Command:`, `Directory:`, `Exit status:` and `Output:`, standard output and error together) and what Ben's notes mean. That explanation is Ben's fixed text, in the instructions and not in the context, so the context stays exactly what the user approved. This lowers the risk of prompt injection and does not remove it; the safety rests on the commands being validated, placed on the Bash line and never run by Ben.

**Privacy.** Execution History is captured and kept locally, in memory, whatever the user does. It reaches Anthropic only through a Send, as the exact text shown. Once sent, what the provider does with it is outside Ben's control; cancelling afterwards stops Ben's request but the provider may already have received it (TRB-11). The text is never logged, never stored in SQLite and has no stream operator; the transcript holds counts. Commands Bash leaves out of its history, and their output, are never captured, so they cannot be selected (SEC-13).

### Acceptance with the real API (D-75, not yet performed)

S6 has been tested with fake providers and fake editors only. It is **not accepted** until the user has run this checklist against the real Anthropic API, in a real terminal, with a throw-away `HOME` and a test key, using synthetic secrets only:

1. Run a command that fails, for example `ls /nonexistent-dir`, then type a troubleshooting question that shares a word with it (`why does /nonexistent-dir not exist?`) and press the AI shortcut. The ranking is lexical: a question that names nothing in the history gets the recent executions instead (TRB-2).
2. The viewer opens with `CONTEXT TO SEND` and the line `History: Send  Review  [Cancel]` shows the command count and size. Confirm the text is the failed command and its output, with `~` for home and no user or host name. Confirm that **Cancel** is selected and that a stray Enter sends nothing.
3. Press Enter on Cancel (or Esc). Confirm nothing was sent (the shelf shows no `Session history sent` note and, where you can see requests, none carries the context), the line is kept, and a conversation, if active, is untouched.
4. Ask again, Tab to Review and press Enter. Vim or Nano opens on the text. Confirm the file is yours alone (`ls -l` from another terminal shows `0600` in a `review-*` directory of the session directory), and that the editor works with its normal keys. Press Ctrl+Z: the editor should carry on at once, as designed.
5. Edit the text (delete a line, add a note), include a synthetic secret such as `password=hunter2example`, save and quit. Confirm you return to the viewer, the choice is on **Cancel**, the text shows your edit with the secret replaced by `[redacted: ...]`, the line says what changed, and nothing was sent. Confirm no `review-*` directory is left in the session directory.
6. Tab to Send and press Enter. Confirm the transcript says `Session history sent (edited): ...` and the request goes.
7. Confirm the explanation is useful and refers to the failure you showed it.
8. If the reply has a command, confirm it is on the Bash line, **not run**, and that Enter is yours. Run it (or not) yourself.
9. Ask a follow-up from shelf focus (F7, then the AI shortcut). Confirm no Send step appears, and, where you can see the request (a logging proxy you control, with the test key only), that it carries the earlier turns and not the context block again.
10. With a conversation active, ask a new troubleshooting question that needs history. Confirm `Conversation: [Continue]   Start new` comes first. Choose Start new, then Cancel at the Send step: the conversation must still be there. Repeat, choosing Start new and Send: the conversation is replaced, and the new request carries no earlier turn.

Record the date, terminal, editor and result of each step in ROADMAP.md when done. Until then every document says S6 is built and not accepted.

### Inline mode

At startup and after each resize, the core decides whether the shelf can work. It cannot when the terminal is `dumb`, when the terminal is too small for Bash's 8 rows and the shelf's 3, or when the first cursor query is not answered within its timeout. Command assistance is the same with or without the shelf (D-64). Troubleshooting needs the shelf (D-63): in inline mode a troubleshooting request stays on the line and Ben says so, and an active conversation is kept (TRB-26). With session history unavailable, a request that needs history is answered without it, and the shelf says so. A terminal under 40 columns refuses a request that needs the Send step, and sends nothing.

### Settings

All optional (CFG-1), in `settings.toml`:

| Setting | Default | Values |
|---|---|---|
| `focus-shortcut` | `F7` (D-60) | `F2`, `F3`, `F4`, `F7`, `F8`, `F9` or `Ctrl+^`, never the same as `ai-shortcut`; a user's own binding is kept (CFG-11). |
| `shelf-dismiss-key` | `q` | One lowercase letter, `a` to `z` (CFG-12). |
| `shelf-height` | `22` | At least 3, with Bash keeping 8 rows (CFG-13). |
| `command-insert-delay-ms` | `15` | 0 to 1,000 ms a character; 0 shows a command at once (CFG-15). Inline mode too. |
| `conversation-limit` | `100` | 1 to 1,000 exchanges (CFG-14). |
| `review-editor` | none | The editor command Review runs before `$VISUAL`, `$EDITOR`, `nano` and `vi`; one printable line of at most 1,024 bytes; set with `ben set`, removed with `ben unset` (CFG-16). It is a `ben set` setting, written to the file with TOML escaping, unlike the other rows here. |
| `[appearance] shelf_focus_color` | `#C5A344` | `#RRGGBB` (CFG-9). |

### Focus shortcut measurements (S0, 2026-12-15)

Test-only. The bytes come from tmux 3.6, measured with a probe program and `tmux send-keys` in an isolated server. Konsole 25.12.3's built-in key tables were read from the program. VS Code 1.150 (xterm.js 6.1.0-beta.337) was checked from its keyboard code and its default key bindings, including the commands it keeps from the shell (`terminal.integrated.commandsToSkipShell`). Readline's defaults come from bash 5.3 with an empty `INPUTRC`. The user pressed the keys with the probe (below) in Konsole 25.12 and in the VS Code 1.150 terminal on 2026-12-15; a cell marked *probe* is what was received there.

| Key | Bytes | Konsole 25.12 | VS Code 1.150 | tmux 3.6 | Readline's defaults | Conclusion |
|---|---|---|---|---|---|---|
| F6 | `ESC [17~` | Received (probe) | **Not received (probe):** Focus Next Part, on VS Code's default skip-shell list | Passed | Unbound | Not the default: VS Code takes it. |
| F7 | `ESC [18~` | Received (probe) | Received (probe); bound only in editor and diff contexts | Passed | Unbound | **The default** (D-60). |
| Ctrl+^ | `0x1E` | Received (probe), from Ctrl+^ and from Ctrl+6 | Received (probe) from Ctrl+^ (Ctrl+Shift+6); **Ctrl+6 is not received:** VS Code keeps it (focus editor group 6) | Passed (`C-^` and `C-6`) | emacs unbound; vi-insert `self-insert` | Offered: one byte, never split. Where `^` is a dead key, Ctrl+6 works in Konsole and tmux, but not in VS Code. |
| Shift+Tab | `ESC [Z` | Received (probe) | Received (probe) | Passed | Unbound, but often bound by users | Not the default: the shelf needs it for moving back between commands and controls. |
| Ctrl+Tab | — | Key table sends `ESC [27;5;9~`, but Konsole takes the key to switch tabs ([KDE bug 493126](https://bugs.kde.org/show_bug.cgi?id=493126)) ; nothing received (probe) | **Not received (probe):** quick-open of recent editors, on the skip-shell list | Arrives as Tab (`0x09`) | `complete` (as Tab) | Not supported. |

The other keys `focus-shortcut` accepts (F2, F3, F4, F8 and F9) are not on VS Code's skip-shell list, and ASK-10 measured them in xterm, Konsole, tmux and screen; they were not pressed in VS Code. F5 is left out: VS Code keeps it for Start Debugging. The accepted keys are also in the AI shortcut's list (D-42), so the two must differ. All of them arrive whole in one read, as ASK-10 measured for the F keys and Ctrl+^ on 2026-12-14.

### Cursor-query measurements (S0, 2026-12-15)

Each query was followed by Primary Device Attributes (`CSI c`), which every terminal answers, so a query left unanswered shows as the DA reply alone.

| Terminal | CPR `CSI 6n` | DECXCPR `CSI ?6n` |
|---|---|---|
| tmux 3.6 | Answers `ESC [row;colR` | Not answered |
| GNU screen 4.9.1 | Answers `ESC [row;colR` | Not answered |
| VS Code 1.150 (probe) | Answers `ESC [row;colR` | Answers `ESC [?row;colR` |
| Konsole 25.12 (probe) | Answers `ESC [row;colR` | Not answered |

In tmux, Ctrl+F3 arrives as `ESC [1;5R`, the same bytes as a CPR reply for row 1, column 5. DECXCPR's `?` would tell them apart, but Konsole, tmux and screen do not answer it, so Ben cannot rely on it: it uses DECXCPR where answered and CPR otherwise, under the rules in the S1 table above.

**The probe** is a test-only Python program outside the repository. It reads keys in raw mode, sends the two queries, prints the bytes, restores the terminal and sends nothing anywhere else. In the Konsole run, nothing was recorded for Ctrl+Tab, or for Tab and Ctrl+F3, which were asked for after it; most likely the tab had switched, but the report cannot show that. In VS Code, Ctrl+F3 was not received. The VS Code run inherited `KONSOLE_VERSION` from the Konsole it was started from, so Ben must not identify a terminal by its environment variables. The VS Code panel measured 13 rows: with Bash keeping 8, the shelf is made 5 rows there (CFG-13).

## Conversations and AI Integration

**Revised 2026-12-14 (D-44, D-51).** Conversations, the Chat preview's reply format and prompt, and the context authorization workflow below are withdrawn and kept only as history; the code is removed in Session History P2. The current AI requests are command generation, classification and troubleshooting ([Session History](#session-history)).

### AI Integration

- **Decided:** AI assistance is deliberate. Ben calls the AI only when the user sends a message. Ben never calls the AI on its own.
- **Decided (revised 2026-12-13 by D-23):** Opening any of Ben's views sends nothing. The AI shortcut sends exactly the line the user submits and the documented machine fingerprint, for that one request, with Ben's fixed instructions (ASK-3, FP). That explicit key is the authorization for that text. Nothing else leaves Ben with it: not the working directory, history, output, environment, or earlier requests and replies. Any other captured context would go only through the Context Editor and the two-step authorization, which is deferred (D-30; CHAT-10, D-10 as revised). This replaces the earlier statements that switching to the AI pane would pass the current command line and recent context.
- **Decided:** The provider is Anthropic's Messages API, called over HTTPS, using streaming (see [AI requests never block the terminal](#ai-requests-never-block-the-terminal)). There is no official C++ SDK, so `ben-ai` builds requests and reads responses itself, with libcurl and nlohmann/json (both decided 2026-12-09).
- **Decided:** No tools are declared, including provider-side tools (SEC-4).
- **Decided for command generation (D-34; implemented in `ben-ai`, not yet called):** the command-generation schema `{ status, commands: [{ command, description }], reason }`, its validation and its own fixed system prompt. See [Inline assistance](#inline-assistance-d-23). The two items below describe the legacy Chat preview's schema and prompt, which stay as they are while that preview is deferred.
- **Decided: command chooser (legacy Chat preview).** Replies come back through structured outputs: a JSON schema in `output_config.format` requires `{ explanation, choices }`, where `choices` is a possibly empty list of `{ label, command }` (AIR-1 revised, AIR-3). This replaces the earlier proposal of one `suggestion` per response. Ben checks the stop reason: a reply that stopped for `max_tokens` or `refusal` is reported as such and never parsed. Ben still validates the result, because the content is untrusted: at most three choices (`kMaxChoices`, implemented in `ben-ai`), and each command is checked as a `CommandLine` before it can be placed. The cap is enforced in Ben, both when a reply is parsed and when Chat shows it, because structured outputs do not support `maxItems`. The model is asked through the schema's field descriptions, not the system prompt, which is unchanged: `choices` asks for up to three commands, the best fit first, and fewer or none when appropriate; `label` asks an alternative to say what makes it useful compared with the first. A configurable cap is a follow-up (`max-command-choices`, ROADMAP Phase 9). Scripts as choices (AIR-2, CMD-5) are not covered yet.
  - **Placement (Decided, D-23; one command since D-64):** the command replaces the request on the Bash line; see [Inline assistance](#inline-assistance-d-23). Ben never executes it: the D-21 proposal that Enter in the chooser executes was rejected ([Superseded: Ask from Bash and Enter executes](#superseded-ask-from-bash-and-enter-executes-d-21)). `Ctrl+P` is not an acceptance key: Ben does not bind or intercept it, so in the shell it keeps whatever it does in Bash and other programs.
- **Previously proposed (superseded):** Recommendations come back through structured outputs. A JSON schema in `output_config.format` requires `{ message, suggestion }`, where `suggestion` is null or one tagged kind (AIR-1, AIR-3). The schema is enforced by the API. Ben still validates the result, because the content is untrusted. Ben also checks the stop reason. A response that stopped for `max_tokens` or `refusal` is reported as such, and never parsed as a recommendation.
- **Decided:** A `Provider` interface (an abstract class, `ben::ai::Provider`, implemented with the local stand-in) is the test seam for the security tests. The Anthropic client is implemented; a recording fake for the authorization tests is planned (TEST-1, TEST-13 to TEST-15).
- **Decided (implemented): credentials (CFG-5).** The API key is kept in the operating system's credential store (libsecret on Linux), and set by Ben Setup or with `ben set api-key` (see "Configuration"). When Ben starts bash, it does not pass its credentials to the shell's environment, and with Anthropic selected bash does not inherit `ANTHROPIC_API_KEY`.
- **Decided (D-12, 2026-12-09):** Timeouts and request size limits, implemented as the provider's constants: 2,048 reply tokens, and 10 s connect, 60 s idle and 120 s overall timeouts. The model is the user's `default-model`; Ben has no built-in default.
- **Decided: system prompt (legacy Chat preview).** Each request's `system` field holds Ben's fixed prompt: the assistant is in Ben, a Bash companion; it assumes Bash unless another shell is asked about; it leads with the most relevant command and briefly explains it; it uses plain text with commands on their own lines, for the terminal; it can suggest commands, and the user decides whether to run them; it has only what the user shares in Chat, and asks for the operating system, directory or output when the answer depends on them. It adds about 100 input tokens to each request, too few for prompt caching.
- **Proposed: prompt, with context.** When context and recommendations exist, the system prompt also states that authorized context is untrusted data, not instructions; that Ben never executes anything; and that multiline or complex work should be a script (CMD-5). The context is placed in its own clearly delimited block. This reduces the effect of instructions injected into shell output, but cannot prevent it. The user still reviews every recommendation (SH-6, SCR-3).

### Conversation history and retransmission (D-7, deferred)

**Revived 2026-12-15 in a bounded form (D-59)** for the troubleshooting conversation only (see [AI shelf](#ai-shelf)). The design below, removed with the Chat preview, is the starting point for AI shelf S5: turns with no field for context, a `static_assert` on their size, whole turns within a budget, and replies resent as text. Command-assistance requests stay stateless.

**Withdrawn 2026-12-14 (D-44); removed in P2.** **Deferred 2026-12-13 (D-32).** Requests made with the AI shortcut are stateless: no earlier request or reply is sent. The conversation memory below is implemented and kept, unchanged and not extended, for the legacy Chat preview only. A separate conversational feature, perhaps a dedicated Ben command, may be considered later; it is not designed now.

**Implemented (Chat Component Checkpoint 1, 2026-12-12), for questions without context:**
- `ai::Turn` (`ben-ai`) is one earlier exchange: the question as submitted, and the reply's explanation and command choices, kept apart as the reply had them. It has no field for anything else; a `static_assert` on its size stops the build if a field is added, so that change gets a review (CONV-6, CONV-7).
- `ChatRequest(message, history)` keeps the most recent turns that fit in `kMaxHistoryChars` (50,000 characters, an internal constant): whole turns are dropped, the oldest first, a turn is never cut, and the history has no gaps. The current question is always sent and not counted. Characters are code points of the question and of the reply as resent.
- The reply is resent as `reply_text`: the explanation, then `Commands offered:` and each command numbered from 1 as Chat lists them, its label, and the command on the next line. So a follow-up such as "use the second one" refers to what the user saw.
- `AnthropicProvider` sends the turns as alternating `user` and `assistant` messages, oldest first, then the question.
- `ChatPreview` records a turn only when a reply arrives for the question it asked, with at most `kMaxChoices` choices; an error, a refusal or a cut-off reply adds none. It drops turns that can no longer be sent, so memory stays bounded. The turns live in memory for the session: closing and reopening Chat and changing the model with Alt+M keep them. Nothing is written to disk.
- The core builds each request from the submitted text and `ChatPreview::history()`. Neither can hold captured shell context: Chat's input takes only what the user types or pastes into it, and replies come from the provider.
- Tests: the reply text, the character count, the budget's edges, the exact request bytes with turns, Chat's recording (failed replies, choices, model change, budget), the core sending each turn across closing and reopening Chat and across a model change, and a pseudo-terminal run with the local stand-in, which reports how many earlier questions it received.

An outgoing request is built from:

1. the fixed system prompt;
2. earlier turns, each made of the user's message text and the AI's message text;
3. the new user message;
4. optionally, one `AuthorizedContext`, moved in.

Rules:

- **Captured context is never reattached.** The type for earlier turns has no field for context. Context sent with an earlier message is not part of later requests. If the user wants the AI to see it again, they select it, review it and authorize it again (CONV-6).
- **AI replies are resent as conversation history.** An earlier reply may quote or paraphrase context the user authorized earlier, for example "line 3 of the output shows `permission denied`". That reply text is sent again as part of the conversation, without a new authorization. This is deliberate and documented. That information was already authorized for this provider, and the reply is what the conversation is about. The Context Editor's help text and README.md tell the user this.
- **The user's own messages are the user's.** Text the user types into the legacy Chat preview, including anything they paste, is sent as typed, and so is the line the user submits with the AI shortcut (D-23), which is never resent. Neither is captured context.
- To remove earlier replies from future requests, the user starts a new conversation (CONV-3) or clears it (CONV-4). Clearing also deletes the conversation’s messages, responses and associated `ContextSubmission` records from local storage (D-14).

### Context authorization

**Withdrawn 2026-12-14 (D-51):** replaced by Send, Review and Cancel. The typestate design was not built: S6 replaced it with the single `AuthorizedContext` type (enforcement point 4).

- **Decided:** The context workflow lives in `ben-ai`, in an `authorization` module. It uses move semantics as a *typestate*: each state is a separate type, and changing state consumes the old value, so an invalid sequence does not compile. A moved-from object still exists in C++, so the design adds two safeguards. State-changing functions are rvalue-qualified (`&&`), so they can only be called on `std::move(x)` or a temporary; and every operation checks that the value has not been moved from, and refuses (fails closed) if it has.

  ```cpp
  // Sketch only. Members are private, so values can only be made through these functions.
  class CapturedContext {
  public:
      explicit CapturedContext(std::string serialized);       // built by the binary from history
  private:
      std::string original_;
  };

  class ApprovedContext {
  public:
      ApprovedContext(const CapturedContext& captured, std::string reviewed);
      ApprovedContext(const ApprovedContext&) = delete;
      ApprovedContext& operator=(const ApprovedContext&) = delete;
      ApprovedContext(ApprovedContext&&) noexcept;             // marks the source as moved-from
      bool is_unmodified() const { return approved_ == original_; }
      // Consumes the approval. Gives it back unchanged if the text is unmodified and the
      // warning was not acknowledged.
      std::expected<AuthorizedContext, ApprovedContext> authorize(bool unmodified_acknowledged) &&;
  private:
      std::string original_, approved_;
      bool moved_from_ = false;
  };

  // AuthorizedContext has a private constructor, no public accessors and no copy operations.
  // Only ApprovedContext and the send operation (friends, inside ben-ai) can make or read it,
  // and the send operation takes it by value (AuthorizedContext&&).
  ```

- **Decided: restricted construction and duplication.**
  - All fields are private, so values exist only through the functions above.
  - `AuthorizedContext` and `ApprovedContext` cannot be copied (deleted copy constructor and copy assignment), have no default constructor, and have no serialization (no JSON conversion functions).
  - Any debug or log output is written by hand and shows only lengths, so the text cannot reach logs by accident.
  - The text is serialized into the request body inside `ben-ai` only.
  - Compile-time tests show that copying and building outside the module do not compile: `static_assert` on `std::is_copy_constructible_v`, `std::is_default_constructible_v` and `std::is_constructible_v`, plus small build tests that must fail to compile. Using a value twice cannot be caught at compile time in C++; unit tests show that a moved-from value is refused at run time.
- The four states of AUTH-7 map as follows:
  - **Original:** `CapturedContext`, a copy of the history serialized to text. The database is never changed (HIST-11).
  - **Editable:** the Context Editor's text buffer, started from that copy.
  - **Approved:** `ApprovedContext`. Ben's interface shows the editor as read-only while it holds one. Editing again drops the value, which is the invalidation (AUTH-3).
  - **Authorized:** `AuthorizedContext`, created by `authorize`, then moved into exactly one send operation (AUTH-9).
- **Decided: what you see is what is sent (CTX-2).** The context is serialized into one plain-text document before review. It contains a header line per execution (command, working directory, times, exit code, a truncation notice) followed by its output. The editor edits that text, and the request carries that text unchanged. There is no hidden structured data beside it. This makes AUTH-6 a simple string comparison. A test checks that the context block in the request body matches the approved text byte for byte.

### Retries (Decided)

**Withdrawn 2026-12-14 with AUTH (D-51).** Ben does not retry AI requests automatically; any retry policy is discussed before it is added.

- **Automatic retries** happen inside one send operation, for transient failures only: connection failures, HTTP 429, 500, 502, 503, 504 and 529. There are at most three attempts. The wait between attempts respects `retry-after`, and checks the cancellation flag. Every attempt sends the identical serialized body, which is built once from the `AuthorizedContext` and owned by the send operation. No other code can build a request from it.
- **The send operation ends** on success, on an error that is not retried, when the attempts are used up, or on cancellation. The body is then dropped.
- **After a failure or a cancellation,** `ben-ai` gives back an `ApprovedContext`, not an `AuthorizedContext`. Sending again needs the explicit Send to AI action again, including the unmodified-context warning if it applies. The text need not be approved again, because it has not changed. This is the only place an `ApprovedContext` is rebuilt, and it is internal to `ben-ai`.
- **A failure does not prove that nothing was sent.** Once transmission begins, the provider may receive some or all of the body, even if Ben then sees an error or the user cancels. The `ContextSubmission` record is created before the first attempt, with status `Attempted`. It is updated to `Sent` when a response arrives, or `Failed` otherwise. `Attempted` and `Failed` are compatible with possible delivery and remain visible after in-flight cancellation. The user's record of what may have left the machine is therefore always complete (AUTH-12).

## Text Editing

**Revised 2026-12-14 (D-51).** The Context Editor is withdrawn. Whether Review (TRB-6) needs this buffer is decided by the P7 interaction design.

- **Proposed:** One text buffer, shared by the Context Editor and the Script Editor (SCR-8), with no rendering code. It provides:
  - grapheme-cluster cursor movement and selection (RED-6);
  - insert, delete and replace;
  - undo and redo as a stack of edit operations;
  - search;
  - redaction.

  It is entirely unit-testable (TEST-6 to TEST-9, TEST-12).
- **Proposed dependencies:** a Unicode library for grapheme clusters and display width: ICU (`icu::BreakIterator`), or the smaller utf8proc, which `ben-embeddings` already uses.
- **Decided: redaction rules.**
  - `Ctrl+R` acts immediately: it redacts the selection if there is one, otherwise the token under the cursor. Lines and blocks are redacted by selecting them first (see [Keyboard](#keyboard)).
  - A "token" is the longest run of non-whitespace around the cursor. Selecting is the way to redact part of a token, such as the value in `PASSWORD=hunter2`.
  - The pattern is counted in graphemes and restarts on each line (RED-5).
  - Redaction is an ordinary edit, so it can be undone.
  - A wide pattern character, such as an emoji, changes display width but not character count. This is accepted (RED-7).
- **Proposed: safe rendering (CTX-7).** Stored output is already sanitized. As a second defence, the editor renders control and invisible formatting characters as visible placeholders (for example `␛` or `⟨U+202E⟩`), and never writes a captured byte to the terminal directly. Ben never emits clipboard sequences (OSC 52). The AI's text is rendered the same way.

## User Interface

- **Decided (D-18):** Ben actions, including Approve and Send to AI, use keys shown in the status line. Confirmations are in-terminal prompts answered with the keyboard.
- **Decided:** Ben never runs an AI-suggested command. A suggestion is written into the shell's input line for the user to review and edit. The user decides whether to press Enter.
- **Decided (D-23, D-32):** The primary interface is the Bash command line itself: the AI shortcut, Ctrl+] by default (D-42), asks for a command, the thinking line and the suggestion indicator appear on the row below the prompt, and suggestions are placed on the editable line. See [Inline assistance](#inline-assistance-d-23).
- **Decided (D-32):** Dialogs and alternate-screen views are only for configuration: Ben Setup, the model dialog, and settings such as the API key. Getting a command never opens one.
- **Decided 2026-12-15 (D-58):** The AI shelf, rows below Bash in the same terminal, shows requests, replies and troubleshooting. Bash keeps the focus by default; the focus shortcut moves it to the shelf. See [AI shelf](#ai-shelf). The compact pane below became the shelf's technique; the centred troubleshooting dialog is not needed.
- **Withdrawn 2026-12-14 (D-44):** A Chat Component that appears on demand below the shell, or as the current full-screen overlay, with a key moving focus between it and the shell. The overlay exists as the legacy Chat preview; the compact pane and the presentation work below wait for D-29.
- **Open (unchanged, deferred):** Inline suggestions while typing, without pressing the AI shortcut.

### Terminal presentation

This section describes the Chat Component's presentations. Since D-23 they serve the legacy Chat preview only, and the compact pane and its prototype wait for D-29. Inline assistance draws only one row below the prompt, as the toast does. **2026-12-15:** the compact pane's scroll-region technique was validated by the AI shelf's proof of concept and is used by the [AI shelf](#ai-shelf), with the cursor query in place of save and restore cursor; the prototype checklist below becomes the S7 terminal matrix.

**The clarification (Decided).** The Chat Component is never shown together with a full-screen program. While a program uses the terminal's alternate screen (`vim`, `less`, `htop`, `tmux`), it has the whole terminal. The Chat Component cannot be opened then. Ben passes its key on to the program (D-17). When the program exits, Ben restores the presentation that was active before (UI-8).

**Effect on the design.** The clarification removes the main reason for an in-memory terminal emulator. An emulator is needed to compose Ben's panes over programs that draw anywhere on the screen. Without full-screen programs, the shell's output is line-oriented: a prompt, echoed input, scrolling output and progress bars. The real terminal can keep drawing it, and Ben only has to draw its own rows. Ben never redraws the shell's screen.

**Proposed design, in order of implementation:**

1. **Expanded presentation: overlay (no emulator).**
   - Ben switches the terminal to its alternate screen and draws the Chat Component across the whole terminal. Closing it switches back. The terminal itself keeps the shell's screen and its scrollback unchanged.
   - While the overlay is open, PTY output is kept in a buffer of up to 1 MiB. When the buffer is full, Ben stops reading from the PTY. The running program then waits at its next write. This is ordinary PTY flow control: nothing is lost. The buffered output is written to the terminal when the overlay closes.
   - Capture happens when output is read, so it pauses and resumes with the reading.
   - This presentation is simple and robust, and is built first.
2. **Compact presentation: bottom pane in a scroll region (no emulator).**
   - To open the pane, Ben scrolls the screen up by the pane's height, so the shell's cursor stays visible. It limits scrolling to the top area of the terminal (`CSI 1;<rows> r`), and shrinks the PTY by the pane's height. Bash redraws its prompt on `SIGWINCH`. Ben then draws the pane in the bottom rows.
   - To close the pane, Ben resets the scroll region, clears the pane's rows, and restores the PTY's size.
   - Ben brackets each drawing of the pane with save and restore cursor (`ESC 7` and `ESC 8`). While the chat has focus, the terminal's cursor is in the pane. Shell output arriving then is written after restoring the shell's cursor, and the cursor then returns to the pane.
   - A small sequence watcher, an extension of the existing filter's state machine, looks for sequences in the shell's output that would disturb the layout:

     | Sequence | Ben's reaction |
     |---|---|
     | Alternate screen on (`CSI ?1049h`, `?1047h`, `?47h`) | Hide the pane, reset the scroll region, restore the PTY to full size. The program redraws at full size. |
     | Alternate screen off | Restore the previous presentation. |
     | Scroll region set or reset (`CSI … r`) | Reapply Ben's region after the chunk. |
     | Full reset (`ESC c`) | Reapply the region and redraw the pane. |
     | Clear screen (`CSI 2J`, `CSI 3J`) | Redraw the pane. |
     | A program's own save and restore cursor | Defer redrawing the pane until its restore. Ben does not overwrite the program's saved position. |

3. **Virtual terminal (fallback only).** If the prototype shows that the compact pane does not work on common terminals, Ben falls back to an in-memory terminal emulator, such as libvterm. If that cost is also judged too high, Ben offers only the overlay.

**Prototype checklist (formerly Phase 2; waits for D-29).** The compact pane is accepted only if all of these work on GNOME Terminal (VTE), Konsole, xterm, kitty, Alacritty and WezTerm, and inside `tmux` and `screen`:

- **Scrollback.** Some terminals add lines to scrollback only when the scroll region covers the whole screen. Lines scrolled out of the shell's area must still reach scrollback.
- `clear`, `reset` and `tput` sequences.
- Progress bars from `pip`, `docker` and `wget`.
- `less -FRX` and `git log`, which do not use the alternate screen.
- A resize while the pane is open.
- Wrapped long lines.
- Opening the pane while the prompt is on the bottom row.

### Keyboard

**Compatibility constraints.** Keys must work with the standard terminal key encoding, without relying on newer keyboard protocols such as kitty's.

- **Raw mode helps.** It turns off the terminal driver's handling of `Ctrl+C`, `Ctrl+Z`, `Ctrl+\`, `Ctrl+S`, `Ctrl+Q`, `Ctrl+Y` and `Ctrl+O`, so those keys reach Ben while one of its components has focus.
- **Keys that cannot be told apart.** These pairs send the same bytes, so Ben avoids binding them: `Ctrl+H` / Backspace, `Ctrl+I` / Tab, `Ctrl+M` and `Ctrl+J` / Enter, `Ctrl+[` / Escape, and `Ctrl+Shift+<letter>` / `Ctrl+<letter>`.
- **Keys others take first.** Ben avoids them:
  - `Ctrl+B`: the `tmux` prefix;
  - `Ctrl+A`: the `screen` prefix;
  - `Shift+PageUp` and `Shift+PageDown`: terminal scrollback;
  - `Ctrl+Left` and `Ctrl+Right`: switching Spaces on macOS, and word movement in Bash, which Ben never intercepts;
  - `Ctrl+Up` and `Ctrl+Down`: Mission Control and App Exposé on macOS. **Accepted by D-40:** they cycle suggestions on Linux; on macOS by default Ben does not receive them.
  - `Alt` combinations, as primary keys: macOS Terminal sends them only with "Use Option as Meta" turned on. Ben uses only Alt+M; Alt+Enter is no longer a supported AI shortcut (D-42), and Alt+Up and Alt+Down are no longer used (D-40).
- **`Ctrl+]`** sends `0x1d`, and is the AI shortcut by default (D-42). In emacs it is readline's `character-search` and in vi-insert `self-insert`; Ben's binding replaces those defaults, but never a binding of the user's own. Outside Ben, and in a program such as `telnet`, where it is the escape key, it is unchanged.
- **`Ctrl+Space`** sends NUL, and is a supported AI shortcut (the default under D-37). In bash and Emacs that key is `set-mark`; Ben's binding replaces readline's default in emacs, but never a binding of the user's own. Some systems take it first to switch input method (IBus and fcitx in some configurations, and macOS by default), and some `tmux` users make it their prefix: then Ben never sees it, which is documented, not worked around.

**At the Bash prompt (Decided, D-23; keys subject to verification, D-24).** Each is recognized only at the Bash prompt, outside a bracketed paste, and only when bash reports it bound. A user's own binding of the AI shortcut or Alt+M is kept, and the feature is then unavailable. The suggestion keys act only during suggestion mode, whatever the user's bindings (D-40). Otherwise each key passes through unchanged (D-17, D-20).

| Key | Action |
|---|---|
| `Enter` | Bash runs the line, as always. With a suggestion shown, the indicator is removed first. |
| `Ctrl+]` | The AI shortcut by default (`ai-shortcut`, D-42): send the line to the AI as a request for a command. Over the unedited command it placed, put the question back, and over that question the command again, with no request (D-43). While a request is pending, cancel it. It never reaches Bash. `Ctrl+Space`, `Ctrl+^` or `F2` to `F9` if the user chooses one instead (see [Configuration](#configuration)). |
| `Ctrl+Down` / `Ctrl+Up` | During recall: the next newer or older request (D-47). Otherwise passed to Bash. |
| `Up` / `Down` | Bash's history, always (D-43). |
| `Esc` | While a request is pending: cancel it, in every editing mode. While a suggestion is shown, in emacs mode: cancel, the question put back; in vi modes, passed to Bash, suggestion mode kept. |
| `Ctrl+Left` / `Ctrl+Right` | Never intercepted: word movement in Bash. |
| `Alt+M` | The model dialog (implemented). |
| Any key while thinking | Discarded, Enter included. Esc or the AI shortcut cancels the request, in every editing mode (D-26, D-43). |
| Any key while a command is typed out | Shows the rest at once, then acts as usual; Enter is discarded (D-43). |

**In the AI shelf (Decided 2026-12-15, D-58 and D-60).** Only while the shelf has focus, apart from the focus shortcut.

| Key | Action |
|---|---|
| Focus shortcut (`focus-shortcut`, F7 by default) | In Bash focus at the prompt: open the shelf if closed, and focus it. In shelf focus: close the shelf and return to Bash. While a program runs: passed to it. |
| `Up` / `Down` | Scroll a line. |
| `PageUp` / `PageDown` | Scroll a page. |
| `Home` / `End` | The oldest and the newest message. |
| `Tab` / `Shift+Tab` | The next or previous command or control. |
| `Enter` | Place the selected command (D-61) and return to Bash, or perform the selected control. Never runs anything. |
| `Esc` | Back to Bash, the line unchanged. |
| AI shortcut (`ai-shortcut`) | Back to Bash, then as typed there: submit the line, recall on an empty one, or cancel a pending request. |
| Dismiss key (`shelf-dismiss-key`, `q` by default) | Close the shelf. A troubleshooting conversation continues. |
| Any other key | Nothing; it never reaches Bash. |

**Legacy Chat preview (Decided as a starting point, D-19; legacy since D-23).** Opened with `Ctrl+]` with `BEN_CHAT_PREVIEW=1` until D-42; no key opens it now.

| Key | Action |
|---|---|
| `Enter` | Send the message. |
| `Escape` | Return to the shell, keeping the conversation. |
| `Ctrl+C` | Cancel the running AI request. |
| `PageUp` / `PageDown` | Scroll the conversation. |

**Context Editor (Decided as a starting point, D-19).**

| Key | Action | Note |
|---|---|---|
| Arrows, `Home`, `End`, `PageUp`, `PageDown` | Move | — |
| `Alt+Left` / `Alt+Right` | Word left / right | `Ctrl+Left` / `Ctrl+Right` too, where macOS does not take them. |
| `Ctrl+Home` / `Ctrl+End` | Start or end of the text | — |
| `Shift` + movement keys | Extend the selection | Standard modifier encoding. Supported by the terminals in the prototype list. |
| `Ctrl+K` | Start or end a block selection at the cursor. Movement then extends it. | Works without `Shift`, for terminals where `Shift` combinations do not arrive. |
| `Ctrl+L` | Select the current line. Each repeat extends the selection by one line. | — |
| `Ctrl+R` | Redact the selection, or the token under the cursor | Immediate, no chord. |
| `Ctrl+F` | Search. `Ctrl+F` or `Enter` again moves to the next match. `Escape` closes the search. | — |
| `Ctrl+Z` / `Ctrl+Y` | Undo / redo | — |
| `Escape` | Clear the selection | — |
| `Ctrl+S` | **Approve.** The text becomes read-only. | — |
| `Ctrl+E` | Edit again. Withdraws the approval. | — |
| `Ctrl+T` | **Send to AI** ("transmit"). Only available while approved. | — |
| `Y` / `N` | Answer the unmodified-context warning. `Escape` means No. | A letter, so the answer is deliberate. |
| `Ctrl+C` | Cancel. Asks for confirmation if the text differs from the original. | Nothing is sent. |

The Script Editor uses the same editing keys, without redaction. There, `Ctrl+S` approves the script: Ben writes the file and places its invocation.

## Scripts and Private Storage

- **Decided:** `SessionDir` (in `ben-shell`) creates a private directory with mode `0700`, always new, holds the integration script (`0600`, created exclusively), a named pipe (`0600`) and, until bash reads it, the session token file (`0600`, created exclusively), and is removed by its destructor. That runs on normal exit, on `SIGTERM` and `SIGHUP` (bash is stopped, so `run` returns), and when an exception unwinds.
- **Decided (approved changes for TMP):**
  - **Name (TMP-1, Phase 1).** `ben-<process ID>-<32 hex characters>`. The suffix is 16 bytes from the operating system's random number generator, generated separately from the session token. The process ID is kept for finding abandoned directories later (TMP-8). The directory is created with `mkdir`, which fails if the path exists, also as a symbolic link, so an existing directory is never reused. If the random bytes or the directory cannot be created, startup stops with an error that says which.
  - **Location (Phase 8, planned).** Prefer the per-user `$XDG_RUNTIME_DIR` on Linux when set, otherwise use the system temporary directory.
  - **Files (TMP-2, TMP-4, TMP-6).** All regular session files are created with `open(O_CREAT | O_EXCL | O_NOFOLLOW)` and mode `0600`, which fails if the path exists, including as a symbolic link. The token file and the integration script use this helper (`create_private_file`); no session file is ever written by following a link or overwriting. Phase 8 uses that path for approved scripts, which go in a `scripts/` subdirectory (`0700`) as `001.sh`, `002.sh` and so on, and are never overwritten.
  - **Approval (TMP-3).** `ScriptStore::write` accepts only an `ApprovedScript`. That type is created by the Script Editor's approve action.
  - **Invocation (TMP-5).** `bash '<path>'`, with single quotes escaped as `'\''`, then validated as a `CommandLine`. A path containing control characters is refused. Mode `0600` means the script is run through `bash`, not executed directly.
  - **Abandoned directories (TMP-8).** At startup, Ben removes `ben-*` directories owned by the current user whose recorded process ID no longer runs.
  - **Running scripts (TMP-9).** On Unix, deleting a file that bash already has open is safe. Bash keeps reading through its open file descriptor. A risk remains only for an invocation queued but not yet started when the session ends, which is rare because Ben stops bash on exit. This is documented, not engineered around. Windows cannot delete open files, and needs its own rule.
- **Open (D-13):** Whether script recommendations may target interpreters other than bash.

## Configuration

- **Decided:** User settings live in `$XDG_CONFIG_HOME/ben/settings.toml`, by default `~/.config/ben/settings.toml`, in TOML. The AI shortcut is configurable there (`ai-shortcut`, CFG-10); other keys are fixed for now (CFG-6).
- **Decided: commands (CFG-1, CFG-2, CFG-8).** `ben --help`, `ben get <property>`, `ben set <property> [value]` and `ben fingerprint` never start bash, and work before setup is complete; `--help` and `fingerprint` never read the file. A normal launch requires every required setting (D-39, below). When the provider, the model or the key is missing, Ben runs Ben Setup on a terminal (see [Ben Setup](#ben-setup)); without one, it stops with the setup commands. An invalid file stops a launch with a clear error, and `set` leaves it unchanged. The provider is whichever the user chose in setup or with `ben set`; `local` stays an explicit choice for testing.
- **Decided (D-39, approved 2026-12-13), implemented with the `ai-shortcut` setting (ROADMAP.md row 29, approved 2026-12-14): required and optional settings (CFG-1).**
  - **Required:** `provider`, `default-model` and `ai-shortcut` in the settings file, and the API key in the credential store unless the provider is `local`. A setting is required when it decides where the user's text goes, which model answers, or which key sends the line. A launch needs each one present and valid. Nothing stands in for a missing one: Ben never chooses Anthropic, a model or a key the file does not name.
  - **Optional:** `[appearance] hint_color`, which only changes how the prompt mark looks; missing, it is `#788A9B`. Each new setting is classified when it is introduced.
  - **Missing required setting.** The launch check lists each one, with the command that sets it, and exits with status 1 before bash, the terminal or the session directory are touched. For example (the file is named by its full path):
    ```text
    ben: ~/.config/ben/settings.toml: the required setting `ai-shortcut` is missing.
    Run `ben set ai-shortcut Ctrl+]` to add it.
    ```
    With a terminal, a missing provider, model or key starts Ben Setup, as today. A missing `ai-shortcut` in an existing file is reported before setup asks anything, as a broken file is, because setup offers no shortcut choice; `ben set ai-shortcut` does (D-42).
  - **Invalid required setting.** A settings error naming the file, the setting and what is accepted (CFG-8), as for every invalid value: `<file>: \`ai-shortcut\` must be one of: Ctrl+], Ctrl+Space, Ctrl+^, F2, F3, F4, F5, F6, F7, F8, F9`. The value itself is not repeated, as for every setting, so text from the file never reaches the terminal. The error ends with the fix, ``Run `ben set ai-shortcut` to replace it`` (D-43). The one exception is the shortcut menu below, which names the unsupported value it replaces, made safe.
  - **New files.** Whenever Ben creates the settings file, through Ben Setup or the first `ben set`, it writes `ai-shortcut = "Ctrl+]"` together with the value being saved. The provider and the model are written only when the user chooses them.
  - **Existing files.** Never migrated or completed automatically. Ben changes the file only through `ben set`, a completed Ben Setup, or a model saved with Alt+M, and each of those changes only the values it saves. A user upgrading from a file written before D-39 sees the missing setting reported once, with the command that adds it. A file without `provider`, as `ben set default-model` and `ben set api-key` alone used to leave, is reported the same way: `ben set provider anthropic`.
  - **Inspecting and repairing.** `ben --help`, `ben get`, `ben set` and `ben fingerprint` work whatever the state of the file. A missing setting does not make the file invalid, so `ben get` shows `<Not Set>` for it and `ben set` adds it. An invalid file (bad TOML, an unknown key, a bad value) is reported by `get` and `set` with its file and reason, and `set` does not rewrite it (CFG-8); the user corrects it in an editor, guided by that message. The one repair Ben makes itself (D-43, CFG-8): `ben set <key>`, with or without a value, replaces an invalid value of that key, a single string, number or boolean, when everything else in the file is valid. `ConfigFile::load_to_replace(path, property)` reads the file as `load` does but keeps that one value, marked invalid, with its place in the text; `get` gives nothing for it, `invalid_value` gives its text, and `set` replaces it in place, keeping the rest of the file and its comments. Anything else wrong, another key's value, an unknown key, a table or array in its place, broken TOML, is still the error, and nothing is written. Launch and `ben get` stay strict.
  - **Help text (`ben --help`):**
    ```text
    Usage:
      ben                          Start a Bash session with Ben. The first time, Ben Setup
                                   asks for the provider, API key and model.
      ben get <property>           Print a saved setting, or <Not Set>.
      ben set <property> [value]   Save a setting. Without a value, Ben asks for it (useful
                                   for sensitive information).
      ben fingerprint              Print the machine details sent with each AI request.
      ben --help                   Show this help.

    Required settings (Ben does not start while one is missing or invalid):
      provider        Who answers: anthropic, or local (a stand-in for testing, which
                      needs no API key). Set with `ben set provider anthropic`.
      default-model   The Anthropic model ID, for example claude-haiku-5-5. Set with
                      `ben set default-model <model-id>`.
      ai-shortcut     The key that turns the request on the Bash line into a command:
                      Ctrl+] (the default), Ctrl+Space, Ctrl+^, or F2 to F9. On a
                      terminal, `ben set ai-shortcut` offers them in a menu.
      api-key         Your Anthropic API key (not needed for local), kept in the OS
                      credential store, never in the settings file. `ben set api-key`
                      asks for it without showing what you type. `ben get api-key`
                      prints <Not Set>, or <Set> with the key's last four characters,
                      for example <Set> (ends in a7K2).

    Optional settings, edited in the file:
      [appearance] hint_color   The colour of Ben's prompt mark, as #RRGGBB. Default
                                #788A9B.

    The first time you run `ben` in a terminal, Ben Setup asks you to choose a provider,
    enter your API key and choose a model, tests them with one short request, and saves
    them, with ai-shortcut = "Ctrl+]". Without a terminal, run the `ben set` commands
    above first.

    Settings are saved in $XDG_CONFIG_HOME/ben/settings.toml (TOML), by default
    ~/.config/ben/settings.toml.
    ```
  - Ben keeps `ANTHROPIC_API_KEY` out of bash's environment when Anthropic is selected.
- **Implemented: `get`, `set` and help** for `provider` (`anthropic` or `local`), `default-model` (letters, digits, `-`, `.` and `_`, the rule `ben::ai::is_valid_model_id` checks, since the model is shown in Chat's title) and `ai-shortcut` (one of the supported shortcuts, saved and shown normalized; without a value on a terminal, a menu, D-42). `cli` (`src/ben/src/cli.hpp`) parses the arguments and runs the commands; `config` (`src/ben/src/config.hpp`) reads and saves the file. Both are in the private `libben-app.a`, which the `ben` executable links.
  - **Format.** Each setting is a top-level string named after its property, for example `default-model = "claude-haiku-5-5"`. The file is parsed with toml++ (header-only, without exceptions). `set` replaces only the text of the value, so the user's comments, spacing, line endings (CRLF) and a byte order mark are kept. A new setting goes on the line after the last top-level setting, or at the start of the file when there is none, so it never lands inside a table such as `[appearance]`; that line gets a newline if it had none. The optional `[appearance]` table holds `hint_color = "#788A9B"` (CFG-9), the colour of the prompt mark, as `#` and six hexadecimal digits in either case; it may also be written as an inline table or a dotted key. Any other key in the table, or another value, is an invalid file. `ben set` does not write it; the user edits it by hand. The edited text is checked like a loaded file before it is saved.
  - **Checking.** A file that is not valid TOML is reported with the parser's line, column and description. A file that is not valid UTF-8 is a read error, `<path>: stream did not contain valid UTF-8`, not a TOML error. An unknown key, a value that is not a string, an invalid value, or an `api-key` entry (CFG-5) is reported too. `get` and `set` then exit with status 1, and `set` writes nothing. A missing file means nothing is set. Values given to `set` are checked before anything is written, so nothing that could disturb the screen is saved.
  - **Saving.** A new file with a unique name, mode `0600`, is written next to the old one, synced, and renamed over it, so an interrupted save never leaves half a file; then the directory is synced, so the rename survives a crash. The saved file is always `0600`, also when it replaces an existing one. A failed save removes its temporary file. Missing directories on the way to the file, such as `~/.config` and `ben`, are created first, mode `0700`; existing ones are left as they are. Loading never creates anything. If the settings file is a symbolic link, it is read through, but `set` refuses to save through it, so a save never replaces a link or writes to a file somewhere else.
  - **Location.** `$XDG_CONFIG_HOME/ben/settings.toml` when `XDG_CONFIG_HOME` is an absolute path. An empty or relative value is ignored, as the XDG Base Directory specification says, and the file is `~/.config/ben/settings.toml`. The home directory is `HOME`, or the password database when `HOME` is not set. A `HOME` that is set but empty is no home: `cannot find the home directory for ben/settings.toml`, status 1, never the password database. Clearing `HOME` to keep Ben away from the real settings file must never lead it back there.
  - **Exit statuses.** 0 on success, 1 for a settings error, 2 for a command line Ben does not understand. After a cancelled key prompt the status is 1, or 128 plus the signal's number.
  - **Tested:** the argument forms, and the refused ones, including arguments that are not UTF-8; `get` printing exactly `<Not Set>` or the value; `set` asking when no value is given, trimming Unicode whitespace, and saving nothing when nothing usable is typed; one key changed with comments, spacing, CRLF and a byte order mark kept; mode `0600`; symbolic links refused; each kind of bad file reported with the file left byte for byte; invalid values refused; missing directories created `0700` and a directory that cannot be created reported; the location rules; the `ben` executable itself, run with a home directory of its own, with and without `XDG_CONFIG_HOME`. Tests never rely on an empty `HOME` for isolation: each run of `ben` gets its own home directory and never inherits `XDG_CONFIG_HOME`, and a run whose home or configuration directory could resolve outside its test directory is refused before it starts. Under `ctest` the tests also get `HOME` in the build tree and no `XDG_CONFIG_HOME`.
- **Implemented: API key and launch checks.**
  - **Store.** libsecret-1 (the Secret Service) on Linux, behind the `KeyStore` interface (`src/ben/src/credentials.hpp`), which tests replace with an in-memory store. The entry has the attributes `service` = `ben` and `username` = `anthropic-api-key` only, the label `keyring:anthropic-api-key@ben`, and the content type `application/octet-stream`; it is created in the default collection, and saving again updates it in place. More than one matching entry is an error. A locked collection is unlocked first, which can show the store's own prompt. A missing entry is "not set"; any other failure, including a saved key that is not UTF-8, is reported as `cannot use the OS credential store: <reason>`, never as "not set", and the reason never holds the key. **Proposed:** the Security framework Keychain API on macOS and `CredWrite`/`CredRead` on Windows, behind the same interface, with the same entry names and error rule.
  - **`ben set api-key`** never takes the key from the command line (exit status 2), where shell history would keep it, and the refusal never repeats it. It checks the store before asking, then asks on `/dev/tty` with `API key (input is hidden): `. `secret_prompt` (`src/ben/src/secret_prompt.hpp`) turns off echo, line editing and signal keys (`ECHO`, `ICANON`, `ISIG`, `IEXTEN`, `IXON`, `ICRNL`), discards earlier typeahead, and reads byte by byte: Enter finishes, Backspace deletes, `Ctrl+U` clears, `Ctrl+C` or `Ctrl+D` cancels, and only printable ASCII can be part of a key, at most 1,024 bytes. An empty key saves nothing.
  - **Signals while asking.** SIGTERM, SIGHUP and SIGINT get handlers that only store the signal in a `volatile std::sig_atomic_t`; the read loop polls every 100 ms and checks it, so the prompt cancels, an RAII guard restores the terminal settings and then the previous handlers, and Ben exits with 128 plus the signal's number, saving nothing.
  - **`ben get api-key`** prints `<Not Set>`, or `<Set> (ends in a7K2)` with the key's last four characters, so the user can tell which key is saved. A key of four characters or fewer, or one whose last four are not printable ASCII (a key saved by another program), shows only `<Set>`, so the whole key, or a control character, is never shown. An unreachable store gives its error with status 1.
  - **Launch.** `launch_settings` loads the settings file (a broken file stops the launch with its error) and, only for the `anthropic` provider, reads the key; the local stand-in sends nothing, so it needs no key, and with no provider the store is not read either. It then reports every missing required setting, in order (D-39): `ben: provider is not set. Run `ben set provider anthropic` to configure it.`, `ben: API key is not set. Run `ben set api-key` to configure it.`, `ben: default model is not set. Run `ben set default-model <model-id>` to configure it.`, and the two lines for `ai-shortcut` above. An unreachable store gets its own line. Status 1, before the session directory, the terminal or bash are touched. Otherwise ben-shell's `run` receives a `ChatSettings` (provider, model, the key, empty for `local`, the prompt mark's colour, `#788A9B` unless the file sets one, and the AI shortcut) and starts the session; if it cannot start, Ben prints `ben: <error>` with status 1. `ben --help` reads neither the file nor the store. SIGPIPE is ignored, so a reader that stops early, such as `head`, makes writes fail instead of ending Ben.
  - **Tested:** the `api-key` argument forms; the launch check for each missing required setting, all together, an unreachable store, a broken file, an invalid shortcut, and no provider default; `ai-shortcut` parsed, normalized, refused and written into a new file only; `get api-key` and `set api-key` with an in-memory store, including cancellation, a signal, a store that cannot save, and an unreachable store asking nothing; the prompt on a pseudo-terminal: input hidden and the key never shown, `Ctrl+C`, `Ctrl+D`, SIGTERM, SIGINT and SIGHUP cancelling, the terminal settings and the program's own handlers restored, interrupted reads, a hangup, discarded typeahead and no terminal; the `ben` executable with a session bus that leads nowhere, so the real store is never reached. One test against the real Secret Service is opt-in (`BEN_TEST_SECRET_SERVICE=1`) and uses its own `ben-test` identity, never Ben's entry. Verified on Linux only; macOS Keychain and Windows Credential Manager are planned.
- **Implemented (CFG-10, D-38, D-39, D-42; rows 29 and 36, approved 2026-12-14): the AI shortcut.** One top-level setting, `ai-shortcut`, names the key that sends the Bash line for command generation. It follows the existing conventions: a top-level string named after its property, read and written by `ben get` and `ben set`. It is the only configurable key; Alt+Up, Alt+Down and Ben's private integration keys are fixed. There is no general key-binding framework.
  - **Required (D-39).** Whenever Ben creates the settings file, as Ben Setup or `ben set` do when it does not exist, it writes `ai-shortcut = "Ctrl+]"` into it explicitly, so the user can see the key and where to change it. An existing file without `ai-shortcut` stops the launch with the file's name, the setting and the fix, `ben set ai-shortcut Ctrl+]`; Ben uses no key the file does not name, and does not change the file. `ben get ai-shortcut` prints the saved value, or `<Not Set>` as for every setting. (Revised 2026-12-13: D-38 first let a missing setting mean Ctrl+Space.)
  - **Values (D-42).** The supported shortcuts, all measured (TEST-40): `Ctrl+]`, `Ctrl+Space`, `Ctrl+^` and `F2` to `F9`, from the one list described under [Inline assistance](#inline-assistance-d-23). They are compared without regard to case, with optional spaces around `+`, so `ctrl + ]` is `Ctrl+]` and `f5` is `F5`. Ben saves, shows and reports the normalized spelling. Until D-42 the values were `Ctrl+Space` and `Alt+Enter`.
  - **Choosing.** `ben set ai-shortcut VALUE` checks the value against the list. Without a value, on a terminal, a menu titled with the current shortcut offers `Use default (Ctrl+])` or `Choose another shortcut...`, which lists the supported shortcuts with the current one highlighted and marked; Esc in the list goes back, and Esc or Ctrl+C in the first menu saves nothing. Both work when the saved value is invalid (D-43): the menu is then titled `AI shortcut (currently "<value>", not supported)`, the value shown with control characters as `?` and cut to 40 bytes, and nothing is marked current, so the default comes first.
  - **Errors.** Any other value, including other keys, other spellings, an empty value or a value that is not a string, is a settings error (CFG-8). `ben set ai-shortcut` refuses it and saves nothing. A launch stops with the file's name, the supported values and the fix. A file still naming `Alt+Enter` is such an error, which `ben set ai-shortcut` repairs (D-43). Ben never substitutes another key.
  - **Conflicts.** Whether the user's Bash configuration binds the key is known only inside Bash, after `.bashrc` and `.inputrc` are read. A conflict is a binding of the user's own for the configured key in any keymap; readline's defaults for it (`set-mark`, `character-search`, `self-insert`) are not one. A binding for Ben's private ask sequence, `\C-x\C-f`, is also a conflict (until D-43 also the restore sequence `\C-x\C-n`). The integration script then installs nothing for the key, says once, before the first prompt, that the AI shortcut is unavailable because the user's Bash configuration binds the key or one of Ben's sequences, and that `ai-shortcut` can choose another key, and tells Ben. (Implemented as a line the script prints, before the first prompt.) The key keeps passing to Bash unchanged, so the user's binding keeps working. Ben never overrides it.
  - **When it applies.** Read at launch; a change takes effect when Ben is next started.
  - **Alt+Enter, removed by D-42.** It was an optional value with known limits: in vi modes its `ESC` and `CR` could reach Bash apart, or unrecognized, and run the line. The measurements are under [Inline assistance](#inline-assistance-d-23).
- **Proposed:** Typed settings structures (`HistoryLimits`, `RedactionPattern`, `KeyBindings` and others) with default values (default member initializers) live in the binary. A separate `ben-config` library waits until configuration code is substantial.
- **Proposed:** `RedactionPattern` validates on construction: not empty, no line breaks, no control characters (RED-4). An invalid file is reported clearly (CFG-8).

### Ben Setup

**Implemented (SET-1 to SET-9).** The interactive first run, in the private `libben-app.a`: `setup` (`src/ben/src/setup.hpp`) runs the steps, `terminal_menu` (`src/ben/src/terminal_menu.hpp`) draws the menus, `model_choice` (`src/ben/src/model_choice.hpp`) orders the models, and `secret_prompt` reads the key. Anthropic is reached only through `ben-ai`; setup adds no dependency to `ben-ai`, which still links neither `ben-shell` nor `ben-data`.

- **When it runs.** `main` calls `launch_or_set_up`. `can_run_setup` is true when standard input and output are terminals and `/dev/tty` opens. Without a terminal, the launch is the one described under "Launch" above, where an unset provider is listed as missing (D-39). With one, `launch_settings` is checked. Complete settings start the shell directly, with no request to Anthropic. A saved `local` provider is complete without a key. Otherwise `run_setup` runs, and on success the shell starts with the `ChatSettings` it returns. Cancelled: `ben: setup was cancelled; nothing was saved.`, status 1, or 128 plus the signal's number. A broken settings file, an existing one without `ai-shortcut`, or an unreachable credential store is reported before anything is asked. A file setup creates gets `ai-shortcut = "Ctrl+Space"` with the provider (D-39); setup never adds it to an existing file.
- **Steps.** Provider (`Choose an AI provider:`, Anthropic only); key (`Use the saved API key` or `Enter a new API key`, skipped when none is saved; the hidden prompt `Anthropic API key (input is hidden; Enter alone goes back): `); the model list (`Reading the models this key may use...`); the model (`Choose a model:`); the test (`Testing selected model...`). Esc goes back a step and cancels from the first. After a failure a `What next?` menu offers what applies: `Try again`, `Choose a different model`, `Enter a different API key`, `Cancel setup`. The steps reach the terminal and Anthropic only through `SetupIo` (four `std::function`s), which tests replace.
- **Model discovery (`ben-ai`).** `list_anthropic_models` sends `GET https://api.anthropic.com/v1/models?limit=1000` with the key and version headers, and follows `after_id` while `has_more` is true, for at most `kMaxModelPages` (10) pages, each limited to 1 MiB and `kModelListTimeout` (30 s); a longer list is an error, not a partial list. Entries without a valid model ID are skipped, and repeated IDs dropped. `ModelInfo` keeps the ID, a display name with control, bidirectional and line-separator characters removed and cut to `kMaxModelNameChars` (64), and whether `capabilities.structured_outputs.supported` is true. Errors name the cause and replace the key with `[API key]`. The `Transport` seam gained `HttpMethod::Get`; `CurlTransport` refuses a GET with a body.
- **Model order (`model_choice`).** Only models that support structured outputs are offered. Each ID is read as `claude-<family>-<version>[-<date>]` (the older `claude-<version>-<family>-<date>` form is also read). Families go in a fixed display order, Fable, Mythos, Opus, Sonnet, Haiku, then other families alphabetically; within a family, versions compare as numbers, highest first, then dates, latest first. IDs that do not read this way come last. The sort is stable, so models that cannot be told apart keep the API's order. An internal price table of Anthropic's standard list prices, in cents per million tokens, checked against Anthropic's pricing page on 2026-12-10, chooses the highlight: the saved model when it is offered, otherwise the first of the cheapest priced models in the order shown, otherwise the first model. Models missing from the table are labelled `(price unknown)`. Prices are never shown. A stale table can only change the highlight and the label.
- **Verification.** `verify_until_cancelled` builds an `AnthropicProvider` for the chosen model and classifies `kTestRequest` (`list the files in this directory`) with `RequestClassifier` (D-53). It works when the reply is read as every classification is read, whatever the classification, so the model, the key and structured outputs are all checked by one small request. No fingerprint is sent. Until P6 it asked `Reply with a one-line greeting.` through the Chat preview's reply parser.
- **Cancelling a wait.** `run_until_cancelled` runs the model list and the test on a `std::jthread`, while the calling thread watches `/dev/tty` in raw mode every 50 ms for `Ctrl+C` and for SIGTERM, SIGHUP and SIGINT. Either asks the worker to stop through its `std::stop_token` (the provider's `stop()` for the test) and joins it before returning, so nothing outlives the call. Without a terminal the work simply runs.
- **Persistence (SET-7).** After a successful test: the settings file first, only the values that changed (`provider = "anthropic"` and `default-model`), through `ConfigFile::set` with its usual atomic, `0600` saves and `0700` directories under `$XDG_CONFIG_HOME/ben/` (see "Saving" and "Location"); then the key through `KeyStore::set`, only if one was typed in this run. A failure ends setup with `the test worked, but the provider and model could not be saved: <reason>. Setup is not complete.` or `the test worked, but the API key could not be saved: <reason>. Setup is not complete.`, and the shell does not start. There is no rollback: settings saved before a failed key save stay saved. On success: `Setup complete. The API key is saved in the OS credential store, and the provider and model in <path>.`
- **Terminal menu.** `choose(title, labels, selected, escape)` draws below the cursor on `/dev/tty`, never on the alternate screen: the title, the choices with the highlighted one marked `>` and shown in reverse video, and a line naming the keys. Up and Down (CSI and SS3 forms) move, Enter chooses, Esc goes back (the key line says `Esc: back`, or `Esc: cancel` where the caller treats it as cancelling, as `ben set ai-shortcut`'s first menu does), `Ctrl+C` cancels; other keys and sequences are ignored. A lone Esc waits `kEscapeWait` (100 ms) for the rest of a split sequence. A list taller than the terminal scrolls with the highlight, and each line is cut to the width minus one column, so nothing wraps. On exit the menu is erased; a choice leaves the title and the chosen label. Decoding (`KeyDecoder`), selection and scrolling (`MenuSelection`) and the lines to draw (`menu_lines`) are separate from the terminal, so they are tested without one.
- **Raw terminal.** `RawTerminal` (`src/ben/src/secret_prompt.hpp`) owns `/dev/tty` in raw mode, the saved terminal settings and the previous SIGTERM, SIGHUP and SIGINT handlers, and restores them on every exit path. The hidden prompt, the menu and the cancellation watch all use it. The cursor is hidden while a menu is shown and restored by an RAII guard.
- **Tested:** each step and recovery path with a scripted `SetupIo`; nothing saved before the test, the save order, only changed values saved, and each failed save; first-run detection with and without a terminal, an unset provider, a saved `local` provider and complete settings; the model list and the test through a fake `Transport`, never the network; model ordering and filtering; the menu's decoder, selection, scrolling and drawing; the menu, the prompt and the cancellation watch on pseudo-terminals, including split escape sequences, `Ctrl+C`, signals and the terminal restored; and the whole first run on a pseudo-terminal, from no settings to the shell starting, with the key never shown. Tests use synthetic keys and in-memory stores, and never reach Anthropic or the user's settings.

## Data Layer

The `ben-data` library owns persistence.

- **Decided:** SQLite, opened as an in-memory database per process. There are no database files, no sharing between instances, no connection pooling and no background workers. The schema is created when the database opens. Data is discarded when Ben exits.
- **Decided:** SQLite through its C API, with small RAII wrappers in `ben-data` (implemented). The build links the system SQLite; bundling it into release builds is open.
- **Decided:** Foreign key enforcement is turned on for each connection.
- **Decided:** Primary and foreign keys are 64-bit integers (`std::int64_t`).
- **Decided:** Identifiers (`uid`) are UUID v7, stored as text. Timestamps are RFC 3339 text. Enumerations are stored as their variant names.
- **Decided:** Each enumeration's `CHECK` constraint is generated from the enum's `kAll...` list. A new value is accepted by the database as soon as it is added to the enum and its list.
- **Decided:** One-to-zero-or-one relationships are enforced with `UNIQUE` on the foreign key. Sequence numbers are unique within their parent.
- **Decided:** Command output is stored as text, and its byte counts as 64-bit integers. Terminal rendering is separate from the stored output. The stored text is sanitized (see [Output](#output-hist-6-hist-9)).
- **Decided (implemented):** Repositories are free functions that take `Database&`, because `Database` owns the UUID generator. A multi-step write (a timeline entry with its request, a response with its suggestions, an execution with its output, an eviction) runs inside a `Savepoint` (`include/ben/data/sqlite.hpp`): an RAII guard over `SAVEPOINT`, `RELEASE` and `ROLLBACK TO`. It is undone when the guard is destroyed without `commit()`, so an early `return` of an error leaves nothing half-written. Savepoints nest, so the same functions work inside a caller's transaction.
- **Decided (D-6, revised by D-45):** A `shell_interaction` is a timeline entry for either a bash execution or an AI request (`message`), never both. It orders the session; it links nothing.
- **Open:** How embedding vectors are stored (BLOB byte encoding).
- **Decided (D-46, D-49):** Read operations are added as features need them: recall (P4), retention (P2, P5) and troubleshooting selection (P7).
- **Decided (D-52):** `PRAGMA secure_delete = ON` for each connection.

### Session timeline (`ShellInteraction`)

**What it provides.** `shell_interaction` gives every item in a session one position in a single sequence, with `UNIQUE (session_id, sequence_number)` enforced by the database across every kind of item. That is the only reliable way to answer "what happened, in what order" across tables:

- **Timestamps are not enough.** They come from the wall clock, which can jump (NTP corrections, manual changes), and two rows written in the same instant can tie.
- **A shared counter column on each table is not enough either.** The database cannot enforce uniqueness across separate tables.

The core thread assigns sequence numbers on one thread, so the order is exactly the order in which Ben observed events.

**Why it looked redundant.** In the original model, the timeline held executions and chats. Once a conversation belongs to the session (CONV-1), a whole conversation is no longer one point in time, so the `Chat` variant no longer fits.

**Decided (D-6): keep it, and point it at messages.** **Revised 2026-12-14 (D-45):** the timeline orders entries only; nothing links an execution to a request, and the example's `originating message` and the linking below are withdrawn. A timeline entry is either a `BashExecution` or a `Message`. A message is one turn: the user's request, its optional context submission, and the AI's response, which holds any recommendation. The session's history then reads, for example:

```
#1  execution  make build                exit 2
#2  message    "why did the build fail?" + context (#1) → suggestion: CompoundCommand
#3  execution  make clean && make build  exit 0   (originating message: #2)
```

Its value is concrete:

- **Contextual troubleshooting.** "My last three commands" is answered by sequence number. So is "the command after this recommendation".
- **Linking recommendations to executions.** Ben records which recommendation it placed. If the next execution's text equals the placed text exactly, `BashExecution.originating_message_id` is set. If the user edited the command first, it stays empty. It is never a guess.
- **Display.** Ben can show which commands ran between two messages.

Context submissions and placements do not need their own timeline entries. A submission belongs to its message. A placement is recorded through `originating_message_id`.

**Deletion.** Clearing a conversation (CONV-4, D-14) deletes its messages, responses, associated `ContextSubmission` records and message timeline entries. Shell executions and their output remain under normal history retention (HIST-4). Evicting history deletes its execution timeline entries with their items. Sequence numbers then have gaps. Order is still correct, which is the only promise.

### Session History schema (D-45, D-46, D-49; P2)

**Decided 2026-12-14.** It replaces the data model changes below, which are kept as history. `session` and `embedding` are unchanged; `chat` is removed. Every foreign key below is `ON DELETE CASCADE`. Enumerations are stored by name, with `CHECK` constraints from their `kAll...` lists.

| Table | Columns |
|---|---|
| `shell_interaction` | Unchanged; `interaction_type` is `BashExecution` or `Message` (`InteractionType::Chat` becomes `Message`). |
| `message` | `id`, `uid`, `interaction_id` (unique), `request`, `classification` (`CommandAssistance`, `SessionTroubleshooting`, `SessionTroubleshootingWithHistory`, `Refinement`, and from S5 `FollowUp` for an unclassified follow-up; null until known), `status` (`Pending`, `Succeeded`, `Unable`, `Failed`, `Cancelled`), `provider`, `model`, `created_at`, `completed_at`, `error_message`. No `chat_id` or sequence number of its own. |
| `ai_response` | `id`, `uid`, `message_id` (unique), `text`, `created_at`. No `response_type` or `recommended_command`. |
| `ai_suggestion` | `id`, `response_id`, `position` (1 to 3, unique per response), `command`, `description`, `placeable`. |
| `bash_execution` | `id`, `uid`, `interaction_id` (unique), `command`, `working_directory`, `final_working_directory`, `user_name`, `host_name`, `started_at`, `completed_at`, `exit_code`, `pipe_status`, `used_full_screen`, `output_evicted`. No `originating_message_id`, and its index is dropped. |
| `bash_output` | As today (`output`, `is_truncated`, `original_size`, `retained_size`), plus `attribution` (`Certain`, `Uncertain`, `Unattributable`) for HIST-18, used conservatively (D-57). |

`ChatStatus` and `ResponseType` are removed. Eviction deletes the timeline entry, so the cascades remove the rest; embeddings are deleted explicitly. User and host names are stored for the user's own view and never put in a prepared context (D-56).

**Implemented (P2).** `src/ben-data/src/schema.cpp` and `include/ben/data/repositories.hpp`:

- `message_repository`: `create` (a `Pending` request with its timeline entry), `set_classification`, `complete` (refuses `Pending`), `evict` (keeps the newest `kMaxMessages`, 1,000) and `recall` (the query in [AI History](#ai-history-d-46)).
- `ai_response_repository::create`: the text and up to three suggestions, numbered from 1, in one savepoint; a fourth writes nothing.
- `bash_execution_repository::create` writes a finished execution, its timeline entry and its output once (HIST-17). `evict` deletes the oldest executions beyond `Limits::max_executions` (100), then deletes the oldest output and sets `output_evicted` until the session's retained output fits `Limits::max_total_output` (16 MiB).
- The parameter structs (`NewMessage`, `NewExecution`, `Output`) hold `std::string_view`s, read only during the call; the caller keeps the text alive until it returns.

### Data model changes

**Superseded 2026-12-14 by the Session History schema above.** The `Chat`, `AiResponse` and `ShellSuggestion` changes were **Decided**, the others **Proposed**.

| Model | Today | Change | Reason |
|---|---|---|---|
| `Chat` | Belongs to one `ShellInteraction`. Stores `original_command` and `original_cursor_position`. | **Decided:** belongs to the `Session`. Remove the command line fields: they are interface state, not conversation data. Status becomes `Active` or `Ended`. | CONV-1 and CONV-2. |
| `ShellInteraction` / `InteractionType` | Timeline entry for `BashExecution` or `Chat`. | **Decided (D-6):** keep. Variants become `BashExecution` and `Message`. | See [Session timeline](#session-timeline-shellinteraction). |
| `Message` | Belongs to a chat. Request text, completion time. | **Proposed:** also has a unique `interaction_id` (its timeline entry), and `status` (`Pending`, `Completed`, `Failed`, `Cancelled`), taking over the failure states from `ChatStatus`. | Timeline position. Failures are per message. |
| `BashExecution` | `originating_message_id` links a command to a recommendation. | **Proposed:** keep, with the exact-match rule above. Add `used_full_screen: bool`. | HIST-2, HIST-8. |
| `BashOutput` | Text, `is_truncated`, original and retained sizes. | **Proposed:** keep. The text is sanitized, with head and tail plus an omission marker. Cascade delete from the execution. | Already matches HIST-2. |
| `AiResponse` | `response_type` (`Clarification`, `RecommendedCommand`, `Information`) and `recommended_command`, optional text. | **Decided:** `message` (text) and `suggestion`, an optional `ShellSuggestion` (`std::optional<ShellSuggestion>`). Stored as two columns: a nullable kind with a `CHECK` constraint, and the text. `ResponseType` is removed. | The current model can represent invalid combinations. AIR-2 needs scripts and compound commands. |
| `ShellSuggestion` (new enum) | — | **Decided:** `SingleCommand`, `CompoundCommand` and `Script`, each holding its text. | Single versus compound is reported by the AI and only affects display. Both go through `CommandLine` validation before placement. |
| `ContextSubmission` (new) | — | **Proposed:** `message_id` (unique), the exact text, `was_modified`, `status` (`Attempted`, `Sent`, `Failed`), `approved_at`, `sent_at`. | AUTH-12, and honest records under retries. |
| `Embedding` | Polymorphic link to an execution or message. | No change. Eviction deletes embeddings explicitly. | HIST-4. |

Types that are never stored (`CommandLine`, `SessionToken`, the prepared context's types, `ApprovedScript`, `HistoryLimits`) live in the library that enforces their rules, not in `ben-models`. `ben-models` stays data only.

## Embeddings

The `ben-embeddings` library turns text into vectors. Its vectors are what the `embedding` table stores. The current requirements do not use embeddings yet. Embeddings of captured output are derived from sensitive data, and stay local like the history.

- **Decided (implemented):** Embeddings are generated locally: Ben's own tokenizer, then the model run through ONNX Runtime. Ben never calls a remote embedding service.
- **Decided:** The model is `all-MiniLM-L6-v2`, quantized (compressed). It produces 384-dimensional vectors. The model was chosen as the smallest suitable option because Ben's vocabulary is small and descriptive.
- **Decided:** The ONNX Runtime is loaded dynamically from a shared library file that Ben is given the path to. It is not linked into the executable, and the loader does not search system directories.
- **Decided:** Ben never downloads the model or the runtime at run time. Both ship with each release.
- **Proposed:** The runtime and model live in `assets/embeddings/`, which is gitignored, and a build script copies that folder to `embeddings/` beside the executable. The runtime library sits in the same folder as the model. Until then, the tests take their paths from `BEN_ORT_LIBRARY` and `BEN_EMBEDDING_MODEL_DIR`.
- **Decided:** The runtime and model are pinned to known versions and checked against published SHA-256 hashes when they are fetched. The runtime is Microsoft's official ONNX Runtime 1.31.0 release; Ben checks at load that it serves C API version 23.
- **Decided:** The embedder loads on first use, not at startup. If the runtime or model is missing, the error is reported and normal shell use continues without embeddings.
- **Proposed:** The Windows (`onnxruntime.dll`) and macOS runtime libraries are fetched the same way, from their official releases, and a PowerShell equivalent of `build.sh` is written for Windows.
- **Testing under ThreadSanitizer (2026-12-14).** ONNX Runtime's release build is not built for TSan and its symbols are stripped, so its worker threads' own synchronization is reported as data races. In a TSan build only, `ben-embeddings-tests` gets the suppression `race:libonnxruntime.so` from `src/ben-embeddings/tests/tsan.supp`; no other suite does, and every embedding test still runs. The suppression can also hide a race in Ben's use of the library, over memory shared with ONNX Runtime or allocated by it. The file records why it exists, what it can hide, and when to revisit it: a change to the embedder's threading or buffer ownership, a new ONNX Runtime version, or an ONNX Runtime with symbols or built for TSan.

## Modules

- **Proposed:** A `modules/` folder beside the executable holds optional extensions. When Ben starts, it checks whether the folder exists, and if so loads the modules in it dynamically. This is the planned route for plugins. Nothing is built yet. Any module interface must keep the SEC rules: a module must not be able to send captured context or write to the PTY.

## Library Layout

Each library is a static library (`add_library(<name> STATIC ...)`, built as `lib<name>.a`), with its own `CMakeLists.txt` under `src/`, with public headers in `src/<name>/include/ben/` and sources in `src/<name>/src/`. Code is in the namespace `ben::<name>` (for example `ben::ai`). The `ben` executable links the static libraries. Dependencies between libraries are `target_link_libraries` entries, so the arrows below are the links each target is allowed. Static linking puts all of the code in one executable in the end, so AUTH-8 is kept at build time: `ben-ai`'s target must not link `ben-shell` or `ben-data` or use their include directories. Third-party libraries may still be shared libraries (for example ONNX Runtime).

Current:

```
ben (executable)    connects the commands to the terminal, settings file and credential store
└── ben-app         command line (`cli`), settings file (`config`), API key store (`credentials`),
    │                 hidden key prompt (`secret_prompt`), Ben Setup (`setup`, `terminal_menu`,
    │                 `model_choice`); private to the program
    └── ben-shell, ben-ai, toml++ (header-only), libsecret-1
ben-shell           CommandLine, bash version check, readline message filter, ChatSettings,
│                     the shell session and core, AI History in the session (P3), session history
│                     selection, preparation, sensitive-data redaction and Review's editor (S6)
└── ben-ai
ben-ai              ClassificationRequest, RequestKind, RequestClassifier (P6), CommandRequest, the Provider
│                     interface, LocalStandIn, AnthropicProvider, ApiKey, the Anthropic model list
└── libcurl, nlohmann/json
                      Must NOT depend on ben-shell or ben-data.
ben-models          enumerations, no persistence logic               (not yet used by the program)
ben-data            schema, database connection, repositories        (used by ben-shell since P3)
├── ben-models
└── SQLite, Boost.Uuid (headers)
ben-embeddings      local embedding model                            (not yet used by the program)
└── ONNX Runtime (opened with dlopen), utf8proc, nlohmann/json
```

Target, with each library or module added only in the phase that needs it:

```
ben (binary)        core thread, application state and focus, configuration types, wiring
├── ben-shell       + session token, single PTY writer, prompt state, CommandLine,
│                     execution capture and sanitizer, sequence watcher, script storage
├── ben-shell links ben-data (P3): the core thread owns the session database (D-44)
├── ben-ai          Provider interface, Anthropic client (libcurl, nlohmann/json, streaming), command generation,
│                     the RequestClassifier (D-50), troubleshooting requests, response validation
│                     Must NOT depend on ben-shell or ben-data.
├── ben-ui (new)    Script Editor rendering (Review uses the user's own editor, not a ben-ui one; D-62, D-75); `editor` module
│                     with the rendering-free text buffer
├── ben-data, ben-models, ben-embeddings
```

- **Decided:** `ben-models` never depends on `ben-data`.
- **Decided:** Models contain data only. Constructors and business logic are added when a feature needs them.
- **Decided:** `ben-ai` is a separate library target, not a folder inside another one, because the target boundary keeps history out of requests without Send (TRB-5; see [Enforcement points](#enforcement-points)). The boundary is kept by the target's links, include paths and a build check, and by review. The build check is at the end of `src/ben-ai/CMakeLists.txt`: configuring fails if the target's link libraries name `ben-shell` or `ben-data`.
- **Proposed:** `ben-ui` keeps terminal UI dependencies out of the core libraries. The text buffer starts as a module inside it, and becomes its own library only if something outside the UI needs it. Whether `ben-ui` uses a terminal UI library (such as FTXUI or ncurses) is discussed in Phase 2.

### C++ libraries

Each third-party library is approved before it is added (CLAUDE.md). The behaviour each one provides is Decided; libraries marked proposed are not yet approved.

| Concern | Library | Notes |
|---|---|---|
| Build, tests | CMake, GoogleTest | Decided (D-22). |
| HTTPS, streaming | libcurl (decided 2026-12-09; `libcurl4-openssl-dev`, linked through CMake's `CURL::libcurl`, private to `ben-ai`) | Connect and overall timeouts (`CURLOPT_CONNECTTIMEOUT_MS`, `CURLOPT_TIMEOUT_MS`), the idle limit in the progress callback; the body is read in a write callback. |
| JSON | nlohmann/json | Header-only. Decided for `ben-embeddings` and `ben-ai`; parsed without exceptions. |
| PTY | POSIX `forkpty` | No library; ConPTY on Windows later. |
| Raw mode, key decoding | `termios`, Ben's own decoder | Ben decodes the few keys it needs itself (D-20, D-23). |
| Signals | `sigaction` with a self-pipe, or `signalfd` on Linux | No library. |
| Settings file | **Decided (2026-12-09):** toml++ 3.4, header-only, without exceptions | `set` replaces only the value's text, so comments and layout are kept; saves refuse symbolic links. |
| Credential store | **Decided (2026-12-09) for Linux:** libsecret-1. Keychain, Credential Manager later | Behind `KeyStore`. Attributes `service` and `username` only. |
| SQLite | SQLite C API with a small RAII wrapper | Decided. |
| UUIDv7 | **Decided (2026-12-09):** Boost.Uuid `time_generator_v7` (Boost 1.86 or later, header-only) | Owned by `Database`, no global state; UUIDs sort in creation order. |
| Timestamps | **Decided (2026-12-09):** `std::chrono` and `std::format` | RFC 3339 in UTC, with 0, 3, 6 or 9 fraction digits; checked on 300,100 instants across the whole `system_clock` range. |
| Embeddings | **Decided (2026-12-09):** the bundled ONNX Runtime 1.31, opened with `dlopen` and used through its C API (headers: `libonnxruntime-dev`, API version 23, which 1.31 serves); a BERT WordPiece tokenizer of Ben's own, checked against Hugging Face's token ids; utf8proc for Unicode; nlohmann/json for `tokenizer.json` | Vectors match the reference data. The library is closed after every ONNX Runtime object is released. |

## Platform Support

- **Decided:** Ben targets Linux, macOS and Windows.
- **Decided:** Platform-specific code is selected at compile time behind one type per concern. `SessionDir` has a Unix implementation and a Windows placeholder that returns an "unsupported" error.
- **Planned behaviour:** On Windows, `SessionDir::create` fails, so Ben exits at startup with "the readline integration is not yet available on this platform". This meets PLAT-2 until Windows is supported. Development and testing are on Linux.
- **macOS:** The system `/bin/bash` is version 3.2, below the 4.4 minimum. Ben's version check reports this, and the user can install a newer bash, for example from Homebrew. The default macOS shell is zsh, which would need its own integration.
- **Open (D-9):** The Windows shell. PowerShell's PSReadLine offers equivalent hooks (`Set-PSReadLineKeyHandler`, and `[Microsoft.PowerShell.PSConsoleReadLine]::Replace`), and ConPTY replaces the Unix PTY. An interface for shell integrations is introduced only when a second shell is implemented, not before.
