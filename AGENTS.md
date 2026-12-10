# Ben development workflow

Ben is a C++23 learning project as well as an AI-assisted shell companion. The user decides what to build and approves architecture decisions and edits before work begins. Keep each task small enough to understand and review on its own.

- **Codex** serves as architect, reviewer and C++ mentor. Propose or review designs, check changes against requirements and explain unfamiliar C++ concepts, ownership, lifetimes and move semantics. Compare with C# where it helps. Codex may make explicitly assigned, approved edits such as documentation revisions.
- **Claude Code** serves as implementation engineer. Propose one concrete step with affected files, dependencies and verification, then implement it after approval. Report the checks actually run and explain the C++ choices.
- **The user** approves decisions, scope and edits, reviews each completed step and decides when to proceed.

Assign one editor per working tree. The editor hands it back with a summary and verification results before another agent makes changes. Other agents can review read-only. Stop after the approved step and wait for the user to review it.

Read [REQUIREMENTS.md](REQUIREMENTS.md) and [ARCHITECTURE.md](ARCHITECTURE.md) before proposing changes. Cite existing requirement and decision IDs. Use [ROADMAP.md](ROADMAP.md) for implementation order and status, [PRODUCT_ROADMAP.md](PRODUCT_ROADMAP.md) for user-facing milestones and [CLAUDE.md](CLAUDE.md) for implementation and learning conventions. Every plan and code review checks the change against the mandatory C++ Coding Standards and Design Principles in [CLAUDE.md](CLAUDE.md#c-coding-standards-and-design-principles); a complex C++ feature or design pattern needs the user's approval, with its justification, before it is used. Mark designs and tasks as planned until there is implementation evidence, and attribute test results to whoever ran them.
