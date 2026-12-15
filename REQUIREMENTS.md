# Ben Requirements

This document holds Ben's functional and security requirements. Each requirement has a stable identifier, such as `SEC-3`. Implementation tasks, tests and other documents refer to requirements by identifier. Identifiers are never reused. A withdrawn requirement keeps its identifier and is marked **Withdrawn**.

- Product overview: [README.md](README.md)
- How the requirements are met: [ARCHITECTURE.md](ARCHITECTURE.md)
- What is built, what is next, and open decisions: [ROADMAP.md](ROADMAP.md)

## Design principle (D-32)

**Ben is an intelligent Bash shell, not a conversational AI application wrapped around Bash.** Bash remains the primary interface at all times during normal shell operation. The user types a Bash command and presses Enter to run it, or types a plain-language request and presses the AI shortcut, Ctrl+] by default, to get a recommended Bash command, then reviews or edits it, optionally cycles through the alternatives, and presses Enter to run it. The user never switches modes or opens a separate interface to get a command. Dialogs and alternate-screen views are used only for configuration, such as model selection, the API key and settings. Every requirement is read in this light.

**Current scope.** ASK, FP, AIR, SUG and CMD (command generation on the Bash line), with SEC, SH, CFG, SET, UI and PLAT as they apply. **Session History milestone (decided 2026-12-14, D-44 to D-52; planned):** HIST (Execution History), AIH (AI History and recall), CLS (request classification) and TRB (troubleshooting with history the user sends), each built in the phase ROADMAP.md names. **Withdrawn 2026-12-14:** CHAT and CONV, with the separate Chat Component and conversations (D-44), and CTX and AUTH, whose Context Editor and two-step authorization are replaced by TRB's Send, Review and Cancel (D-51). RED stays as guidance for Review (TRB-6). **Deferred:** SCR and TMP (scripts, D-30).

Wording: **must** is mandatory. **Should** is expected unless a documented reason says otherwise. **May** is optional.

## Terms

| Term | Meaning |
|---|---|
| Shell Component | The user's underlying shell (currently bash) running inside Ben, plus Ben's handling of its input and output. |
| Inline assistance | Ben's primary AI interaction: the user types a plain-language request at the Bash prompt and presses the AI shortcut, and up to three recommended commands are offered on that line (ASK, SUG, D-23). Each request stands alone. |
| AI shortcut | The key that sends the Bash line as a request: Ctrl+] by default, or another key from Ben's list of supported shortcuts (CFG-10, D-38, D-42). |
| Request | The plain-language text the user submits with the AI shortcut. |
| Machine fingerprint | The fixed, documented set of platform facts sent with each request: operating system, distribution and version, kernel version, CPU architecture and Bash version (FP, D-33). |
| Suggestion | One command from an AI reply that can be placed on the command line, one of up to three (AIR-1). |
| Chat Component | **Withdrawn 2026-12-14 (D-44).** Ben's former separate, full-screen conversational interface. It is removed from the product, and the legacy Chat preview's code with it (Session History P2). |
| Conversation | **Withdrawn 2026-12-14 (D-44).** A sequence of user messages and AI responses. Every AI request stands alone. |
| AI request | A request submitted with the AI shortcut. It is classified first (CLS), then answered as command assistance or as troubleshooting. |
| Classification | The kind of an AI request, decided from the request alone: `command_assistance`, `session_troubleshooting` or `session_troubleshooting_with_history` (CLS, D-50). |
| AI History | The session's record of AI requests, with their status, responses and suggestions (AIH, D-46). Recall reads it. |
| Recall | Browsing earlier AI requests on the Bash line with the AI shortcut and Ctrl+Up and Ctrl+Down (AIH, D-47). |
| Execution History | The session's record of executed commands and their output (HIST, D-45). It is independent of AI History. |
| Execution | One command line that the user submitted to the shell, together with its captured metadata and output. |
| Captured shell context | Anything Ben captured from the Shell Component: command text, the current unexecuted command line, working directories, timestamps, exit codes, output and environment. |
| Prepared context | The bounded text Ben prepares from Execution History for one troubleshooting request, and shows before anything is sent (TRB, D-51). |
| Original context | The prepared context, before review. |
| Editable context | A working copy of the prepared context, changed only in Review (TRB-6). |
| Approved context | **Withdrawn 2026-12-14 (D-51).** An immutable snapshot of the editable context, created by the Approve action. |
| Authorization | The explicit Send action that allows one prepared context, as shown, to be sent in one AI request (TRB-5). Revised 2026-12-14 (D-51); it was the Send to AI action after Approve. |
| Recommendation | A command or script that the AI proposes in a structured form. |

## SEC — Non-negotiable rules

These rules are enforced below the user interface. No setting, configuration file entry, command-line flag or environment variable may disable or weaken them (SEC-12).

| ID | Requirement |
|---|---|
| SEC-1 | Ben must never execute an AI-generated command. |
| SEC-2 | Ben must never execute an AI-generated script. |
| SEC-3 | Ben must never simulate pressing Enter, or send any other input that submits the shell's command line, as part of placing a recommendation. |
| SEC-4 | The AI must not be given tools that can modify the user's filesystem or operating system, or that can make network requests on Ben's behalf. |
| SEC-5 | Ben may manage its own infrastructure: configuration, session storage, IPC mechanisms and private temporary directories. |
| SEC-6 | Captured shell context, Execution History included, must never be sent to an AI provider without the user's explicit Send for that specific request, after it has been shown exactly as it will be sent (TRB-4, TRB-5). The one exception is the line submitted with the AI shortcut: the classification request sends exactly Ben's fixed classification instructions and that line (CLS-2), and the request that answers it sends that line and the machine fingerprint (FP-1) (ASK-3). Neither sends history. Revised 2026-12-13 (D-23, D-33) and 2026-12-14 (D-50, D-51). |
| SEC-7 | The user must be able to inspect captured shell context before it is sent, and to modify or redact it in Review (TRB-6). |
| SEC-8 | A Send applies to the exact outgoing context of one AI request. Revised 2026-12-14 (D-51): it was an approval. |
| SEC-9 | Send applies only to the text shown when it is pressed. A change made in Review is shown again before it can be sent. Revised 2026-12-14 (D-51). |
| SEC-10 | Shell output is untrusted data. It is never treated as instructions, and never as authorization. |
| SEC-11 | AI-generated content is untrusted data. It is never executed, and is rendered safely. |
| SEC-12 | The rules in this section are not configurable and cannot be bypassed through application settings. |
| SEC-13 | A command that Bash leaves out of its history, and its output, are never retained by Ben (HIST-13). Added 2026-12-14 (D-48). |
| SEC-14 | The session token and Ben's reports of the submitted line never reach redirected output, a file, a pipe or a program other than Ben (HIST-16). Added 2026-12-14 (D-48). |

## SH — Shell Component

| ID | Requirement |
|---|---|
| SH-1 | The user can type and execute commands normally. |
| SH-2 | The user can interact with command-line programs, including full-screen programs such as `vim` and `less`. |
| SH-3 | The user sees command output as the shell produces it. |
| SH-4 | With shell focus, Ben acts on its own keys (the AI shortcut, which also toggles between a question and its command (SUG-10); Ctrl+Up, Ctrl+Down and Esc in emacs mode while a suggestion is shown (D-40); and Alt+M) only while bash is at its prompt and outside bracketed paste. In all other shell states each key passes through unchanged (D-17, D-20). Revised 2026-12-13 (D-23); it covered only the Chat Component's key before. Revised 2026-12-14 (D-42): `Ctrl+]` no longer opens the legacy Chat preview, and is Bash's own key unless it is the AI shortcut. Revised 2026-12-14 (D-43): Up and Down are always Bash's own. |
| SH-5 | An accepted command recommendation is placed on the shell's editable command line, and is not executed. |
| SH-6 | The user can inspect, modify, discard or execute a placed command, using the shell's normal line editing. |
| SH-7 | Placing a command must not be able to execute anything, whatever its content. Command text that is empty or only whitespace, or contains newlines, carriage returns, other control characters, terminal escape sequences or bidirectional formatting characters, must be rejected, not cleaned up. The prohibited characters are listed precisely in ARCHITECTURE.md, and legitimate international text is allowed. This validation concerns safe placement only, not whether the command is safe to run. |
| SH-8 | Ben places a command only while the shell is waiting at its own prompt. It never sends line-editing keys to a running program. |
| SH-9 | Normal shell use does not depend on the AI. If the AI or the network is unavailable, the shell keeps working. |
| SH-10 | Ben accepts integration messages from the shell only when they carry a secret generated for the session. The secret reaches the shell without appearing in any environment variable or command-line argument, and is absent from the environment and arguments of external programs bash launches. Bash subshell execution contexts, including command substitutions and shell code running in pipeline segments, may retain the unexported variable. If the shell cannot obtain it, the integration is disabled and Ben does not communicate with the shell unauthenticated. |
| SH-11 | Ben's prompt mark. While Ben's shell integration is active, a lowercase Greek beta (`β`) and one space appear immediately before the user's Bash prompt, as a quiet sign that the shell runs inside Ben. Where the locale cannot show `β` as one character, the mark is `-B`. The mark is drawn in the colour of CFG-9: 24-bit colour where the terminal reports it, otherwise the nearest of 256 colours, otherwise grey, and no colour with `NO_COLOR` or a `dumb` terminal. The user's prompt, its colours, line editing, cursor positioning and Bash configuration are kept. `~/.bashrc` is never changed, nothing remains after Ben exits, there is no status bar, and nothing is drawn inside full-screen programs. |
| SH-12 | Ben does not start a session inside a shell that Ben started (D-41). Ben sets `__BEN_SHELL_ACTIVE_SESSION__=1` in the environment of the bash it starts, and only there, never in its own environment or the terminal's, so programs run in that shell inherit it. Plain `ben` whose environment holds exactly the value `1` prints `ben: Nested Ben sessions are not supported.` and exits with a nonzero status, before it reads the settings or the credential store, or creates a provider, a pseudo-terminal or bash. `ben --help`, `ben get`, `ben set` and `ben fingerprint` work there as anywhere. No value, or any other value, is not a nested session, so each terminal can run its own Ben. The marker guards against accidental nesting and is not a security boundary: it is not the session token, and anyone can set or remove it. No locks, marker files, background services or process-tree inspection are used. |

