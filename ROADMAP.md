# Ben Roadmap

This document tracks what is built, what comes next and in what order, and the decisions still open. Requirements are in [REQUIREMENTS.md](REQUIREMENTS.md). Design is in [ARCHITECTURE.md](ARCHITECTURE.md).

The user-facing milestones are in [PRODUCT_ROADMAP.md](PRODUCT_ROADMAP.md). Roles and working-tree coordination are in [AGENTS.md](AGENTS.md).

Each phase is delivered as a series of small tasks. Each task is proposed, approved, implemented and reviewed on its own, as described in [CLAUDE.md](CLAUDE.md).

## Current State

Ben is a C++23 application, built with CMake and tested with GoogleTest. Each library is a static library (`lib<name>.a`) linked into the `ben` executable. 507 GoogleTest tests pass with strict warnings, clean under AddressSanitizer and UBSan; the threaded tests are also clean under ThreadSanitizer (December 12, 2026).

| Area | State |
|---|---|
| `ben` command line: `--help`, `get`, `set`, `fingerprint`, the API key in the OS credential store, launch checks | Implemented. Plain `ben` checks the required settings (`provider`, `default-model`, `ai-shortcut`, and the key unless `local`; D-39), then starts Bash in a PTY. |
| Ben Setup: first-run detection, provider, hidden key entry, model discovery, family-ordered model menu, test request, saving, then the shell | Complete (approved 2026-12-11). Runs when a setting is missing and a terminal is available. Anthropic is the only provider offered. |
| `CommandLine`: validated command text, the only text that may be placed on the command line | Implemented and tested (SH-7). |
| Bash version check, OSC 7777 message filter | Implemented, tested and used by the shell session. |
| SQLite schema (8 tables), and repositories that create and complete sessions, interactions and executions | Implemented. Not used by the binary. |
| Local embeddings | Implemented. Not used by the binary. |
| AI request and reply types, `Provider` interface, local stand-in provider, `AnthropicProvider` | Implemented and tested. Used by the Chat preview. |
| Bash in a PTY, session directory, integration script, session token, line access, core thread, prompt state | Implemented and tested. Chat's activation uses the command pipe; reading and replacing the line have no caller while placement is off. |
| Chat preview (opt-in, `BEN_CHAT_PREVIEW=1`): `Ctrl+]` at the prompt, questions to Anthropic or the local stand-in, command choices, whole-command view, paging, input editing, conversation memory | Complete (approved 2026-12-10). Deferred since 2026-12-13 (D-32): kept in the code, not extended, and not current product behaviour, until D-29. Placing a command in Bash is off. |
| Inline assistance (D-23): the AI shortcut, Ctrl+Space by default (D-37), turns a plain-language request on the Bash line into up to three commands; the machine fingerprint; a thinking line; the first command placed on the line; Ctrl+Up and Ctrl+Down cycle, and Up and Down lead back to the question (D-40) | Decided 2026-12-13, refined the same day (D-32 to D-34, D-37 to D-39). Keys verified (D-24). The machine fingerprint and `ben fingerprint` (row 33), command generation in `ben-ai` (row 34), and the shortcut with its setting, the required settings and the request (row 29) implemented; thinking, placement and cycling not implemented. The next work. |
| Execution capture, history, Context Editor, scripts | Not started. |

### Libraries

| Library | State |
|---|---|
| `ben-ai` | `src/ben-ai/`, `libben-ai.a`: `ChatRequest`, `ReplySource`, `Reply`, `CommandChoice`, `kMaxChoices`, `ProviderError`, the `Provider` interface and `LocalStandIn`; `ApiKey`, which never prints its key (`ApiKey(hidden)`) and refuses text that is not valid UTF-8 or only whitespace; `is_valid_model_id`, `is_valid_utf8` and `trim`. **`AnthropicProvider`: Complete** (approved 2026-12-09): `include/ben/anthropic.hpp` and `kDefaultMaxTokens`; the private `Transport` seam (`src/transport.hpp`) and `CurlTransport` (`src/curl_transport.hpp`), libcurl and nlohmann/json linked privately. For Ben Setup, `list_anthropic_models` (`GET /v1/models`, every page up to 10, names sanitized, `ModelInfo` with structured-output support) and `HttpMethod::Get` in the transport. For the Chat milestone, `AnthropicProvider::stop()` (a `std::stop_source`; permanent, safe from any thread) ends a request in progress within about a second and makes later requests send nothing. 65 GoogleTest tests (`ben-ai-tests`): the request and reply types and `LocalStandIn`; the provider through a recording fake transport (the exact request bytes, the stream split at every byte, limits, nesting, every error message with the key hidden, `stop()` before and during a request); `CurlTransport` against a server on the loopback interface (body as it arrives, error statuses, stopping, disconnects, the idle and overall limits, a refused connection, plain HTTP refused, a stop before connecting, while connecting, while waiting and while streaming). The UTF-8 validator was checked against a strict decoder on 1.4 million cases. |
| `ben-models` | `src/ben-models/`, `libben-models.a`: the four enums with their stored names and `kAll...` lists. Entities planned. 1 GoogleTest test. |
| `ben-data` | **Complete, awaiting review.** `src/ben-data/`, `libben-data.a`: SQLite RAII wrappers (`Connection`, `Statement`), `Database::open_in_memory` and the schema, and the three repositories as namespace functions (`include/ben/data/repositories.hpp`). UUIDv7s come from Boost.Uuid `time_generator_v7`, owned by `Database`. Timestamps are stored as RFC 3339 text in UTC by the private `timestamp_text`, which was checked on 300,100 instants across the whole `system_clock` range. An update of an unknown id gives a `DataError` with `not_found`. 26 GoogleTest tests. Links the system SQLite and Boost headers. |
| `ben-embeddings` | **Complete** (approved 2026-12-09). `src/ben-embeddings/`, `libben-embeddings.a`: `Embedder`, with the model's standard pipeline: a BERT WordPiece tokenizer, the bundled ONNX Runtime 1.31 opened with `dlopen` (C API, version 23, checked at load), mean pooling and normalization. All five model files must exist, and `config.json` and `special_tokens_map.json` must be valid JSON. Vectors match the reference data in `tests/data/reference.json`. Token ids match Hugging Face's reference tokenizer on every code point except 618 characters added or reclassified after Unicode 8.0, which its tables predate (documented in `src/tokenizer.hpp`, one of each kind pinned by tests). 12 GoogleTest tests; 11 need `BEN_ORT_LIBRARY` and `BEN_EMBEDDING_MODEL_DIR` and are skipped without them. Not yet used by the binary. |
| `ben-shell` | **Bash runs inside Ben: Complete** (approved 2026-12-09). `src/ben-shell/`, `libben-shell.a`. Public: `run(ChatSettings)` (`include/ben/shell/run.hpp`), `CommandLine` (`include/ben/shell/command_line.hpp`, rejects text that is not valid UTF-8 with `InvalidUtf8{offset}`), `ChatProvider` and `ChatSettings` (hides the key when printed; the key is optional, empty for `local`). Private: the bash version check; the readline message filter; `SessionDir` (`0700`, random name, exclusive `0600` files, the command pipe, removed on destruction); `SessionToken` (one-time file delivery, constant-time `authenticate`, redaction, hidden printing); the integration script, compiled in from `shell/readline-integration.bash`, and the bash command and environment; `ShellSession` (bash on a PTY through `posix_spawn` with a new session, resize, `SIGHUP` then `SIGKILL` termination, reaped on destruction); `RawModeGuard` and `terminal_size`; `SignalWatcher` (`SIGWINCH`, `SIGTERM`, `SIGHUP` through a self-pipe); `StopSignal` (`eventfd`); the bounded `Queue`; `PtyWriter`, the only writer to the PTY; `Core`, which owns prompt state, paste tracking and `LineAccess` and is the only terminal writer; `FileDescriptor` (RAII, move-only) and strict UTF-8 decoding. Threads are `std::jthread`s, stopped through `StopSignal` and joined. **Chat milestone: Complete** (approved 2026-12-10). Private: `Handoff` (`src/readline/activation.hpp`, the activation messages and the hold of keys typed after `Ctrl+]`); `ChatPreview` (`src/chat_preview.hpp`, no I/O: key decoding, input editing, rendering, replies, the command chooser, the command view and paging); `prohibited_characters.hpp`, shared with `CommandLine`; in `run.cpp`, `SessionProvider` and the shutdown guard that stops the provider before the core joins its worker. 218 GoogleTest tests, including real bash runs of the integration script, of the core with Chat, and of `run()` on a pseudo-terminal with a temporary home and `TMPDIR`. |
| `ben` | **Complete** (approved 2026-12-09). `src/ben/`: the `ben` executable (`src/main.cpp`) and the private `libben-app.a`. `config` (`src/config.hpp`, toml++ header-only without exceptions): `set` replaces only the text of the value, so comments, spacing, CRLF and a byte order mark are kept; a new setting goes on the line after the last one; each edited text is checked again before it is saved; saves write a uniquely named `0600` temporary file, sync it, rename it into place and sync the directory; missing directories are created `0700`; saving through a symbolic link is refused; a file that is not UTF-8 is a read error; an empty `HOME` is no home (ARCHITECTURE, "Configuration"). `secret_prompt` (`src/secret_prompt.hpp`): the key is read from `/dev/tty` with echo, line editing and signal keys off; SIGTERM, SIGHUP and SIGINT handlers only store to a `volatile std::sig_atomic_t`; an RAII guard restores the terminal and the previous handlers on every exit path. `credentials` (`src/credentials.hpp`): the Secret Service through libsecret-1, with attributes `service` and `username` only and the label `keyring:anthropic-api-key@ben`; `KeyStore` has `get` and `set`, `OsKeyStore` is the real store and `TestStore` (tests only) the in-memory one. `cli` (`src/cli.hpp`): arguments, help, messages and exit statuses (0; 1 for settings and store errors; 2 for usage; 128 plus the signal for a signalled key prompt). SIGPIPE is ignored. 48 GoogleTest tests, including 8 on a pseudo-terminal for the key prompt and 7 that run the executable. Every run of `ben` in the tests gets a home directory of its own, never inherits `XDG_CONFIG_HOME`, and is refused before it starts if its home or configuration directory could resolve elsewhere; under ctest the tests also get `HOME` in the build tree and no `XDG_CONFIG_HOME`. One test against the real Secret Service is opt-in (`BEN_TEST_SECRET_SERVICE=1`) and uses its own `ben-test` identity. **Ben Setup: Complete** (approved 2026-12-11): `setup` (`src/setup.hpp`: the steps, `launch_or_set_up`, `can_run_setup`, `run_until_cancelled` and the wrappers that list models and send the test request), `terminal_menu` (`src/terminal_menu.hpp`), `model_choice` (`src/model_choice.hpp`, the internal price table), and `RawTerminal` in `secret_prompt`, now shared by the prompt and the menu. Tests include the whole first run on a pseudo-terminal and the model list and test request through a fake transport. |

