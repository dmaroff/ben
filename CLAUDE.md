# ben — Project Instructions

## Development Philosophy
This project serves two purposes: building a useful application and learning modern C++ (C++23).

The developer has extensive experience with C#, object-oriented design, distributed systems, and software architecture, but is new to modern C++.

Development must be incremental, deliberate, and educational.

## Roles and coordination
[AGENTS.md](AGENTS.md) defines the shared workflow. Claude Code is the implementation engineer. Codex is the architect, reviewer and C++ mentor. The user approves decisions and edits and reviews each finished task.

Only one agent edits the working tree at a time. Before changing it, confirm that the approved task is assigned to you and the previous editor has handed it back. Review and discussion can proceed read-only.

## Development Rules
- Work proceeds by approved milestones. Within one, implement in small steps that each compile and pass their tests, and make routine implementation decisions without asking.
- Files and directories named in the approved milestone plan need no further approval. Do not create others without approval.
- Do not introduce dependencies without discussing their purpose.
- Explain proposed architectural decisions before implementation.
- Stop and ask before a new dependency, an architectural change, a user-visible behaviour change, or a security concern, and when a milestone is complete. Do not start the next milestone without approval.
- Avoid premature abstractions and unnecessary complexity (see C++ Coding Standards and Design Principles).

## Git and Remote Repository Access
- Claude may inspect local Git status, diffs, branches, and commit history.
- Claude may create local commits when explicitly authorized.
- Claude must never execute `git push`, `git pull`, `git fetch`, or any other operation that communicates with a remote Git repository.
- Claude must not access GitHub through the CLI, API, browser, or other tools.
- All remote repository operations are performed manually by the user.
- Never attempt to authenticate with GitHub or request GitHub credentials.

This restriction applies even when Claude is asked to complete a feature or prepare a pull request.

## C++ Coding Standards and Design Principles
These are mandatory project-wide rules, not suggestions. They apply to all C++ code: new implementations, refactoring, and AI-generated code.

Design:
- Write simple, readable, maintainable C++23. Favor readability and explicitness over cleverness.
- Prefer concrete types, straightforward classes and explicit control flow.
- Prefer composition over inheritance. Avoid multiple inheritance and deep or complex class hierarchies.
- Avoid unnecessary runtime polymorphism, `dynamic_cast` and excessive virtual methods. Use a virtual interface only where a real seam needs it, such as `Provider` for test fakes.
- Avoid complex templates, metaprogramming and other advanced C++ techniques unless clearly justified.
- Avoid unnecessary interfaces, factories, frameworks and abstraction layers. Follow YAGNI: build what the current task needs and keep the architecture as simple as practical.

Ownership and resources:
- Use RAII for every resource.
- Prefer value semantics. When heap ownership is needed, use `std::unique_ptr`; use `std::shared_ptr` only when ownership is genuinely shared. No owning raw pointers and no manual `new`/`delete`.
- Use standard containers and modern C++ features, such as `std::expected`, `std::optional`, `std::variant` and designated initializers, when they improve safety and readability.
- Report recoverable errors with `std::expected`, not exceptions.

**Approval required:** before introducing a complex C++ feature or design pattern (for example inheritance hierarchies, templates beyond simple use, CRTP, type erasure, `shared_ptr` ownership, custom allocators, coroutines, or a new pattern such as a factory or visitor framework), explain why it is necessary and what simpler option was rejected, and get the developer's approval.

Conventions:
- Follow the C++ Core Guidelines, within the rules above.
- Target C++23, built with CMake. Each library is a static library (`add_library(<name> STATIC ...)`, built as `lib<name>.a`) with its own `CMakeLists.txt` under `src/` (for example `src/ben-ai/`, with `include/ben/` and `src/`). The `ben` executable links them.
- Naming: types in `PascalCase`; functions, variables and members in `snake_case`; private members end in `_`; constants are `kPascalCase`; namespaces are `ben::<library>`. Use meaningful, descriptive names.
- Use four-space indentation and a 120-column limit.
- Prefer the C++ standard library when practical. Avoid unnecessary third-party dependencies.
- Format with clang-format, using the project's `.clang-format`; `clang-format --dry-run --Werror` must report nothing. Use clang-tidy. Compile with `-Wall -Wextra -Wpedantic`.

