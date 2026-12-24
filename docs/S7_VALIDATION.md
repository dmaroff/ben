# S7 — Regression and manual validation

Tracks the S7 test matrix, observed results, failures and outstanding work for the AI shelf (ROADMAP.md row 55). ROADMAP.md stays focused on milestones; this file holds the detail.

- Branch: `dmaroff/feature/ai-shelf-validation`, from `origin/master` at `b2c16eb`.
- Scope: validate and stabilize the completed AI shelf. No new features, no unrelated refactoring. A defect found is recorded here and fixed only after review and approval.
- Required terminals: Konsole and the VS Code integrated terminal. Other terminals are out of scope for this milestone.
- Not built unless later approved: a tmux test harness, an HTTP fault-injection server.

Status values: `Pass`, `Fail`, `Not run`, `Observed earlier` (seen working by the developer before S7, not formally accepted), `Deferred`, `N/A`.

## 1. Stage 1: automated validation

Run 2026-12-22 on `b2c16eb`, in isolated environments (`HOME` in a scratch directory, `XDG_CONFIG_HOME` unset, the D-Bus address pointed at a dead path), so the developer's settings and keyring were not touched. No test reaches the network.

| ID | Check | Result | Status |
|---|---|---|---|
| A1 | Normal build, `-Wall -Wextra -Wpedantic` | build ok, 0 diagnostics; 1188 of 1188 tests passed | Pass |
| A2 | ASan and UBSan | build ok, 0 diagnostics; 1188 of 1188 passed, no sanitizer reports | Pass |
| A3 | TSan | build ok, 0 diagnostics; 1188 of 1188 passed, no reports | Pass |
| A4 | `clang-format --dry-run --Werror` over all 178 tracked `.cpp` and `.hpp` files under `src/` | clean | Pass |
| A5 | Skip audit | 12 distinct tests skipped, the same in all three builds; see below | Pass (explained) |

**Skip audit (A5).** Each skip is an opt-in test that needs something this environment does not provide:

| Skipped | Count | Reason |
|---|---|---|
| `EmbedderTest.*` | 7 | needs `BEN_EMBEDDING_MODEL_DIR` (and for five of them `BEN_ORT_LIBRARY`) |
| `TokenizerTest.*` | 4 | needs `BEN_EMBEDDING_MODEL_DIR` |
| `Credentials.RealSecretServiceSavesOneEntryWithOnlyBensAttributes` | 1 | opt-in: `BEN_TEST_SECRET_SERVICE=1` uses the real Secret Service |

No test is skipped for want of `tmux`, bash, root or a terminal, so the two tmux-based suites (`cli_test`, `transcript_test`, 13 tests) did run. Context ranking is lexical (TRB-2), so the embedding skips do not touch the shelf. They are outside S7's scope.

Not run in Stage 1, by choice: repeated runs for flakiness (A6). It stays available if a timing-dependent failure appears.

## 2. Stage 2: manual checks

Run in an isolated `HOME` with a throw-away config, in **Konsole** (K) and **VS Code** (V). Fill in one result per terminal. Rows marked `P1` are the first batch; the rest follow once P1 is reviewed.

### 2.0 How the shelf's keys behave (clarified 2026-12-22, from `event_loop.cpp` and SHF-4, SHF-5, SHF-7)

- **F7 at the Bash prompt** (alone in its read, not in a paste, not while a program runs) opens the shelf if it is closed and moves focus into the viewer. If the shelf is already visible with Bash focus, it only moves focus in.
- **F7, Esc and `q` in the viewer all close the shelf**, give Bash the focus and give Bash every row back. None of them leaves the shelf open. The conversation and scroll position are kept.
- **The AI shortcut in the viewer** closes the shelf first, then acts as typed in Bash.
- **No key leaves the shelf visible with Bash focus.** Only a troubleshooting reply with no command opens the shelf in that state (SHF-7); the header then reads `Bash focus` and `F7 enters viewer`, and the shelf stays open while you type and run commands. Reaching it needs the real API.
- **The `local` provider cannot do that.** It classifies every request as command assistance, so it never opens the shelf. With it, no command can run while the shelf is visible, because in the viewer no key reaches Bash.
- **To get output into Bash's area while the shelf is open** without the real API, start a background job at the prompt and press F7 before it prints, for example `(sleep 8; seq 1 300) &`.
- **To end Ben with the shelf open** without the real API, send SIGTERM from a second tab (see B1.3). `exit` and Ctrl+D need a reply-opened shelf (B1.8).

### 2.0a Konsole batch 1 results (run by the developer, 2026-12-22)

Konsole version not recorded. `Stage 1` binary, isolated home, `local` provider.

| Test | Covers | Result |
|---|---|---|
| T1 | Prompt, command entry, mid-line edit, history, wrapped line | Pass |
| T2 | `exit`, Ctrl+D, `exit` after closing the shelf, SIGTERM with the shelf open: terminal flags, cursor, echo, colours and full height restored | Pass. `exit 3` ending Ben with status 0 is S7-1, deferred until after S7. Exits with a reply-opened shelf remain pending (B1.8) |
| T3 | F7, Esc, `q`, viewer keyboard isolation, navigation keys, opening at the bottom of the terminal | Pass |
| T4 | Mid-line cursor kept across open and close, Esc and `q` keeping the command, vi editing mode | Pass |
| T5 | Wide, narrow and short window resizing, adaptive header, a wrapped command kept, foreground output and background output with the shelf open | Pass |
| Saved scrollback (T5 C and B2.8) | Numbers 1 to 300 once each, in order | Pass, zero errors in both; the accepted SHF-1 blank rows were seen |

No new defect in Konsole batch 1. Not covered yet in Konsole: B1.5 to B1.7, B2.7, B3.4 to B3.8, B4, B5, B6, B7 (except B7.2 in part), and everything needing the real API.

### 2.0b VS Code batch 1 results (run by the developer, 2026-12-22)