C++ does not enforce some security rules at compile time: a moved-from object still exists, nothing forbids `const_cast` or copying a private field's contents, and library boundaries hold only through CMake target links. Each step names those gaps and covers them with `static_assert`, compile-failure build tests, runtime checks or review (ARCHITECTURE, "Enforcement points").

## Functional Checklist

The first objective is a complete, working Ben with its established behaviour: the commands, keys, screens, messages and security rules described in ARCHITECTURE.md. No new features are started until every row below is Complete.

Statuses: **Not Started**, **In Progress**, **Complete** (implemented, its tests pass with strict warnings and sanitizers, and its behaviour has been checked against the reference behaviour, including real bash and a real terminal where it applies), **Blocked** (waiting for a decision or another row).

| # | Area | Functionality | Status | Notes |
|---|---|---|---|---|
| 1 | `ben` program | `--help`, `get`, `set`, exit statuses, messages | Complete | |
| 2 | `ben` program | Settings file `$XDG_CONFIG_HOME/ben/settings.toml`, by default `~/.config/ben/settings.toml` (TOML, comments kept, private atomic saves) | Complete | Kept on purpose: CRLF and a byte order mark; an empty `HOME` is no home. |
| 3 | `ben` program | API key: hidden prompt, OS credential store, `get api-key` ending only | Complete | Linux (libsecret). |
| 4 | `ben` program | Launch checks (key, model, broken file, unreachable store) | Complete | |
| 5 | `ben` program | Launch starts the shell session (`run`) | Complete | A startup error is printed as `ben: <error>` with exit status 1. |
| 6 | Shell | `CommandLine` validation | Complete | |
| 7 | Shell | Bash version check | Complete | Runs first at startup, before the terminal or any file is touched. |
| 8 | Shell | OSC 7777 message filter | Complete | |
| 9 | Shell | Session directory (`0700`, random name, exclusive `0600` files, command pipe, removal on exit) | Complete | Names come from `getrandom`. A directory is left behind only if Ben is killed with `SIGKILL`. |
| 10 | Shell | Session token: generation, one-time file delivery, authentication, redaction, hidden printing; authenticated message parsing | Complete | Constant-time comparison. A moved-from token authenticates nothing. |
| 11 | Shell | Integration script and bash startup (`--init-file`, token first, `~/.bashrc`, bindings in emacs, vi-insert and vi-command, environment kept clean) | Complete | The script is compiled into the library from `src/ben-shell/shell/readline-integration.bash`. `BEN_CHAT_PREVIEW=1` sets `BEN_ACTIVATION=1` for bash (row 16); neither reaches bash's programs. |
| 12 | Shell | PTY, raw-mode relay, window resizing, `SIGTERM`/`SIGHUP`, terminal restore, launch directory, exit message | Complete | Ben ends when the PTY output ends, so a background job that keeps the PTY open keeps Ben running (unchanged behaviour). After the first `SIGTERM` or `SIGHUP`, later ones are ignored while Ben shuts down. |
| 13 | Shell | Core thread, bounded event channel, core-owned PTY writer | Complete | Events: `Queue` with capacity 64; `close()` releases blocked senders and receivers. Reader threads stop through an `eventfd` and are joined. |
| 14 | Shell | Readline line access: read and replace requests, timeouts, suspension | Complete | Chat's activation writes its answers through it (`send_answer`). Read and replace requests have no caller while placing a command is off. |
| 15 | Shell | Prompt state (`prompt` and `start` messages) and bracketed-paste tracking | Complete | |
| 16 | Chat | Activation key and focus handoff (opt-in Chat preview) | Complete | Deferred since 2026-12-13 (D-32); the handoff is reused by inline assistance. Approved 2026-12-10. `Ctrl+]` with `BEN_CHAT_PREVIEW=1` only; without it the key stays readline's. In vi mode as well as emacs. |
| 17 | Chat | Chat screen: questions, waiting line, replies, Escape and the key back to the shell, draft and conversation kept | Complete | Deferred since 2026-12-13 (D-32). Approved 2026-12-10. Chat Component Checkpoint 1 (2026-12-12, accepted 2026-12-13, deferred with the preview): earlier turns are sent with each question, within 50,000 characters, in memory for the session (CHAT-2, CHAT-5). Added on purpose: cursor editing in the input (Left, Right, Home, End, Delete, Backspace and typing at the cursor), with sideways scrolling. Provider stopped and worker joined at exit. |
| 18 | Chat | Command chooser, whole-command view, Page Up and Page Down | Complete | Deferred since 2026-12-13 (D-32). Approved 2026-12-10. Placing a command in Bash is off. |
| 19 | AI | Request and reply types, `Provider` interface, local stand-in | Complete | |
| 20 | AI | `ApiKey`, model id rule | Complete | |
| 21 | AI | Anthropic provider: streaming request, structured reply, errors, limits | Complete | Approved 2026-12-09. Used by Chat (rows 16 to 18). Compared with the reference on 3,136 offline cases (no difference) and 20 loopback scenarios (one difference: the wording of a malformed-response error). The shutdown delay of an outstanding request was settled in the Chat milestone with `stop()` (ARCHITECTURE, "Shutdown"). |
| 22 | Data | Schema, repositories, UUIDs, timestamps | Complete | Not used by the program yet. |
| 23 | Data | Local embeddings | Complete | Not used by the program yet. |
| 24 | All | End-to-end check in a real terminal on Kubuntu | Not Started | After rows 5 to 21. |
| 25 | `ben` program | Ben Setup: first-run detection, provider menu, hidden key entry, model discovery, family-ordered model menu, test request, saving, shell start | Complete | Approved 2026-12-11. Added on purpose: there is no reference behaviour to compare. Anthropic only; models are grouped by family, prices choose the highlight and are never shown. |
| 26 | Shell | Prompt mark: `β` (or `-B` outside UTF-8 locales) before the Bash prompt, in `[appearance] hint_color` | Complete | Added on purpose (SH-11, CFG-9). Drawn by Ben's prompt hook; the colour follows the terminal's colour support. |
| 27 | Shell | Model dialog: `Alt+M` shows the provider and model; `E` lists the models in SET-5 order; Enter saves and switches, Esc cancels | Complete | Added on purpose (SET-10, TEST-35); awaiting review. Drawn as a centred, bordered box on the alternate screen, re-centred on resize. A toast below the prompt confirms a chosen model. Always available, not behind the Chat preview, unless the user binds `\em`. No test request on selection. A question already sent finishes with its original provider. |
| 28 | Inline | Key verification: what several terminals send for Ctrl+Space, Alt+Enter, Alt+Up and Alt+Down, and how bash and readline handle it in every keymap; the AI shortcut never submitting the line (ASK-10, D-24, TEST-40) | Complete | Test-only, measured 2026-12-13 in xterm, Konsole, `tmux` and `screen`, and accepted the same day; results in ARCHITECTURE.md. Led to D-37 and D-38. |
| 29 | Inline | Requesting: the AI shortcut (Ctrl+Space, or Alt+Enter if configured) recognized by Ben, translated, confirmed by bash with the line; the `ai-shortcut` setting and conflict reporting (CFG-10, TEST-43); the line sent with the instructions and the fingerprint, and nothing else (ASK-1 to ASK-4) | Complete | Awaiting review. With the required settings (D-39). Keys typed while a request is pending are discarded. The reply's placeable commands are kept, not placed; the line is never changed; a line that cannot be sent, an error, `unable` or nothing placeable rings the bell, with the status left to row 31. No cancel key yet (D-26, row 30). |
| 30 | Inline | Thinking: the request kept, the animated thinking line, every key discarded, cancel (ASK-5 to ASK-8) | Not Started | |
| 31 | Inline | Acknowledged placement of the first suggestion, and the status when none can be placed; Up and Down leading back to the question through `__ben_restore` (SUG-1, SUG-7 to SUG-10, TEST-44) | Not Started | |
| 32 | Inline | The indicator, cycling with Ctrl+Up and Ctrl+Down, Esc cancelling in emacs mode, Enter removing the indicator (SUG-2 to SUG-6, SUG-11, D-40) | Not Started | |
| 33 | Inline | Machine fingerprint: the five fields from `uname`, `os-release` and the `$BASH_VERSION` that the Bash inside Ben reports through the authenticated channel, once per session (FP-1 to FP-6, TEST-41) | Complete | Awaiting review. `ben fingerprint` shows the block with `Bash: unknown`. Sent nowhere until rows 34 and 29. |
| 34 | AI | Command generation in `ben-ai`: the stateless request, the fixed instructions, the `{ status, commands, reason }` schema and its validation (AIR-1 to AIR-7, TEST-42) | Complete | Awaiting review. `Provider::generate_commands`, reusing `AnthropicProvider`'s transport, key handling, streaming, errors and `stop`; the `CommandLine` check in ben-shell (`placeable_suggestions`). Tested through a fake transport; nothing calls it yet (row 29). |

