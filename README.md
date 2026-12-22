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
- **The command on your line.** Ben replaces your request with one command, for example `ls -lt`, which appears as if typed, where you can read it, edit it, run it with Enter, or delete it. Press `Ctrl+]` again to see your request, and once more for the command, without asking the AI again; once you edit either, `Ctrl+]` asks about your edited line. Up and Down browse your Bash history, as always. Ben never presses Enter for you, and never runs a command itself.
- **Change it in your own words.** Not quite right? Add a correction after the command, separated by a space, for example `ls -lt include hidden files`, and press `Ctrl+]` again. Ben sends your first request, the command and your corrections, and replaces the whole line with a better command, still never run. This works while the command is the one Ben just placed: after `Up`, `Down`, `Ctrl+R`, `Ctrl+U` and other keys that bring another line or clear it, `Ctrl+]` sends your line as a new request.
- **Commands that fit your system.** Ben tells the AI a few facts about your machine, such as your Linux distribution and Bash version, so it suggests commands that work there. See [Your Data Stays Yours](#your-data-stays-yours).
- **One request at a time for commands.** A request for a command stands on its own. A troubleshooting question can continue in a conversation (below).
- **Troubleshooting.** Ask about a problem in plain words and `Ctrl+]`. If Claude suggests a step, its command is put on your line, never run, and `F7` opens a read-only view below Bash with the explanation; `F7` or `Esc` closes it. A reply with no command opens the view by itself. Reply by typing at your prompt and pressing `Ctrl+]`. A conversation lasts until you exit Ben or start a new one: when you ask a troubleshooting question during a conversation, Ben shows `Continue` or `Start new` below your line, `Tab`, the right arrow and the left arrow switch, `Enter` confirms and `Esc` cancels, and nothing is sent before `Enter`. Keys sent together, such as an arrow and `Enter` in one go, are ignored. Claude cannot see your commands or their output unless you choose to send them (see [Sending your session history](#sending-your-session-history)). If Claude's answer is not in the expected form, Ben asks once more before showing an error.

Ask why a command failed and, when your question needs it, Ben offers your recent commands and their output, and sends them only after you have seen exactly what would be sent and chosen **Send**. This is built and covered by automated tests; it has not yet been accepted against the real Anthropic API. Terminals where the rows below Bash cannot work have commands from plain words but no troubleshooting. Scripts for bigger jobs are deferred. Each has to fit the same principle: Bash comes first.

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

Ben asks in two steps. First it sends only the line you typed, with Ben's instructions for telling what kind of request it is: a request for a command, or for help with a problem. Then it sends the line and the description of your system, to answer it: with one command, or, for a question about a problem, with an explanation and at most one command.

When you add a correction to a command Ben placed, there is one step: Ben sends your first request, up to five earlier corrections, the command, your new correction and the description of your system.

Pressing the AI shortcut is your permission to send these, for that one request. Nothing else goes with them: not your user name, host name or IP address, not your environment variables, working directory or files, not your command history or output unless you choose Send (below), and not other requests or Ben's other answers. Ben reads the system description from the operating system itself, and the Bash version from the Bash running in your session, without running other programs.

Run `ben fingerprint` to see the description exactly as it would be sent. It reads no settings and sends nothing. Outside a Ben session no Bash is running in it, so it shows `Bash: unknown`.

### Sending your session history

Ben keeps what you do in a session in memory only, never in a file: your requests, and the commands you run with their output (standard output and error together, as the terminal shows them). A command that Bash leaves out of its own history, for example one typed with a leading space under `HISTCONTROL=ignorespace`, is not kept at all, nor is its output. **Keeping this on your machine is not sending it.** It reaches Anthropic only if you choose Send, as below.

When you ask about something that went wrong, Ben first asks the AI what kind of request it is, sending only the line you typed and Ben's fixed instructions. If it is a question that needs your session, Ben prepares the recent commands that look relevant and shows them in the view below Bash, in a box titled `CONTEXT TO SEND`. Beneath your prompt it asks:

`History: Send  Review  [Cancel]   3 commands, 3 KiB   Tab/←/→ selects · Enter confirms · Esc cancels`

- **Cancel is selected first**, so pressing Enter by mistake sends nothing. `Tab` and the right arrow move to the next of the three and the left arrow to the previous one, going round from the last to the first and from the first to the last; `Enter` confirms, `Esc` or the AI shortcut cancels. Other keys are ignored and never reach Bash.
- **Send** sends exactly the text you can see, with your request and the description of your system, for that one request. Your commands are never run by Ben.
- **Review** opens a copy of the text in your own editor: the `review-editor` setting if you have set one (see Settings), otherwise `$VISUAL`, then `$EDITOR`, then `nano`, then `vi`. Edit it as you like, save and quit. **Saving never sends.** Ben then removes control characters from the text and hides secrets it finds in your edit, shows you the final text, and puts the choice back on Cancel; you choose Send again, or Cancel. If the editor fails, or the file is unusable, you keep the original text, and Ben says why; it never tries a different editor.
- **Cancel** sends nothing, keeps your line, and keeps any conversation you were in.

The text is not changed after you have seen it. Nothing is sent by default, after a timeout or by any other key, and none of this can be turned off in settings.

**What is in it.** The commands, their directories (your home shown as `~`), exit status and output, oldest first, up to 64 KiB, at most 16 KiB of output for any one command; long output is cut, with a note. It has no times, user name or host name. Each command is written as `Command:`, `Directory:`, `Exit status:` and `Output:`, with a blank line between one command and the next, and nothing before the first one: what you see is the whole text, with no introduction added to it. (Ben tells the AI how to read it in its own fixed instructions, which are not part of this text.) Ben chooses which commands by matching the words of your request against the commands and the end of their output, so a request that shares no word with them gets your most recent commands instead; it understands no synonyms. Look at the box: if the command you mean is missing, cancel and ask again using its name.

**Secrets.** Ben replaces values that look like secrets (keys, tokens, passwords in common forms, private keys) with `[redacted: ...]`, and leaves out the output of commands that read well-known secret stores (key files, `.env`, credential files, `printenv`, password managers). **This is a best effort, not a guarantee.** It cannot recognize every secret: one in an unusual shape, a password you typed at a visible prompt, a value split over lines, or one in a part of a long output that Ben did not keep can get through. Read the box before you choose Send, and use Review to remove anything else.

**Your editor keeps its own files.** Ben puts the text in a private file (readable only by you) that it deletes afterwards, together with the swap and backup files made next to it. It cannot control what your editor writes elsewhere: Vim and Neovim undo and `viminfo` files, Emacs auto-save files, VS Code backups and local history, JetBrains local history, the editor's own command history, and your terminal's scrollback. Those may hold the text you edited. If that matters, use an editor configured not to keep them.

**Sending once.** Sending covers that one request. A follow-up in the same conversation repeats the earlier questions and answers, which may quote a line of output you sent, but not the text again; if the AI needs fresher history, ask again and choose Send again. When you ask a new question during a conversation, `Continue` or `Start new` comes first. `Start new` takes effect when the request is sent, so cancelling the history step keeps your conversation.

Cancelling before sending sends nothing. If sending has started, the provider may already have received it. Information you send is handled under the configured AI provider's data policies, and Ben cannot take it back. Ben never executes a command the AI suggests: it can place one on your line, and only you can run it, with Enter.

## Status

| Feature | Status |
|---|---|
| Ben Setup (first run) | Implemented: on the first launch in a terminal, choose the provider (Anthropic), enter your API key, choose a model from those your key may use, and test it before anything is saved. See [Getting started](#getting-started) |
| Configuration (`~/.config/ben/settings.toml`) | Implemented: `ben --help`, and `ben get` and `ben set` for `provider`, `default-model`, `ai-shortcut` and `api-key` (kept in the OS credential store). Required settings are checked at launch |
| Machine fingerprint | Implemented and inspectable with `ben fingerprint`; sent only with a request made with the AI shortcut |
| Changing the model while Ben runs | Implemented: `Alt+M` at the Bash prompt shows the current provider and model, and lets you choose another. See [Changing the model](#changing-the-model) |
| Bash running inside Ben, with resizing and full-screen programs | Implemented: `ben` checks its settings, then starts Bash in a pseudo-terminal. Typing `ben` inside Ben is refused with `ben: Nested Ben sessions are not supported.`; `ben get`, `ben set`, `ben fingerprint` and `ben --help` still work there |
| Reading and replacing the shell's command line | Implemented inside the shell session (authenticated with a per-session token); used to place a command on your line, never to run it |
| Local session database | Implemented, in memory: holds the requests you make in the session (AI History) |
| Local text embeddings | Implemented, not yet connected |
| Session history: your earlier requests recalled with `Ctrl+]` on an empty line, and the commands you run with their output, kept in memory | Implemented: `Ctrl+]` on an empty line brings back your most recent request of the session, never run and never sent. `Ctrl+Up` shows older ones and `Ctrl+Down` newer ones, each once; `Ctrl+Down` past the newest, or `Esc` in emacs mode, empties the line again. `Ctrl+]` sends the request shown; Enter does nothing and says `Press Ctrl+] to ask Ben`; any edit makes the line yours. Commands you run and their output are kept in memory for the session, and leave your machine only through Send |
| Commands from plain words with `Ctrl+]`, placed on the command line | Implemented: `Ctrl+]`, or the key you chose, sends the line and the fingerprint, and Ben checks the reply. `Thinking, please wait...` shows beneath the prompt meanwhile, and `Esc` or `Ctrl+]` cancels. One command replaces your request on the line, typed out in about half a second, never run, with `Ctrl+] shows your request · or add a correction, then Ctrl+]` beneath it. `Ctrl+]` switches between the command and your request; an Enter typed before the command is back on the line is ignored, with the bell, and so is `Ctrl+O` in emacs mode. Keys you have bound yourself to run the line are not recognized. When no command can be offered, the bell rings and a short status beneath the prompt says why, for example that the command was split over several lines; Ben never shows a command it rejected. `Ctrl+]` at a `>` continuation prompt does nothing |
| AI integration | Implemented: Anthropic, used by Ben Setup and the AI shortcut |
| Chat preview | Removed. See [The Chat preview (removed)](#the-chat-preview-removed) |
| The AI shelf: troubleshooting in rows below Bash, with follow-up questions | Implemented; with your session history when you choose Send |
| Refining a command by adding a correction | Implemented: `Ctrl+]` on the command Ben placed, followed by a space and your correction |
| Troubleshooting with your session history, with Send, Review and Cancel, and Review in your own editor | Built and tested; not yet accepted against the real Anthropic API. Redaction of secrets is best effort. See [Sending your session history](#sending-your-session-history) |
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

`ben --help` lists Ben's commands. `ben get <property>` prints a saved setting, or `<Not Set>`, and `ben set <property> [value]` saves one, and `ben unset <property>` removes an optional one, in `$XDG_CONFIG_HOME/ben/settings.toml`, by default `~/.config/ben/settings.toml`, asking for the value if you leave it out. The file and its directories are created on the first save. The properties are `provider` (`anthropic`, or `local`, a stand-in for testing that needs no API key), `default-model`, `ai-shortcut` (`Ctrl+]`, `Ctrl+Space`, `Ctrl+^`, or `F2` to `F9`) `api-key`, and the optional `review-editor`. `ben get api-key` never shows the key: it prints `<Not Set>`, or `<Set>` with the key's last four characters, such as `<Set> (ends in a7K2)`, so you can tell which key is saved.

**Required and optional settings.** `provider`, `default-model` and `ai-shortcut` must be in `settings.toml`, and the API key in the credential store unless the provider is `local`. Ben does not start while one is missing or invalid, and nothing stands in for it: Ben names the setting and the command that fixes it, such as `ben set ai-shortcut Ctrl+]`. New settings files get `ai-shortcut = "Ctrl+]"` automatically; existing files are never changed for you. `ben --help`, `ben get`, `ben set` and `ben fingerprint` always work, so you can inspect and repair the file. The prompt mark's colour below is optional.

**Choosing the Review editor.** `review-editor` is optional. It names the editor Review opens the text in, with its arguments, and takes precedence over `$VISUAL`, `$EDITOR`, `nano` and `vi`:

```
ben set review-editor "code --wait"   # save it (or `ben set review-editor` to type it)
ben get review-editor                 # show it, or <Not Set>
ben unset review-editor               # remove it: Review goes back to $VISUAL, $EDITOR, nano, vi
```

A program with arguments and quoting is accepted: `vim`, `emacsclient -t`, `"/opt/my editor/ed" -w`. Ben starts the program itself and appends the file name to it. No shell reads the command, so `$VARIABLES`, `$(...)`, backticks, `~`, `;`, pipes and `NAME=value` prefixes are ordinary characters and are never evaluated (use `env NAME=value editor` for a variable). The same applies to `$VISUAL` and `$EDITOR`. A GUI editor needs the option that makes it wait for you, such as `--wait`, or Review would return at once. Only the text is checked when it is saved: one line, printable, at most 1,024 bytes, with its quotes closed. Whether the editor exists is found out when Review runs it, so one you install later works without changing anything. If a configured editor is missing, fails or is stopped by a signal, Review reports it, names the setting, and keeps your original text: it never falls back to another editor, so the text is never opened where you did not choose. The file is handed over exactly as for any editor: a private file in a private directory, removed afterwards, with the terminal and keyboard returned to Ben. The setting changes only which editor is run; it changes nothing about what is sent, what is hidden or what you must approve. It applies to Ben sessions started afterwards.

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
| `Ctrl+]` | Bash prompt | The AI shortcut, unless you chose another key: sends the line to the AI as a request for a command; Bash never sees it, and the line is never run. The best command then replaces it on the line. Pressed again over that command, as long as neither is edited, it switches back to your request, and again to the command, without asking the AI again; with a space and a correction after the command, it asks for a better one; over any other edited line it asks about that line. While `Thinking, please wait...` is shown, it cancels | Implemented |
| `Ctrl+Up` / `Ctrl+Down` | While an earlier request is recalled | Older or newer requests. At other times the keys go to Bash | Implemented |
| `Up` / `Down` | Bash prompt | Bash's history, as always | Implemented |
| `Esc` | While `Thinking, please wait...` is shown | Cancels the request, in every editing mode, and leaves your request on the line | Implemented |
| `Esc` | While a command Ben placed is unedited, in emacs mode | Puts your request back. In vi mode, Esc keeps its usual meaning, and `Ctrl+]` puts your request back | Implemented |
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