VS Code 1.151.1 (read afterwards from the running installation's `product.json`, commit `5333c1dd…`; not noted at the time, so please confirm with Help > About). The integrated terminal was confirmed by `TERM_PROGRAM=vscode`. The first terminal measured 190 columns by 22 rows. `Stage 1` binary, isolated home, `local` provider.

| Test | Covers | Result |
|---|---|---|
| V1 | Command execution, editing, `exit`, Ctrl+D, terminal restoration | Pass |
| V2 | F7, Esc, `q`, viewer keyboard isolation, bottom of the terminal; shelf layouts at 13, 22 and 61 rows | Pass |
| V3 | A partly typed command and the cursor kept across open and close | Pass |
| V4 | Ctrl+] with the `local` provider: the suggestion toggled correctly and nothing ran automatically | Pass |
| V5 | Resizing, and background output with the shelf open; saved scrollback: 300 numbers, zero errors | Pass |
| V6 | SIGTERM with the shelf open: flags, cursor, echo and the full panel restored | Pass |

**Measurement recorded: Ctrl+] is received by the VS Code integrated terminal** (first measured here; the earlier key measurements covered xterm, Konsole, tmux and screen). A later documentation update could add it to ARCHITECTURE.md's key measurements, with approval.

No new defect in VS Code batch 1. Not covered in VS Code yet: the rest of the P1 rows in sections 2.1 to 2.7 and everything needing the real API. VS Code's own key conflicts did not affect F7.

### 2.0c Final session progress, Konsole (run by the developer, 2026-12-22)

| Batch | Result |
|---|---|
| F1 full-screen programs (`vim`, `less`, `top`) | Pass |
| F2 Unicode and the ASCII locale fallback | Pass |
| F3 quick checks | Paste, `clear`, `reset` and blocking of keys while a request is pending: Pass. The terminal-size check found S7-2. The flood and `less -FRX` step and Esc-cancel were not reported separately and are not marked passed |
| F4 real API | Not run |

### 2.0d F4 real-API session, results reported by the developer (2026-12-22/23)

Configuration as agreed: scratch `HOME` and `TMPDIR`, the developer's existing provider and credential store, synthetic data only.

| Item | Result |
|---|---|
| Revised Bash-active and viewer headers | Pass (the 6b header wording) |
| S7-2 minimum-height warning | Pass at 9, 10 and 11 rows |
| Real command suggestion and refinement | Pass; nothing ran automatically |
| Reply-opened shelf with Bash focus | Pass |
| Vim geometry with the shelf visible | Pass on retest (51 rows, then 29 in Vim, back to 51, then 29). **Discrepancy:** an earlier attempt showed only 29 rows inside Vim. The cause was not investigated; the retest was clean and the developer did not repeat the earlier conditions. Recorded, not explained. |
| Conversation scrolling, Unicode (日本語, emoji) in replies | Pass |
| History Send step: Cancel selected first | Pass |
| Review opens the editor | Pass |
| Review directory mode `0700`, file mode `0600`; directory removed afterwards | Pass |
| Password and URL-password redaction; redaction of text added in the editor | Pass |
| Explicit Send of the edited history | Pass (771 bytes) |
| Follow-up after the history Send (R4 step 10) | **Found S7-3**: the AI retracted its own correct reply. Corrected twice (section 6); **real-API retest passed 2026-12-23** |
| First `CONTEXT TO SEND` preview at the Send step | **Found S7-4**: the preview was missing until Review returned. Corrected (section 6). **Manual retest passed 2026-12-24**: immediate context preview, redaction, Cancel selected first, Review, and a small terminal |
| `Start new` followed by Send (D10) | **Pass 2026-12-24** |
| Exits with the reply-opened shelf visible: `exit` and Ctrl+D (B1.8, R5) | **Pass 2026-12-24**; the terminal was restored correctly both times |

The `Start new` Send (D10) and the reply-opened-shelf `exit` and Ctrl+D checks (B1.8, R5) were not yet performed at first. Both were performed on 2026-12-24 (rows above), so nothing in F4 is outstanding.