## Requirement Coverage

| Group | Status | Notes |
|---|---|---|
| SEC | Partial | The Chat preview shows AI replies, but nothing executes or places AI output: placement is off, and nothing is ever sent to Bash from Chat (SEC-1, SEC-3). The request has no `tools` field (SEC-4). Only the submitted question is sent. `CommandLine` is implemented (SH-7). `ben-ai` links neither `ben-shell` nor `ben-data`. The authorization types and placement from Chat are planned. |
| ASK, FP, SUG | Not started | Decided 2026-12-13 (D-23, D-33). ASK-9 withdrawn. Checklist rows 28 to 34. |
| SH | Partial | SH-7 is met by `CommandLine`. The shell session, the session token, authenticated messages, prompt state and line access exist and are tested. Chat opens only at the prompt outside bracketed paste, and keys typed after `Ctrl+]` are held and never reach Bash (SH-4). Placement from Chat waits for Phase 4. The prompt mark is shown before the prompt (SH-11). `Alt+M` opens the model dialog under the same rules, and a binding of the user's own is kept. |
| HIST | Schema only; deferred | The schema holds executions and their output. No capture, boundaries, sanitizing or retention. No consumer in the current scope (D-32). |
| CHAT, CONV | Deferred (D-32) | CHAT-1 withdrawn. Implemented in the legacy opt-in Chat preview only: questions with no shell context, replies with or without choices, and conversation memory within a 50,000-character budget, kept for the session (CHAT-2 to CHAT-5, CONV-1, CONV-2). Kept in the code, not extended. Requests made with the AI shortcut are stateless. |
| CTX, RED, AUTH | Deferred (D-32, D-30) | — |
| AIR | Partial | Revised for command generation (D-34): the success-or-unable schema and its validation are not started (AIR-1, AIR-2, AIR-5). Implemented for the legacy Chat preview, and reusable: commands taken only from a structured field (AIR-3), replies treated as untrusted (AIR-4), each command checked as a `CommandLine` (AIR-6), structured outputs and stop-reason handling in `AnthropicProvider`. |
| CMD | Not started | `CommandLine` is the foundation. CMD-1 and CMD-7 revised for inline assistance (D-23). |
| SCR, TMP | Deferred (D-32, D-30) | — |
| CFG | Partial | `$XDG_CONFIG_HOME/ben/settings.toml` (by default `~/.config/ben/settings.toml`) in TOML, with `ben get`, `ben set` and `ben --help` for `provider`, `default-model` and `api-key`, the key in the OS credential store (CFG-1, CFG-2, CFG-4, CFG-5, CFG-8), and the `[appearance]` table with `hint_color` for the prompt mark (CFG-9). Other settings (CFG-3, CFG-6) wait for Phase 9; the AI shortcut (CFG-10) comes with requesting (Phase 2). |
| SET | Complete | Ben Setup (SET-1 to SET-9), with TEST-29 to TEST-33. The model dialog (SET-10), with TEST-35. |
| UI | Partial | The Chat preview is drawn on the alternate screen, so the shell's screen comes back unchanged. A static waiting line is shown while a reply is awaited, and waiting never blocks the shell or Chat (UI-5, without animation). At exit Ben stops the provider, restores the screen and the terminal's mode, and removes its private directory without waiting more than about a second (UI-12). There is no cancel key (UI-11). The compact pane needs a prototype. |
| PLAT | Partial | The bash version check runs at startup (PLAT-3). Platforms other than Linux are planned. |

