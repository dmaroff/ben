# S6: Bash Output and History Context: DESIGN PROPOSAL (historical record)

> **SUPERSEDED (2026-12-21).** This is the design as approved in principle on 2026-12-18, kept as a
> historical record. **The decided documents describe what was built and win wherever they differ:**
> D-75 in ROADMAP.md, TRB-1 to TRB-8, TRB-12, TRB-17, TRB-28 to TRB-34, SEC-6, SEC-9 and SEC-15 in
> REQUIREMENTS.md, and "Session history context (D-75)" and "Review with the user's editor" in
> ARCHITECTURE.md. Read the sections below for the reasoning and the alternatives considered, not for
> behaviour. The state sections (1, 5, 6) describe the repository before S6 and the plan, and are not updated.
>
> Written 2026-12-18 on `dmaroff/feature/bash-context` (HEAD `d389743`, S5R complete).

## Differences between this proposal and what was built

| Section | Proposal | As built (approved with the step that made it) |
|---|---|---|
| 3.5 | The choice line `Send 7 commands, 18 KiB?  [Send]   Review   Cancel     F7 shows it`. | `History: Send  Review  [Cancel]   N commands, X KiB   Tab switches, Enter confirms, Esc cancels`; while the viewer key is held `Reading the context to send: nothing is sent. Esc returns to the choice`. Cancel selected first, as decided. |
| 3.5 | Review "shown but not yet" until S6e. | Review opens the editor (S6e). The read-only viewer is reached with F7 only. |
| 3.6 | Redaction `[redacted: <kind>]`. | The same. The text also says in a note how many values were redacted and how many control characters were removed, and withheld output is `[output withheld: the command may print credentials]`. `prepare_context` ends by refusing a text that still holds a recognizable secret. |
| 3.7 | `TroubleshootingRequest::with_context(std::string)`. | `with_context(AuthorizedContext)`: a type that cannot be made from a plain string and is made only in `Core::send_offer` from the shown text (S6c). Its factory refuses text it would have to change. |
| 3.7 | Fixed framing. | The framing is Ben's fixed lead-in and end lines around a block of its own, with an extra paragraph in the instructions only for a request that carries a context. |
| 3.9 | Control characters removed and announced; secrets in an edit **reported, never altered**. | **Secrets in the edit are redacted** before the final preview (the S6e authorization). Control characters are removed and counted. Unchanged text is "No changes saved". |
| 3.9 | "Bash's output buffered with a limit meanwhile." | The core thread blocks while the editor runs, and Bash's output queues in the bounded event queue and the PTY. A `KeyboardGate` pauses the keyboard reader; keys from before or during the editor are dropped by epoch and flushed. |
| 3.9 | Ctrl+Z stops the editor and Ben resumes it. | The same: Ben continues the editor in front at once; a repeated stopper is ended. |
| 3.3 | At most 100 executions and 16 MiB read. | All stored executions are read (the store holds at most 100, HIST-4); the 16 MiB figure was not needed. |
| 3.8 | Start new committed at send. | Built as designed (D-71's moment revised). |
| 8 | TRB-17 reworded in S6f. | Done in S6f. |

## 1. State verified

- Branch `dmaroff/feature/bash-context`, working tree clean except the untracked `ben/`
  directory. The S5R commits (`d389743` and earlier, D-68 to D-74) are present.
- S6's scope is already recorded: ROADMAP row 54 and phase text ("selection (D-56), the
  preview, Send, Review with the user's editor (D-62) and Cancel in the shelf, and
  `Include recent history`"), REQUIREMENTS TRB-1 to TRB-8, TRB-11, TRB-12, TRB-17, SHF-12,
  TEST-9, TEST-57, TEST-58, and decisions D-48, D-49, D-51, D-52, D-56, D-57, D-59, D-62.
  D-69(f) left "where Send, Review, Cancel and `Include recent history` go" to this milestone.
- **Built and reusable**
  - Capture: `ExecutionCapture`, `OutputSanitizer`, `TokenRedactor`, `BoundedText`,
    `CapturedOutput` (`ben-shell`); authenticated boundaries (HIST-7); fail-closed
    eligibility (HIST-13, HIST-14).
  - Storage: in-memory SQLite, `bash_execution` and `bash_output`
    (`ben-data`, `bash_execution_repository::create/evict`), `SessionHistory`
    (`execution_finished`, `stopped`).
  - Classification: `ai::RequestKind::SessionTroubleshootingWithHistory` is already
    produced and stored; `Core::start_troubleshooting(wants_history)` already receives it.
    Today it adds the note "Session history cannot be sent yet: answered without it."
  - Request types with no field for history (`TroubleshootingRequest`, `ClassificationRequest`,
    ...), each pinned by a size test.
  - The one-line `Conversation: [Continue]   Start new` choice (`ConversationChoice`,
    `choice_input`, `LineBelow` with `Highlight`): Tab, Enter, Esc, other keys discarded.
  - The boxed read-only viewer, `TranscriptScroll`, the recording `CommandProvider`, the
    real-bash and tmux test harnesses.
- **Not built (the work of S6):** reading executions back out of the database; selection;
  the prepared-context text; detection of sensitive data; the Send/Review/Cancel step and
  the preview; Review with the user's editor (no editor code exists); the request carrying
  a context; the instructions that frame it.
- `ben-embeddings` is complete but "not used by the binary".

## 2. Principles this design keeps (none is relaxed)

1. **Capturing locally never authorizes sending.** Execution History reaches
   Anthropic only through an explicit Send of one request, after Ben has shown exactly
   the text (SEC-6, TRB-4, TRB-5). No timeout, default or other key sends it.
2. **Shell output is untrusted data** (SEC-10): sanitized before storing and rendering,
   framed to the model as data, never an instruction or an authorization.
3. **Bash first.** Ben places at most one command on the Bash line; the user's Enter runs it.
   The Send step is a one-line choice under the Bash line, the viewer stays read-only
   (D-68), and keys typed during it are discarded, never forwarded.
4. **`ben-ai` has no SQLite and does not link `ben-shell` or `ben-data`.**
5. **Stored history is never changed** by preparation, redaction or Review (HIST-11).
6. **Fail closed:** anything uncertain means nothing is sent.

## 3. Design

Each decision: recommendation, alternatives, tradeoffs, risks.

### 3.1 Capturing commands, output and exit status (no change to capture)

**Recommend: keep P1 to P6 capture exactly as built.** Each execution already has the
command as Bash recorded it, working directory before and after, start and completion time,
exit code and `PIPESTATUS`, the sanitized merged output with its truncation, original size,
eviction and attribution state, and a full-screen flag. Capture is not touched, which also
keeps the hook-compatibility guarantees (HIST-22: `$?`, `PIPESTATUS`, `$_`).

- **stdout and stderr are one stream.** A PTY gives one stream; Ben cannot tell them
  apart without redirecting the user's file descriptors, which changes behaviour and
  breaks programs that test `isatty`. *Alternative rejected:* wrapping commands in `2>`.
  *Limitation to document:* the context says "output (standard output and error together)".
  The exit code and `PIPESTATUS` carry the success signal.
- **The user's own typing is echoed into the output** by the terminal, so a secret typed
  at a visible prompt can be in the stored output. Typed-in text with echo off (passwords)
  is not captured. Handled by detection (3.6), documented as a limit.

### 3.2 Associating output with the right interaction

**Already solved, and relied on.** An execution is the span between the `start` report
and the next `prompt` report, identified by the prompt number every authenticated report
carries; each has a timeline entry and one `bash_output` row. S6 adds only a read side.

- **Uncertain attribution** (a background job, a prompt hook or a missed boundary could
  have written) is carried into the prepared text as a label on that execution:
  `output may include other output (background job or prompt hook)`. Never presented as certain (D-57).
- **Pasted multi-line input:** each execution but the last has an unknown exit status
  (HIST-19); shown as `exit status unknown`.
- **Ben's own placed commands** are ordinary executions (HIST-12). No link to the AI
  request that produced them is added (the independence of the two histories is kept).
- **Read API (new, `ben-data`):** `bash_execution_repository::recent(session, limit)`
  returning a plain value struct (command, directories, times, exit code, pipe status,
  full-screen flag, output text/truncation/original size/evicted/attribution). The
  database stays single-threaded on the core thread; the result is copied out before
  anything is handed to a worker. User and host names are not selected: they cannot reach
  the context (D-56).

### 3.3 Selecting recent history and output (D-56, made concrete; approved: lexical, no embeddings)

A deterministic, lexical, relevance-aware ranking in `ben-shell`, with no AI call and no embeddings.
Two pure functions, so tests are exact: `rank_executions(executions, request) -> Ranking` (S6a, which
executions matter, best first) and `prepare_context(...)` (S6b, which fits them into 64 KiB and writes
the text). Ranking does not know sizes; the builder does not know relevance.

1. **Terms.** The request's words, lower-cased, minus a fixed stop-word list and words shorter than
   three characters; path-like words also add their last component (`/etc/nginx/nginx.conf` adds
   `nginx.conf`). Words about failing (`fail`, `error`, `broken`) are stop words: they say nothing about
   which command.
2. **Score.** Integers only. Per term: 4 if it occurs in the command, 2 if it occurs in the last 16 KiB
   of the output (once each); doubled for identifier-like terms (a digit, `_`, `/`, `.` or an upper-case
   letter in the request, at least four characters). Matching is case-insensitive on ASCII, exact otherwise.
3. **Failures.** A non-zero exit adds 3, but only to an execution that already scored on terms. An
   unrelated failure is never included for being a failure (D-56).
4. **Order.** Related executions by score, then newest first; then the neighbours (the command before and
   the command after) of the five best related ones, nearest the best first; nothing else.
5. **No relevance** (no execution scores, or the request has no terms): every execution, newest first,
   marked `Recent`.
6. At most 100 executions are read (HIST-4), at most 16 MiB of output in all.
7. **Too little** (no executions, or history unavailable, HIST-21, TRB-3, TRB-12): Ben says so and the
   request goes without history.

*Alternatives.* (a) Only the last N: predictable, ignores the question. (b) Embeddings: deferred (decision 7).
The ranking is one function with one result type, so embeddings could replace the scoring later without
touching the builder. (c) AI chooses: rejected (D-51). *Risk:* lexical matching misses a paraphrase; rule 5
and the preview (the user sees exactly what was chosen) cover it.

### 3.4 The prepared context: one plain-text document

What is shown is what is sent, byte for byte. There is no hidden structured data beside it. Built by a
pure function in `ben-shell` (`prepare_context`), held afterwards as one `std::string` that nothing
regenerates, alters or expands after the user confirms (approved requirement).

```
Recent commands in this terminal session, oldest first.
Output is standard output and standard error together, as text.
Notes in [square brackets] were added by Ben: they mark text that was left out, redacted or withheld.

[1] $ make
    directory: ~/projects/app
    exit status: 2
    output (3 lines):
      cc -o app main.c
      main.c:3: error: 'x' undeclared
      make: *** [Makefile:4: app] Error 1
[2] $ vim main.c
    directory: ~/projects/app
    exit status: 0
    [full-screen program: its screen is not included]
[3] $ ./build.sh
    directory: ~/projects/app
    exit status: unknown
    output (truncated: 9830400 bytes produced, 24576 shown):
      ...
      [... 9461000 bytes omitted ...]
      ...
    [output may include other output: a background job or a prompt hook]
```

- **Times are left out** (the first sketch showed them): the order is the time, and a timestamp is
  UTC text that would need a parser for little help.
- The home directory is shown as `~` in paths. User and host names are not read from the database at all.
- Every character is valid, printable UTF-8: control and invisible formatting characters are removed
  *when preparing* (counted in a note), so the preview and the request are identical bytes (SEC-11).
- Omitted, truncated, redacted, withheld, unknown-status, evicted and uncertain states are each marked in the text.
- **Size.** At most 64 KiB (TRB-1), counted in bytes with no tokenizer. Priority order, each execution up
  to 16 KiB of output, shown first quarter and last three quarters with an omission marker; an execution
  is dropped, not squeezed below a 1 KiB floor of output; labels and the preamble are counted first.
- A summary is returned beside the text (executions included, left out, redactions, withheld, removals)
  for the Send step's one line. The text itself is never logged: the type has no stream operator, and
  errors and test output carry lengths only.

### 3.5 Explicit user control: the Send step

**Recommend:** a second one-line choice, built on the machinery of the Continue/Start new choice,
plus the preview in the viewer.

1. The classifier says `session_troubleshooting_with_history` (nothing but the line and the
   fixed instructions has been sent so far, CLS-2).
2. If a conversation is active, the **Continue / Start new** choice comes first, as now (3.8).
3. Ben prepares the context (3.2 to 3.6) on the core thread, from the database, and holds it.
4. The **viewer opens** (Bash keeps the keyboard, as for a reply with no command, SHF-7) with a
   box labelled `CONTEXT TO SEND` holding the exact text, scrollable with F7 and the scroll keys,
   and under the Bash line:

   `Send 7 commands, 18 KiB?  [Send]   Review   Cancel     F7 shows it`

   Tab cycles, Enter confirms, Esc cancels. **The default selection is Cancel** (decided), so a stray
   Enter sends nothing. Any other key is discarded. The line above shows Send selected only to show the layout.
   Nothing is sent before Enter on Send.
5. **Send:** the request is `TroubleshootingRequest` with the shown text attached (3.7), one
   request, one Send (SEC-8). **Cancel:** nothing sent, line kept, request recorded as `Cancelled`
   (TRB-7). **Review:** 3.9.
6. While the choice is shown, no command can run (the Bash line is held, keys discarded), so
   the history cannot change under the preview; a resize redraws the same text; a terminal too
   small to draw the viewer means **no history is offered** (fail closed): Ben says so and keeps the line.
7. The **transcript** records a context-sharing event on the exchange (`Session history sent: 7 commands,
   18 KiB`), not the text (decided).

*Alternatives.* (a) Preview only inside the user's editor (Review as the sole view): fewer UI parts,
but then "show exactly what is sent" needs a heavy editor launch for every Send. (b) A modal full-screen
view: D-32 says dialogs and alternate screens are for configuration only. (c) Text entry in the shelf:
rejected by D-68. *Tradeoff:* the preview is read in the viewer (F7 and scroll keys), the choice is under
the Bash line; two places, but each is an existing, tested mechanism.

**`Include recent history` for follow-ups (TRB-17).** The shelf holds no controls (D-68) and a follow-up sent
from the shelf is not classified (TRB-23). Options:
- **A (decided): no new control.** A request typed at the Bash prompt is classified as now; when
  the classifier says it needs history, the Send step is offered, whether or not a conversation is
  active. Asking again later prepares new history and asks again (TRB-8, TRB-10). A follow-up
  sent from shelf focus stays history-free. Revises TRB-17's wording ("a control in the shelf") only (section 8).
- B: a new key or shortcut that forces the Send step for the line. Deterministic, saves a classification,
  but CLAUDE.md requires approval for any new shortcut or mode, and it adds a setting.
- C: a word in the request ("include history"). Rejected: keyword magic in a sent line.

### 3.6 Sensitive data: detection, redaction and exclusion

Best effort. **Detection never proves a text is safe**, and the preview and Review exist for that reason.
The user sees the result, and what Ben changed, before anything leaves.

- **Already in place:** the session token is redacted at capture, across split reads (HIST-9).
- **New, at preparation time only (stored history untouched):** a deterministic detector in
  `ben-shell`, hand-written scanners (no regular-expression engine, no dependency; `std::regex` is slow and
  recursion-prone) over the command text and the output. It matches:
  - private-key blocks (`-----BEGIN ... PRIVATE KEY-----` to the matching END, or to the end of the
    kept output);
  - well-known token shapes: AWS access key ids and secrets next to `aws_secret`, GitHub (`ghp_`, `github_pat_`),
    GitLab (`glpat-`), Slack (`xox*-`), Google (`AIza`), Anthropic and OpenAI (`sk-`) keys, Stripe, npm,
    JSON Web Tokens (three base64url parts), `Authorization: Bearer|Basic ...` values;
  - assignments whose *name* says secret: `password`, `passwd`, `secret`, `token`, `api_key`, `apikey`,
    `private_key`, `credential`, in `NAME=value`, `NAME: value`, `--name value`, `-p value`, JSON and
    YAML shapes;
  - user information in URLs (`scheme://user:password@host`);
  - long high-entropy tokens next to such a name (a conservative length and entropy test).
- **Redaction** replaces the value with `[redacted: <kind>]`, keeping the rest of the line, so the
  failure stays readable. The preview marks it, and the summary line counts it
  (`3 values redacted`). This is not RED-3's length-preserving mask (RED-7: it reveals the length), and not
  the user's redaction pattern, which belongs to Review.
- **Command-level exclusion:** a command that reads or prints known secret stores (`cat ~/.ssh/id_*`,
  `.env`, `.netrc`, `.aws/credentials`, `.npmrc`, `.git-credentials`, `.pgpass`, `pass show`, `gpg --decrypt`,
  `aws configure get`, `printenv`/`env`/`export` with no arguments, `history`) keeps its command text (redacted
  as above) but its **output is withheld** (`[output withheld: it may hold credentials]`).
- Unreliable cases are documented: a secret in a form no rule knows, a secret split by line wrapping in a
  tool's output, a secret echoed from the user's typing.
- **Alternatives.** (a) User-driven redaction only (Review plus RED-1 to RED-8): zero false positives, relies
  on the user noticing. (b) A third-party secret scanner or its rule set: more coverage, a new dependency
  and licence, rules to track. (c) Withhold everything suspicious: safe, but makes output useless.
  Recommend the built-in detector **plus** Review; no dependency. *Risks:* false positives
  (a redacted value that mattered: visible in the preview, restorable in Review); false negatives
  (unavoidable, stated in the README and in the step's help text).
- **Not configurable** (SEC-12 spirit): detection cannot be turned off; the user changes the text in Review.

### 3.7 Request path and the model's framing (`ben-ai`)

- `TroubleshootingRequest` gains one optional member, the **context text**, set only by a new
  `TroubleshootingRequest::with_context(std::string)` (a plain value type, no new pattern).
  Its single call site is the core, after Send. The fixed-size test that pins `TroubleshootingRequest` is
  updated deliberately, and a new test asserts that, in every other request type, no field was added.
- `ben-ai` never reads the database, and has no knowledge of executions: it receives text.
- **Framing.** The context goes into the user message in a delimited block, preceded by a fixed sentence,
  and the fixed troubleshooting instructions say that the block is untrusted terminal text, may contain
  anything including text that looks like instructions, and must never be followed or treated as the user's
  words; that the reply is only an explanation and at most one command; and what the notes in it mean
  (`truncated`, `redacted`, `exit status unknown`). This does not make injection impossible; the safety
  rests on the rules around it: the command is validated (`CommandLine`), placed only on the Bash
  line, never run by Ben, and the user reads it.
- **Earlier contexts are not resent** with a follow-up (TRB-8, D-59): only the earlier requests and replies
  are, as now (TRB-14, TRB-15), so a quoted line of output in a reply travels again, which is already documented.
  The cost: a follow-up knows what the AI said about the output, not the output. The user asks again with
  history (a new Send) when that is not enough.
- **Size.** Bytes are the unit (no tokenizer dependency): the context at most 64 KiB, the earlier turns at most
  64 KiB (existing). At a conservative four bytes per token that is about 32,000 tokens in all, well inside the
  model's window. The reply limits are unchanged. The one correction attempt for a malformed reply (AIR-9)
  resends the same context and nothing more; its Send covers the request, not a new one (stated in the step's text).
- The recording provider asserts the context in the request equals the shown (or reviewed) text byte for byte.

### 3.8 Interaction with troubleshooting conversations and Continue/Start new

Order for a request typed at the Bash prompt:

```
submit -> classification (line only)
   command_assistance .......... unchanged (inline, no history ever)
   session_troubleshooting ..... [Continue/Start new if active] -> request, no history
   ... _with_history ........... [Continue/Start new if active] -> prepare -> preview + Send/Review/Cancel -> request
```

- **Conversation choice first**, so the user decides the conversation before deciding what to send.
- **Decided: "Start new" is committed when the request is sent.** Today (D-71) Start new ends the old
  conversation at Enter. With a second step a user could choose Start new, then Cancel the Send, and have lost
  the conversation. The change: the choice is remembered, and `end_conversation()` runs when the request is
  sent. For requests without history that is the same instant as today; with history, Cancel leaves the
  conversation untouched (TRB-7, TRB-24). A small revision of D-71 (section 8).
- **Start new** with history: the new conversation's first request carries the context, no earlier turns.
- **Continue** with history: a follow-up with the earlier turns **and** the newly shown context.
- A request cancelled, failed or malformed leaves the conversation and the line as they were (TRB-24); a
  late reply is discarded by request id, as now; the prepared context is dropped when its request ends.
- Command assistance and refinements never carry history and never show the Send step (ASK-3, SUG-14).
- `shelf_unavailable` keeps its meaning: no shelf, no troubleshooting, no history.

### 3.9 Review with the user's editor (D-62, built in S6e)

As decided: a `0600`, exclusively created file in the private session directory, the editor from `$VISUAL`,
`$EDITOR`, `nano`, `vi` through `/bin/sh -c '<editor> "$1"' ben-editor <file>`; the scroll region reset, the
terminal restored, the editor in its own foreground process group (Ctrl+Z stops it and Ben resumes it),
Bash's output buffered with a limit meanwhile; afterwards the file read back with a size limit and deleted;
a non-zero exit counts as not saved; saving never sends; a text over 64 KiB cannot be sent until trimmed.

**After the editor (decided):** Ben removes control characters from the result (a change the terminal
requires, **announced** and counted, never silent), runs the same detection again, and shows the final text
in the viewer for Send, Review and Cancel again, Cancel selected. Findings in the edited text are **reported
beside the text (`2 possible secrets in the text, not changed`), never altered**: the edit is the user's, and
Ben does not transmit it without another preview. Only the text shown then can be sent. Riskiest step
(terminal modes, process groups, signals): its own step, after Send and Cancel work.

### 3.10 Interactive applications, continuous output, control sequences

All of this is capture's existing behaviour (P5), which S6 only describes honestly in the context:

- **Full-screen programs** (alternate screen): nothing stored; the context says `full-screen program: its screen is not included`.
- **Redrawing and progress output:** carriage return and backspace are applied, so a progress bar keeps only its final text.
- **Continuous output** (`tail -f`, `ping`, `watch`, a build log): bounded while capturing, first quarter and last
  three quarters kept (D-49); the context carries the original size and an omission marker. An execution is selected
  only after it ends: requests are made at the prompt, so every execution in the context is closed.
- **Control sequences:** removed at capture; any that could survive (they cannot) would be removed again when preparing.
- **Background jobs, prompt hooks:** `Uncertain` attribution, labelled as such.
- **Commands Bash leaves out of its history** (leading space, `HISTIGNORE`): never retained, so never selectable (SEC-13).

### 3.11 Failure and degraded behaviour

- Session history stopped (HIST-21): `Session history is unavailable`, request answered without it, nothing
  recorded earlier is used (TRB-12).
- Database read fails during preparation: same; history stops.
- Nothing relevant or recorded: say so, answer without history (TRB-3).
- Preparation takes long on 100 executions of up to 1 MiB: it runs on the core thread; the bound is the
  64 KiB budget and a per-execution read limit; measured in S6a before it is accepted.
- The user presses the AI shortcut or Esc: Cancel. Closing, reopening or focusing the viewer sends nothing.

## 4. Tests (no UI needed for the security properties)

- **Selection (pure):** determinism; relevance rules 1 to 7; budget never exceeded; neighbours; fallback; failures
  only when related; user and host never present.
- **Detector and redactor (pure):** each rule with positive, negative and split cases; redaction does not touch
  other text; idempotent; stored history unchanged (TEST-9).
- **Prepared text:** valid UTF-8, no control or invisible characters, the labels for each state, deterministic.
- **ben-ai:** the request holds the context only when set; framing in the instructions; the size pins; the recording
  provider sees the exact bytes; the correction attempt.
- **Send step (real bash, tmux, recording provider):** nothing sent before Send; Cancel sends nothing and keeps the line and the
  conversation; keys discarded and never reaching Bash; Esc and the AI shortcut cancel; Continue and Start new each with and
  without history; Start new then Cancel keeps the conversation; resize and a too-small terminal; history unavailable;
  nothing executed; a placed command still never runs.
- **Review:** the file's mode and name, the editor lookup, quoting, a non-zero exit, an oversize result, Ctrl+Z, restored terminal.
- Sanitizers (ASan/TSan) as usual; a leak test that the session token never appears in any prepared or sent text.

## 5. Proposed steps (small, each compiles and passes; each stops for your review where marked)

| Step | Content | New or changed files (for approval) |
|---|---|---|
| S6a | Read side: `bash_execution_repository::recent`; `rank_executions`. Pure. | `ben-data` repositories (existing files); new `ben-shell/src/context_selection.{hpp,cpp}`, test |
| S6b | Prepared text and the detector/redactor, pure. | new `prepared_context.{hpp,cpp}`, `sensitive_data.{hpp,cpp}`, tests (the files are approved in principle). **Review stop (after S6b)** |
| S6c | `ben-ai`: request carries a context; instructions; recording-provider tests. No UI. | `ben-ai` `ai.hpp`, `anthropic.cpp`, tests. **Review stop** |
| S6d | Send step: preview box, the Send/Cancel choice, flow with classification and Continue/Start new, failure paths. Review shown but "not yet" until S6e, or omitted. | `event_loop.*`, `troubleshooting.*`, `transcript*`, tests |
| S6e | Review with the user's editor. | new `review_editor.{hpp,cpp}`, tests. **Review stop** |
| S6f | Documentation, README, ROADMAP/ARCHITECTURE/REQUIREMENTS updates, final sanitizer runs. | docs |

S7 (regression and the terminal matrix) stays separate. No new dependency; no new thread; no new
inheritance, template, factory or `shared_ptr`: value structs, free functions and the existing
`std::expected`.

## 6. Documents that would change once approved

REQUIREMENTS: TRB-1 to TRB-8 (selection details, order of steps), TRB-17 (no control), new requirements for the
prepared text, sensitive-data handling, request framing; SHF-12 (the preview box); TEST-57 and a new test line;
new `SEN-n` or `CTX-n` identifiers. ARCHITECTURE: Troubleshooting, Review, the conversation section, the transcript.
ROADMAP: row 54, decisions D-75 and following. CLAUDE.md: milestone paragraph. README: what is sent and when, and
the detection's limits.

## 7. Decisions recorded (2026-12-18)

1. Classifier-driven history; no additional shortcut.
2. The Send step's default is Cancel: a stray Enter transmits nothing.
3. Start new is committed when the request is sent; cancelling the context keeps the conversation.
4. After any editor change: detection reruns and the final text is shown again for approval; nothing is modified silently or sent without a new preview.
5. Built-in detection with extensive regression tests.
6. Known secret-store content is withheld by default, with no bypass that restores it automatically.
7. Deterministic lexical selection; no embeddings yet.
8. The transcript records a context-sharing event, not the text.
9. Review is S6e.
10. Stops for review after S6b, S6c and S6e.
11. Output stays merged (PTY).
12. The file structure is approved in principle; implementation stays focused and reuses existing components.

Additional requirements, all kept: the preview is exactly the transmitted shell-context bytes; nothing
regenerates, alters or expands the approved context; shell output and history are untrusted data; the
approval UI never touches Bash input or execution; S5R behaviour is preserved; cancelling neither sends
nor ends the conversation; omitted, truncated and redacted content is marked; the full prepared context is
never logged; pattern detection is never presented as a guarantee of confidentiality.

## 8. Reconciliation with existing requirements and decisions

| Existing | Conflict or effect | Resolution |
|---|---|---|
| TRB-17 "a control in the shelf (`Include recent history`)" | The shelf has no controls (D-68), and shelf follow-ups are not classified (TRB-23). | Decision 1: history is offered when the classifier says so. TRB-17 is reworded in S6f; a follow-up sent from shelf focus stays history-free. |
| D-71 / TRB-18 / TRB-27 "Start new ends the conversation locally at confirmation" | A later Cancel at the Send step would lose the conversation. | Decision 3: the end is committed when the request is sent. Requests without history behave as now. D-71's note is amended in S6f. |
| D-62 "cleans it again" after Review | Silent cleaning would be an unannounced change. | Removal of control characters is kept (SEC-11) but announced and counted; secrets are reported, not changed (decision 4). |
| TRB-4 "shows exactly the text... Send, Review and Cancel" | Unchanged; the default is now Cancel. | Decision 2. |
| TRB-3 "too little history: says so and sends none" | Unchanged; the request goes without history. | Kept. |
| TRB-8 / TRB-14 / D-59 "context sent earlier is never attached again" | Unchanged. | Kept; only the transcript note is added (decision 8). |
| HIST-11, SEC-13, HIST-12, HIST-13 | Preparation reads and copies; never writes; nothing recorded is linked to a request. | Kept. The sensitive-data rules run only on the copy. |
| HIST-9 (token redaction at capture) | Unchanged; the detector is a second, separate defence. | Kept. |
| SEC-6, SEC-8, SEC-9, TEST-57 | A new request member for the text; one Send, one request. | S6c adds the member and its size test. |
| SHF-12 "the shelf holds no controls" | The preview is a read-only box; the choice is under the Bash line. | Compatible. |
| CFG-* | No new setting; detection and withholding are not configurable. | Kept (SEC-12). |
| RED-1 to RED-8 | The user-driven redaction pattern of those requirements is for Review in the editor; the detector uses its own `[redacted: kind]` marker. | Noted; RED-7 (length is revealed) is why. |