### 2.1 Bash, PTY, restoration

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B1.1 | P1 | Prompt, β mark, colours; a long wrapped line, with and without the shelf | Pass | Pass | Konsole batch 1, T1: prompt, commands, mid-line edit, history recall and a wrapped line all passed. The with-shelf part is covered by T3 to T5 Konsole 2026-12-22: T1, and the shelf parts in T3 to T5. VS Code 2026-12-22: V1. |
| B1.2 | P1 | `exit`, `exit 3` and Ctrl+D: no second `exit` line (SH-13); terminal restored (`stty -a`, cursor visible, scroll region reset) | Pass, except `exit 3` status (S7-1, deferred) | Pass, except `exit 3` status (S7-1, deferred) | Plain `exit` restored the terminal flags, colours, cursor, echo and full height, and `Exiting Ben...` followed the typed line. `exit 3` ended Ben with status 0 instead of 3 Konsole 2026-12-22: `exit`, Ctrl+D and `exit` after closing the shelf restored flags, cursor, echo, colours and full height. The status of `exit 3` is S7-1, deferred until after S7. VS Code: V1, `exit` and Ctrl+D; flags, cursor, echo and height restored. |
| B1.3 | P2 | Ben ending by signal with the shelf open (SHF-13, UI-12). In Ben run `echo $PPID` (Bash's parent is Ben) and note the number; press F7; in a second tab run `kill -TERM <that number>`, never `pkill`. Expect `Exiting Ben...` on its own line, the prompt in the full window, `seq 1 100` using every row, no separator or header left, echo and cursor working, `stty` as before Ben | Pass | Pass | Replaces the wrong T2 step 6. Use a spare tab; closing the window is a separate check Konsole 2026-12-22: SIGTERM from a second tab with the shelf open restored the terminal. VS Code: V6, SIGTERM from a second tab with the shelf open. |
| B1.4 | P2 | `bash` inside Ben works; a second `ben` is refused | Not run | Not run | |
| B1.5 | P1 | Bracketed paste of a multiline command, shelf open and closed | Pass | Not run | | Konsole, final session F3: paste, including a paste while the viewer has focus. |
| B1.6 | P1 | `clear`, `reset`, `tput clear`, Ctrl+L | Pass | Not run | | Konsole, F3: `clear`, `reset`, Ctrl+L. |
| B1.7 | P1 | `git log`, `less -FRX`, `curl -#` or `wget` progress bar, `seq 1 5000` | Not run | Not run | |
| B1.8 | P2 | `exit` and Ctrl+D typed while a reply-opened shelf is visible (Bash focus): no second `exit` line, `Exiting Ben...` last, terminal restored | Not run | Not run | Needs the real API (a reply with no command) |

### 2.2 Cursor, resize, scrollback

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B2.1 | P1 | Open and close the shelf with the prompt on the top, middle and bottom row: the prompt returns where it would have been, no output line lost, repeated or reordered | Pass | Pass | Konsole: T3, including opening at the bottom of the terminal. VS Code: V2, shelf layouts at 13, 22 and 61 rows, and at the bottom of the terminal. |
| B2.2 | P1 | A partly typed line with the cursor mid-line: open, scroll, close; line, cursor and keymap unchanged (SHF-11) | Pass | Pass | Konsole: T4, emacs and vi editing. VS Code: V3. |
| B2.3 | P1 | After `seq 1 200` with the shelf open, everything is reachable in the terminal's scrollback | Pass | Pass | Konsole and VS Code differ here (ROADMAP risk) Konsole: T5 C. Saved scrollback held 1 to 300 once each, in order, with zero errors. VS Code: V5, 300 numbers, zero errors. |
| B2.4 | P1 | Resize while idle; while a command runs with the shelf closed (`while sleep .2; do date; done`); while output arrives with the shelf open (`(for i in $(seq 1 40); do date; sleep 0.5; done) &`, then F7 at once and resize); and while a request is pending | Partial: idle, command running and background output with the shelf open Pass; a request pending not run | Partial: resizing and background output with the shelf open Pass; a request pending not run | A command cannot run in the viewer, so the shelf-open case uses a background job Konsole: T5, wide, narrow and short windows, adaptive header. VS Code: V5. |
| B2.5 | P2 | Shrink below Bash's 8 rows plus the shelf's 3: inline mode with a message; enlarging brings the shelf back | Partial: the shelf opens at 11 rows or more; below 11 rows F7 gives no message (**S7-2**); hide-and-return while open not reported | Not run | Konsole: T5. Konsole, F3. |
| B2.6 | P2 | VS Code split pane; maximise and restore | N/A | Partial: maximise and restore Pass; a split pane not run | VS Code: V2 and V5. |
| B2.7 | P2 | `shelf-height` 3, 10 and 22 | Not run | Not run | |
| B2.8 | P1 | Output while the shelf is open: `(sleep 8; seq 1 300) &`, F7 within 8 seconds, wait, F7 to close, Enter once; File > Save Output As `/tmp/s7-k2.txt`; `grep -E '^[0-9]+$' /tmp/s7-k2.txt \| awk 'NR>1 && $1!=p+1{print "gap or repeat at " $1} {p=$1; n++} END{print n " numbers, last " p}'` prints `300 numbers, last 300`, and the numbers appear above the shelf | Pass | Pass | Replaces the wrong T5 step C7 Konsole: saved scrollback held 1 to 300 once each, in order, with zero errors. The SHF-1 blank rows were seen, as accepted. VS Code: V5, saved scrollback 300 numbers, zero errors. |

### 2.3 Shelf activation, focus, keys, scrolling, cancellation

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B3.1 | P1 | F7 opens the viewer; F7, Esc and `q` each close the shelf and give Bash every row (section 2.0); separator colour and header label follow focus; `NO_COLOR=1` leaves the label | Pass for F7, Esc and `q`; `NO_COLOR` not run | Pass for F7, Esc and `q`; `NO_COLOR` not run | The header says `Esc/F7 return to Bash`: see observation O-1 Konsole: T3. VS Code: V2. |
| B3.2 | P1 | Viewer keys: Up, Down, PageUp, PageDown, Home, End scroll; a typed letter reaches nothing and shows the notice; Enter and Tab do nothing | Pass | Pass | Konsole: T3, viewer keyboard isolation and navigation keys. VS Code: V2, viewer keyboard isolation. |
| B3.3 | P1 | A reply with a command does not open the shelf and shows `Press F7 to view AI explanation`; a reply with no command opens it with Bash focus (header `Bash focus`, `F7 enters viewer`), and the shelf stays open while you type and run a command; F7 then enters the viewer | Not run | Not run | Needs the real API. A question such as "explain what 'Permission denied' means; I only want an explanation, no command" usually gives a reply without a command, but the model's reply is not deterministic |
| B3.4 | P1 | The newer-messages indicator; a long reply from its start; scroll position kept across close and reopen | Not run | Not run | |
| B3.5 | P1 | Cancel with Esc or the AI shortcut while pending: line and cursor kept, nothing placed; keys typed while waiting are discarded, Enter included | Partial: keys typed while a request is pending are blocked (F3); Esc cancelling with the line kept was not reported separately | Not run | | Konsole, F3. |
| B3.6 | P2 | `Conversation kept` on close; Continue and Start new; the conversation limit | Not run | Not run | |
| B3.7 | P1 | F7 arrives as measured in S0; also the alternatives F2 to F4, F8, F9 and Ctrl+^ in VS Code, where the editor may take some | Not run | Not run | |
| B3.8 | P2 | A user's own readline binding of F7 or the AI shortcut is kept and the feature reported unavailable | Not run | Not run | |

### 2.4 Command suggestions (nothing is ever run)

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B4.1 | P1 | The AI shortcut puts one command on the line; nothing runs until Enter. Use a request whose command has a visible effect (`touch` in a scratch directory) | Partial: the AI shortcut with the `local` provider Pass (V4); the real-API part not run | Not run | Needs the real API VS Code: Ctrl+] puts `ls -la` on the line, never runs it, and toggles back to the request. |
| B4.2 | P1 | Refinement: append a correction, press the shortcut, one replacement; the toggle returns the original request | Not run | Not run | |
| B4.3 | P2 | `set -o vi`: B4.1 and B4.2 in insert and command mode | Not run | Not run | |
| B4.4 | P2 | Up after a placement: the command is not treated as a refinement | Not run | Not run | |

### 2.5 Session history, authorization, redaction, Review

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B5.1 | P1 | Send, Review, Cancel: Cancel first; stray Enter sends nothing; Tab, ←, → and Esc as documented; other keys discarded | Not run | Not run | Same as D2, D3 |
| B5.2 | P1 | `CONTEXT TO SEND` shows exactly what will be sent: `~` for home, no user or host name, output indented four spaces | Not run | Not run | |
| B5.3 | P1 | Synthetic secrets redacted (`password=hunter2example`, a fake token, a URL with credentials). Detection is best effort: record misses, do not fail on them | Not run | Not run | |
| B5.4 | P2 | A command with a leading space (`ignorespace`) or under `HISTIGNORE` never appears in the context | Not run | Not run | |
| B5.5 | P1 | Review in Vim and in Nano: the file is `0600` in a `review-*` directory; the directory is gone afterwards | Not run | Not run | Same as D4, D5 |
| B5.6 | P2 | `review-editor` set to a missing program: reported, no other editor tried | Not run | Not run | |
| B5.7 | P1 | After Review: edited text shown redacted, Cancel selected, nothing sent; Send then sends the edited text | Not run | Not run | Same as D5, D6 |
| B5.8 | P2 | A terminal under 40 columns refuses the Send step and sends nothing | Not run | Not run | |