## Phases

Each phase depends on the phases before it unless noted otherwise. The order delivers general questions before contextual troubleshooting, because general questions need no shell context and therefore no authorization workflow.

**Reprioritized 2026-12-13 (D-23, D-32).** Ben is an intelligent Bash shell: command generation on the Bash line is the next work. Phase 2 now delivers requesting a command with the AI shortcut, and Phase 4 the suggestions on the line. Phase 3's provider work is done, and its conversation work is deferred. Phases 5 to 8 (history, editors, context authorization, scripts) are deferred until D-30 reconciles them with D-32.

### Phase 1 — Shell integration hardening

Goal: a safe, wired-in way to place text on the command line. No AI yet.

1. `CommandLine` type with validation and unit tests (done), and `LineAccess::replace_line` accepting only a `CommandLine` (SH-7, TEST-17).
2. Session token (D-16, TEST-23), delivered through a one-time file, read-only and unexported under `set -a`, failing closed (SH-10). Under `set -a`, Ben's functions and helper variables must not be exported to child processes.
3. Bindings in the emacs, vi-insert and vi-command keymaps. A test of the cursor unit with non-ASCII text: on bash 5.2.21 under `C.UTF-8`, `READLINE_POINT` counts characters, not bytes, so the integration script converts, and the protocol and `BashLineMessage::cursor` stay in bytes.
4. Bash version check before startup and in the integration script (PLAT-3). Ben exits with a clear message if bash is missing or older than 4.4, before changing the terminal or creating files. The check itself is done.
5. Core thread and event channel. The keyboard and PTY reader threads send events to it. The core thread becomes the single PTY writer and the single terminal writer. Wire `LineAccess` into `run`, reporting a failed pipe write or timeout as "the shell integration is unavailable" (SH-10). Showing the message to the user is a Phase 2 follow-up, because no line request has a caller until the Chat Component.
   - Step 1: the core thread, a bounded event channel, and a core-owned PTY writer thread.
   - Step 2: line requests as state in the core thread (start, match each authenticated payload, time out), so output keeps being displayed while a reply is awaited. `LineAccess` is non-blocking (`start_read`, `start_replace`, `handle_payload`, `check_timeout`, `deadline`), and the key is sent only after its command is written. The core loop owns `LineAccess`, checks deadlines after every event, ends a pending request when bash exits, and suspends line requests for the session after a timeout. The late-edit limitation must be reviewed before a live replacement caller is added (ARCHITECTURE, "Readline line access").
6. The `prompt` message from `PROMPT_COMMAND`, and prompt-state tracking, including leaving `AtPrompt` when Bash accepts a command. Refuse to place a command unless `AtPrompt`. Define the activation gate as `AtPrompt` outside bracketed paste (SH-4, D-20). Hold user keys during line operations (SH-8, TEST-22).
7. Harden `SessionDir`: generate unpredictable names from OS randomness and use exclusive `0600` creation for all regular session files, including the integration script (TMP-1, TMP-6, TEST-20). Reuse the existing token-file helper. Verify collisions or existing files and links cannot cause replacement.

### Phase 2 — Requesting a command with Ctrl+Space (reprioritized 2026-12-13)

Goal: ASK-1 to ASK-10, FP-1 to FP-6, AIR-1 to AIR-7, CFG-10. The AI shortcut, Ctrl+Space by default, at the Bash prompt sends the line, with the machine fingerprint, as a request for commands, and Ben waits safely. Design in ARCHITECTURE.md, "Inline assistance" and "Machine fingerprint".

1. Key verification, test-only: the bytes several terminals send for the shortcut candidates, Alt+Up and Alt+Down, and readline's handling of them in every keymap, with no terminal preferred (ASK-10, D-24, TEST-40). Complete 2026-12-13; results in ARCHITECTURE.md. Ctrl+Space became the default (D-37) and the shortcut configurable (D-38).
2. The machine fingerprint, collected and formatted, unit-tested, sent nowhere yet; the Bash version sent once by the integration script with the session token, unauthenticated or repeated reports rejected, `unknown` until it arrives; `ben fingerprint` (D-36) (FP, TEST-41). Complete 2026-12-13, awaiting review.
3. Command generation in `ben-ai`: the stateless request, the fixed instructions, the schema and its validation, through a fake transport (AIR, ASK-3, TEST-42, D-35). Complete 2026-12-13, awaiting review.
4. The AI shortcut in `Handoff`. Ctrl+Space (NUL) recognized at the prompt outside a paste, translated to a private sequence, with the Enter guard. When configured, Alt+Enter (`ESC CR` in one read) translated the same way, plus a bash binding of `\e\C-m` to the handler as a safety net that Ben declines. The integration script's ask binding, installed only without a user's own binding, a conflict reported once, and a handshake whose confirmation carries the line. The request sent; the line checked as sendable (ASK-1 to ASK-4, SH-4, TEST-36).
   The `ai-shortcut` setting: `Ctrl+Space` or `Alt+Enter`, read at launch, required, written explicitly into a new settings file, a missing or other value refused with the fix named (CFG-10, D-38, TEST-43). With it, the required-settings policy: `provider`, `default-model` and `ai-shortcut` required, the implicit Anthropic fallback removed, existing files never migrated, the help text listing the required settings and their commands (CFG-1, SET-1, D-39, TEST-29). Complete 2026-12-13, awaiting review (row 29).
5. Thinking: the thinking line with its animated ellipsis, every key discarded, output still displayed, cancel (ASK-5 to ASK-8, TEST-37).

**Deferred, waiting for D-29 (formerly Phase 2, "Chat Component shell and presentation"):** alternate-screen detection and the sequence watcher, the expanded and compact presentations with their prototype (D-1, D-1a), focus switching (UI-2, UI-6 to UI-8), and showing "the shell integration is unavailable" in Chat (SH-10). The overlay exists as the legacy Chat preview. Inline assistance must still report an unavailable integration on the row below the prompt.

### Phase 3 — AI integration (done) and general questions (deferred)

Goal, as first planned: CHAT-2 to CHAT-5 and CONV-1 to CONV-5 for general questions. **Deferred 2026-12-13 (D-32)**, apart from the provider work, which is done and is reused by Phase 2: the `Provider` interface, `AnthropicProvider` with streaming, structured outputs, stop reasons, limits and `stop()`, and the worker thread. Conversation memory is implemented in the legacy Chat preview and kept unchanged. Items 4 and 5 (chat models and repositories, the conversation lifecycle) wait for a possible later conversational feature, which is not designed now.

1. The `ben-ai` library: `Provider` interface, recording fake, conversation request assembly (D-7 rules).
2. The Anthropic client: streaming HTTPS request, event parsing, structured output schema, stop-reason handling, response validation.
3. The AI worker thread: cancellation flag, retries for transient errors, events to the core thread, bounded shutdown (UI-5, UI-11, UI-12, TEST-28).
4. Model changes: `Chat` belongs to the session, `Message` gets a timeline entry and status, `AiResponse` gets `ShellSuggestion`. Repositories for chats, messages and responses.
5. Conversation lifecycle: continue, new conversation, clear messages, responses and associated message timeline entries (CONV-4, TEST-2). Phase 7 extends clear to context submission records (D-14).
6. Activity indicator (the thinking line, Phase 2), and sanitized rendering of AI text (AIR-4).

Dependencies: libcurl and nlohmann/json, decided for `ben-ai` (ARCHITECTURE, "C++ libraries").

### Phase 4 — Suggestions on the command line (reprioritized 2026-12-13)

Goal: SUG-1 to SUG-9 and CMD-1 to CMD-7 (CMD-5 deferred), under inline assistance (D-23).

