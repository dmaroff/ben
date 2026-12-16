# Ben

**AI-assisted. Human-controlled.**

Ben is an intelligent Bash shell, written in C++23: Bash, taken a step further with AI built into the command line. It is not a chat application wrapped around Bash. You keep using Bash exactly as before. When you don't know the command, type what you want in plain words at the prompt and press Ctrl+] instead of Enter, and Ben puts a recommended Bash command on that same line, ready to review, edit and run. You stay in charge of what runs.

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
- **Commands from plain words.** Type what you want where you would type a command, for example `β ~/projects $ list files by modification date`, and press `Ctrl+]`. Enter still runs the line in Bash as always. You can choose another key: see [Settings](#settings).
- **A moment to think.** Your request stays on the line while `Thinking, please wait...` shows beneath the prompt. Keys you type meanwhile, Enter included, are ignored, so nothing runs by accident. Bash keeps running, and `Esc` cancels, leaving your request on the line.
- **The command on your line.** Ben replaces your request with the best command, for example `ls -lt`, which appears as if typed, where you can read it, edit it, run it with Enter, or delete it. Beneath the prompt, `Suggestion 1 of 3 · Ctrl+↑/↓ to cycle` tells you there are alternatives, ranked best first: `Ctrl+Down` and `Ctrl+Up` show them in turn, at once. Press `Ctrl+]` again to see your request, and once more for the command you had chosen, without asking the AI again; once you edit either, `Ctrl+]` asks about your edited line. Up and Down browse your Bash history, as always. Ben never presses Enter for you, and never runs a command itself.
- **Commands that fit your system.** Ben tells the AI a few facts about your machine, such as your Linux distribution and Bash version, so it suggests commands that work there. See [Your Data Stays Yours](#your-data-stays-yours).
- **One request at a time.** Each request stands on its own: Ben does not hold a conversation.
- **The AI shelf.** Where your terminal allows, the request and Ben's commands appear in rows below Bash instead, and your line is left as you typed it. Press `F7` to move to the shelf, `Tab` to choose a command and Enter to place it on your line, where nothing runs until you press Enter again. `Esc` returns to Bash and `q` or `F7` closes the shelf. `Ctrl+]` in the shelf returns to Bash and sends your line again. If Claude's answer is not in the expected form, Ben asks once more before showing an error.

**Changing next.** Commands will go back onto your command line, one best command at a time, in every terminal, with no list to cycle through; if it is not what you meant, you will add a correction after it and press `Ctrl+]` again. The rows below Bash will be used only for troubleshooting, where Claude explains, proposes one step at a time, and places its command on your line when you approve it. Nothing will run until you press Enter. The descriptions above are of what Ben does today.

In progress, in the Session History milestone: `Ctrl+]` on an empty line brings back your earlier requests (available now), and next you will be able to ask why a command failed, with Ben offering your recent commands and their output only once you have seen exactly what would be sent and chosen to send it. Planned next, in the AI shelf milestone: troubleshooting in a few rows at the bottom of the terminal, below Bash, which Bash never writes into. A troubleshooting question can have follow-ups until you end the session, and closing the rows does not end it. Terminals where those rows cannot work have commands from plain words but no troubleshooting. Scripts for bigger jobs are deferred. Each has to fit the same principle: Bash comes first.

## Your Data Stays Yours

When you press the AI shortcut (`Ctrl+]` unless you chose another key), Ben sends your configured AI provider exactly two things from your machine, with Ben's fixed instructions:

1. **The line you typed**, as it is.
2. **A small description of your system**, the same for every request in a session:

   | Field | Example |
   |---|---|
   | Operating system | `Linux` |
   | Distribution and version | `Ubuntu 24.04` |
   | Kernel version | `6.8.0-48-generic` |
   | CPU architecture | `x86_64` |
   | Bash version | `5.3.9(1)-release` |

Ben asks in two steps. First it sends only the line you typed, with Ben's instructions for telling what kind of request it is: a request for a command, or for help with a problem. Then it sends the line and the description of your system, to answer it. For now every request is answered with commands.

Pressing the AI shortcut is your permission to send those two things, for that one request. Nothing else goes with them: not your user name, host name or IP address, not your environment variables, working directory or files, not your command history or output, and not your earlier requests or Ben's earlier answers. Ben reads the system description from the operating system itself, and the Bash version from the Bash running in your session, without running other programs.

Run `ben fingerprint` to see the description exactly as it would be sent. It reads no settings and sends nothing. Outside a Ben session no Bash is running in it, so it shows `Bash: unknown`.

The rest of this section describes the planned Session History milestone; how it looks and which keys it uses are still being designed.

Ben will first ask the AI what kind of request you made, sending only the line you typed: a request for a command, or a question about something that went wrong. Ben will keep your requests, and the commands you run with their output, in memory for the session only, never in a file. A command that Bash leaves out of its own history, for example one typed with a leading space under `HISTCONTROL=ignorespace`, is not kept at all, nor is its output.

Ben never sends your command history or output to an AI provider unless you say so, for each request:

1. Ben shows exactly what would be sent.
2. You choose **Send**, **Review** to read it and edit or redact anything first, or **Cancel**.

Sending covers that one request only. Nothing you shared earlier is sent again without your choosing Send again. These protections cannot be turned off in settings.

Cancelling before sending sends nothing. If sending has started, the provider may already have received it. Information you send is handled under the configured AI provider’s data policies.

## Status

| Feature | Status |
|---|---|
| Ben Setup (first run) | Implemented: on the first launch in a terminal, choose the provider (Anthropic), enter your API key, choose a model from those your key may use, and test it before anything is saved. See [Getting started](#getting-started) |
| Configuration (`~/.config/ben/settings.toml`) | Implemented: `ben --help`, and `ben get` and `ben set` for `provider`, `default-model`, `ai-shortcut` and `api-key` (kept in the OS credential store). Required settings are checked at launch |
| Machine fingerprint | Implemented and inspectable with `ben fingerprint`; sent only with a request made with the AI shortcut |
| Changing the model while Ben runs | Implemented: `Alt+M` at the Bash prompt shows the current provider and model, and lets you choose another. See [Changing the model](#changing-the-model) |
| Bash running inside Ben, with resizing and full-screen programs | Implemented: `ben` checks its settings, then starts Bash in a pseudo-terminal. Typing `ben` inside Ben is refused with `ben: Nested Ben sessions are not supported.`; `ben get`, `ben set`, `ben fingerprint` and `ben --help` still work there |
| Reading and replacing the shell's command line | Implemented inside the shell session (authenticated with a per-session token); not used yet, because placing a command is off |
| Local session database | Implemented, in memory: holds the requests you make in the session (AI History) |
| Local text embeddings | Implemented, not yet connected |
| Session history: your earlier requests recalled with `Ctrl+]` on an empty line, and the commands you run with their output, kept in memory | In progress: `Ctrl+]` on an empty line brings back your most recent request of the session, never run and never sent. `Ctrl+Up` shows older ones and `Ctrl+Down` newer ones, each once; `Ctrl+Down` past the newest, or `Esc` in emacs mode, empties the line again. `Ctrl+]` sends the request shown; Enter does nothing and says `Press Ctrl+] to ask Ben`; any edit makes the line yours. Commands you run are not recorded yet |
| Commands from plain words with `Ctrl+]`, placed on the command line, `Ctrl+Up` and `Ctrl+Down` to cycle | In progress: `Ctrl+]`, or the key you chose, sends the line and the fingerprint, and Ben checks the reply. `Thinking, please wait...` shows beneath the prompt meanwhile, and `Esc` or `Ctrl+]` cancels. The best command replaces your request on the line, typed out in about half a second, never run; `Suggestion 1 of 3 · Ctrl+↑/↓ to cycle` beneath it, and `Ctrl+Up` and `Ctrl+Down` show the others at once, without a new request. `Ctrl+]` switches between the command shown and your request; an Enter typed before the command is back on the line is ignored, with the bell, and so is `Ctrl+O` in emacs mode. Keys you have bound yourself to run the line are not recognized. When no command can be offered, the bell rings and a short status beneath the prompt says why, for example that the command was split over several lines; Ben never shows a command it rejected. `Ctrl+]` at a `>` continuation prompt does nothing |
| AI integration | Implemented: Anthropic, used by Ben Setup and the AI shortcut |
| Chat preview | Removed. See [The Chat preview (removed)](#the-chat-preview-removed) |
| The AI shelf: answers, commands and troubleshooting in rows below Bash, reached with a key | In progress: `Ctrl+]` shows your request and Ben's commands in the shelf; `F7` moves to it, Enter there places the chosen command on your line without running it, and `q` or `F7` closes it. Where your terminal cannot have the shelf, commands are placed on the line as described above. Troubleshooting is not built yet |
| One command on the line, refined by adding a correction | Planned next |
| Troubleshooting with your session history, with Send, Review and Cancel, and follow-up questions | Planned, in the AI shelf |
| Scripts | Deferred |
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
4. **Testing selected model...** Ben sends one short fixed test request to the model (`list the files in this directory`), which it classifies as it does every request, with no description of your system. If the test fails, Ben tells you why and lets you try again, choose another model, enter another key, or cancel.

Use Up and Down to move, Enter to choose, and Esc to go back a step. At the key prompt, Enter with nothing typed goes back. `Ctrl+C` cancels setup at any point, even while Ben waits for Anthropic.

Nothing is saved until the test works. Then Ben saves the provider and model in `~/.config/ben/settings.toml` (or under `$XDG_CONFIG_HOME`) and the key in your operating system's credential store, and starts your Bash session. Later launches start straight away, without setup or a test request. If saving fails, Ben says what went wrong and does not start.

Ben Setup needs a terminal. Without one, for example in a script, `ben` lists what is missing and exits; set the values first with `ben set provider anthropic`, `ben set api-key` and `ben set default-model <model-id>`. Ben never picks a provider or a model for you.

## Settings

`ben --help` lists Ben's commands. `ben get <property>` prints a saved setting, or `<Not Set>`, and `ben set <property> [value]` saves one in `$XDG_CONFIG_HOME/ben/settings.toml`, by default `~/.config/ben/settings.toml`, asking for the value if you leave it out. The file and its directories are created on the first save. The properties are `provider` (`anthropic`, or `local`, a stand-in for testing that needs no API key), `default-model`, `ai-shortcut` (`Ctrl+]`, `Ctrl+Space`, `Ctrl+^`, or `F2` to `F9`) and `api-key`. `ben get api-key` never shows the key: it prints `<Not Set>`, or `<Set>` with the key's last four characters, such as `<Set> (ends in a7K2)`, so you can tell which key is saved.

**Required and optional settings.** `provider`, `default-model` and `ai-shortcut` must be in `settings.toml`, and the API key in the credential store unless the provider is `local`. Ben does not start while one is missing or invalid, and nothing stands in for it: Ben names the setting and the command that fixes it, such as `ben set ai-shortcut Ctrl+]`. New settings files get `ai-shortcut = "Ctrl+]"` automatically; existing files are never changed for you. `ben --help`, `ben get`, `ben set` and `ben fingerprint` always work, so you can inspect and repair the file. The prompt mark's colour below is optional.

**Choosing the AI shortcut.** `ben set ai-shortcut F5` saves a key directly; a value that is not one of the supported keys is refused, and the message lists them. Run `ben set ai-shortcut` on its own for a menu that shows your current key: choose `Use default (Ctrl+])`, or `Choose another shortcut...` for the list. Up and Down move, Enter saves, and Esc goes back or, in the first menu, leaves without saving. The new key applies to Ben sessions started afterwards. Ben offers only keys that were checked to arrive intact in common terminals and never to run your line: `Ctrl+]`, `Ctrl+Space`, `Ctrl+^`, and `F2` to `F9`. `Alt+Enter` is no longer offered, because in vi mode it could run the line. If your settings still name it, or another key Ben does not support, Ben will not start and tells you to run `ben set ai-shortcut`: the menu names the unsupported key and offers the default first, and `ben set ai-shortcut Ctrl+]` replaces it directly. The same works for any other setting with a bad value: `ben set <setting> <value>` replaces it, as long as the rest of the file is valid.

While Ben is running, a small `β` in front of your Bash prompt shows that the shell runs inside Ben. Where your locale cannot show `β`, Ben shows `-B` instead. Its colour can be changed in `settings.toml`:

```toml
[appearance]
hint_color = "#788A9B"
```

The colour is `#` and six hexadecimal digits; `#788A9B`, a muted blue-gray, is the default. Ben uses 24-bit colour where your terminal supports it, and the nearest available colour otherwise. Your own prompt and `~/.bashrc` are left as they are.

How fast a suggested command is typed onto the line can be changed too. The value is in milliseconds per character, from `0`, which shows it at once, to `1000`; the default is `15`. Enter is ignored until the whole command is shown.

```toml
command-insert-delay-ms = 15
```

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
| `Ctrl+]` | Bash prompt | The AI shortcut, unless you chose another key: sends the line to the AI as a request for a command; Bash never sees it, and the line is never run. The best command then replaces it on the line. Pressed again over that command, as long as neither is edited, it switches back to your request, and again to the command, without asking the AI again; over an edited line it asks about that line. While `Thinking, please wait...` is shown, it cancels | Implemented |
| `Ctrl+Down` / `Ctrl+Up` | While `Suggestion n of m` is shown | Next or previous suggestion, wrapping round, wherever the cursor is. It appears at once, and asks the AI nothing. Moving the cursor keeps the suggestions, though the indicator stays hidden until the next switch; editing the command makes it yours and ends them. `Ctrl+]` then brings back your request, and again the suggestion you had chosen. At other times the keys go to Bash | Implemented |
| `Up` / `Down` | Bash prompt | Bash's history, as always | Implemented |
| `Esc` | While `Thinking, please wait...` is shown | Cancels the request, in every editing mode, and leaves your request on the line | Implemented |
| `Esc` | While `Suggestion n of m` is shown, in emacs mode | Puts your request back. In vi mode, Esc keeps its usual meaning, and `Ctrl+]` puts your request back | Implemented |
| Any key | While a new command is being typed out | Shows the whole command at once, then does as usual; `Enter` is ignored then, so a command never runs before you have seen it all | Implemented |
| `Alt+M` | Bash prompt | Shows or changes the AI model | Implemented |

While a program is running, every one of these keys goes to the program. If you have bound the AI shortcut or `Alt+M` yourself in bash, your binding is kept, and Ben tells you that its feature is unavailable. Readline's own defaults for these keys, such as `character-search` on `Ctrl+]`, do not count as yours; outside Ben, and while a program such as `telnet` runs, the keys work as before. `Ctrl+Up` and `Ctrl+Down` are Ben's only while a suggestion is shown; your own bindings of them work at all other times. If the AI shortcut does nothing, your terminal, desktop or `tmux` may be taking it first (input methods and macOS often use `Ctrl+Space`, for example); run `ben set ai-shortcut` to choose another key. On macOS, `Alt+M` will need "Use Option as Meta", and Mission Control takes `Ctrl+Up` and `Ctrl+Down` unless you turn its shortcuts off. In the Visual Studio Code integrated terminal, `Ctrl+Up` and `Ctrl+Down` do not cycle suggestions; use another terminal to cycle, or the AI shortcut to switch between the question and the command shown. `Ctrl+Left` and `Ctrl+Right` always keep moving by word in Bash.

## The Chat preview (removed)

The Chat preview was Ben's first way of asking questions, on a separate screen. Ben has chosen a different direction, commands on the Bash line, and has no conversations. No key opens the preview any more: `Ctrl+]` is the AI shortcut, and `BEN_CHAT_PREVIEW` does nothing. Its code was removed in the Session History milestone.

## Documentation

- [REQUIREMENTS.md](REQUIREMENTS.md): functional and security requirements
- [ARCHITECTURE.md](ARCHITECTURE.md): design and technical decisions
- [ROADMAP.md](ROADMAP.md): phases, progress and open decisions
- [AGENTS.md](AGENTS.md): development roles, approvals and coordination
- [CLAUDE.md](CLAUDE.md): implementation and C++ learning workflow