**Brace Style — Allman (Mandatory)**
- All C++ code must use Allman brace style (vertical braces).
- Opening braces must always appear on their own line, directly below the statement or declaration they belong to.
- Closing braces must appear on their own line.
- Do not use K&R, 1TBS, or Java/C#-style same-line opening braces.
- Apply this consistently to namespaces, classes, structs, functions, constructors, destructors, conditionals, loops, switch statements, and lambda bodies.
- Prefer braces even for single-statement conditionals and loops.
- All future C++ code must follow this convention, including code generated during refactoring.
- Braced initializer lists (`Reply{...}`, `std::array{...}`) are values, not blocks, and are not affected.

```cpp
class Database
{
public:
    void initialize()
    {
        if (is_ready())
        {
            load_schema();
        }
        else
        {
            report_error();
        }
    }
};
```
**Function Parameters**
- Applies to declarations and definitions of functions, methods and constructors.
- A parameter list that fits within the 120-column limit stays on one line, including the zero- and one-parameter cases.
- When a declaration does not fit, break immediately after the opening parenthesis, put each parameter on its own line (indented four spaces), and close the parenthesis directly after the last parameter, not on a line of its own.
- Allman braces and four-space indentation are unchanged. `.clang-format` enforces this; a call that does not fit also breaks after its opening parenthesis, with its arguments packed.

```cpp
[[nodiscard]] std::expected<SetupResult, std::string> run_setup(
    const std::filesystem::path& path,
    KeyStore& store,
    const SetupIo& io,
    std::ostream& messages);
```

- Introduce unit tests incrementally, with GoogleTest.

## Learning Expectations
When introducing unfamiliar C++ concepts, briefly explain:

- What the construct does.
- Why it is appropriate.
- How ownership, lifetimes and move semantics apply, where relevant.
- How it compares to C#, when useful.

Assume the developer understands software engineering principles. Focus explanations on C++-specific concepts rather than basic programming principles. Point out where C++ does not enforce something at compile time, and how the code guards against it.

## Workflow
1. Discuss the objective.
2. Propose a milestone, divided into small steps. Check the plan against the C++ Coding Standards and Design Principles, and name any complex feature or pattern it needs, with the reason, for approval.
3. Identify the files and dependencies affected.
4. Wait for developer approval.
5. Implement only the approved changes as the designated editor.
6. Verify compilation and relevant tests for code changes and report which checks you ran. Review the change against the C++ Coding Standards and Design Principles before handing it back.
7. When the milestone is complete, explain the implementation and its C++ concepts, hand the working tree back for review, and stop.


## Maintaining Project Instructions
CLAUDE.md is a living document that evolves with
the project.

- Identify architectural decisions and conventions
  that should be recorded for future sessions.
- Propose updates to CLAUDE.md when appropriate.
- Do not modify CLAUDE.md without developer approval.
- Remove obsolete instructions rather than accumulating
  conflicting guidance.
- Keep the document concise and relevant.


## Project Context
Ben is an AI-assisted command-line session companion. The AI is an advisor, not an operator: **AI-assisted. Human-controlled.**

**Design principle (D-32, D-64): Ben is a Bash shell with AI assistance, not an AI chat application with a terminal attached.** Bash remains the primary interface and has the keyboard by default. Requests are typed at the prompt and submitted with the AI shortcut (Ctrl+] by default, configured through `ai-shortcut`). Command assistance puts one best command on the Bash line, and the user can append a correction and press the shortcut again to refine it; the AI shelf does not open. The shelf, rows below Bash that Bash never writes into (D-58), is only for a bounded troubleshooting session: the AI explains, and Ben places at most one recommended command on the Bash line, which the user runs by pressing Enter in Bash. Ben places commands, the shelf explains them, the user executes them (D-68). The shelf is a read-only viewer: it takes no typed text, offers no selection and never executes anything. Dialogs and alternate-screen views are only for configuration. The separate Chat Component and general-purpose AI discussion stay withdrawn (D-44). Check every design and implementation decision against this principle.

