# Ben Architecture

Status labels: **Decided** means agreed and implemented or ready to implement. **Proposed** means the direction is agreed but the detail needs prototyping. **Open** means no decision yet.

## Purpose

Ben is a cross-platform, AI-enhanced command shell. It presents a shell that behaves like bash, and offers AI assistance on demand. See [README.md](README.md) for the product vision.

## Process Model

- **Decided:** Ben runs as an application started from the user's login shell, not as the login shell itself. Bash stays the login shell, so profile loading and login behaviour are unchanged. Making Ben the login shell is deferred until it is stable enough to replace bash.
- **Decided:** Ben wraps a single, long-lived bash process. Environment variables, aliases, functions, history and the working directory persist across commands, exactly as they do in a normal bash session.
- **Decided:** Ben does not parse or execute shell syntax. Bash handles pipes, redirection, globbing, job control and expansion.
- **Decided:** Ben does not echo the command line. Bash echoes it, so Ben's output matches a normal bash session.
- **Decided:** Ctrl+C is forwarded to bash. It stops the running command and Ben stays open. Ben does not exit on Ctrl+C.
- **Decided:** Command output is streamed as it arrives, character by character. It is not buffered by line.
- **Proposed:** Bash runs inside a pseudo-terminal (PTY), not connected through plain pipes. Programs such as `ls` colouring, `vim`, `less`, `sudo` and `ssh` need a terminal to behave correctly. This direction is subject to prototyping.
- **Proposed:** Ben reads command metadata from bash through a hidden escape sequence, emitted by `PROMPT_COMMAND`, rather than by embedding a marker in `PS1`. The sequence carries the session identifier, the working directory and the exit code. It is invisible to the user and does not replace the user's prompt.

## Sessions

- **Decided:** One Ben process owns one session, and the session's database lives only as long as that process.
- **Open:** Whether Ben will later manage several sessions at once, such as tabs or split shells. The design should not block it, but no registry is built yet.

## Runtime and Concurrency

- **Decided:** Ben uses the `tokio` async runtime. Reading user input, reading bash output and handling signals run as concurrent tasks.
- **Decided:** Ben reads terminal input through a crate rather than platform APIs. The specific crate is part of the PTY prototype.

## User Interface

- **Decided:** Ben is keyboard-only. No feature requires a mouse, and no feature uses buttons or dialogs.
- **Proposed:** The screen is split. The shell occupies most of the height, and an AI pane sits below it, similar to Emacs windows. The AI pane appears on demand and is hidden until first used.
- **Proposed:** A configurable hotkey moves focus between the shell and the AI pane. Switching to the AI pane passes the current command line and recent context to the AI.
- **Proposed:** The AI interaction is a chat, not a form. The user types a request, and Ben answers in the pane. Escape or the toggle key returns focus to the shell.
- **Decided:** Ben never runs an AI-suggested command without the user pressing Enter. A suggestion is written into the shell's input line for the user to review and edit.
- **Open:** How suggestions are presented while typing, such as inline suggestions in the shell. This is separate from the core task-completion feature and is deferred.

## Configuration

- **Decided:** User settings live in `.benrc`, the Ben equivalent of `.bashrc`. The AI hotkey is configurable there.

## AI Integration

- **Decided:** AI assistance is deliberate. Ben calls the AI only when the user presses the hotkey or sends a message. Ben never calls the AI on its own.
- **Open:** The AI provider, the model and how requests are authenticated. The prompt context is limited to what the user has chosen to share: the current command line, the working directory, and recent history.

## Data Layer

The `ben-data` crate owns persistence. See the crate layout below.

