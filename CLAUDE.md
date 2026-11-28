# ben — Project Instructions

## Development Philosophy
This project serves two purposes: building a useful application and learning the Rust programming language.

The developer has extensive experience with C#, object-oriented design, distributed systems, and software architecture, but is new to Rust.

Development must be incremental, deliberate, and educational.

## Development Rules
- Do not generate large amounts of code at once.
- Do not create files or directories without prior approval.
- Do not introduce dependencies without discussing their purpose.
- Explain proposed architectural decisions before implementation.
- Implement one small, clearly defined task at a time.
- Stop after each approved task and allow the developer to review and understand the implementation.
- Do not automatically proceed to subsequent tasks.
- Avoid premature abstractions and unnecessary complexity.
- Prefer the Rust standard library when practical.

## Coding Standards
- Follow idiomatic Rust conventions.
- Use four-space indentation.
- Use meaningful, descriptive names.
- Favor readability, maintainability, and explicitness.
- Avoid unnecessary third-party dependencies.
- Use rustfmt and Clippy.
- Introduce unit tests incrementally.

## Learning Expectations
When introducing unfamiliar Rust concepts, briefly explain:

- What the construct does.
- Why it is appropriate.
- How ownership and borrowing apply, where relevant.
- How it compares to C#, when useful.

Assume the developer understands software engineering principles. Focus explanations on Rust-specific concepts rather than basic programming principles.

## Workflow
1. Discuss the objective.
2. Propose a small implementation step.
3. Identify the files and dependencies affected.
4. Wait for developer approval.
5. Implement only the approved changes.
6. Verify compilation and relevant tests.
7. Explain the implementation and stop.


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
The application's purpose, vision, and core
requirements are maintained in README.md.

Read README.md to understand the product vision
before proposing architectural changes or
implementing new functionality.