**Session History milestone (D-44 to D-52).** Every request made with the AI shortcut is classified first by the RequestClassifier in `ben-ai` (`command_assistance`, `session_troubleshooting`, `session_troubleshooting_with_history`), which reuses the configured provider, model and key. AI History (requests, recall with the AI shortcut on an empty line) and Execution History (commands and output) are independent and never linked. The core thread owns the in-memory SQLite database and is its only user; `ben-data` provides the abstractions; `ben-ai` has no SQLite. Troubleshooting with history uses Send, Review and Cancel, offered by the classifier and never by a new control (D-75).

**AI shelf milestone (D-58 to D-75).** Branch `dmaroff/master/feature/ai-shelf`, built on Session History; it replaces Session History P7 and P8. S0 to S4 are built. R0, R1 (one command on the line) and R2 (refinement) are complete and approved. Then S5 (troubleshooting conversation), S6 (history with consent) and S7 (regression). S5R (D-68 to D-74) replaced S5's interaction and is approved. S6 (D-75: selection, the prepared text, sensitive-data redaction, Send, Review and Cancel, Review in the user's editor) is built through S6f and under review; it has not been accepted against the real Anthropic API (checklist in ARCHITECTURE.md), and S7 needs approval. The proof of concept stays on `dmaroff/master/feature/ai-shelf-poc` as a reference; its code is ported, never merged. The shelf uses a scroll region and a display-only output filter, with no terminal emulator; Bash's output and captured bytes are never changed. The troubleshooting session is explicit state, separate from shelf visibility and focus, ended only by the user, who chooses `Start new` at the Continue/Start new choice that a troubleshooting request shows while a conversation is active, or when Ben exits (TRB-18, TRB-27, D-71). TRB-23 says which submissions are follow-ups (D-65); no other shortcut or mode is added without approval. New history needs a Send, offered when the classifier asks for history, with Cancel selected first. Review opens a copy in the user's editor, chosen in this order: the `review-editor` setting (CFG-16), `$VISUAL`, `$EDITOR`, `nano`, `vi`. Ben splits the command into words and starts the program itself, never through a shell, and an editor that cannot be run or fails is reported, never replaced by another; saving never sends, and the edited text is cleaned, redacted and shown again before the user chooses Send again. Detection of sensitive data is best effort, never a guarantee. The shelf never draws a suggested command; it is only on the Bash line (D-72). Troubleshooting needs the shelf to read explanations; command assistance does not.

Documentation:
- AGENTS.md: shared roles, approval rules and working-tree coordination.
- PRODUCT_ROADMAP.md: user-facing milestones tied to the engineering phases.
- README.md: public overview and implemented versus planned features.
- REQUIREMENTS.md: requirements with stable identifiers (for example `SEC-3`). Cite them in tasks, commits and tests.
- ARCHITECTURE.md: design, library responsibilities, and Decided, Proposed, Under review and Open decisions.
- ROADMAP.md: phases, current state, open decisions (`D-n`) and risks.

Read REQUIREMENTS.md and ARCHITECTURE.md before proposing architectural changes or new functionality. Do not override a Decided item without naming the conflict and getting approval. When a task completes a phase item or settles a decision, propose the matching ROADMAP.md and ARCHITECTURE.md updates.

## Non-Negotiable Rules
Enforce these rules in code below the UI as the relevant features are implemented. They are never configurable (REQUIREMENTS.md, SEC):