- **Decided:** SQLite, opened as an in-memory database per process. There are no database files, no sharing between instances, no connection pooling and no background workers. The schema is created when the database opens. Data is discarded when Ben exits.
- **Decided:** SQLite is built into the executable through the `rusqlite` `bundled` feature. Users install nothing separately. Builders need a C compiler.
- **Decided:** Foreign key enforcement is turned on for each connection.
- **Decided:** Primary and foreign keys are 64-bit integers (`i64`).
- **Decided:** Identifiers (`uid`) are UUID v7, stored as text. Timestamps are RFC 3339 text. Enumerations are stored as their variant names.
- **Decided:** Each enumeration's `CHECK` constraint is generated from the enum itself, using `strum`. A new variant is accepted by the database as soon as it is added to the enum.
- **Decided:** One-to-zero-or-one relationships are enforced with `UNIQUE` on the foreign key. Sequence numbers are unique within their parent.
- **Decided:** Command output is stored as text, and its byte counts as `u64`. Terminal rendering is separate from the stored output.
- **Decided:** Repositories are free functions that take `&Connection`. A multi-step write runs inside a `rusqlite::Transaction`, which dereferences to a connection, so the same functions work in either case. The caller decides when to commit.
- **Decided:** A `shell_interaction` is either a bash execution or a chat, never both, and this is recorded in its `interaction_type`. AI-only questions are chats.
- **Open:** How embedding vectors are stored. The `vector` column is a BLOB, and the byte encoding of the `f32` values is decided when the embedding repository is written.
- **Open:** Read operations. Repositories currently create and complete rows only. Reads are added when a feature needs them.
- **Open:** Whether to enable the `rusqlite` `uuid` and `chrono` features instead of converting values by hand. The current code converts by hand.

## Embeddings

The `ben-embeddings` crate turns text into vectors. Its vectors are what the `embedding` table stores.

- **Decided:** Embeddings are generated locally by `fastembed`, which runs the model through ONNX Runtime. Ben never calls a remote embedding service.
- **Decided:** The model is `all-MiniLM-L6-v2`, quantized (compressed). It produces 384-dimensional vectors. The model was chosen as the smallest suitable option because Ben's vocabulary is small and descriptive.
- **Decided:** The ONNX Runtime is loaded dynamically from a shared library file that Ben is given the path to. It is not linked into the executable, and the loader does not search system directories.
- **Decided:** Ben never downloads the model or the runtime at run time. Both ship with each release.
- **Decided:** Source files live in `assets/embeddings/`, which is gitignored. `scripts/build.sh` builds Ben and copies that folder to `embeddings/` beside the executable. The runtime library sits in the same folder as the model.
- **Decided:** The runtime and model are pinned to known versions and checked against published SHA-256 hashes when they are fetched. The runtime is Microsoft's official ONNX Runtime 1.31.0 release, matching the version `ort` expects.
- **Decided:** The embedder loads on first use, not at startup. If the runtime or model is missing, the error is reported and normal shell use continues without embeddings.
- **Proposed:** The Windows (`onnxruntime.dll`) and macOS runtime libraries are fetched the same way, from their official releases, and a PowerShell equivalent of `build.sh` is written for Windows.
- **Open:** The byte encoding of embedding vectors in the database (see Data Layer).

## Modules

- **Proposed:** A `modules/` folder beside the executable holds optional extensions. When Ben starts, it checks whether the folder exists, and if so loads the modules in it dynamically. This is the planned route for plugins. Nothing is built yet.

## Crate Layout

```
ben (binary)
├── ben-models       entities and enumerations, no persistence logic
├── ben-data         schema, database connection, repositories
│   ├── ben-models
│   └── rusqlite
└── ben-embeddings   local embedding model, loaded from bundled files
    └── fastembed, ort
```

- **Decided:** `ben-models` never depends on `ben-data`.
- **Decided:** Models contain data only. Constructors and business logic are added when a feature needs them.

## Platform Support

- **Decided:** Ben targets Linux, macOS and Windows.
- **Open:** Windows has no `/etc/passwd` login shell model and uses ConPTY rather than Unix PTYs. The Windows approach needs its own design before implementation.

## Open Questions Summary

1. PTY prototype: which crates to use for the PTY and the terminal emulation, and whether the split-pane layout works in practice.
2. AI provider, model and authentication.
3. Embedding vector byte encoding.
4. Whether to enable `rusqlite` conversion features.
5. Windows terminal and shell model.
6. Whether Ben will manage multiple sessions in the future.
