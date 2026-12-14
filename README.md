# Ben

**AI-assisted. Human-controlled.**

Ben is an intelligent Bash shell, written in C++23: Bash, taken a step further with AI built into the command line. It is not a chat application wrapped around Bash. You keep using Bash exactly as before. When you don't know the command, type what you want in plain words at the prompt and press Ctrl+Space instead of Enter, and Ben puts a recommended Bash command on that same line, ready to review, edit and run. You stay in charge of what runs.

Ben is not an autonomous agent. It never runs commands on its own.

## Philosophy

- Bash comes first. There are no modes to switch and no chat panel to open.
- Ben recommends.
- Ben prepares the command on your line.
- You decide.
- You execute.

The AI helps you build commands. It is an advisor, not an operator. Ben's own screens are only for configuration, such as choosing a model.

## What Ben Will Do

> Ben is in early development. Most of what follows is planned. See [Status](#status).

- **Your shell, unchanged.** Ben runs your shell (bash) inside a terminal session. Commands, aliases, `~/.bashrc`, and full-screen programs such as `vim` and `less` work as usual.
- **Commands from plain words.** Type what you want where you would type a command, for example `β ~/projects $ list files by modification date`, and press `Ctrl+Space`. Enter still runs the line in Bash as always.
- **A moment to think.** Your request stays on the line while `Thinking, please wait...` shows beneath the prompt. Keys you type meanwhile, Enter included, are ignored, so nothing runs by accident. Bash keeps running, and `Esc` cancels, leaving your request on the line.
- **The command on your line.** Ben replaces your request with the best command, for example `ls -lt`, where you can read it, edit it, run it with Enter, or delete it. Beneath the prompt, `Suggestion 1 of 3 · Ctrl+↑/↓ to cycle` tells you there are alternatives, ranked best first. Up and Down still browse your Bash history, and coming back down shows your request again, not the suggestion. Ben never presses Enter for you, and never runs a command itself.
- **Commands that fit your system.** Ben tells the AI a few facts about your machine, such as your Linux distribution and Bash version, so it suggests commands that work there. See [Your Data Stays Yours](#your-data-stays-yours).
- **One request at a time.** Each request stands on its own: Ben does not hold a conversation.

Ben may later help with troubleshooting from your command history and with scripts for bigger jobs. Those ideas are deferred, and will have to fit the same principle: Bash comes first.

## Your Data Stays Yours

When you press `Ctrl+Space`, Ben sends your configured AI provider exactly two things from your machine, with Ben's fixed instructions:

1. **The line you typed**, as it is.
2. **A small description of your system**, the same for every request in a session:

   | Field | Example |
   |---|---|
   | Operating system | `Linux` |
   | Distribution and version | `Ubuntu 24.04` |
   | Kernel version | `6.8.0-48-generic` |
   | CPU architecture | `x86_64` |
   | Bash version | `5.3.9(1)-release` |

Pressing `Ctrl+Space` is your permission to send those two things, for that one request. Nothing else goes with them: not your user name, host name or IP address, not your environment variables, working directory or files, not your command history or output, and not your earlier requests or Ben's earlier answers. Ben reads the system description from the operating system itself, and the Bash version from the Bash running in your session, without running other programs.

Run `ben fingerprint` to see the description exactly as it would be sent. It reads no settings and sends nothing. Outside a Ben session no Bash is running in it, so it shows `Bash: unknown`.

The rest of this section describes planned, deferred features.

Ben never sends your command history or output to an AI provider unless you say so, for each request:

1. Ben shows exactly what would be sent in the Context Editor.
2. You can edit it, and redact passwords, tokens, host names or anything else.
3. You **Approve** the final text.
4. You choose **Send to AI**. If you changed nothing, Ben asks you to confirm that the text contains nothing private.

Approval covers that one request only. Context you shared earlier is not sent again without your approval. These protections cannot be turned off in settings.

Cancelling before transmission prevents Ben from sending the context. If transmission has started, the provider may already have received it. Clearing a conversation removes its messages, responses and context submission records from Ben’s local storage. Your local shell execution history has its own retention rules. Information you send is handled under the configured AI provider’s data policies.

## Status

| Feature | Status |
|---|---|
| Ben Setup (first run) | Implemented: on the first launch in a terminal, choose the provider (Anthropic), enter your API key, choose a model from those your key may use, and test it before anything is saved. See [Getting started](#getting-started) |
| Configuration (`~/.config/ben/settings.toml`) | Implemented: `ben --help`, and `ben get` and `ben set` for `provider`, `default-model`, `ai-shortcut` and `api-key` (kept in the OS credential store). Required settings are checked at launch |
| Machine fingerprint | Implemented and inspectable with `ben fingerprint`; sent only with a request made with the AI shortcut |
| Changing the model while Ben runs | Implemented: `Alt+M` at the Bash prompt shows the current provider and model, and lets you choose another. See [Changing the model](#changing-the-model) |
| Bash running inside Ben, with resizing and full-screen programs | Implemented: `ben` checks its settings, then starts Bash in a pseudo-terminal. Typing `ben` inside Ben is refused with `ben: Nested Ben sessions are not supported.`; `ben get`, `ben set`, `ben fingerprint` and `ben --help` still work there |
| Reading and replacing the shell's command line | Implemented inside the shell session (authenticated with a per-session token); not used yet, because placing a command is off |
| Local session database | Implemented, not yet connected |
| Local text embeddings | Implemented, not yet connected |
| Command history and output capture | Planned |
| Commands from plain words with `Ctrl+Space`, placed on the command line, `Ctrl+Up` and `Ctrl+Down` to cycle | In progress: `Ctrl+Space` (or `Alt+Enter`, if configured) sends the line and the fingerprint, and Ben checks the reply. `Thinking, please wait...` shows beneath the prompt meanwhile, and `Esc` cancels. The best command replaces your request on the line, never run; Up and Down lead back to your request. When no command can be offered, the bell rings and a short status beneath the prompt says why. No `Suggestion n of m` or cycling yet |
| AI integration | Implemented: Anthropic, used by Ben Setup and the Chat preview |
| Chat preview (deferred) | Ben's earlier, separate chat screen, off unless turned on. Kept in the code, but no longer the direction. See [The Chat preview (deferred)](#the-chat-preview-deferred) |
| Command history, troubleshooting with it, scripts | Deferred |
| Windows and macOS support | Planned |

See [PRODUCT_ROADMAP.md](PRODUCT_ROADMAP.md) for product milestones and [ROADMAP.md](ROADMAP.md) for engineering tasks and open decisions.

## Platforms

Ben targets Linux, macOS and Windows. It is developed and tested on Linux. On macOS the system bash (3.2) is too old, so a newer bash, such as Homebrew's, will be needed.

## Building

Ben needs a C++23 compiler (GCC 14 or later, or Clang 18 or later), CMake 3.28 or later, and on Ubuntu `libsqlite3-dev`, `libgtest-dev`, `libboost-dev` (1.86 or later), `libtomlplusplus-dev`, `libsecret-1-dev`, `libonnxruntime-dev` (headers only; Ben loads its bundled runtime), `libutf8proc-dev` and `nlohmann-json3-dev`.

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

The build produces the `ben` executable, its static libraries (`ben-ai`, `ben-models`, `ben-data`, `ben-embeddings`, `ben-shell` and `ben-app`) and their tests. The embedding tests need the bundled model: set `BEN_ORT_LIBRARY` to the ONNX Runtime 1.31 library (`libonnxruntime.so.1.31.0`) and `BEN_EMBEDDING_MODEL_DIR` to the `all-MiniLM-L6-v2-quantized` model folder; without them they are skipped. The tests never touch your own settings or credentials: under `ctest` they get a home directory in the build tree, and the one test that uses the real Secret Service runs only with `BEN_TEST_SECRET_SERVICE=1`, under a separate test identity.

## Getting started

You need an Anthropic API key. Run `ben` in a terminal (`build/src/ben/ben` during development). The first time, Ben Setup walks you through it:

1. **Choose an AI provider.** Anthropic is the only provider offered for now.
2. **API key.** Type your key at a prompt that does not show what you type. If a key is already saved, you can keep it or enter a new one.
3. **Choose a model.** Ben asks Anthropic which models your key may use and lists those Ben can work with, grouped by family (Fable, Mythos, Opus, Sonnet, Haiku, then any others), newest version first within each family. The cheapest is highlighted, or your saved model if you have one. Models Ben has no price for are marked `(price unknown)`. Prices are not shown.
4. **Testing selected model...** Ben sends one short test question to the model. If the test fails, Ben tells you why and lets you try again, choose another model, enter another key, or cancel.

Use Up and Down to move, Enter to choose, and Esc to go back a step. At the key prompt, Enter with nothing typed goes back. `Ctrl+C` cancels setup at any point, even while Ben waits for Anthropic.

Nothing is saved until the test works. Then Ben saves the provider and model in `~/.config/ben/settings.toml` (or under `$XDG_CONFIG_HOME`) and the key in your operating system's credential store, and starts your Bash session. Later launches start straight away, without setup or a test request. If saving fails, Ben says what went wrong and does not start.

Ben Setup needs a terminal. Without one, for example in a script, `ben` lists what is missing and exits; set the values first with `ben set provider anthropic`, `ben set api-key` and `ben set default-model <model-id>`. Ben never picks a provider or a model for you.

## Settings

`ben --help` lists Ben's commands. `ben get <property>` prints a saved setting, or `<Not Set>`, and `ben set <property> [value]` saves one in `$XDG_CONFIG_HOME/ben/settings.toml`, by default `~/.config/ben/settings.toml`, asking for the value if you leave it out. The file and its directories are created on the first save. The properties are `provider` (`anthropic`, or `local`, a stand-in for testing that needs no API key), `default-model`, `ai-shortcut` (`Ctrl+Space` or `Alt+Enter`) and `api-key`. `ben get api-key` never shows the key: it prints `<Not Set>`, or `<Set>` with the key's last four characters, such as `<Set> (ends in a7K2)`, so you can tell which key is saved.

**Required and optional settings.** `provider`, `default-model` and `ai-shortcut` must be in `settings.toml`, and the API key in the credential store unless the provider is `local`. Ben does not start while one is missing or invalid, and nothing stands in for it: Ben names the setting and the command that fixes it, such as `ben set ai-shortcut Ctrl+Space`. New settings files get `ai-shortcut = "Ctrl+Space"` automatically; existing files are never changed for you. `ben --help`, `ben get`, `ben set` and `ben fingerprint` always work, so you can inspect and repair the file. The prompt mark's colour below is optional.

While Ben is running, a small `β` in front of your Bash prompt shows that the shell runs inside Ben. Where your locale cannot show `β`, Ben shows `-B` instead. Its colour can be changed in `settings.toml`:

```toml
[appearance]
hint_color = "#788A9B"
```

The colour is `#` and six hexadecimal digits; `#788A9B`, a muted blue-gray, is the default. Ben uses 24-bit colour where your terminal supports it, and the nearest available colour otherwise. Your own prompt and `~/.bashrc` are left as they are.

## Changing the model

At the Bash prompt, press `Alt+M` to see which provider and model Ben uses, in a small box in the middle of the terminal. Press `Esc` to close it, or `E` to choose another model:

- Ben lists the models your key may use, in the same order as Ben Setup, with the current one highlighted.
- Up and Down move the highlight. Enter saves the highlighted model as `default-model` and returns you to Bash. Esc returns you to Bash with nothing changed.
- No test question is sent: the list comes from Anthropic for your key, and holds only models Ben can work with.
- A question already being answered finishes with the model it was sent to. Later questions use the new one.
- If the list cannot be read or the model cannot be saved, Ben shows why and keeps the model you had.
- Back at the prompt, a short note below it confirms the new model, for example `Now using Anthropic · claude-sonnet-5-5`. It fades over two seconds and goes by itself, or as soon as you type or Bash prints anything. It is shown only when the cursor was at the end of your command line, so it never covers part of it.

The box is drawn on a screen of its own, so your shell's screen is hidden while it is open, and comes back exactly as it was, with your partly typed command and the cursor where they were. The box is re-centred when you resize the terminal, and in a small one it drops its padding, then its border. While a program is running, `Alt+M` goes to the program. If you have bound `Alt+M` (`\em`) yourself in bash, your binding is kept and Ben's dialog is not available. With `provider` set to `local` there are no models to choose from.

## Keys

| Key | Where | What it does | Status |
|---|---|---|---|
| `Enter` | Bash prompt | Bash runs the line, as always | |
| `Ctrl+Space` | Bash prompt | Sends the line to the AI as a request for a command; Bash never sees it, and the line is never run. The best command then replaces it on the line | Implemented |
| `Ctrl+Down` / `Ctrl+Up` | While `Suggestion n of m` is shown | Next or previous suggestion, wrapping round, wherever the cursor is. Moving the cursor keeps the suggestions; editing the command makes it yours and ends them. At other times the keys go to Bash | Planned |
| `Up` / `Down` | Bash prompt | Bash's history, as always. After a suggestion is placed, coming back down shows your request, not the suggestion, and `Down` alone puts your request back at once. A suggestion you have edited stays as you left it | Implemented |
| `Esc` | While `Thinking, please wait...` is shown | Cancels the request, in every editing mode, and leaves your request on the line | Implemented |
| `Esc` | While `Suggestion n of m` is shown, in emacs mode | Puts your request back. In vi mode, Esc keeps its usual meaning, and `Down` puts your request back | Planned |
| `Alt+M` | Bash prompt | Shows or changes the AI model | Implemented |
| `Ctrl+]` | Bash prompt, with `BEN_CHAT_PREVIEW=1` | Opens the deferred Chat preview | Deferred |

While a program is running, every one of these keys goes to the program. If you have bound `Ctrl+Space` or `Alt+M` yourself in bash, your binding is kept, and Ben tells you that its feature is unavailable. `Ctrl+Up` and `Ctrl+Down` are Ben's only while a suggestion is shown; your own bindings of them work at all other times. Some input methods, `tmux` setups and macOS use `Ctrl+Space` themselves; if it does nothing, run `ben set ai-shortcut Alt+Enter` to use `Alt+Enter` instead. On macOS, `Alt+M` will need "Use Option as Meta", and Mission Control takes `Ctrl+Up` and `Ctrl+Down` unless you turn its shortcuts off. `Ctrl+Left` and `Ctrl+Right` always keep moving by word in Bash.

## The Chat preview (deferred)

The Chat preview was Ben's first way of asking questions. Ben has since chosen a different direction, commands on the Bash line, and conversations are outside its current scope. The preview stays in the code for now, unchanged, and may be removed. It is off unless you start Ben with `BEN_CHAT_PREVIEW=1`:

```bash
BEN_CHAT_PREVIEW=1 ben
```

At the Bash prompt, press `Ctrl+]` to open Chat. While a program is running, the key goes to the program instead. Type a question and press Enter. Your question is sent with the conversation so far, your earlier questions and the replies with their suggested commands, and nothing from your shell. The oldest exchanges are left out once the conversation passes about 50,000 characters. Chat's title says where questions go: to Anthropic with your saved model, or nowhere if `provider` is set to `local`, which answers with a fixed test reply.

- **Editing:** Left, Right, Home, End, Backspace and Delete edit the question.
- **Choices:** Tab moves to the suggested commands. Up, Down or `1` to `3` highlight one, Enter shows the whole command, and Tab returns to your question.
- **Scrolling:** Page Up and Page Down scroll the conversation.
- **Leaving:** Escape or `Ctrl+]` returns you to the shell, exactly where you left it. Your conversation and unsent question are kept until Ben exits, also when you change the model with `Alt+M`. Nothing is saved to disk.

Limits of the preview:
- Commands are shown, not placed on your command line.
- A request cannot be cancelled.
- There is no key yet to start a new conversation or clear it.
- Wide characters, such as emoji, can upset the layout.

## Documentation

- [REQUIREMENTS.md](REQUIREMENTS.md): functional and security requirements
- [ARCHITECTURE.md](ARCHITECTURE.md): design and technical decisions
- [ROADMAP.md](ROADMAP.md): phases, progress and open decisions
- [AGENTS.md](AGENTS.md): development roles, approvals and coordination
- [CLAUDE.md](CLAUDE.md): implementation and C++ learning workflow