### 2.6 Alternate-screen programs

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B6.1 | P1 | `vim`, `less`, `top` with the shelf open and closed: the program has the whole screen | Pass with the shelf closed; shelf visible pending (F4) | Not run | | Konsole, F1: `vim`, `less`, `top`. |
| B6.2 | P1 | After quitting, the shelf, prompt and scrollback are as before (UI-8) | Pass with the shelf closed; the shelf-visible case pending (F4) | Not run | | Konsole, F1. |
| B6.3 | P1 | Resize inside `vim`, `less` and `top`, then quit | Pass | Not run | | Konsole, F1: resize inside each program. |
| B6.4 | P1 | F7 and the AI shortcut inside `vim` reach the program and Ben does not act on them | Pass | Not run | | Konsole, F1: F7 and Ctrl+] reach `vim` and Ben does not act. |
| B6.5 | P2 | `man` and `nano` | Not run | Not run | |

### 2.7 Unicode, narrow terminals, edge cases

| ID | Pri | Check | K | V | Notes |
|---|---|---|---|---|---|
| B7.1 | P1 | A reply and a request with CJK, emoji (including joined sequences), combining marks and tabs: box edges stay aligned; note any glyph the terminal draws at a different width than Ben counts (known risk) | Partial: request and recall, editing, wrapping and Bash output Pass (F2); AI-response part pending (F4) | Not run | | |
| B7.2 | P1 | Widths 12, 20, 40 and 80 columns: below 12 a label row replaces the box; the header is cut, never wrapped | Partial: a narrow window (about 60 columns) Pass; 12, 20 and 40 columns not run | Not run | Konsole: T5, adaptive header rendering. |
| B7.3 | P2 | `LANG=C`: ASCII corners and the `-B` mark | Pass | Not run | | Konsole, F2: `LC_ALL=C` gives `-B` and the ASCII shelf. |
| B7.4 | P2 | `NO_COLOR` and a 256-colour fallback | Not run | Not run | |
| B7.5 | P1 | Escape sequences in command output and in a reply (CSI, OSC, backspace, carriage return) are shown safely | Not run | Not run | A reply case needs a fake or logging provider |
| B7.6 | P2 | `cat /bin/ls` (binary), 1 MB of output | Not run | Not run | |

## 3. Real Anthropic API

Throw-away `HOME`, a test key, synthetic data only. Never read or log the key.

| ID | Check | Status | Notes |
|---|---|---|---|
| C1 | Command request, then a refinement | Observed earlier | Checked with the real API in R1 and R2 (ROADMAP rows 57 and 58) |
| C2 | Troubleshooting without history, then three or more follow-ups | Observed earlier | Per the developer; date and terminal not recorded |
| C3 | Start new: no earlier turn carried | Pass (2026-12-24) | Same as D10 |
| C4 | A wrong key: a clear error, the key never shown, the line kept | Not run | Safe to do with a deliberately wrong test key |
| C5 | No network: an error within the stated time, Ben still responsive | Deferred | Needs an agreed isolated method |
| C6 | 429 or 5xx: a message and no automatic retry | Deferred | Needs fault injection (not approved yet). Unit tests cover the messages (`anthropic_test`) |
| C7 | A malformed reply: exactly one correction attempt (AIR-9) | Deferred | Needs fault injection. Unit tests cover it (TEST-42) |
| C8 | Cancel during a pending request; exit during one: the UI returns at once, exit not delayed | Not run | |
| C9 | Request bodies hold what the documents say (needs a logging proxy you control, test key only) | Deferred | Also needed for D9 |

Retries: there are none by design (CLS-5). The only automatic second attempt is the single AIR-9 correction. The rows above check that nothing is retried silently.

## 4. S6 acceptance (ARCHITECTURE.md, "Acceptance with the real API")

The developer reports that the main S6 workflow was exercised successfully against the real API before S7: authorization, redaction, sending context and multi-turn follow-ups. That is marked **Observed earlier**, not accepted: no date, terminal or per-step result was recorded. Several commits changed S6's behaviour after S6f (the editor started directly, Tab and arrow keys in the two choices, the plain context document, `kContextInstructions`), so the steps that touch them need a fresh look.

| Step | What | Status | Why |
|---|---|---|---|
| D1 | A failed command, then a question sharing a word with it; the shortcut | Observed earlier | |
| D2 | The viewer shows `CONTEXT TO SEND`, the text, `~` for home, no user or host; **Cancel selected first, a stray Enter sends nothing** | Pass | F4 and the S7-4 retest (2026-12-24): the context preview shows from the first drawing, redacted, with Cancel selected first. `~` for home and no user or host name are covered by tests, not separately recorded by hand. A stray Enter sends nothing: covered by `SendStep.EnterAtOnceCancelsAndNothingIsSent`, not separately recorded by hand. |
| D3 | Cancel or Esc: nothing sent, line kept, conversation untouched | Covered automatically | Cancel and Esc: `SendStep.EscapeAndTheShortcutCancelAndNothingIsSent` and the related core tests. Not recorded as a separate manual step. |
| D4 | Review opens Vim or Nano; **file mode `0600` in a `review-*` directory; normal editor keys; Ctrl+Z carries on** | Pass, one part not recorded | F4: Review opened the editor; directory mode `0700`, file `0600`. Ctrl+Z in the editor was not recorded. |
| D5 | Edit and save with a synthetic secret: back in the viewer on Cancel; text redacted; the line says what changed; **no `review-*` directory left** | Pass | F4: edit with a synthetic secret, back in the viewer, text redacted; the review directory was removed. |
| D6 | Send: the transcript says `Session history sent (edited): ...` | Pass | F4: the explicit Send of the edited history (771 bytes). The exact transcript wording was not recorded separately. |
| D7 | The explanation is useful and refers to the failure | Observed earlier | Re-judge with the new document layout |
| D8 | A command in the reply is on the Bash line, not run | Observed earlier | Also B4.1 |
| D9 | A follow-up from shelf focus: no Send step; **the request carries earlier turns and not the context block again** | Unverified | The first part was seen; the request body needs a logging proxy (C9). The core tests check it with a recording provider (TEST-63) |
| D10 | A new troubleshooting question with a conversation active: `Conversation: [Continue]   Start new` first; Start new then Cancel keeps the conversation; Start new then Send replaces it and carries no earlier turn | Pass (2026-12-24) | `Start new` followed by Send passed. The Start-new-then-Cancel half is covered by `SendStep.OnlyTheTurnSentWithAContextIsMarkedCancelKeepsItAndStartNewDropsIt`. |