## HIST — Execution History and output capture

Revised 2026-12-14 (D-45, D-48, D-49, D-52) for the Session History milestone. Planned: P2 (storage), P3 (the database in the session) and P5 (capture). HIST-1 to HIST-11 keep their identifiers; HIST-12 to HIST-20 are new.

| ID | Requirement |
|---|---|
| HIST-1 | Ben keeps a local, in-memory Execution History of the current session. |
| HIST-2 | Each execution records: the command text as Bash added it to its history, an identifier and its place in the session timeline, the working directory before and after, the user and host names, the start and completion times, the exit code and `PIPESTATUS`, the captured output with its truncation and eviction state, and whether a full-screen program was used. A repeated command is a new record. Revised 2026-12-14 (D-45). |
| HIST-3 | Session storage uses the in-memory SQLite database, unless a technical limitation is identified and documented. |
| HIST-4 | History is bounded: at most 100 executions, 1 MiB of output per execution and 16 MiB of output in all (D-49). The oldest executions are evicted first. If the total is still too large, the oldest outputs are evicted and their executions kept, marked as evicted. Revised 2026-12-14. |
| HIST-5 | The limits in HIST-4 have built-in defaults, and become configurable later (CFG-3). |
| HIST-6 | Output is bounded while it is being captured, not only after the command ends. A command that prints without limit must not make Ben's memory grow without limit. |
| HIST-7 | Execution boundaries are identified by authenticated signals from the shell, not by recognizing prompt text: the report of the submitted line, `start` and `prompt` (D-48). |
| HIST-8 | Capture accounts for full-screen programs, asynchronous output such as background jobs, terminal control sequences, and the limits of capturing through a PTY. Each limitation that remains is documented. |
| HIST-9 | Stored output contains no terminal control sequences or session token. Token redaction covers tokens split across PTY reads (TEST-16). |
| HIST-10 | Execution History stays on the local machine unless the user sends part of it under SEC-6 (TRB-5). |
| HIST-11 | Reviewing or redacting prepared context never changes the stored history (TRB-6). Revised 2026-12-14 (D-51): it named the Context Editor. |
| HIST-12 | Execution History and AI History are independent. No execution refers to an AI request or response, and no AI request refers to an execution. A command placed from a suggestion and then run is recorded like any other (D-45). |
| HIST-13 | When Bash does not add a command to its history (for example a leading space under `HISTCONTROL=ignorespace` or `ignoreboth`, a match in `HISTIGNORE`, or history turned off), Ben retains nothing of that execution: no command, output, exit code, time or placeholder (SEC-13, D-48). |
| HIST-14 | Ben records an execution only when it can determine reliably that Bash added it to its history, and otherwise omits it: capture fails closed. A repeat that Bash folds under `ignoredups` or `erasedups` is recorded only when the submitted line equals the last history entry, history is on, and `HISTCONTROL` and `HISTIGNORE` are unchanged since the last recorded execution. The rare eligible executions that may be omitted are documented (ARCHITECTURE.md, Execution Capture). |
| HIST-15 | The submitted line is reported through the keys that run the line: Enter and Ctrl+J in every keymap, and Ctrl+O in emacs mode, each only where it has readline's default binding. A key the user has bound is left alone, and executions run with it are recorded from Bash's history alone, where that is reliable. The execution-key safeguards of D-28 are unchanged. |
| HIST-16 | The line report is sent only while Bash reads a command line at its own prompt, never from a program that uses readline (such as `read -e`), and only through Ben's authenticated channel, so the session token and the line never reach redirected output, a file or another program (SEC-14). This includes the first prompt of a session. |
| HIST-17 | Output is retained as text: standard output and standard error merged, sanitized (HIST-9), and without alternate-screen content. An execution's output over its limit keeps about its first quarter and its last three quarters, cut at a UTF-8 character boundary, and at a line boundary when one lies within 1 KiB of the cut (D-49). Output is held in bounded buffers while captured and written once, when the execution ends, never per chunk. |
| HIST-18 | Each execution's output is one of: none produced, retained whole, truncated, evicted, or not attributable. Output that may come from a background job is marked as uncertain, never presented as the command's own: attribution is `Certain` only when no background or asynchronous output could have contributed (D-57). |
| HIST-19 | When several lines are pasted and run together, Bash reports one prompt for them: each execution but the last is recorded with its exit status unknown. |
| HIST-20 | The database is never written to a file, and SQLite's `secure_delete` is on, so evicted and deleted rows are overwritten in memory. Ben captures no environment variables (D-52). |
| HIST-21 | If the session database cannot be opened, or any read or write of it fails, session history is unavailable for the rest of the session: AI History and Execution History record nothing more, recall shows `Session history is unavailable.` and offers nothing, and nothing recorded before the failure is used again (TRB-12). The shell and command assistance go on as before (SH-9). Added 2026-12-14. |
| HIST-22 | Capture leaves Bash as the user configured it: the user's `PROMPT_COMMAND` hooks run in their order and see the `$?`, `PIPESTATUS` and `$_` they would see without Ben, and so does the next command; an exported string `PROMPT_COMMAND` stays an exported string. The exit code and `PIPESTATUS` are recorded only when they are captured reliably, and are otherwise unknown, never guessed: with user hooks on bash 4.4 and 5.0, and with an exported string `PROMPT_COMMAND`, they are unknown (D-48). Added 2026-12-15. |

## AIH — AI History and recall

Decided 2026-12-14 (D-46, D-47). Planned: P2 (storage), P3 (recording) and P4 (recall).

| ID | Requirement |
|---|---|
| AIH-1 | Ben records every AI request in AI History: the exact request text, its identifiers and place in the session timeline, the time it was submitted and completed, the provider and model, its classification once known (CLS), its status (`Pending`, `Succeeded`, `Unable`, `Failed` or `Cancelled`), Ben's own error message on failure, and its response. |
| AIH-2 | A response records the reply's text (an `unable` reason, a troubleshooting explanation, or nothing) and its suggestions in order, at most three, each with its command, its description and whether it could be placed. |
| AIH-3 | Every submission is stored, even when it equals an earlier one. Failed and cancelled requests are kept, so they can be recalled. |
| AIH-4 | AI History keeps at most 1,000 requests. The oldest are evicted first, with their responses and suggestions. |
| AIH-5 | The AI shortcut on an exactly empty line at the prompt starts recall, with the most recent request on the line. It sends nothing to the AI. |
| AIH-6 | During recall, Ctrl+Up shows the next older request and Ctrl+Down the next newer. Ctrl+Down on the newest returns to the empty line and ends recall. |
| AIH-7 | Recall shows each distinct request once, at its most recent occurrence, newest first. Two requests are the same only when they are exactly equal: case, punctuation and whitespace all count. |
| AIH-8 | The AI shortcut on a recalled request submits it as a new request, classified first (CLS-1). |
| AIH-9 | Any edit of a recalled request ends recall and keeps the text on the line. Nothing is submitted automatically. |
| AIH-10 | Enter, Ctrl+J and, in emacs mode, Ctrl+O during recall do nothing: the line is neither run nor submitted, and a brief reminder beneath the prompt names the AI shortcut, for example `Press Ctrl+] to ask Ben` (D-54). In emacs mode Esc ends recall and restores the line that existed before it began; in vi modes Esc keeps its meaning. |
| AIH-11 | Recall keeps Bash's Up and Down history, suggestion cycling and placement unchanged, and works in emacs and vi keymaps, under `tmux` and across resizes. Input is never discarded silently. Terminals that take Ctrl+Up and Ctrl+Down, such as the VS Code integrated terminal, cannot browse; this is documented. |
| AIH-12 | A recalled request reaches the line through the same validated, acknowledged placement as a suggestion (SH-7, SUG-9). It is never added to Bash's history. |

## ASK — Requesting a command from the command line