1. From Phase 2: the validated reply, at most three commands, each checked as a `CommandLine` (AIR-5, AIR-6).
2. The acknowledged `place` request: the integration script's handler and `LineAccess`, with the expected line, the expiry and single-use request numbers, tested against real bash in every keymap and connected to no key (SUG-9, TEST-39). Its primitives were probed under D-21.
3. Placing the first suggestion when a reply arrives; the status when none can be placed, with an `unable` reply's reason; the question kept by bash and put back before the first Up or Down (SUG-1, SUG-7, SUG-8, SUG-10, D-40).
4. The indicator and its hint, cycling with Ctrl+Up and Ctrl+Down, Esc cancelling in emacs mode, and Enter removing the indicator before Bash runs the line (SUG-2 to SUG-6, SUG-11, TEST-38, TEST-44).
5. Rejected recommendations: say why when none can be placed (CMD-6).
6. Deferred with HIST: link the next execution to the suggestion when its text matches exactly.

The chooser, whole-command view and paging of the legacy Chat preview stay as they are. The D-21 plan (a reviewed-state chooser, `Ctrl+E` and Enter executing) is withdrawn: D-23 superseded it.

### Phase 5 — Execution capture and history

**Deferred 2026-12-13 (D-32).** Kept as planned work, outside the current scope, until D-30 decides whether and how it returns under D-32.

Goal: HIST-1 to HIST-10. Can run in parallel with Phases 2 to 4. It depends only on Phase 1.

1. `start` and `command` messages (resolve D-4 by prototype).
2. Output sanitizer, including token replacement before retaining or storing output (HIST-9, TEST-16). Test every split within a token across PTY chunks, including one-byte input chunks, and check stored output and derived context. Decide between a hand-written state machine and an existing VT parser library.
3. Capture with bounds (head plus tail ring buffer) and full-screen detection (HIST-6, HIST-8).
4. Model changes: `InteractionType` variants `BashExecution` and `Message` (D-6), `used_full_screen`, cascades. Output repository and read queries.
5. `HistoryLimits` defaults and eviction (HIST-4, TEST-5). Execution and output linking tests (TEST-4).

### Phase 6 — Text editing core

**Deferred 2026-12-13 (D-32).** Kept as planned work, outside the current scope, until D-30 decides whether and how it returns under D-32.

Goal: the shared, rendering-free text buffer. Independent of Phases 2 to 5.

1. Grapheme-aware buffer, cursor and selection, including block (`Ctrl+K`) and line (`Ctrl+L`) selection (TEST-7).
2. Edits, undo and redo.
3. Search.
4. `RedactionPattern` and redaction of a selection or token (RED, TEST-6, TEST-8).

Dependencies to discuss: grapheme segmentation and display width (utf8proc, already used by `ben-embeddings`, provides both).

### Phase 7 — Context authorization and contextual troubleshooting

**Deferred 2026-12-13 (D-32).** Kept as planned work, outside the current scope, until D-30 decides whether and how it returns under D-32.

Goal: CTX, AUTH, CHAT-6, CHAT-7, CHAT-9 and CHAT-10. Needs Phases 3, 5 and 6.

1. The `authorization` module typestates, with unit tests, `static_assert` checks and build tests that must fail to compile (TEST-10 to TEST-15, TEST-25).
2. Send operation integration: the body is built once, retries reuse it, and failure returns an `ApprovedContext` (TEST-24, TEST-26).
3. Serializing selected executions, or the current command line, to the review text, with truncation and full-screen notices (CTX-2, CTX-5, CHAT-10).
4. The Context Editor's rendering and keys. Read-only display while approved. Approval invalidation.
5. Send flow: the unmodified-context warning, send and cancel (AUTH-5, AUTH-10, TEST-13). Test zero transmission before send and cooperative cancellation without retries once transmission begins.
6. `ContextSubmission` storage with `Attempted`, `Sent` and `Failed`. Display sent or possibly disclosed context in the conversation (AUTH-12, TEST-13). Clearing the conversation deletes its submission records and keeps shell history (CONV-4, D-14, TEST-2). Verify later requests follow CONV-7 and CONV-8 (TEST-27).
7. Selecting executions from the chat (CHAT-9).

### Phase 8 — Script recommendations

**Deferred 2026-12-13 (D-32).** Kept as planned work, outside the current scope, until D-30 decides whether and how it returns under D-32.

Goal: SCR and TMP. Needs Phases 4 and 6.

1. Prefer `$XDG_RUNTIME_DIR` on Linux when available, with the system temporary directory as fallback. Reuse Phase 1’s random session names and exclusive private file creation.
2. `ScriptStore` and `ApprovedScript`: numbered, never overwritten (TMP-3, TMP-4, TEST-18).
3. The Script Editor, using the Phase 6 buffer.
4. Quoted invocation placed as a `CommandLine` (TMP-5, TEST-19).
5. Cleanup of abandoned directories at startup (TMP-8, TEST-20).

### Phase 9 — Configuration file

Goal: CFG-2 to CFG-8.

1. TOML parsing into the existing settings types. Report errors clearly (CFG-8). Started early: the settings file with `get` and `set` for `provider` and `default-model`, the API key, launch checks and Ben Setup are done.
2. Key bindings beyond the AI shortcut (CFG-6), only if needed: the AI shortcut is a single top-level setting, `ai-shortcut`, brought forward to Phase 2 (CFG-10, D-38), and the suggestion keys stay fixed. (Superseded: the `[key-bindings]` table with the ask key and the suggestion keys, 2026-12-13; earlier, `toggle-chat` and `place-command`, D-23.)
3. `max-command-choices`: default 3, accepting 1 to 9.
4. Decide whether a separate `ben-config` library is warranted.

Dependencies: toml++ (decided). `set` keeps the user's comments and layout when it changes one key.

### Later

- Windows: ConPTY, a shell decision (D-9), and the private directory and script rules.
- macOS: zsh integration.
- Showing AI text while it streams.
- Using embeddings, for example to propose relevant past executions for troubleshooting.
- Inline suggestions while typing, without pressing the AI shortcut.
- The Chat Component's presentation work, if D-29 keeps the Chat Component (see Phase 2).
- Several sessions per process.

## Next Task

Milestone "Bash runs inside Ben" (checklist rows 5 and 9 to 15) is Complete (approved 2026-12-09). Its behaviour was compared with the reference end to end, in a PTY with a temporary home and a private Secret Service, and matched byte for byte. Milestone "AnthropicProvider" (checklist rows 19 and 21) is Complete (approved 2026-12-09). Reviews also open: `ben-shell` step 1 and `ben-data`.

The Chat milestone (rows 16 to 18) is Complete (approved 2026-12-10). Ben and the reference executable were run end to end in a PTY with the local stand-in, each with a temporary home, `TMPDIR` and private Secret Service, through 12 scenarios: asking, choosing and viewing a command, a paste, the draft kept across reopening, a reply arriving while Chat is closed, Enter while waiting, paging on a 40 by 10 screen, resizing while open, `Ctrl+]` while a program runs, vi mode, `SIGTERM` and `SIGHUP` with Chat open or a reply pending, `exit` while a reply is pending, and the key without the preview. Chat's screens matched byte for byte in every run, as did the exit statuses, the restored terminal modes, the files left in the home directory and the absence of leftovers in `TMPDIR`. Outside Chat's screens, Bash's redraw of its prompt next to the switch of screens varies from run to run in both executables, because Bash's output and Chat's messages travel on separate channels; that redraw is the only text excluded from the comparison. With the Anthropic provider and no network at all, both show the error and stay usable; the only difference is the network detail in the message (`host not found` here), the known wording difference of row 21. The cursor-editing keys are a deliberate addition and were checked separately.