## 5. Coverage gaps noted (no action yet)

To decide after the manual results:

- G1: real-terminal behaviour (scrollback, resize, real `vim`, `less`, `top`) is tested only through Ben's filter and a PTY. Only 13 tests use tmux. Stage 2 is the first check against real terminals.
- G2: no automated test starts `vim`, `less` or `top` under Ben; alternate-screen tests send the raw sequences.
- G3: no Unicode-width test against a real terminal.
- G4: the HTTP failure paths are covered with fakes only; none is exercised end to end through the shelf.
- G5: restoration after SIGHUP or SIGTERM with the shelf open is covered in `shelf_test` and `run_test` only in part.
- G6: Windows and macOS are untested and out of scope for S7 (PLAT-1).

## 6. Defects

Format: `S7-n`, the row that found it, what was seen, the terminal, and the proposed fix once reviewed. No fix is made before review.

### S7-1: Ben ends with status 0 whatever status the shell ended with (found by B1.2, Konsole, 2026-12-22)

- **Seen.** `"$B"; printf 'Ben exit status: %s\n' "$?"`, then `exit 3` inside Ben: `Exiting Ben...` and `Ben exit status: 0`. Plain bash would give 3.
- **Reproduced** in a pseudo-terminal with the same Stage 1 binary and an isolated home: `exit 3`, `exit`, `false; exit`, `exit 130` and Ctrl+D all end Ben with 0. Only plain `exit` after a success should be 0.
- **Cause.** `ShellSession::~ShellSession` reaps the shell with `waitpid` and discards the status; `run()` returns `std::expected<void, std::string>`, so there is nowhere to carry a status; `main` returns 0 for success.
- **Pre-existing, not a regression.** `run()` has never returned the shell's status. The tests have asserted a Ben status of 0 for a plain `exit` since the initial commit. The `exit 3` case in `Run.ExitShowsOnlyTheTypedCommandAndBensMessage` was added with the SH-13 work (2026-12-22) and asserts `0` too: that assertion followed the existing behaviour and did not check it against a requirement, and no requirement says either way (see below).
- **`Exiting Ben...` is intentional**: SH-13, `run.cpp`, and TEST-74 (it also appears after SIGTERM and SIGHUP). It is Ben's own line and is not what S7-1 is about.
- **Documentation.** No requirement says Ben passes the shell's status on or that it does not. ARCHITECTURE.md, "Exit statuses", covers only the `get`/`set` commands (0, 1, 2). SH-13's words "Bash's exit status ... unchanged" mean the exit-line change does not alter bash's own status; they do not say Ben relays it. That wording is easy to misread and should be reworded with the fix.
- **Status.** Deferred until after S7 (developer decision, 2026-12-22). Kept as a documented pre-existing issue. Proposed fix, for then: `ShellSession::reap()` returns the shell's status (its exit code, or 128 plus the signal number); `run()` returns `std::expected<int, std::string>`; `ShellStarter`, `start_session` and `main` carry it; SIGTERM and SIGHUP to Ben itself stay 0; SH-13's wording "Bash's exit status ... unchanged" is reworded and the CLI exit statuses gain one sentence. Regression tests, with real bash in a PTY in `run_test.cpp`: `exit 3`, `exit 130` and `false; exit` end Ben with 3, 130 and 1; plain `exit` and Ctrl+D after a success give 0, and Ctrl+D after `false` gives 1; a shell killed by SIGKILL gives 137; SIGTERM and SIGHUP to Ben give 0; the SH-13 assertions stay; and a `cli_test.cpp` case for a starter returning a non-zero status. Existing test to change then: the `exit 3` case of `Run.ExitShowsOnlyTheTypedCommandAndBensMessage`, which now asserts 0.


### S7-2 (resolved; confirmed by the developer in F4 at 9, 10 and 11 rows): F7 on a terminal too small for the shelf gives no message (found by B2.5, Konsole, 2026-12-22)

