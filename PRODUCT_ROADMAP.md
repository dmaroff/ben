# Ben product roadmap

Ben helps people work in their own shell. People decide what runs and what shell context is shared. [ROADMAP.md](ROADMAP.md) tracks the nine engineering phases and their implementation status.

Ben is in early development on Linux. Today it runs Bash inside Ben. The first launch in a terminal runs Ben Setup, which is complete: choose Anthropic, enter your API key, pick a model from those your key may use, and test it before anything is saved. The settings commands work too: `ben get`, `ben set` and `ben --help`, with the API key in the operating system's credential store. A preview of the chat, turned on with `BEN_CHAT_PREVIEW=1`, answers general questions and shows suggested commands without placing them. The rest of the milestones below are planned.

| Product milestone | What users gain | Engineering phases |
|---|---|---|
| Ben Setup (complete) | A guided first run: provider, hidden API key entry, a model chosen from those the key may use with the cheapest highlighted, and a test request before anything is saved. | Configuration, started early from 9 |
| Shell foundation | Prompt-aware shell integration, support for vi bindings and private session storage. | 1 |
| Chat and general questions | Keyboard-driven chat within the terminal and AI answers to general questions without shell context. | 2–3 |
| Command suggestions | Preview a suggestion and place it at the prompt for editing and manual execution. | 4 |
| Local history and contextual help | Bounded local command and output history, review and redaction, then explicit authorization for each request that shares shell context. | 5–7 |
| Scripts and preferences | Review and approve private script files, then choose when to run them. Configure supported preferences through `~/.config/ben/settings.toml`. | 8–9 |

Later platform milestones include native zsh integration on macOS and Windows support through ConPTY. Windows shell choice and platform-specific private storage remain open. macOS needs a newer Bash than the system one.