Ben Setup is Complete (approved 2026-12-11, checklist row 25): the settings file in `$XDG_CONFIG_HOME/ben/settings.toml`, and the interactive first run (SET-1 to SET-9).

Chat Component Checkpoint 1, conversation memory, is Complete (accepted 2026-12-13) and deferred with the Chat preview. Work on `Ctrl+Space` and the separate Chat interface stopped on 2026-12-13 (D-23, D-32).

**Next:** command generation on the Bash line (D-23), in small checkpoints awaiting approval. Key verification (row 28, D-24) is complete, with Ctrl+Space as the AI shortcut (D-37), the `ai-shortcut` setting (D-38) and required settings (D-39) decided. The fingerprint (row 33), the command-generation request and reply (row 34), and requesting with the shortcut, its setting and the required settings (row 29) are complete and awaiting review. Next come thinking, with the cancel key (row 30, D-26), placement with the status (row 31) and cycling (row 32). The end-to-end check in a real terminal (row 24) follows.

## Decision Log

| ID | Decision | Date |
|---|---|---|
| D-1 | Full-screen programs take over the terminal. The Chat Component is not shown with them, and its presentation is restored afterwards. Overlay first. Compact pane by scroll region, subject to a prototype. Terminal emulator only as a fallback. | 2026-12-04 |
| D-22 | C++23 with CMake: one static library (`lib<name>.a`) per library, linked into the `ben` executable, GoogleTest, `std::expected` for errors, clang-format and clang-tidy. Each third-party library is proposed and approved on its own. | 2026-12-09 |
| D-12 | The model is the user's `default-model` (no built-in default). Replies of at most 2,048 tokens; 10 s to connect, 60 s without data, 120 s for the whole request. | 2026-12-09 |
| D-2 | Threads and channels (`std::thread` and a mutex-guarded queue), no async runtime (no Asio). AI requests run on worker threads, with cooperative cancellation and bounded shutdown. | 2026-12-04 |
| D-3 | Blocking HTTPS with streaming responses. libcurl (decided 2026-12-09). | 2026-12-04 |
| — | Settings file in TOML at `$XDG_CONFIG_HOME/ben/settings.toml` (location decided 2026-12-10), with `ben get`, `ben set` and `ben --help`. A normal launch requires a saved `default-model` and API key (CFG-1 revised); an invalid file stops a launch (CFG-8 revised). Anthropic is the provider after setup; `local` is for testing. | 2026-12-07 |
| — | Ben Setup runs on the first launch in a terminal when the provider, model or (except for `local`) key is missing; an unset provider counts as missing there; without a terminal it is listed as missing too (D-39, row 29: the implicit Anthropic fallback is removed). Nothing is saved before one test request works; then the settings file (changed values only), then the key (only a new one), with no rollback. Models are grouped by family (Fable, Mythos, Opus, Sonnet, Haiku, then others alphabetically), highest version first; an internal price table chooses the highlighted model, and prices are never shown (revised 2026-12-11). Anthropic is the only provider offered. | 2026-12-11 |
| — | The model can be changed during a session with `Alt+M` (not `Ctrl+M`, which terminals send as Enter). Enter saves the highlighted model with no confirmation and no test request; replaced providers live until the session ends, so a question already sent finishes with its original model. `Alt+M` is bound in every keymap unless the user has bound `\em`, and starts a hold only when `ESC m` arrives in one read. | 2026-12-11 |
| D-6 | Keep `ShellInteraction` as the session timeline. Entries are a `BashExecution` or a `Message`. | 2026-12-04 |
| D-7 | Earlier AI responses may be resent as conversation history, and this is documented. Original captured context is never reattached without new authorization. Deferred 2026-12-13 (D-32): applies to the legacy Chat preview only; requests made with the AI shortcut are stateless. | 2026-12-04 |
| D-8 | `Ctrl+R` redacts the selection or token immediately. Lines and blocks are selected with separate keys (`Ctrl+L`, `Ctrl+K`, `Shift` + movement). | 2026-12-04 |
| D-10 | The unexecuted command line is captured context, and goes through the Context Editor. Revised 2026-12-13 by D-23: the line the user submits with the AI shortcut is sent as their request, authorized by that key for that one request. | 2026-12-04 |
| D-14 | Clearing a conversation deletes its associated `ContextSubmission` records along with messages, responses and message timeline entries (CONV-4). Shell execution history follows HIST retention. | 2026-12-06 |
| D-16 | The session token reaches bash through a one-time file in the private session directory (exclusive creation, `0600`). Bash receives only the path, reads the token into a read-only, unexported `__ben_` variable before `~/.bashrc`, and deletes the file. Failure disables the integration. An environment variable was rejected: it would leave the token readable in `/proc/<bash pid>/environ` for the whole session. Remaining exposure (a short-lived file, crash leftovers, same-user processes) is documented. | 2026-12-06 |
| D-17 | While a full-screen or other interactive program runs, the chat key passes through to it, and the Chat Component does not open. | 2026-12-04 |
| D-18 | Ben actions are keyboard-only. The status line shows action keys and confirmations use in-terminal prompts answered with the keyboard. | 2026-12-06 |
| D-19 | The proposed key map is the starting point, adjusted after use. | 2026-12-04 |
| D-20 | Raw byte passthrough while the shell has focus. Ben recognizes its own keys only while bash is at its prompt, never while a program owns the terminal. Ben's own key decoding while its components have focus (library open). Extended 2026-12-13 by D-23: every key is discarded while a request made with the AI shortcut is processing. | 2026-12-04 |
| — | `ben-ai` library with no dependency on `ben-shell` or `ben-data`. Typestate authorization with restricted construction and duplication. Retries cannot bypass authorization. Sent context is exactly the reviewed text. `ShellSuggestion` replaces the recommendation fields. No AI tools, including provider-side tools. Unsafe command text is rejected. Secure private directories and file creation. Prompt-state tracking. Single PTY writer. Bash version detection. vi-mode bindings. `Chat` belongs to `Session`. Session token. | 2026-12-04 |
| D-23 | **Inline assistance is Ben's primary interaction** (refined 2026-12-13). The AI shortcut (Alt+Enter when decided; Ctrl+Space by default since D-37) at the Bash prompt sends the line, a plain-language request, for command generation only; Enter still submits to Bash. Each request is stateless: Ben's fixed instructions, the machine fingerprint (D-33) and the line, nothing else. While the AI works, the request stays on the line, `Thinking, please wait...` animates beneath the prompt, and every key is discarded. The reply (D-34) gives one to three ranked commands or a reason; the first command that can be placed replaces the request, unexecuted, with `Suggestion 1 of <n> · Alt+↑/↓ to cycle` beneath the prompt; Alt+Up and Alt+Down cycle, wrapping (keys replaced by Ctrl+Up and Ctrl+Down, D-40); Enter removes the indicator and Bash runs the line. Ben recognizes the shortcut itself and forwards a private sequence, so it never reaches Bash; Bash performs and acknowledges every replacement. Supersedes `Ctrl+Space` as the Chat key and the separate Chat Component; the shortcut itself became Ctrl+Space again by D-37. Revises SH-4, SEC-6, CHAT-3, CHAT-10, CMD-1, CMD-2, CMD-6, CMD-7, UI-1, UI-4, UI-5, CFG-6, AIR and D-10; withdraws CHAT-1 and ASK-9; adds ASK, FP and SUG. | 2026-12-13 |
| D-32 | **Design principle: Ben is an intelligent Bash shell, not a conversational AI application wrapped around Bash.** Bash is the primary interface at all times; getting a command never needs a mode switch, a panel or a separate screen; dialogs and alternate-screen views are only for configuration. Conversation history, the Chat Component and general-purpose AI discussion are outside the current scope, and the Chat preview and conversation memory are kept in the code, not extended. Context troubleshooting, scripts and their editors are deferred until D-30 reconciles them with this principle. | 2026-12-13 |
| D-33 | **Machine fingerprint.** Exactly: operating system, distribution and version (`os-release` `NAME` and `VERSION_ID`), kernel version, CPU architecture (all three from `uname(2)`), and the Bash version that the Bash inside Ben reports as `$BASH_VERSION` through the authenticated channel (revised 2026-12-13; formerly the startup check, which runs a different Bash process). No CPU model, user name, host name, network details, environment, history, output or directory information. Collected once per session with no new subprocess, each value bounded and checked, `unknown` when unreadable, sent only with a request made with the AI shortcut. Bash version reporting approved 2026-12-13: sent once with the session token; unauthenticated or repeated reports rejected; `unknown` until it arrives. | 2026-12-13 |
| D-34 | **Command-generation reply.** Structured outputs with `{ status: success \| unable, commands: [{ command, description }], reason }`: one to three commands, best first, or a reason. Ben validates the schema itself and rejects a reply that breaks it, including more than three commands; each command must pass `CommandLine`; neither check is taken as proof that a command is correct or safe; nothing is executed. Reuses `AnthropicProvider`. The legacy Chat preview keeps its own schema. | 2026-12-13 |
| D-24 | **Key verification measured** (2026-12-13, test-only; results in ARCHITECTURE.md, "Inline assistance"). In xterm, Konsole, `tmux` and `screen`, Alt+Enter is `ESC CR` (xterm takes it for full screen by default), Alt+Up and Alt+Down are `ESC [1;3A` and `ESC [1;3B`, and Ctrl+Space is NUL. Every key arrived in one read. Ben accepts only those forms. Forwarded to Bash, `ESC CR` executes the line in vi modes, also split across reads; no Ctrl+Space encoding executes it. VTE, kitty, Alacritty, WezTerm and macOS terminals were not available and are unverified. Accepted 2026-12-13; the shortcut is D-37. Alt+Up and Alt+Down were replaced by Ctrl+Up and Ctrl+Down (D-40), which send `ESC [1;5A` and `ESC [1;5B` in the same terminals. | 2026-12-13 |
| D-37 | **Ctrl+Space is the default AI shortcut** (approved 2026-12-13). It is the shortcut users learn: type a request at the prompt, press Ctrl+Space, review, cycle or edit the suggestion, press Enter. Verification (D-24) found that no form of Ctrl+Space executed the line in any keymap, while Alt+Enter can execute it in vi modes when its bytes arrive apart, after a pending prefix followed by a split, or in an encoding Ben does not recognize. Ctrl+Space (NUL) is recognized at the prompt outside a paste and translated to a private sequence, with the Enter guard. Alt+Enter stays supported only as an explicitly configured choice: translation plus a bash binding of `\e\C-m` to the handler, as a safety net that Ben declines. It is not advertised in onboarding, the README's main workflow or primary documentation, and its limits are documented with the setting; no further work goes into removing them. Where a terminal, the desktop, an input method or a `tmux` prefix takes Ctrl+Space, that is documented, not worked around. | 2026-12-13 |
| D-38 | **The `ai-shortcut` setting** (approved 2026-12-13; implemented, row 29). A top-level string in `settings.toml`, following the existing settings conventions: `ai-shortcut = "Ctrl+Space"` or `"Alt+Enter"`, compared without regard to case, with optional spaces around `+`, normalized to those spellings. A new settings file is written with `ai-shortcut = "Ctrl+Space"`. Revised by D-39 (2026-12-13): the setting is required, so an existing file without it is a configuration error naming the fix, `ben set ai-shortcut Ctrl+Space`, and Ben does not change the file; it first meant Ctrl+Space. Any other value is a settings error (CFG-8) that names the supported values; nothing is substituted. A user's own readline binding of the configured key is kept, Ben's binding is not installed, and the conflict is reported once. Applied at the next launch. No general key-binding framework. | 2026-12-13 |
| D-35 | **Command generation is a separate `Provider` method** (architecture approved 2026-12-13, implemented the same day as `generate_commands`, not yet called). A second method beside `reply`, with its own request and reply types, stateless, reusing the Anthropic transport, authentication, streaming and stop wherever practical, and the strict schema of D-34; the conversational API and its implementation are kept unchanged for possible later use. `LocalStandIn` returns fixed commands. | 2026-12-13 |
| D-36 | **`ben fingerprint`** (approved and implemented 2026-12-13). Prints the fingerprint block exactly as a request would send it, through the same formatter, reads no settings and sends nothing (FP-5). Outside a session no Bash is running to report its version, and none is started to ask, so it shows `Bash: unknown` (settled 2026-12-13). | 2026-12-13 |
| D-39 | **Required and optional settings** (approved 2026-12-13; implemented with the `ai-shortcut` setting, row 29, awaiting review). Required: `provider`, `default-model` and `ai-shortcut` in `settings.toml`, and the API key unless the provider is `local`. A launch needs each present and valid, with no fallback for a missing one: Ben never chooses Anthropic, a model or a key for the user, so the implicit Anthropic provider without a terminal is removed. A missing required setting is a clear error naming it and its `ben set` command; an invalid one is a settings error (CFG-8). Optional: `[appearance] hint_color`; later settings are classified as they are introduced. A new settings file gets `ai-shortcut = "Ctrl+Space"`; the provider and model only as the user chooses them. Existing files are never migrated or completed automatically. `ben --help`, `get`, `set` and `fingerprint` work whatever the state of the file. The help text lists the required settings and their commands. Revises D-38 and the first-run rule for an unset provider. | 2026-12-13 |
| D-40 | **Ctrl+Up and Ctrl+Down cycle suggestions; Up and Down lead back to the question** (approved 2026-12-13; not implemented). Supersedes Alt+Up and Alt+Down (D-23). Ctrl+Down shows the next suggestion and Ctrl+Up the previous one, wrapping both ways. Ben takes them only during suggestion mode, as `ESC [1;5B` and `ESC [1;5A` in one read at the prompt outside a paste; otherwise they reach Bash unchanged, and Ctrl+Left and Ctrl+Right are never intercepted. Any other key ends suggestion mode and is forwarded; an edited suggestion is the user's and is never replaced. Up and Down keep Bash's history: readline saves the unfinished line when it is first left, which after a placement is the suggestion (investigated 2026-12-13, emacs and vi), so bash's `place` handler keeps the question and a token-free `__ben_restore` handler puts it back over the unedited suggestion, sent by Ben in front of the first Up or Down. Readline then restores the question on the way back. No history entry is changed and the question is never added to history. Esc cancels and restores in emacs mode; in vi modes it is forwarded unchanged. Limitations: only the arrow keys restore (emacs `undo` still reaches the question after other history commands; vi does not); macOS takes Ctrl+Up and Ctrl+Down for Mission Control by default; rxvt's encoding is not accepted. Settles part of D-27. Revises SH-4, ASK-10, SUG-3 to SUG-5, TEST-38, TEST-40; adds SUG-10, SUG-11, TEST-44. | 2026-12-13 |
| D-31 | **Closed 2026-12-13 (D-32).** Keys for a new conversation and for clearing it: moot, as requests are stateless and conversations are deferred. | 2026-12-13 |
| D-21 | **Closed, superseded by D-23.** Ask from Bash was adopted in a revised form (the AI shortcut, for command generation, not an opt-in, no Chat screen). Enter executing the reviewed command was rejected: Ben never submits a line. The probed `place` request and the line carried by the handshake are reused. | 2026-12-13 |
| — | `Ctrl+Space` as the key that opened Chat is no longer planned. A test-only prototype (2026-12-12) made it reliable by translating NUL into a private sequence, but the work stopped when D-23 changed the interaction. The technique was reused, and Ctrl+Space became the AI shortcut (D-37). | 2026-12-13 |