Decided 2026-12-13 (D-23), refined the same day: the AI shortcut is for command generation only, and each request stands alone. The shortcut is Ctrl+] by default (D-42, replacing D-37's Ctrl+Space) and configurable from a fixed list (CFG-10, D-38, D-42). Implemented (checklist rows 28 to 38); the keys were verified on 2026-12-13 (ASK-10, D-24). With the Session History milestone, every request is classified first (ASK-11, CLS).

| ID | Requirement |
|---|---|
| ASK-1 | The user requests a command by typing a plain-language request at the Bash prompt and pressing the AI shortcut, Ctrl+] by default (CFG-10). The shortcut submits the current line to Ben's AI provider, not to Bash, and asks for up to three recommended Bash commands. Enter submits the line to Bash as always. The shortcut does not start a conversation. |
| ASK-2 | The AI shortcut, once Ben recognizes it, never reaches Bash, so a request can never run as a command, in any keymap. Ben acts on it only under SH-4, and only once Bash confirms that it is at its prompt with no input queued. No supported shortcut contains Enter or a line feed in any form, so none can submit the line even when Ben does not recognize it (D-42). A binding of the user's own for the key is kept, requesting is then unavailable, and Ben says so (CFG-10). Revised 2026-12-14: it named Ctrl+Space and Alt+Enter. |
| ASK-3 | A request sends exactly three things: Ben's fixed command-generation instructions, the machine fingerprint (FP-1), and the submitted line as typed. Pressing the AI shortcut is the explicit authorization to send that line and the fingerprint, for that one request. Nothing else is sent: no earlier requests or replies, history, output, working directory, environment or other line (SEC-6). Both the line and the fingerprint go to the configured AI provider, and the user is told so (FP-5). The classification request that comes first sends less: the line and its own instructions only (CLS-2). Revised 2026-12-14 (D-50). |
| ASK-4 | An exactly empty line starts recall instead (AIH-5). A line of only whitespace, or one Ben cannot send exactly (not valid UTF-8, too long, or holding control characters, escape sequences or bidirectional formatting), sends nothing. The line is kept, and Ben says why. |
| ASK-5 | While the AI request is processing, the request stays visible on the Bash command line, and `Thinking, please wait...` is shown immediately beneath the prompt, steady, without animation (UI-5). It is removed when the request ends or is cancelled, and drawn again below the line after Bash's output or a resize, without changing the line, the prompt or the cursor. |
| ASK-6 | While the request is processing, Ben intercepts keyboard input, so no keystroke reaches Bash. Keys typed then, Enter included, are discarded, never buffered and never replayed later. |
| ASK-7 | While the request is processing, Bash stays alive with its shell state intact, its output and its jobs' output are still displayed, and the terminal, the mouse and the operating system are never frozen. |
| ASK-8 | Esc or the AI shortcut cancels a request while it is processing, in every editing mode (UI-11, D-26; the shortcut since D-43); a second shortcut never starts another request. The request stays on the line, unchanged and not run; keys reach Bash again at once; another request can start at once. The request is cancelled logically at once even when its network transfer cannot be stopped at once: whatever arrives for it later is ignored. |
| ASK-9 | **Withdrawn 2026-12-13 (D-23 refined, D-32).** Requests made with the AI shortcut belonged to the session's conversation. Each request is now stateless. |
| ASK-10 | Before Ben relies on a key for the AI shortcut, or on Ctrl+Up and Ctrl+Down (D-40), the key is verified to be reliably distinguished in several terminal environments, with no particular terminal preferred, and in bash's emacs, vi-insert and vi-command keymaps. The verification shows above all whether the shortcut can submit the request to Bash as a command, whole or split. Normal behaviour is kept for running programs, bracketed paste and the user's own key bindings. Results are documented per terminal (D-24). Verified 2026-12-13, test-only, with the results in ARCHITECTURE.md: Ctrl+Space never executed the line; Alt+Enter can execute it in vi modes when its bytes arrive apart or unrecognized. Ctrl+Space was therefore the default (D-37). Ctrl+Up and Ctrl+Down measured 2026-12-13 (D-40). Extended 2026-12-14 (D-42): Ctrl+], Ctrl+^ and F1 to F12 measured; Ctrl+], Ctrl+^ and F2 to F9 each arrive whole in one read and contain no Enter; Alt+Enter is no longer supported. |
| ASK-11 | Every request is classified before it is answered (CLS-1). A `command_assistance` request is answered as ASK-3 and SUG describe; troubleshooting requests are answered under CLS-6 and TRB. Added 2026-12-14 (D-50). |

## FP — Machine fingerprint

Decided 2026-12-13 (D-33). Not implemented.

| ID | Requirement |
|---|---|
| FP-1 | The machine fingerprint holds exactly these fields: the operating system (for example `Linux` or `macOS`); the Linux distribution and its version, where applicable; the kernel version; the CPU architecture; and the Bash version. The CPU model is not included unless a clear reason is documented first. |
| FP-2 | Ben never collects or sends, as part of the fingerprint or with a request, the user name, the host name, IP addresses or other network details, environment variables, command history, shell output, the working directory, directory contents, or any other system information. |
| FP-3 | The fingerprint is collected with standard operating-system facilities, without launching a subprocess for it. The Bash version is `$BASH_VERSION` of the Bash running inside Ben, reported by the integration script through the authenticated channel (with the session token); until it is reported, the field is `unknown`. |
| FP-4 | The fingerprint is collected once per Ben session and reused for every request in that session. |
| FP-5 | The fingerprint is small, predictable and inspectable. Its fields and their sources are documented for the user, each value is bounded in length and safe to display, and a value that cannot be read is sent as `unknown`. `ben fingerprint` prints the user's own fingerprint exactly as a request would send it, without reading settings or sending anything (D-36). |
| FP-6 | The fingerprint is sent only with a request made with the AI shortcut (ASK-3). |

## SUG — Suggestions on the command line

Decided 2026-12-13 (D-23); keys and the return to the question revised the same day (D-40), and the return to the question replaced by the AI shortcut's toggle on 2026-12-14 (D-43). Implemented: placement, the status, the toggle and the typing effect (SUG-1, SUG-7 to SUG-10, SUG-12; rows 31 and 37), and the indicator, cycling and Esc after placement (SUG-2 to SUG-6, SUG-11; row 32).

| ID | Requirement |
|---|---|
| SUG-1 | When the AI replies with at least one command that can be placed (SH-7), Ben selects the first and places it on Bash's editable command line in place of the question. It is not executed (SEC-1, SEC-3). |
| SUG-2 | A small indicator immediately beneath the prompt reads `Suggestion <i> of <n>`, where `<n>` is the number of suggestions that can be placed, for example `Suggestion 1 of 3`, or `Suggestion 1 of 1` when there is one. |
| SUG-3 | The indicator includes a subtle hint that Ctrl+Up and Ctrl+Down cycle through the alternatives. The whole indicator reads, for example, `Suggestion 1 of 3 · Ctrl+↑/↓ to cycle`; outside a UTF-8 locale, `Suggestion 1 of 3 - Ctrl+Up/Down to cycle`. With one suggestion there is nothing to cycle, and the hint is left out. Revised 2026-12-14 (row 32): the hint with one suggestion. |
| SUG-4 | Ctrl+Down shows the next suggestion and Ctrl+Up the previous one, wrapping continuously in both directions: Ctrl+Down on the last returns to the first, and Ctrl+Up on the first goes to the last. Each selection replaces the editable command line without executing it, and updates the indicator. It appears at once, without the typing effect (SUG-12), and asks the provider nothing: the reply's commands are kept for the current command line only. The AI shortcut then toggles with the suggestion selected (SUG-10). Ben takes these keys only while suggestion mode is active; otherwise they reach Bash unchanged. Ctrl+Left and Ctrl+Right are never intercepted, and Up and Down keep their history behaviour (D-40). |
| SUG-5 | Ordinary Bash command-line editing remains available after a suggestion is placed. Moving the cursor alone keeps suggestion mode: Left, Right, Ctrl+Left, Ctrl+Right, Home and End, and in emacs mode `C-a`, `C-e`, `C-b`, `C-f`, `M-b` and `M-f`, are forwarded, and Ctrl+Up and Ctrl+Down still cycle, replacing the whole command whatever the cursor's position. Any other key may edit the line: it is forwarded, and suggestion mode ends with the indicator removed. Bash's output and a resize keep suggestion mode, with the indicator drawn again (D-27). Every forwarded key removes the indicator first, as the cursor may then leave the end of the line, where the row below is free: after cursor movement it comes back with the next cycle or toggle, which put the cursor at the end again. Revised 2026-12-14 (row 32): the indicator after cursor movement. Bash replaces a suggestion only while the line still equals it exactly, so a suggestion the user has edited is the user's and is never replaced (D-40). |
| SUG-6 | Enter immediately removes the indicator, and Bash executes the displayed command normally, as the user's own command. Ben never executes a command on the user's behalf. |
| SUG-7 | When no command can be placed, the line is not replaced, and Ben shows a clear, non-destructive status beneath the prompt. That covers a reply of `unable`, whose reason is shown; commands that all fail validation; a malformed, refused or cut-off reply; and an error. |
| SUG-8 | Keys typed while the AI was processing are never replayed after a suggestion is placed (ASK-6). |
| SUG-10 | The AI shortcut toggles between the question and its command (D-43). Over the placed command, unedited, it puts the question back at once; over that question, unedited, it puts the same command back at once. Neither sends a request. Bash decides, by comparing the line it holds with both: Ben's own state never does. Cursor movement keeps the toggle; any edit of either ends it, and the shortcut then sends the line as a new request, whose reply replaces the suggestions. A command the user has edited is never replaced by the toggle. The question and the suggestions are kept in memory for the current command line only, and forgotten at the next prompt. Ordinary Up and Down keep Bash's history behaviour, unchanged: returning to the unfinished line shows it as the user left it. The question is never added to history, and no history entry is changed. Replaces the return to the question with Up and Down (D-40). |
| SUG-11 | Esc after placement differs from Esc while a request is pending, which always cancels the request (ASK-8). In emacs mode, Esc during suggestion mode cancels it and puts the question back over the unedited suggestion, without forwarding Esc. In vi modes Esc keeps its meaning, including leaving insert mode: it is forwarded, suggestion mode stays, and the AI shortcut puts the question back (SUG-10). No suggestion is ever executed (D-40, D-43). |
| SUG-12 | A newly generated command appears on the line as if typed, over about half a second (D-43). The whole reply is validated, and Bash holds the whole command, placed in one step and acknowledged (SUG-9), before any of it is shown: only readline's redraw of the line is slowed down, so no key is sent, Bash never holds part of the command, and readline's state, the cursor and the line are exactly as without the effect, in emacs and vi modes. A key typed meanwhile shows the rest at once and then acts as usual, except that Enter is discarded, so a command never runs before it is fully shown. A command of more than 160 characters, or one that readline does not draw in one piece, appears at once, and so do the toggle's question and command (SUG-10). |
| SUG-9 | Bash performs and acknowledges every replacement. It replaces the line only while at its own prompt, only if the line still equals the text Ben expects to replace, and only once for each request, before the request expires. Ben treats a suggestion as placed only on that acknowledgement. An unacknowledged placement is reported and never retried. Ben never injects a command into a running program and never overwrites an unrelated command line (SH-8). |

## CLS — Request classification

Decided 2026-12-14 (D-50). Planned: P6.