- **Seen.** At 11 rows or more F7 opens the shelf. Below 11 rows F7 does nothing visible. The expected `AI shelf unavailable: the terminal is too small.` does not appear.
- **Expected by the documents.** ARCHITECTURE.md, S1 as built: "Opening it on too small a terminal, or one that reports no cursor position, is refused with a message." SHF-14 says functionality is never reduced silently, for troubleshooting requests; those do say `make the terminal larger` through a different path and are not affected.
- **Cause (confirmed).** The refusal goes through `Core::show_toast` ([event_loop.cpp:646](src/ben-shell/src/event_loop.cpp#L646)), which returns without drawing unless `model_dialog_at_line_end_` is true. That flag is set only when the model dialog (Alt+M) opens ([event_loop.cpp:1206](src/ben-shell/src/event_loop.cpp#L1206)) and defaults to false, so the refusal toast is suppressed in an ordinary session. The same applies to the `does not report the cursor` refusal. It came in with the commit that added the model-confirmation toast, which reused the toast helper.
- **Evidence.** In a pseudo-terminal with the Stage 1 binary and the `local` provider (80 columns): 9 and 10 rows, F7 shows no message and no shelf; 11 and 14 rows, the shelf is drawn; at 9 rows after opening and closing the model dialog with Alt+M, the message appears.
- **Classification.** An implementation defect: not a rendering problem and not a wrong expectation. No test asserts the message text; the shelf tests check the refusal state only (`shelf_test.cpp`).
- **Release-blocking?** No, under the agreed definition: there is no crash, hang, data loss, command execution, privacy or credential effect, and the terminal is not left in a bad state. F7 is consumed by Ben and nothing is forwarded to Bash. It is a silent no-op in a rare small-terminal case.
- **Recommendation.** Fix early in S8 or immediately after S7, not before closing S7. Until fixed it is a documented limitation.
- **Fix (authorized and made 2026-12-22; see section 6b).** Show the refusal toast on the conditions a toast needs (at the prompt, not at a line start), and keep `model_dialog_at_line_end_` for the model confirmation only. Tests, with real bash in a PTY: a terminal of 9 rows and F7 shows the message beneath the prompt and leaves the line unchanged; a terminal that does not answer the cursor query shows the other message; the model confirmation toast is unchanged.

### S7-3 (resolved, real-API verified 2026-12-23): a follow-up after a history Send made the AI disown its correct reply (found by F4 R4 step 10)

- **Seen.** After an edited history was sent and the AI explained the failed command, output and exit status correctly, the follow-up (`and how do I fix it?`, F7 then Ctrl+]) was answered: "I need to correct my last reply. I can't see your terminal ... I made up ..."
- **Cause (source inspection).** TRB-8, TRB-14 and TRB-15: a follow-up resends earlier requests and replies, never the context. The model saw its own earlier reply quoting a command, output and exit status with no user message that held them, and Ben's instructions said it cannot see the terminal. The privacy rule worked as designed.
- **First correction, 2026-12-23 (insufficient).** One fixed note added whenever earlier turns existed, saying earlier replies *may* have been based on authorized history. **Real-API retest failed:** after "Session history sent: 2 commands, 314 bytes" and a correct first explanation, the follow-up `and how do I fix this?` was answered "I can't see your terminal, so I can't confirm the path I named in my last reply. I should not have stated it as fact. Please paste the exact ls command you ran and the error line it printed." The same defect: a general "may have been" was not enough.
- **Second correction, 2026-12-23 (conditional; automated tests pass; real-API retest passed).**
  - `TroubleshootingTurn` gets one `bool used_context`: only a record that the user's Send put a context with that request. It holds no context and no summary, is in memory only and is never persisted. The core sets it from the pending request (`PendingTroubleshooting::used_context`, true only when the request carried the approved context) when the reply is accepted; a failed or cancelled request makes no turn. Start new drops it with the turns (when the new request is sent); Cancel leaves it as it was.
  - `anthropic.cpp` adds a note to the instructions only when at least one earlier turn has the flag, naming those requests by number ("with request 1", "1 and 3", "1, 2 and 4"): the user authorized the context for them; it is left out of this and later requests on purpose; what the replies reported from it remains valid conversation history and is not to be disowned only because the context is not shown; a reply that contradicts the user or is plainly mistaken is still corrected; the AI asks if it needs more; it still cannot see the terminal and must not assume that the reported state still holds. Where no earlier turn had a context there is no note and the instructions are as before. The base sentence says the AI knows only what the user writes in this conversation and what Ben says the user sent.
  - Unchanged: what is sent, Send, Review, Cancel, Continue, Start new, the never-resend rule (TRB-8), the model-context note for a request that carries a new context.
- **Documents.** TRB-14.
- **Automated tests.** `ShellContext.AFollowUpNamesTheEarlierRequestsThatHadAContextAndSendsNoneOfIt`, `...WithoutAnEarlierRequestThatHadAContextThereIsNoNote`, `...TheNoteNamesExactlyTheRequestsThatHadOneInAMixedConversation` (1, 1 and 3, 1/2 and 4, none; multiple follow-ups; message order), `...AFollowUpWithANewContextHasBothNotes...`, and `SendStep.OnlyTheTurnSentWithAContextIsMarkedCancelKeepsItAndStartNewDropsIt` (core: the marked turn, unmarked follow-ups, no context resent, Start new then Cancel keeps the marks; Start new then Send is covered by the existing `SendStep.CancellingTheContext...` test, which expects no earlier turns). `reply_types_test.cpp` still pins the turn's fields.
- **Verification status.** Model behaviour cannot be tested with a fake transport. **Real-API retest passed (2026-12-23, the developer's manual run with synthetic data):** the history-authorized request correctly identified the failed `ls /nonexistent-s7` and its exit status 2; the follow-up `and how do I fix this?` kept the conversation's continuity, did not retract the earlier explanation, said correctly that it cannot see the terminal now, and suggested a read-only diagnostic command, which Ben placed on the Bash line and did not run. No further change to S7-3 was requested.
- **Release-blocking?** Not under the agreed list (no privacy, security or credential effect), but conversation continuity is core to troubleshooting. Closed by the real-API retest.

### S7-4 (resolved, manually verified 2026-12-24): no `CONTEXT TO SEND` preview at the first Send step (found by F4, reproduced consistently, including in an isolated scratch environment)

- **Seen.** When Send, Review and Cancel first appear there is no preview in the viewer, with ample terminal space. After Review, opening the editor and quitting without a change, the preview appears. Selecting Send directly bypassed the visible preview. Cancel is selected first in both cases.
- **Expected.** TRB-4 and SHF-12: the viewer shows the prepared context from its first row while the choice is offered, so the user can inspect it before authorizing.
- **Binary check.** The developer's `./build/src/ben/ben` (built 2026-12-23 12:39) contains the S7-3 note text (the string is present in the binary), so it had the S7-3 changes. S7-4 is not caused by a stale binary.
- **Why the harness did not see it.** The tests asserted that the text appeared somewhere in the byte stream (`shows(text, from)`). The stream did contain the preview. It was drawn and then erased, which a search of the bytes cannot show. Replaying the same bytes through a real terminal emulator (tmux, on a private socket) showed rows 15 to 24 empty, with the options line and the request above them.
- **Root cause.** `Core::apply` handles a shelf step in this order: write the step's drawing, redraw the thinking line (the line that holds the Send, Review and Cancel options) because the drawing may have cleared it, and only then tell the toast, thinking and indicator lines whether the rows below the prompt are the shelf's (`set_rows_below_reserved`). When the shelf is first opened for the Send step, the drawing is the first one, made when the terminal answers the cursor query. The thinking line was still marked "nothing is below it", so hiding it before the redraw used the erase to the end of the screen (`ESC[J`), which also erased the rows of the shelf just drawn. Nothing redrew the shelf afterwards: the shelf only redraws on a change. Returning from the editor starts a new refresh, with the flag already set, so the preview then appeared. The same ordering applied to any first drawing of the shelf while a line below the prompt was showing.
- **Correction.** One reordering in `Core::apply` (`event_loop.cpp`): the three `set_rows_below_reserved` calls come before the thinking redraw, so the redraw clears only its own row. No other behaviour, key, consent step or drawing changes. Nothing in the shelf, the choice line or the preview text changed.
- **Documents.** None needed: TRB-4 and SHF-12 already require the behaviour.
- **Regression test.** `SendStep.TheContextIsOnTheScreenWhenTheStepFirstAppears` replays everything written to the terminal through a small terminal model (`VisibleScreen` in `event_loop_test.cpp`: text, cursor moves, row and screen erasing, index and reverse index in a scroll region, save and restore) and asserts on the rows: the shelf header, `CONTEXT TO SEND`, the command and its output, the options line with Cancel selected, the request on the Bash line, and the shelf's separator on the row below Bash's with the rows below it filled. Verified to fail when the old ordering is restored (the preview is missing from the screen) and to pass with the correction. The model is a test aid and is not used by Ben.
- **Automated results (2026-12-23, isolated environment).** Normal build: 0 diagnostics, 1198 of 1198 pass. ASan/UBSan: 0 diagnostics, no findings, 1198 of 1198. TSan: 0 diagnostics, no findings, 1198 of 1198. clang-format over 178 files: clean. The same 12 optional skips. (These counts supersede the 1192 in section 6b.)
- **Release-blocking?** It did not execute anything or send anything: Cancel stayed the default and Send needed an explicit choice. But it undermined informed consent (the user chose Send without seeing what would be sent), which is a privacy defect under the agreed list. It was treated as release-blocking until the manual retest, which passed on 2026-12-24 (immediate context preview, redaction, Cancel selected first, Review, small terminal).

## 6a. Observations (non-blocking)

Not defects: nothing is wrong against a requirement. They are recorded for review after S7.

- **O-1 (usability, from B3.1 review, 2026-12-22).** In the viewer the header says `Esc/F7 return to Bash`. Esc, F7 and `q` close the shelf, as SHF-5 requires, but the wording can be read as "the shelf stays open and focus moves". Suggested for later: say `close` where the shelf closes (for example `Esc/F7/q close`). Wording only; no behaviour changes. Where it appears: `shelf_hint()` in `event_loop.cpp`, with tests that quote it. **Addressed 2026-12-22 (section 6b); manual confirmation pending.**

## 6b. Corrections made after review (authorized 2026-12-22; confirmed manually in F4)

Two narrow corrections, no new feature and no change to key behaviour or focus transitions. Not committed.

**1. Header wording (O-1).** Source: `Core::shelf_hint()` and the new `Core::shelf_hint_short()` in `event_loop.cpp`; `header_row` and `ShelfAppearance` in `transcript_view.*` (a `short_first` form of the first key). The focus, dismiss and AI keys come from the configured values, never hard-coded.

| Case | Wide | Narrow (shortened first key) |
|---|---|---|
| Bash active | `Ben AI Shelf · Bash active · F7 to browse conversation · Ctrl+] to ask AI` | `Bash active · F7 to browse` |
| Viewer active | `Ben AI Shelf · Viewer active · Esc/F7/q to close shelf · ↑↓/PgUp/PgDn to scroll` | `Viewer active · Esc/F7/q to close` |
| ASCII (`LC_ALL=C`) | ` - ` separators and `Up/Down` in place of the arrows; the words are the same | |

Narrowing order: the note becomes `↓ newer`; keys at the end are left out (the first stays); the first key takes its short form; the title is left out; what remains is cut before the note. `Conversation active`/`ended` and the newer-messages note are kept. Colours (grey, gold), centring and the one-row rule are unchanged.

**2. S7-2.** Cause as in section 6: `show_toast` required `model_dialog_at_line_end_`. The gate moved into the model-confirmation path (`Core::choose_model`), so `show_toast` now needs only what a toast needs (Bash's prompt, not a line start). Both refusals, `too small` and `does not report the cursor`, use it. Minimum height and sizing rules are untouched; F7 is still consumed by Ben.

**Documents changed:** REQUIREMENTS.md SHF-5 (header wording), ARCHITECTURE.md (the mock-up header), this tracker.

**Automated results (2026-12-22, isolated environment, working tree with the corrections):**

| Check | Result |
|---|---|
| Normal build (GCC 15.2) | 0 diagnostics; 1192 of 1192 tests pass (4 new) |
| ASan/UBSan | 0 diagnostics, no sanitizer findings; 1192 of 1192 pass |
| TSan | 0 diagnostics, no sanitizer findings; 1192 of 1192 pass |
| clang-format, all 178 tracked `.cpp`/`.hpp` | clean |
| Skips | the same 12 as in Stage 1 (embedding model and ORT library, Secret Service); no tmux skips |
| Both new behaviour tests fail with the old gate restored | confirmed once, then reverted |

New or changed tests: `ShelfRendering.TheHeadersSayWhatEachKeyDoesAndWhichKeysCloseTheShelf` (wide, narrow, ASCII, state and note, one row at every width 0 to 120), the revised header tests, `ShelfWithBash.TheConfiguredKeysAndHeightAreUsed` (configured keys in the header), `ShelfWithBash.ATerminalBelowTheMinimumHeightSaysSoAndLeavesTheLineAndTheCursorAlone` (real Bash, 9 and 10 rows, fresh session, line and cursor kept, F7 not sent to Bash, 11 rows opens), `ShelfWithBash.ATerminalThatDoesNotReportTheCursorSaysSoWhenTheShelfIsAskedFor`, and `ShelfInTmux.BelowTheMinimumHeightTheFocusKeySaysWhyAndTheLineIsUntouched`. The model-dialog toast tests pass unchanged.

**Not covered by an automated test:** the ASCII header through the live event loop (the unit test covers `header_row` with ASCII text; the event loop's charset is fixed to UTF-8 in the test harness) and real Konsole and VS Code rendering. Both are in the manual retest.

## 7. Outstanding

Nothing outstanding blocks closing S7. See section 8. What remains is documentation and housekeeping, which needs the developer's approval:

- Commit the S7 work (all of it is uncommitted; section 8.5).
- The documentation to correct when S7 closes (section 8.6).

## 8. S7 readiness assessment (2026-12-24)

### 8.1 The finish line

| Criterion | Status | Evidence |
|---|---|---|
| Automated regression and sanitizer testing satisfactory | Met | Normal build, ASan/UBSan and TSan: 0 diagnostics, 1198 of 1198 tests pass in each, no sanitizer findings; clang-format clean over 178 files (section 6, S7-4). Stage 1 (section 1) before the corrections. |
| Essential manual validation passed | Met | Konsole batch 1 (2.0a), VS Code batch 1 (2.0b), the final session (2.0c) and F4 with the real API (2.0d); S7-2, S7-3 and S7-4 each retested by hand after correction; D10 and B1.8/R5 passed 2026-12-24. |
| No known release-blocking crash, hang or data loss | Met | None found. S7-1 (exit status) is neither. |
| No unresolved release-blocking security or credential-handling issue | Met | No finding. F4 confirmed redaction of passwords and URL passwords (including text added in the editor), consent defaults to Cancel, review directory `0700` and file `0600`, directory removed afterwards. The single privacy-adjacent defect found, S7-4, is corrected and manually verified. Never executing AI output was observed in F4 (suggestions and refinements placed, nothing ran). |
| Terminal restoration reliable | Met | Konsole and VS Code batches, B1.3 and similar, and R5 (`exit` and Ctrl+D with the reply-opened shelf visible), all clean. |
| Core AI functionality validated with a real provider | Met | R1, R2, troubleshooting, history Send, Review, follow-up (S7-3) and Start new, all with the real API and synthetic data. |
| Known limitations and deferred defects documented | Met | Section 8.3. |
| Optional test skips understood and recorded | Met | The same 12: 7 embedder and 4 tokenizer tests (need `BEN_EMBEDDING_MODEL_DIR` and `BEN_ORT_LIBRARY`; the embeddings library is not linked into `ben` yet) and 1 credential test (`BEN_TEST_SECRET_SERVICE=1`, to avoid touching a real credential store). |
| No mandatory release-blocking requirement unverified | Met, with accepted residuals | The unverified items are listed in 8.3 with the reason each is accepted. None is a requirement that the agreed release-blocking definition makes mandatory. |

### 8.2 Defects found in S7

| ID | What | Outcome |
|---|---|---|
| S7-1 | Ben exits with status 0 whatever the shell's status | Deferred past S7 (pre-existing, not release-blocking) |
| S7-2 | F7 on a terminal too small for the shelf gave no message | Fixed; confirmed by hand at 9, 10 and 11 rows |
| S7-3 | A follow-up after a history Send made the AI disown its correct reply | Fixed in two steps (the first failed the real-API retest); real-API retest passed. Depends on model behaviour, see 8.3 |
| S7-4 | The first `CONTEXT TO SEND` preview was erased by a redraw | Fixed (one reordering in `Core::apply`); regression test checks the visible screen; confirmed by hand |
| O-1 | Header wording | Done; confirmed in F4 |

### 8.3 Known limitations and deferred items (all non-blocking)

| Item | Why it is accepted |
|---|---|
| S7-1: exit status | Pre-existing; no data loss or security effect; decided to defer until after S7 |
| SHF-1: blank scrollback rows after the shelf closes | Cosmetic; accepted; seen and recorded in Konsole |
| C9 and D9: the real request body is not inspected on the wire | Accepted residual. The automated tests with a recording provider verify the payload, the redaction and that no context is resent. A logging proxy was not approved |
| C5 (no network), C6 (429/5xx), C7 (malformed reply) with the real server | Deferred (need fault injection or an isolated network method). Unit tests cover the messages, the single correction attempt (AIR-9) and that nothing is retried (CLS-5) |
| C4 (a wrong key) and C8 (cancel and exit during a pending request) | Not run by hand. Covered by unit and core tests; low risk. Optional |
| D3 and Ctrl+Z in the Review editor | Covered by automated tests; not separately recorded by hand. Optional |
| Vim geometry: one earlier attempt showed 29 rows in Vim | One unexplained observation, not reproduced on retest. Carry into the macOS validation in S8 |
| S7-3 relies on the model following Ben's note | Verified once with the real API. The note is a fixed instruction, not a guarantee. Watch for a regression when the default model changes |
| Only Konsole and VS Code were tested, on Linux x86_64 | As agreed for S7. macOS and other terminals are S8 work (PLAT-1) |
| G1 to G5 (coverage gaps in section 5) | Accepted. Real-terminal behaviour was covered by the manual batches; no further tests are proposed |
| 12 optional skips | Understood (8.1) |

### 8.4 Mandatory and optional work

Mandatory before S7 is closed: no technical work. Two decisions from the developer:
1. Commit the S7 changes (section 8.5).
2. Approve the documentation consistency updates (section 8.6).

Optional, not recommended before closing: C4 by hand (two minutes), D3 and the editor's Ctrl+Z by hand, fault-injection tests for C5 to C7, a logging proxy for C9 and D9, and an investigation of the one-time Vim geometry observation. Each can follow in S8 or later.

### 8.5 Uncommitted work

Everything from S7 after the four documentation commits (`3add041`, `19e9fb2`, `a691692`, `44bb3b8`) is uncommitted: the header wording, S7-2, S7-3, S7-4, their tests and the documents. Suggested commits, each with its own message, once approved: header wording and S7-2; S7-3 (with TRB-14); S7-4 (with the screen model); the tracker and documents. Nothing has been committed, pushed or merged.

### 8.6 Documentation to update on closing S7 (needs approval; not done)

- ROADMAP.md: row 55 (S7) to done; the "rows 48 to 58" text.
- ARCHITECTURE.md: line about "S0 to S4 done, S5 to S7 planned"; the S6 "Acceptance with the real API (not yet performed)" paragraph, replaced by a summary of D1 to D10 as in section 4.
- README.md and PRODUCT_ROADMAP.md: S7 is no longer "not started".
- REQUIREMENTS.md: the S7 status line.

### 8.7 Recommendation

**Ready to close S7 with documented non-blocking limitations.**

No genuine release blocker remains. Every release-blocking class the developer set (crash, hang, data loss, unintended command execution, history sent without authorization, credential exposure or ineffective redaction, insecure review files, terminal restoration failure, other privacy or security defects) was checked or is covered by tests, and the one defect in that class that was found (S7-4) is corrected and verified by hand. The remaining items are limitations, deferred defects and optional extra checks, listed above.