## Open Decisions

| ID | Decision | Recommendation | Needed by |
|---|---|---|---|
| D-1a | Outcome of the compact pane prototype. | Pass all items on the checklist, or fall back. Waits for D-29. | If D-29 keeps the Chat Component |
| D-4 | Source of command text: Enter rebinding, or `history 1` in `PS0`. | Prototype both. | Phase 5 |
| D-5 | Output truncation: head and tail split, line-boundary cuts. | Keep head and tail, cut at line boundaries where possible. | Phase 5 |
| D-9 | Windows shell: PowerShell, bash, or both. | Decide when Windows work starts. | Later |
| D-11 | Show AI text as it streams, or only when complete. | Only when complete, at first. Streaming transport is already decided. | Phase 3 |
| D-13 | Script interpreters other than bash. | Bash only, at first. | Phase 8 |
| D-15 | Embedding vector encoding, several sessions per process. | Unchanged. | When needed |
| D-25 | Whether a suggestion's description is shown, and where: in the indicator row, on demand, or not at all. The reason of an `unable` reply is shown in the status row (SUG-7). | Not at first: the indicator stays `Suggestion <i> of <n> · Ctrl+↑/↓ to cycle`. Revisit after use. | Phase 4 |
| D-26 | The key that cancels a request while it is processing (UI-11, ASK-8). | `Ctrl+C` or Esc, the request kept on the line. Every other key is discarded. | Phase 2, step 5 |
| D-27 | Partly settled by D-40: any key other than Ctrl+Up and Ctrl+Down ends cycling, and an edited line is never replaced. Still open: whether Bash's output or a resize ends it, and whether the AI shortcut works at a continuation prompt. | Output and a resize keep suggestion mode; the indicator is drawn again. No AI shortcut at a continuation prompt, which bash does not report. | Phase 4 |
| D-28 | A guard against a reflex Enter just after a suggestion is placed. | Consider discarding Enter, `Ctrl+J` and `Ctrl+O` for about 300 to 500 ms after placement. Weigh it against D-23's "Enter runs the line" and against surprise. | Phase 4 |
| D-29 | Whether to remove the deferred Chat preview and its conversation memory from the code, or keep them for a possible later conversational feature, for example a dedicated Ben command (not designed now). | Keep them, unchanged and off by default, until command generation is in use; then decide. | After Phase 4 |
| D-30 | Whether contextual troubleshooting (CHAT-6 to CHAT-10, CTX, RED, AUTH), scripts (SCR, TMP) and their full-screen editors return, and how, under D-32, which keeps alternate-screen views for configuration. | Open. | Before any of Phases 5 to 8 |