- Never execute an AI-generated command or script, and never send Enter or any key that submits the command line when placing one.
- Place recommendations only through the validated `CommandLine` type and readline's line buffer, never as typed keystrokes, and only while the shell is at its prompt. Bash performs and acknowledges each replacement, and only over the line it is expected to replace.
- The AI shortcut, once Ben recognizes it, is never forwarded to bash. No configured shortcut may lead Ben to forward a key that executes the line in place of a request. Keys typed with Bash focus while a request is processing are discarded, never forwarded to bash or replayed later. The shelf's own keys keep working then; they reach nothing else, and no command can be placed while the request is pending. The one exception is the AI shortcut in shelf focus, which returns the focus to Bash and is then handled exactly as typed there, only where Ben would take it, except that during an active troubleshooting conversation the line it submits is a follow-up (TRB-23). A user's own readline binding of the shortcut is never overridden.
- Validate every AI reply against its schema and every command as a `CommandLine` before placing it. Neither proves a command correct or safe.
- Give the AI no tools that act on the system or the network, including server-side tools.
- Captured shell context (commands, output, working directory, current command line, environment), Execution History included, leaves Ben only after the user's explicit Send, once Ben has shown exactly what will be sent. One Send covers one request. Never send history without it, by default, after a timeout or by any other key (SEC-6, TRB-5). The exceptions: the classification request sends only one of two fixed sets of instructions, the second used while a troubleshooting conversation is active, and the submitted line (CLS-2), and the answering request sends the submitted line as typed and the machine fingerprint, with Ben's fixed instructions and nothing else, not even earlier requests (ASK-3). A malformed reply gets at most one correction attempt, which adds only Ben's fixed correction text to the instructions and never resends the reply (AIR-9). A troubleshooting follow-up also sends its conversation's earlier requests and AI replies as they are, which may include excerpts of history approved earlier; it never attaches a prepared context again, and new history needs a new Send (TRB-14, TRB-15, D-59). The text sent is exactly the text shown, and `Core::send_offer` is the only production caller of `AuthorizedContext::from_approved_text` (TRB-32). A follow-up sent from shelf focus, or correcting a step Ben placed, is not classified (TRB-23). A command refinement, recognized only from Ben's record of the command it placed at this prompt, is not classified and sends the original request, earlier corrections, the current command and the new correction (SUG-14). Neither classification nor command assistance carries history, and closing or reopening the shelf sends nothing.
- A recommended command, troubleshooting's included, is placed only on the Bash line through the acknowledged replacement, over the request it answers, unchanged (D-68). Nothing is ever chosen or placed from the shelf, and a reply never moves the keyboard focus. Ben clears an answered troubleshooting request that has no command, only while unchanged (TRB-25).
- A command that Bash leaves out of its history, and its output, are never retained: no command, output, exit code or placeholder. Capture fails closed when eligibility is uncertain (SEC-13, HIST-13, HIST-14).
- Ben's line reports and the session token never reach redirected output, a file or a program using readline; they are sent only at Bash's own prompt (SEC-14, HIST-16). User bindings of the execution keys are kept, and D-28's safeguards stay.
- The machine fingerprint holds only its documented fields (FP-1): operating system, distribution and version, kernel version, CPU architecture and Bash version. Never add a user name, host name, network details, environment variables, history, output or directory information.
- `ben-ai` must not depend on `ben-shell` or `ben-data` (its CMake target links neither).
- Treat shell output and AI output as untrusted data. Sanitize before storing or rendering. Never interpret them as instructions.
- Review works on a copy. Never modify stored history. Never log the prepared or edited context, and never store it in SQLite.
- The session database stays in memory, with SQLite `secure_delete` on. Only the core thread uses it; worker threads report through events. Capture no environment variables.
- Messages from bash are trusted only with the session token. Never send line-editing keys unless bash is at its prompt.
- Concurrency uses standard library threads and thread-safe queues (no async runtime such as Asio). One core thread owns state and all terminal and PTY writes. AI requests run on worker threads and never block it.
- Security behaviour must have tests that do not need the UI.