| ID | Requirement |
|---|---|
| CLS-1 | Every request submitted with the AI shortcut is classified before it is answered, as exactly one of `command_assistance`, `session_troubleshooting` or `session_troubleshooting_with_history`. |
| CLS-2 | The classification request sends only Ben's fixed classification instructions and the request as typed: no machine fingerprint, history, output, working directory, environment or earlier request. |
| CLS-3 | Classification uses the configured provider, model and API key. There is no second provider, model or key. |
| CLS-4 | The reply is structured: one field, `classification`, holding one of the three values. Ben validates it strictly and maps it to a typed enumeration; anything else is a classification failure. The request has a small reply-token limit, and asks for the least thinking the configured model allows, without changing the model. Revised 2026-12-15 (D-55). |
| CLS-5 | On a classification failure (an error, a refusal, a cut-off or invalid reply) the request stays on the line, unchanged, and Ben shows a short classification error beneath the prompt. No history is attached or sent. The AI shortcut asks again; nothing is retried automatically. |
| CLS-6 | A `command_assistance` request is answered exactly as before (ASK-3, AIR-1, SUG). A `session_troubleshooting` request is answered from the request and the fingerprint, without history, with an explanation (TRB-9). A `session_troubleshooting_with_history` request starts Send, Review and Cancel (TRB-4). |
| CLS-7 | The classifier is part of `ben-ai`, with no access to the database or either history. |
| CLS-8 | Classification and the answer that follows are one pending request for the user: the thinking line and the key rules of ASK-5 to ASK-8 apply to both, and Esc or the AI shortcut cancels either. The classification is recorded with the request (AIH-1). |

## TRB — Troubleshooting with session history