## Risks and Limitations

| Risk | Effect | Mitigation |
|---|---|---|
| Forged Ben messages in command output | Wrong command line read, wrong execution boundaries, keys sent to a running program. | Session token (Phase 1). Limits documented in ARCHITECTURE. |
| Trigger keys reaching a running program | Unwanted input to `vim` or another program. | Prompt state, single PTY writer (Phase 1). |
| Enter pressed twice, or held, around asking | The placed command runs before review. | Under D-23, every key typed while a question is processing is discarded, never replayed, and placement needs no key (CMD-7, ASK-6, SUG-8). An Enter pressed after placement is the user's; a short guard is open (D-28). |
| Alt+Enter, when configured, reaching Bash as `ESC` and `CR` | In vi-insert and vi-command, readline takes `ESC` as leaving insert mode and `CR` as accept-line, so the request would run as a command. Measured 2026-12-13: this happens when the bytes arrive in separate reads, when the terminal sends an encoding Ben does not recognize (8-bit meta in a non-UTF-8 locale), when a user binding in one keymap keeps Ben's off, and with xterm's Alt+keypad-Enter, which sends a plain `CR`. | Ben recognizes the chord in one read and never forwards it. A bash binding of `\e\C-m` can catch a split that readline still joins (within `keyseq-timeout`). Ctrl+Space, a single byte with no `CR`, avoids the risk and is the default (D-37). Alt+Enter is used only when configured, with these limits documented (CFG-10). |
| Ctrl+Space taken before Ben sees it | Nothing happens: an input method (IBus, fcitx), macOS's input-source switch, or a `tmux` prefix takes the key. In emacs, it replaces readline's default `set-mark`. | Documented, not worked around. A user's own binding of the key is kept and the conflict reported. `ai-shortcut` can name another supported key (CFG-10). |
| The fingerprint revealing more than intended | Identifying details leave the machine. | Five fixed fields in a fixed type; the host name, user name and other `os-release` keys never read into it; values bounded and checked; documented for the user (FP, D-33). The kernel and distribution versions are sent, which the user is told. |
| A malformed or hostile reply | Wrong or dangerous text offered as a command. | Schema validation in Ben, `CommandLine` on every command, nothing executed, the user reviews and decides (AIR-5 to AIR-7). |
| Alt keys differing between terminals | A key does nothing, or a terminal takes it (full screen, input methods; Option on macOS). | Verification per terminal (D-24, ASK-10). A configurable AI shortcut (CFG-10). |
| A replacement acting late or on the wrong line | A command placed over text the user typed, or into a program. | Bash performs and acknowledges each replacement only at its prompt, over the expected line, once, before expiry (SUG-9). Unacknowledged placements are reported, never retried. |
| Instructions injected into shell output | The AI recommends something harmful. | Context is data, not instructions. No tools. Mandatory preview. Never executed. |
| AI text with escape sequences or bidirectional characters | Screen manipulation, or a command that looks different from what it does. | Sanitized rendering. `CommandLine` rejects them. |
| Exfiltration through AI tools | Context sent to third parties. | No tools, including provider-side tools (SEC-4). |
| Captured text placed in a plain user message by a code mistake | Unauthorized sending. | Dependency boundary. Tests with the recording provider (TEST-14). Code review. |
| Request fails or is cancelled after transmission begins | The provider may have received context. | Keep an honest `ContextSubmission` record of possible disclosure (AUTH-12). |
| An AI request outstanding when Ben exits | Exit could wait up to 120 s for the request's worker thread. | Settled in the Chat milestone: Ben calls `AnthropicProvider::stop()` before joining the worker, so a request ends within about a second. The local stand-in is not stopped and finishes its one-second pause. Stopping during a name lookup is untested, since it would need a real network. |
| AI responses quoting earlier context | That text is sent again with later turns. | Documented (CONV-8). New conversation or clear removes it. Deferred with conversations (D-32): a request sends no earlier turns. |
| Partial scroll regions on some terminals | Lines may miss the scrollback while the compact pane is open. | Prototype checklist. Overlay as fallback. |
| Programs that reset the terminal | Compact pane disturbed. | Sequence watcher repairs it. |
| Blocking HTTP reads | Slow cancellation. | Cooperative check between stream events. Immediate logical cancellation. |
| Length-preserving redaction | Reveals the length of secrets. | Documented (RED-7). |
| Output capture through a PTY | Merged stdout and stderr. Screen-drawing programs. Background job output. Nested shells. | Documented limits (ARCHITECTURE, Execution Capture). |
| macOS system bash 3.2 | Integration fails. | Version check and a clear error (Phase 1). |
| Unbounded output | Memory growth. | Bounded during capture (HIST-6). Flow control while the overlay is open. |
| Rules the compiler cannot enforce | A moved-from authorization value can still be used; a library could link `ben-shell` by mistake; memory errors. | `static_assert` and compile-failure tests, runtime checks on moved-from state, CMake target links reviewed, sanitizers (ASan, UBSan) in tests. |
| Abnormal termination (`SIGKILL`, power loss) | Leftover private directory, possibly with an undeleted token file. | Startup cleanup. `$XDG_RUNTIME_DIR`. The token is useless once its session has ended. |