Decided 2026-12-14 (D-51). Planned: P7. **The interaction design (the keys, the preview of what will be sent, Review's editor and the display of an explanation) needs its own approval before P7 is implemented.**

| ID | Requirement |
|---|---|
| TRB-1 | For a `session_troubleshooting_with_history` request, Ben selects relevant recent executions from Execution History deterministically, with no AI involved, and prepares a context of at most 64 KiB. |
| TRB-2 | The selection follows documented, relevance-aware rules and depends only on the history and the request, with no AI call: executions related to the question first, relevant failures before successes, useful surrounding executions where appropriate, and recent executions when relevance cannot be established (D-56). An unrelated failure is not included automatically. User and host names are never included. Truncated, evicted, not attributable and full-screen output is marked as such (HIST-18). |
| TRB-3 | When the history holds too little to help, Ben says so and sends no history. |
| TRB-4 | Before anything is sent, Ben shows exactly the text that would be sent with the request, and offers three actions: Send, Review and Cancel. |
| TRB-5 | Send sends the shown context with the request and the machine fingerprint, for that one request. Without Send, no Execution History leaves Ben: nothing is sent by default, after a timeout, or by any other key. |
| TRB-6 | Review lets the user inspect, edit and redact the prepared context (RED as guidance), on a copy, then shows the result for Send or Cancel. Only the text shown can be sent. The stored history is never changed (HIST-11). |
| TRB-7 | Cancel sends nothing, leaves the request on the line, and records the request as `Cancelled`. |
| TRB-8 | One Send covers one request. A later request, even the same text again, prepares, shows and asks again. Context sent earlier is never attached again. |
| TRB-9 | A troubleshooting reply holds a plain-language explanation, always, and zero to three commands, each a diagnostic or corrective command with a description (AIR-8). Commands are validated and offered on the line as suggestions (SUG); none is executed. |
| TRB-10 | Troubleshooting is iterative: the user runs a suggested command, Ben records it like any other execution, and asking again prepares a new context and asks for Send again. |
| TRB-11 | Cancelling after Send ends the request in Ben at once. The provider may already have received the context; Ben does not claim otherwise. |
| TRB-12 | When session history is unavailable (HIST-21), a `session_troubleshooting_with_history` request never uses the part recorded before the failure, never presents it as the session's history, and sends no history: Ben says that session history is unavailable. What the request does next is part of the interaction design (P7). Added 2026-12-14. |

## CHAT — Questions and the Chat Component

**Withdrawn 2026-12-14 (D-44).** The separate Chat Component, conversations and general-purpose questions are removed from the product; their code goes in Session History P2. Troubleshooting returns on the Bash line (CLS, TRB). The identifiers are kept and never reused.

| ID | Requirement |
|---|---|
| CHAT-1 | **Withdrawn 2026-12-13 (superseded by ASK-1, D-23).** The user opened the Chat Component with a key at the shell prompt under SH-4, by default `Ctrl+Space`. The legacy Chat preview opens with `Ctrl+]` when turned on. |
| CHAT-2 | **Withdrawn 2026-12-14 (D-44).** **General questions.** The user can ask general questions with no shell history, and hold an ongoing conversation. |
| CHAT-3 | **Withdrawn 2026-12-14 (D-44).** General questions never automatically include shell history, environment variables, working directories or command output. The current command line is sent only when the user submits it as the request with the AI shortcut (ASK-3). Revised 2026-12-13 (D-23). |
| CHAT-4 | **Withdrawn 2026-12-14 (D-44).** The AI may answer with conversational text only, without a recommendation. |
| CHAT-5 | **Withdrawn 2026-12-14 (D-44).** **Command generation.** The user can describe a task and ask for a command, including after a long conversation. The conversation keeps enough context for this. |
| CHAT-6 | **Withdrawn 2026-12-14 (D-44).** **Contextual troubleshooting.** The user can ask the AI about earlier commands and their output, for example "why did my last command fail?" or "review my last three commands". |
| CHAT-7 | **Withdrawn 2026-12-14 (D-44).** When a request needs captured shell context, Ben starts the Context Editor and authorization workflow (CTX, AUTH). |
| CHAT-8 | **Withdrawn 2026-12-14 (D-44).** The three scenarios happen within one conversation, without the user switching modes explicitly. |
| CHAT-9 | **Withdrawn 2026-12-14 (D-44).** The user chooses which executions are included in a troubleshooting request. Ben may propose a selection, such as the last execution, but the Context Editor shows exactly what will be sent. |
| CHAT-10 | **Withdrawn 2026-12-14 (D-44).** The current, unexecuted command line is captured shell context. It is sent only through the Context Editor and authorization workflow, except as the request itself when the user submits it with the AI shortcut (ASK-3). Revised 2026-12-13 (D-23). |

## CONV — Conversation lifecycle

**Withdrawn 2026-12-14 (D-44).** Every AI request stands alone (ASK-3). Conversation memory is removed with the Chat preview (P2).

| ID | Requirement |
|---|---|
| CONV-1 | **Withdrawn 2026-12-14 (D-44).** Asking a question, showing or hiding any of Ben's views, and changing the model do not create or end a conversation. |
| CONV-2 | **Withdrawn 2026-12-14 (D-44).** The user can start a conversation, run commands, ask again and continue the same conversation, whether they ask with the AI shortcut or in the legacy Chat preview. |
| CONV-3 | **Withdrawn 2026-12-14 (D-44).** The user can explicitly start a new conversation. The key under inline assistance is open (D-31). |
| CONV-4 | **Withdrawn 2026-12-14 (D-44).** The user can clear the conversation history. Clearing removes the conversation's messages, responses, associated `ContextSubmission` records and their conversation timeline entries from Ben's storage (D-14). Original shell execution history remains subject to HIST retention. Cleared material is excluded from future requests. |
| CONV-5 | **Withdrawn 2026-12-14 (D-44).** A conversation can contain questions, explanations, command recommendations, script recommendations and authorized shell context. |
| CONV-6 | **Withdrawn 2026-12-14 (D-44).** Shell context sent in an earlier request is not sent again in a later request unless it is approved and authorized again for that request. |
| CONV-7 | **Withdrawn 2026-12-14 (D-44).** Authorization covers all captured shell context in an outgoing request, including context retained from earlier messages. Original captured context is never silently reattached to a later request. |
| CONV-8 | **Withdrawn 2026-12-14 (D-44).** Earlier AI responses are sent again as ordinary conversation history, even when they quote or describe context authorized earlier. This behaviour is documented for the user. Starting a new conversation or clearing it removes those responses from later requests. |

## CTX — Context Editor

**Withdrawn 2026-12-14 (D-51).** Replaced by TRB's preview of what will be sent and its Review (TRB-4, TRB-6).

| ID | Requirement |
|---|---|
| CTX-1 | **Withdrawn 2026-12-14 (D-51).** Ben provides a keyboard-driven, in-terminal Context Editor for reviewing captured shell context before it is sent. |
| CTX-2 | **Withdrawn 2026-12-14 (D-51).** The editor shows the complete outgoing context, including command text and metadata, in a scrollable view. What the user sees is exactly what will be sent. |
| CTX-3 | **Withdrawn 2026-12-14 (D-51).** The editor supports cursor movement, text selection, text editing, search, undo, redo, cancel, approve, and send. |
| CTX-4 | **Withdrawn 2026-12-14 (D-51).** The editor supports redaction of a word or token, a line, a selection, and a selection that spans several lines (RED). |
| CTX-5 | **Withdrawn 2026-12-14 (D-51).** The editor clearly marks truncated output. |
| CTX-6 | **Withdrawn 2026-12-14 (D-51).** The editor works on a separate working copy. The original history is not changed (HIST-11). |
| CTX-7 | **Withdrawn 2026-12-14 (D-51).** The editor renders untrusted text safely. Captured escape sequences cannot change the editor, the clipboard or the surrounding terminal. Control characters and invisible formatting characters, such as bidirectional overrides, are shown visibly. |
| CTX-8 | **Withdrawn 2026-12-14 (D-51).** Cancelling in the editor before transmission closes it and sends nothing (AUTH-10). |

## RED — Redaction

**Guidance for Review (D-51).** These rules guide redaction in Review (TRB-6), as the P7 interaction design adopts them.

| ID | Requirement |
|---|---|
| RED-1 | Redaction replaces the outgoing text itself. It never only hides text on screen. |
| RED-2 | Redaction uses a replacement pattern. The default pattern is a single asterisk (`*`). |
| RED-3 | The pattern is repeated and cut off so the result has the same number of characters as the redacted text. Examples: `Password123` with `*` gives `***********`; with `XYZ` gives `XYZXYZXYZXY`. `Hello` with `XYZ` gives `XYZXY`. `AB` with `XYZ` gives `XY`. |
| RED-4 | An empty pattern is rejected. A pattern containing line breaks or control characters is rejected. |
| RED-5 | Multiline redaction keeps line breaks. Each line's redacted part is replaced separately. |
| RED-6 | A "character" is a user-perceived character (an extended grapheme cluster). Redaction never splits one. |
| RED-7 | The design recognizes that character count, byte length and display width differ, and that length-preserving redaction reveals the original length. |
| RED-8 | Keyboard shortcuts are provided for redaction, search, undo and redo. The proposed shortcuts are in [ARCHITECTURE.md](ARCHITECTURE.md#keyboard), with their known conflicts. |

## AUTH — Two-step context authorization

**Withdrawn 2026-12-14 (D-51).** The two steps, Approve and then Send to AI, are replaced by Send, Review and Cancel (TRB-4 to TRB-8).

| ID | Requirement |
|---|---|
| AUTH-1 | **Withdrawn 2026-12-14 (D-51).** Sending captured shell context requires two separate user actions: Approve, then Send to AI. |
| AUTH-2 | **Withdrawn 2026-12-14 (D-51).** Approve creates an immutable snapshot of the reviewed context. The approved context is read-only. |
| AUTH-3 | **Withdrawn 2026-12-14 (D-51).** To change approved context, the user returns it to editing, which invalidates the approval. |
| AUTH-4 | **Withdrawn 2026-12-14 (D-51).** Approval alone never starts an AI request. |
| AUTH-5 | **Withdrawn 2026-12-14 (D-51).** If the approved context is identical to the original context, Ben shows a warning before sending, and the user must confirm or cancel. Suggested text: "You have not modified or redacted the original command context. By continuing, you confirm that you have reviewed the information and that it contains nothing you wish to keep private from the configured AI provider." |
| AUTH-6 | **Withdrawn 2026-12-14 (D-51).** The check in AUTH-5 compares the actual outgoing text with the original text. Editing and then undoing every change still counts as unmodified. |
| AUTH-7 | **Withdrawn 2026-12-14 (D-51).** The design keeps four states distinct: original context, editable context, approved context, and authorization to send. |
| AUTH-8 | **Withdrawn 2026-12-14 (D-51).** The AI provider integration cannot read shell history directly, and cannot bypass this workflow. |
| AUTH-9 | **Withdrawn 2026-12-14 (D-51).** An authorization applies to one outgoing request only, and is used up by it. |
| AUTH-10 | **Withdrawn 2026-12-14 (D-51).** Cancelling before transmission prevents any captured context from being sent. Once transmission begins, cancellation takes effect immediately in Ben and stops further attempts cooperatively (UI-11). The provider may already have received some or all of the context. Keep the possible disclosure visible in the submission record (AUTH-12). |
| AUTH-11 | **Withdrawn 2026-12-14 (D-51).** The warning in AUTH-5 is always shown. It cannot be turned off (SEC-12). |
| AUTH-12 | **Withdrawn 2026-12-14 (D-51).** Ben keeps a local record of exactly what context was sent, or may have been sent, in each request, so the user can review it later in the conversation. |
| AUTH-13 | **Withdrawn 2026-12-14 (D-51).** Automatic retries of a failed request resend exactly the same authorized text, within the same send operation. Sending again after the operation has ended requires the Send to AI action again. |
| AUTH-14 | **Withdrawn 2026-12-14 (D-51).** Authorization objects cannot be created outside the authorization workflow, and cannot be copied. |

## AIR — AI responses

Revised 2026-12-13 for command generation (D-34), and 2026-12-14 for troubleshooting (AIR-8, D-51). The legacy Chat preview's reply format is removed with it (D-44).

| ID | Requirement |
|---|---|
| AIR-1 | A reply to a command-generation request is structured, never free conversational prose. It is either a success, with one to three commands ranked by their order, the best first, each with a short description; or `unable`, with no commands and a short reason why no command can be generated. |
| AIR-2 | Ben distinguishes two kinds of reply, success and unable. A command may be single or compound (CMD-4). Script replies are deferred (D-30). |
| AIR-3 | Commands come only from the structured `commands` field. Ben never takes a command from a description or a reason. |
| AIR-4 | All AI content is untrusted. It is validated before use and rendered safely (SEC-11). |
| AIR-5 | Ben validates every reply against the expected schema itself: the status, the number of commands, a non-empty command and a non-empty description of at most 256 characters for each, and a reason exactly when the status is unable. A reply that breaks the schema, or stopped early or was refused, is rejected whole and offers nothing. The error names the rule the reply broke, in Ben's own fixed words, and never quotes the reply. |
| AIR-6 | Each command is validated as a `CommandLine` (SH-7) before it may be placed on the Bash command line. A command that fails is not offered. Neither the schema nor this validation is taken to mean a command is correct or safe to run: that judgement is the user's. |
| AIR-7 | A suggested command is never executed automatically (SEC-1). |
| AIR-8 | A reply to a troubleshooting request is structured: a non-empty plain-language explanation and zero to three commands, best first, each with a description, validated as AIR-5 and AIR-6 describe. Replies to `command_assistance` requests are unchanged (AIR-1). Added 2026-12-14 (D-51). |

## CMD — Command recommendations

| ID | Requirement |
|---|---|
| CMD-1 | The user can review a single or compound command recommendation before running it. Under inline assistance the Bash command line is the preview: the command is placed there, whole, and not executed (SUG-1). Revised 2026-12-13 (D-23). |
| CMD-2 | Placing a recommendation puts the command on the shell's command line (SH-5), and nothing else. |
| CMD-3 | Ben never executes the recommendation (SEC-1). |
| CMD-4 | Compound commands may contain pipes, conditional operators and several programs. |
| CMD-5 | Operations too complex to read as one line are recommended as scripts. Ben's instructions to the AI say so. Deferred with SCR (D-32, D-30). |
| CMD-6 | A recommendation that fails validation (SH-7), such as one containing a newline, cannot be placed, and Ben says why when none can be placed (SUG-7). The status names what was wrong with the first rejected command in Ben's own words (split over several lines, a control character, an invisible formatting character, too long, empty, or not valid text), never the command, its description or any other text from the reply. When some commands pass, only those are offered and nothing is said about the others. Implemented 2026-12-14. |
| CMD-7 | No key that places or cycles a recommendation is Enter, and Enter typed while a question is processing is discarded (ASK-6), so a repeated or held key cannot execute a command placed afterwards. Revised 2026-12-13 (D-23): the first suggestion is placed without a key. Decided 2026-12-14 (D-28): the keys that run the line by readline's default bindings (Enter, Ctrl+J, and Ctrl+O in emacs mode) are discarded while a new command is typed out (SUG-12), and dropped, with the bell, from keys held behind the AI shortcut when the toggle brings a command back; after Esc in emacs mode every key is discarded until bash answers its toggle, so one toggle's answer is never taken for another's. Cycling and the toggle add no delay. A user's own binding of another key to run the line is not covered. |

## SCR — Script recommendations

**Deferred 2026-12-13 (D-32).** Script recommendations and their Script Editor are outside the current scope, pending D-30.

| ID | Requirement |
|---|---|
| SCR-1 | The AI can return a structured script recommendation. |
| SCR-2 | Ben shows the complete script in a scrollable Script Editor. |
| SCR-3 | The user can review and modify the script. |
| SCR-4 | The user explicitly approves the script. |
| SCR-5 | Only after approval, Ben writes the script into its private session directory. |
| SCR-6 | Ben places the script invocation on the command line, for example `bash '/tmp/ben-…/scripts/001.sh'`, under the same rules as commands (SH-5, SH-7, SH-8). |
| SCR-7 | The user decides whether to run the script. Ben never runs it (SEC-2). |
| SCR-8 | The Context Editor and the Script Editor share text-editing code where practical. Their authorization rules stay separate. The Context Editor protects information leaving Ben. The Script Editor lets the user inspect instructions coming from the AI. |

## TMP — Temporary script storage

**Deferred 2026-12-13 (D-32).** Script recommendations and their Script Editor are outside the current scope, pending D-30.

| ID | Requirement |
|---|---|
| TMP-1 | Each session has its own private directory, with a name that cannot be predicted. |
| TMP-2 | On Unix, directories are created with mode `0700` and scripts with mode `0600`. |
| TMP-3 | Scripts are written only after approval (SCR-5). |
| TMP-4 | An approved script is never overwritten. Each approval creates a new file. |
| TMP-5 | Script paths in the placed invocation are quoted safely. |
| TMP-6 | File creation is protected against predictable names, symbolic link attacks and unsafe replacement. A file is only ever created new, never opened if it already exists. |
| TMP-7 | The session directory is removed when the session ends normally. |
| TMP-8 | Directories abandoned by an abnormal exit are detected and removed safely on a later start. Only directories owned by the current user, whose Ben process no longer runs, are removed. |
| TMP-9 | Cleanup never breaks a script that a running process still needs. Platform behaviour for this is documented. |
| TMP-10 | Unix permissions and bash behaviour are not assumed on Windows. Platform-specific code is isolated. |

## CFG — Configuration

| ID | Requirement |
|---|---|
| CFG-1 | Settings are held in strongly typed structures. Each setting is either required or optional (D-39). The required settings are `provider`, `default-model` and `ai-shortcut` in the settings file, and the API key in the credential store unless the provider is `local`. A launch needs every required setting present and valid; there is no built-in fallback for a missing one, and Ben never chooses a provider or a model for the user. A missing required setting is reported as a clear error that names it and the command that sets it, and bash is not started. An optional setting, such as `[appearance] hint_color` (CFG-9), has a built-in default and may be left out; an invalid value is still an error (CFG-8). Each new setting is classified as required or optional when it is introduced. When Ben creates the settings file, it writes `ai-shortcut = "Ctrl+]"` into it; the provider and the model are written only when the user chooses them, in Ben Setup or with `ben set`. Ben never adds a missing setting to an existing file or migrates it; it changes the file only when the user runs `ben set`, completes Ben Setup or saves a model with Alt+M. `ben --help`, `ben get`, `ben set` and `ben fingerprint` never start bash and work whatever the state of the file: missing, incomplete or invalid. When the provider, the model or the key is missing and a terminal is available, Ben runs Ben Setup (SET-1). |
| CFG-2 | The user configuration file is `$XDG_CONFIG_HOME/ben/settings.toml`, by default `~/.config/ben/settings.toml`, in TOML. `ben get <property>` prints a saved value, or exactly `<Not Set>`, and `ben set <property> [value]` saves one, asking for it when no value is given. |
| CFG-3 | Configurable categories may include history limits, the redaction pattern, editor display, key bindings, the AI provider, presentation sizes and whether scripts are enabled. |
| CFG-4 | The configuration file is parsed as data. It is never executed. |
| CFG-5 | API credentials are never stored as plain text in the configuration file. |
| CFG-6 | The AI shortcut is configurable (CFG-10). Other keys, including the keys that cycle suggestions, are fixed for now. |
| CFG-7 | The Send step before any history is sent (TRB-5), the privacy exclusion (HIST-13) and the ban on automatic execution are not configurable (SEC-12). Settings that would weaken them do not exist. Revised 2026-12-14 (D-51): it named approval and the unmodified-context warning. |
| CFG-8 | An invalid configuration file (not valid TOML, or holding an unknown setting or an invalid value) is reported clearly, naming the file. A normal launch then stops with a nonzero status, and `ben set` leaves the file unchanged. Ben never starts with weaker security. One exception lets a setting be repaired without editing the file (D-43): `ben set <property>`, with or without a value, replaces an invalid value of that property, such as a shortcut no longer in the list, and `ben set ai-shortcut` on a terminal names the unsupported value and offers the default first. Any other problem, including an invalid value of another setting, is still reported and saves nothing. The launch's error for an invalid value names the `ben set` command that replaces it. |
| CFG-9 | The optional `[appearance]` table holds `hint_color`, the colour of Ben's prompt mark (SH-11), as `#` and six hexadecimal digits. The default is `#788A9B`. Another key in the table, or another value, makes the file invalid (CFG-8). `ben set` writes top-level settings only, and never inside a table. |
| CFG-10 | The top-level setting `ai-shortcut` names the AI shortcut, the key that sends the Bash line for command generation. It is required (CFG-1, D-39). A new settings file is written with `ai-shortcut = "Ctrl+]"` (D-42). An existing file without the setting is a configuration error that names the setting and the fix, `ben set ai-shortcut Ctrl+]`; Ben does not use a key the file does not name, and does not change the file. The accepted values are Ben's list of supported shortcuts: `Ctrl+]`, `Ctrl+Space`, `Ctrl+^` and `F2` to `F9` (D-42). One table in the code holds the list, and validation, the menu, Bash's binding and Ben's recognition all use it. Values are compared without regard to case and with optional spaces around `+`, and normalized to those spellings. Any other value, `Alt+Enter` included, is invalid (CFG-8): Ben names the supported values and never substitutes another key. `ben set ai-shortcut VALUE` checks the value against the list. `ben set ai-shortcut` without a value, on a terminal, shows a menu titled with the current shortcut, offering `Use default (Ctrl+])` and `Choose another shortcut...`; the second lists only the supported shortcuts, the current one highlighted and marked. Up and Down move, Enter chooses and saves, Esc in the list goes back to the first menu, and Esc or Ctrl+C there saves nothing. Without a terminal, the value is read from standard input and checked the same way. No supported shortcut contains Enter or a line feed, or is one of Ben's other keys (Alt+M, the arrows, Ctrl+Up and Ctrl+Down, Esc). If the user's Bash configuration already binds the configured key, Ben installs nothing for it, keeps the user's binding, and reports the conflict clearly once; readline's defaults for the key (`set-mark`, `character-search`, `self-insert`) are not the user's. Once recognized, the shortcut is never forwarded to Bash. The setting applies from the next launch. There is no general key-binding configuration (D-38). |

## SET — Ben Setup

Ben Setup is the interactive first run. It is drawn on the terminal, below the cursor, not on a screen of its own. SET-10 covers changing the model later, inside a session.

| ID | Requirement |
|---|---|
| SET-1 | First-run detection. Plain `ben` checks the provider, the model and, unless the provider is `local`, the API key. When standard input, standard output and `/dev/tty` are terminals and one of them is missing, Ben runs Ben Setup. Without a terminal, Ben lists each missing setting with the command that sets it, and exits with status 1. An unset provider is missing in both cases; it never means Anthropic (CFG-1, D-39). A missing or invalid `ai-shortcut` in an existing file is reported before setup asks anything, as a broken file is. When everything is set, Ben starts without setup and without contacting the provider. |
| SET-2 | Provider selection. Setup starts with a menu of providers. Anthropic is the only one offered. The local stand-in is never offered, but a saved `local` provider keeps working without a key. Ben never substitutes a provider or a model the user did not choose. |
| SET-3 | API key entry. With a saved key, the user chooses between it and a new one. A new key is typed at a hidden prompt on `/dev/tty`. The key is never echoed, and never appears in messages, errors or logs. |
| SET-4 | Model discovery. Ben reads the models the key may use from Anthropic's Models API. Only models that report support for structured outputs are offered, since Ben's replies need them. Model names are untrusted: control and direction-changing characters are removed, and long names are cut. When no model qualifies, Ben says so and offers another key or cancelling. |
| SET-5 | Family-ordered selection. Models are grouped by family in a fixed display order: Fable, Mythos, Opus, Sonnet, Haiku, then any other family in alphabetical order. This is Ben's preferred display order, not a claim about relative capability. Within a family, versions are compared as numbers, highest first (5.5, 5.2, 5.1, 5), then by date, latest first. Model IDs that cannot be read come last, in the API's order. Models without a known price are marked `(price unknown)`. Prices are never shown. The saved model is highlighted when it is offered. Otherwise the cheapest model by a built-in price list (output price first, then input price) is highlighted, wherever it appears, or the first model when none is priced. |
| SET-6 | Verification. Ben sends one small request to the chosen model: the classification of the fixed text `list the files in this directory`, through the provider and the strict classification parser that requests made with the AI shortcut use (CLS-4), with no fingerprint (FP-6), and shows `Testing selected model...`. Any of the three classifications passes. A failure shows the reason, and offers to try again, choose another model, enter another key or cancel. Revised 2026-12-14 (D-53): it asked `Reply with a one-line greeting.` through the Chat preview's reply parser. |
| SET-7 | Persistence. Nothing is saved before the verification succeeds. Then the provider and model are saved in the settings file, only if either changed; a settings file created by this save also holds `ai-shortcut = "Ctrl+]"`, the default (CFG-1, CFG-10), and after them the API key in the OS credential store, only if a new key was typed. A failed save is reported, setup is not reported as complete, and the shell does not start. Earlier saves are not undone. |
| SET-8 | Automatic startup. After setup completes, Ben starts the shell with the verified settings. |
| SET-9 | Navigation and cancellation. Up and Down move, Enter chooses, Esc goes back one step and, at the first step, cancels. At the key prompt, Enter alone goes back. `Ctrl+C` cancels at any step, including while Ben waits for Anthropic. SIGTERM, SIGHUP and SIGINT end setup with status 128 plus the signal's number. A cancelled setup saves nothing, and the terminal is always restored. |
| SET-10 | Changing the model in a session. `Alt+M` at the shell prompt (SH-4) shows the current provider and model, with `E` to edit and `Esc` to close; the model list is not shown at first. `E` lists the models the key may use under SET-4, ordered under SET-5, with the current model highlighted. Up and Down move. Enter saves the highlighted model as `default-model` and returns to the shell; Esc returns with nothing changed; there is no confirmation step and no test request. Opening and closing keeps the command line, the cursor and the shell's state. A question already sent finishes with the model it was sent to. If the list cannot be read or the model cannot be saved, the previous model stays in use and saved, and the reason is shown. A user's own `Alt+M` binding is kept, and then the dialog is unavailable. Both views are a bordered box titled `Ben — AI Model`, centred and sized to its text and the terminal, and centred again after a resize; the shell's screen is hidden behind it and restored exactly. After Enter saves a model, a toast on the row below the prompt reads `Now using <provider> · <model>`, fades over two seconds and is removed. It is removed at once before anything else is displayed, and it never changes the command line, the cursor or the history. It is shown only when bash reports the cursor at the end of the line, and never after Esc or a failed save. |

## UI — Presentation

Ben actions are keyboard-only (D-18). The status line shows available keys. Confirmations are in-terminal prompts answered with the keyboard.

UI-2, UI-3, UI-6, UI-7, UI-9 and UI-10 described the Chat Component and are withdrawn with it (D-44). Alternate-screen views are only for configuration (D-32).

| ID | Requirement |
|---|---|
| UI-1 | Ben's assistance is part of the terminal experience, not a separate application. Under inline assistance it lives on the Bash command line and the row beneath the prompt. |
| UI-2 | **Withdrawn 2026-12-14 (D-44).** It has a compact default presentation and an expanded presentation for long conversations. |
| UI-3 | **Withdrawn 2026-12-14 (D-44).** Responses scroll. |
| UI-4 | Command recommendations are shown on the Bash command line itself (SUG). Scripts are shown in the Script Editor (SCR-2). Revised 2026-12-13 (D-23). |
| UI-5 | An activity indicator is shown while Ben waits for the AI: under inline assistance, the thinking line (ASK-5). Waiting never freezes Bash, its output or the terminal (ASK-7). |
| UI-6 | **Withdrawn 2026-12-14 (D-44).** The keyboard moves focus between the Shell Component, the Chat Component, and the preview or editors. |
| UI-7 | **Withdrawn 2026-12-14 (D-44).** Returning focus to the shell keeps the conversation. |
| UI-8 | After a full-screen program exits, Ben restores the presentation that was active before it started. |
| UI-9 | **Withdrawn 2026-12-14 (D-44).** The components are always called the Shell Component and the Chat Component. |
| UI-10 | **Withdrawn 2026-12-14 (D-44).** Ben is not required to show the Chat Component together with a full-screen program. While one is active, it may use the whole terminal, and the Chat Component key is passed on to it. |
| UI-11 | The user can cancel a running AI request. Cancelling takes effect for the user immediately. |
| UI-12 | When Ben exits, it ends AI requests, restores the terminal and removes its private directory without waiting indefinitely. |

## PLAT — Platforms

| ID | Requirement |
|---|---|
| PLAT-1 | Ben targets Linux, macOS and Windows. |
| PLAT-2 | On a platform or shell where a feature is not yet supported, Ben reports this clearly. It never falls back to behaviour that weakens a SEC rule. |
| PLAT-3 | The minimum supported shell versions are documented, and checked at startup where practical. |

## TEST — Testing

Security-sensitive behaviour is tested below the user interface wherever practical. Each item lists the requirements it covers. TEST-1 to TEST-3, TEST-10 to TEST-15 and TEST-24 to TEST-27 are withdrawn with CHAT, CONV, CTX and AUTH; TEST-50 to TEST-58 cover the Session History milestone. TEST-6 to TEST-8 apply if Review adopts RED (TRB-6). Tests of deferred groups (TEST-18 to TEST-20) apply when those groups return.

| ID | Behaviour under test | Covers |
|---|---|---|
| TEST-1 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** General questions are sent with no shell context. | CHAT-2, CHAT-3 |
| TEST-2 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** A conversation continues across questions, with commands run between them, and after the legacy Chat Component is hidden and reopened. Clearing deletes its messages, responses, message timeline entries and any context submissions, preserves shell history and excludes cleared material from later requests. | CONV-1, CONV-2, CONV-4 |
| TEST-3 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** A command is generated after a long conversation, with the earlier turns included. | CHAT-5 |
| TEST-4 | Captured output is linked to the right execution. | HIST-2, HIST-7 |
| TEST-5 | History limits and output truncation are applied, including during capture. | HIST-4, HIST-6 |
| TEST-6 | The redaction pattern is repeated and cut off correctly. | RED-3, RED-4 |
| TEST-7 | Editing is Unicode-safe, by grapheme cluster. | RED-6 |
| TEST-8 | Multiline redaction keeps line breaks. | RED-5 |
| TEST-9 | The stored history is unchanged after Review edits or redacts the prepared context. | HIST-11, TRB-6 |
| TEST-10 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Modifying context invalidates its approval. | AUTH-3, SEC-9 |
| TEST-11 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Unmodified context requires the extra confirmation. | AUTH-5 |
| TEST-12 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Editing and then undoing every change still requires the confirmation. | AUTH-6 |
| TEST-13 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** With the recording provider and controlled transport, cancellation before transmission sends no context, including at the pre-send warning. Once transmission starts, cancellation returns the UI to idle, ignores late results, prevents subsequent retry attempts and preserves a record of possible disclosure. | AUTH-10, AUTH-12, CTX-8, UI-11 |
| TEST-14 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Context cannot be sent without authorization. | SEC-6, AUTH-8 |
| TEST-15 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Context from an earlier request is not sent again. | CONV-6, CONV-7, AUTH-9 |
| TEST-16 | Terminal control sequences are handled safely in storage, the preview and Review. Capture redacts the session token before retaining or storing output. Test each split within a token across consecutive PTY chunks, including one-byte chunks, and confirm that stored output and the context derived from it contain no token. | HIST-9, CTX-7, AIR-4 |
| TEST-17 | Placing a command never executes it, and invalid command text is rejected. | SH-5, SH-7, SEC-3 |
| TEST-18 | A script file is created only after approval. | SCR-5, TMP-3 |
| TEST-19 | Placing a script invocation never executes it. | SCR-6, SCR-7 |
| TEST-20 | The private directory is created securely and cleaned up. | TMP-1 to TMP-9 |
| TEST-21 | Unsupported platforms and shells behave as documented. | PLAT-2 |
| TEST-22 | Line-editing keys are never sent while a program is running. With shell focus, Ben's keys act only at the prompt outside bracketed paste, and pass through unchanged while executing, in the unknown state or within a paste. | SH-4, SH-8 |
| TEST-23 | Forged Ben messages in command output are rejected. The session token is absent from the environment and arguments of bash and external programs it launches, including under `set -a`. Bash subshells may retain the unexported variable. Its one-time file is deleted before `~/.bashrc` runs. A missing or invalid token file disables the integration. | SEC-10, SH-10 |
| TEST-24 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** A retried request sends a byte-identical body. Sending after a failure needs a new Send to AI action. | AUTH-13 |
| TEST-25 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Authorization objects cannot be copied or built outside the workflow (compile-time checks: `static_assert` on type traits, and build tests that must fail to compile). | AUTH-14 |
| TEST-26 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** The context in the request body equals the approved text, byte for byte. | CTX-2, SEC-8 |
| TEST-27 | **Withdrawn 2026-12-14 (D-44, D-51); see TEST-50 to TEST-58.** Later requests do not contain context authorized for earlier requests. Earlier AI responses do appear. | CONV-7, CONV-8 |
| TEST-28 | AI requests do not block input or display, can be cancelled, and do not delay exit. | UI-5, UI-11, UI-12 |
| TEST-29 | First-run detection: setup runs only with a terminal and a missing setting, including an unset provider; complete settings and a saved `local` provider start without setup or any request; without a terminal, missing settings are listed with their commands, an unset provider among them, never taken as Anthropic; an existing file without `ai-shortcut` reported before setup asks anything; a file created by setup holding `ai-shortcut = "Ctrl+Space"`. | SET-1, SET-2, CFG-1 |
| TEST-30 | Nothing is saved before verification. Only changed settings and a newly typed key are saved, settings first. A failed save, a cancelled setup or a signal never starts the shell. | SET-7, SET-8, SET-9 |
| TEST-31 | Models are filtered by structured-output support, ordered by family and numeric version with unknown families and unreadable IDs last, the cheapest highlighted, and their names sanitized. | SET-4, SET-5 |
| TEST-32 | The menu and the hidden prompt on a pseudo-terminal: keys, split escape sequences, scrolling, `Ctrl+C` and signals, the terminal restored, and the key never shown. The whole first run, from `ben` without settings to the shell starting. | SET-3, SET-8, SET-9 |
| TEST-33 | The model list and the verification request through a fake transport: tests never contact Anthropic, and errors never contain the key. | SET-4, SET-6 |
| TEST-34 | The prompt mark: `β` or `-B` by locale, right before the prompt and after its leading newlines; replaced, never repeated, when the user's hook rebuilds the prompt or the locale changes; readline counting it as the columns it takes; a style that is not SGR parameters ignored and never expanded; its variable not inherited by programs. The colour chosen for each kind of terminal. The `[appearance]` table read and checked, and `ben set` never writing inside it. | SH-11, CFG-9, CFG-8 |
| TEST-35 | The model dialog: `Alt+M` starts a hold only as one read at the prompt, outside a paste, and only when bound; a user's own binding is kept in every keymap. On a pseudo-terminal with the real integration script: Esc, and E then Esc, change nothing and keep the line and cursor; Enter saves the highlighted model, returns to the shell with the line kept, and later questions use it; a failed save shows the reason and keeps the previous model; `Alt+M` while a program runs reaches the program. A question pending during a switch is answered by its original provider. The session's list and save go through a fake transport and a temporary settings file. The box is centred, re-centred after a resize, fits every terminal size without writing in the last column, and is ASCII outside UTF-8 locales. The toast: its shades, deadlines, replacement and removal; drawn below the prompt and leaving the screen and cursor as they were, on the last row too; removed before bash's output and the echo of keys typed right after Enter, which reach bash unchanged; not shown after Esc, a failed save, or with the cursor inside the line; removed on a resize; safe text cut to the width. | SET-10, SH-4, SEC-11 |
| TEST-36 | Requesting: the AI shortcut at the prompt sends exactly the instructions, the fingerprint and the line, and nothing else, through a recording provider, and a second request carries nothing of the first; the shortcut, recognized, never reaches Bash or runs the line, in emacs, vi-insert and vi-command, for Ctrl+Space and for Alt+Enter; an empty or unsendable line sends nothing and is kept; while a program runs, or inside a paste, the key passes through unchanged; a user's own binding is kept. | ASK-1 to ASK-4, SH-4, SEC-6 |
| TEST-37 | Thinking: the request stays on the line and the thinking line is drawn below it and removed before output; keys typed while waiting, Enter included, never reach Bash, now or after the reply; Bash's output is still displayed, with the thinking line drawn again below it, and after a resize; Esc, or the AI shortcut, cancels in every keymap and keeps the request, and the shortcut twice in one read sends nothing; a late reply is ignored; Esc and a reply arriving together give one consistent outcome; repeated cancelling and a new request at once. | ASK-5 to ASK-8, SUG-8 |
| TEST-38 | Suggestions: the first placeable command replaces the question and nothing runs; the indicator counts only placeable commands, shown once the command is, drawn again after output and at a new width, and without the hint for one; Ctrl+Up and Ctrl+Down wrap both ways, each a conditional placement over the selected command, shown at once, with no request and no thinking line, keys typed meanwhile discarded, and reach Bash unchanged outside suggestion mode, over the question, after an edit, inside a paste and after a new prompt; a refused cycle ends suggestion mode with a status; each movement key keeps suggestion mode and removes the indicator, and every other key ends it; Ctrl+Left and Ctrl+Right are never intercepted; the toggle brings back the selected suggestion, and suggestion mode with it; Esc in emacs puts the question back through bash's toggle and asks nothing, and in vi is forwarded and keeps suggestion mode; a new request replaces the suggestions; Enter removes the indicator before Bash's output and Bash runs the line; no placeable command leaves the line unchanged with a status. With real bash, in emacs, vi-insert and vi-command: cycling both ways after cursor movement, the toggle after cycling, an edited suggestion never replaced, Esc in emacs, and Enter running only the command shown. | SUG-1 to SUG-7, SUG-10, SUG-11 |
| TEST-39 | Acknowledged placement, against real bash: a replacement is refused for a different line, a wrong token, an expired or served request number, or queued input, each leaving the line as it was; an unacknowledged placement is reported and not retried; nothing is placed while a program runs. | SUG-9, SH-8, SEC-3 |
| TEST-40 | Key verification: the bytes each available terminal sends for each AI shortcut candidate (Ctrl+Space and Alt+Enter; Ctrl+], Ctrl+^ and F1 to F12 since D-42), Alt+Up and Alt+Down, Ctrl+Up and Ctrl+Down (D-40), and readline's handling of them in every keymap, alone, after text in the same read, split across reads and inside a paste, recorded before the keys are relied on; in no case does a supported shortcut submit the line to Bash, and the cases where Alt+Enter can, which removed it from the list, are recorded. | ASK-10, ASK-2, CFG-10 |
| TEST-44 | The toggle (real bash in a PTY, emacs, vi-insert and vi-command): after a placement the AI shortcut shows the question, then the command, then the question, at once, with no request; cursor movement keeps the toggle; an edited command is never replaced and the shortcut sends it as a new request; an edited question is a new request whose reply replaces the suggestions and toggles with the edited question; the same text typed at a later prompt is a new request; the toggle needs no answer from Ben, and keys typed meanwhile follow it in order, a paste still a paste; Up and Down after a placement are Bash's history, unchanged; the question is never in the history list; nothing is executed. | SUG-10, SUG-11, SUG-5 |
| TEST-41 | The fingerprint: exactly the five fields from `uname` and `os-release`, with `NAME` and `VERSION_ID` only; quoting removed; long or unsafe values cut or sent as `unknown`; a missing file giving `unknown`; no host name, user name or other field in the request; collected once per session; no subprocess started; the Bash version taken only from the integration script's authenticated message, a forged or second message ignored, and `unknown` before it arrives. | FP-1 to FP-6 |
| TEST-42 | The reply: success with one to three commands, and unable with a reason, accepted; every schema violation (an unknown status, no commands or more than three on success, commands on unable, a missing reason or description, a description over 256 characters, an empty command, extra fields where the schema forbids them) rejected whole; a refused or cut-off reply never parsed; a command failing `CommandLine` not offered and not counted. | AIR-1 to AIR-7, SUG-7 |
| TEST-43 | The AI shortcut setting: every shortcut in the list accepted in any case and with spaces around `+`, and normalized; unknown names, other combinations, `Alt+Enter`, F1, F10 to F12, a missing key, an empty value and a value that is not a string refused, naming the supported values, with the file left unchanged by `ben set`, given the value as an argument or on standard input; a launch with an invalid value stopping with the file's name; a launch with the setting missing stopping with the file's name, the setting and `ben set ai-shortcut Ctrl+]`, with the file untouched; a newly created settings file, by `ben set` or setup, holding `ai-shortcut = "Ctrl+]"`; `ben --help`, `ben get`, `ben set` and `ben fingerprint` working with the setting missing or invalid. In a PTY probe: with the user's binding of the configured key, nothing installed, the user's binding working and the conflict reported once; with each supported shortcut, in every keymap, the line never executed. | CFG-10, CFG-8, ASK-2 |
| TEST-45 | Nested sessions: bash and a program it runs see the marker as `1`, set over any inherited value, with Ben's own environment unchanged; plain `ben` with exactly `1` is refused with the message and status 1, reading no settings and creating nothing; `--help`, `get`, `set` and `fingerprint` work with the marker; unset, empty, `0` and other values are not refused; two sessions run at the same time. | SH-12 |
| TEST-46 | The shortcut list and menu (D-42): one list for validation, the menu, Bash's binding and recognition, in its order with Ctrl+] first and the default; each entry's readline notation equal to its bytes; no entry containing Enter, a line feed or another control key that ends, interrupts or suspends the line, overlapping Ben's other keys or another entry, or ending with Escape; each entry recognized whole in one read and bound in every keymap, and only the configured one acting; an F key split across reads reaching Bash's own binding and running nothing; `ben set ai-shortcut` without a value: the default saved from the first menu, another chosen from the list with the current one highlighted and marked, Esc in the list going back, Esc, Ctrl+C, a signal or a menu error saving nothing, and a broken file reported before any menu; Ctrl+] in a session Bash's own key unless it is the shortcut, opening no Chat. | CFG-10, ASK-2, SH-4 |
| TEST-47 | The typing effect: readline's redraw written at once up to the command, the command a little at a time over about half a second, then the rest, exactly readline's bytes in order; a short command at the pace of a character; characters never split; output meanwhile following the command; a key showing the rest at once and acting on the whole command, Enter discarded with the bell; no effect for a toggle, a command of more than 160 characters or one not drawn in one piece; with real bash in every keymap, part of the command shown before the rest and nothing run. | SUG-12 |
| TEST-49 | Rejected recommendations and the continuation prompt: each kind of `CommandLine` error given its short reason, never quoting the command; the first rejection kept; with a recording provider, no placeable command leaving the line untouched with the bell and the reason, `it` for one command and `the first` for several, the generic status for a reply with no commands, and never the command or its description on the screen. With real bash: a reply of rejected commands saying why, the question kept and Enter running only it; in emacs and vi, the AI shortcut at a continuation prompt sending no request and changing nothing, the loop then running as typed, and the shortcut asking again at the next prompt. Enter held behind the AI shortcut (D-28): with a recording provider, CR and LF dropped with the bell when bash toggles to the command, other held keys and a paste's line break kept, an Enter typed afterwards forwarded, and held keys over the question unchanged; with real bash in emacs, vi-insert and vi-command, the shortcut and Enter in one read over the question restoring the command without running it, and a later Enter running it. Execution keys (D-28): Enter and Ctrl+J in every mode, Ctrl+O in emacs only, removed outside a paste and kept inside one; with a recording provider, Ctrl+O discarded while a command is typed in emacs and forwarded in vi, Ctrl+O held behind a toggle to the command dropped, keys after Esc in emacs discarded until bash says `toggled` or `declined` or the timeout passes, then the shortcut and Enter working again; with real bash in emacs, Esc then the shortcut and Enter never running the command, and Ctrl+O never running a restored or typed command, a later Enter running it. | CMD-6, CMD-7, SUG-7, D-27, D-28 |
| TEST-48 | Repairing a setting: `ben set` with a value, or reading one, replaces an obsolete `ai-shortcut` such as `Alt+Enter`, and an invalid `provider` or `default-model`, or a value of the wrong type, keeping the rest of the file; `ben set ai-shortcut` on a terminal naming the unsupported value safely and offering the default first; a launch and `ben get` still refusing the file, naming the `ben set` command; another setting's invalid value, an unknown key, a table or array, broken TOML or an API key still reported, with nothing saved. | CFG-8, CFG-10 |
| TEST-50 | AI History: every submission stored with its status, provider, model, classification, Ben's error message, response and suggestions in order; failed and cancelled requests kept; the 1,000-request limit evicting the oldest with their responses and suggestions; no column linking a request to an execution or the reverse. | AIH-1 to AIH-4, HIST-12 |
| TEST-51 | Recall, against real bash in a PTY: the AI shortcut on an empty line shows the newest request with no provider call (recording provider); Ctrl+Up and Ctrl+Down in order with exact duplicates shown once, at the most recent; Ctrl+Down past the newest returning to the empty line; a failed database making recall unavailable for the rest of the session while requests still work; the shortcut submitting through classification; an edit ending recall with the text kept; Enter doing nothing; Bash's Up and Down, cycling and placement unchanged in emacs, vi-insert and vi-command, under `tmux` and after a resize. | AIH-5 to AIH-12, HIST-21 |
| TEST-52 | Execution capture, against real bash in a PTY: Enter, Ctrl+J and Ctrl+O; emacs, vi-insert and vi-command; multiline commands, pastes and typeahead; reverse search; `!!`; builtins that change directory; the exit code and `PIPESTATUS` with user hooks that change `$?`; repeats under `ignoredups` and `erasedups`; the `$?`, `PIPESTATUS` and `$_` that user hooks and the next command see; an exported string `PROMPT_COMMAND` with the status unknown. | HIST-2, HIST-7, HIST-14, HIST-15, HIST-19, HIST-22 |
| TEST-53 | The privacy exclusion: a leading space under `ignorespace`, `HISTIGNORE`, history turned off, a private line equal to the last entry, and a repeat after history settings changed each leave no trace: no command, output, exit code or placeholder. A user's own binding of an execution key is kept, and capture then fails closed. | HIST-13 to HIST-15, SEC-13 |
| TEST-54 | The line report's safeguards: `read -e` and other readline programs, with output redirected to a file or a pipe, never receive the token or a report, including at a session's first prompt. | HIST-16, SEC-14 |
| TEST-55 | Output: the per-execution and total limits, the quarter and three-quarter split, cuts at UTF-8 and line boundaries, eviction order, each of the five output states, alternate-screen output not stored, one write per execution, and `secure_delete` on. | HIST-4, HIST-6, HIST-17, HIST-18, HIST-20 |
| TEST-56 | Classification, with a recording provider: the request holds exactly the instructions and the line, and the least-thinking setting for each known model with the configured model unchanged; each value mapped to its kind; every invalid reply, error, refusal and cut-off reply a failure that leaves the line unchanged and attaches no history; the AI shortcut asking again; no automatic retry. | CLS-1 to CLS-8, SEC-6 |
| TEST-57 | The Send step, with a recording provider: nothing from the history sent before Send; Cancel sending nothing; the request body holding exactly the shown text, or the reviewed text; one Send for one request; a later request asking again; the selection deterministic and within 64 KiB; too little history reported. | TRB-1 to TRB-8, TRB-11, SEC-6 to SEC-9 |
| TEST-58 | The troubleshooting reply: an explanation required; zero to three commands validated as `CommandLine`s and none executed; `command_assistance` replies unchanged. | TRB-9, AIR-8 |
