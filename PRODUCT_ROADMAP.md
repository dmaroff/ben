# Ben product roadmap

Ben is an intelligent Bash shell, not a conversational AI application wrapped around Bash. It helps people build commands without leaving the Bash command line, and people decide what runs. [ROADMAP.md](ROADMAP.md) tracks the engineering phases, including the Session History milestone, and their implementation status.

Ben is in early development on Linux. Today it runs Bash inside Ben. The first launch in a terminal runs Ben Setup, which is complete: choose Anthropic, enter your API key, pick a model from those your key may use, and test it before anything is saved. The settings commands work too: `ben get`, `ben set` and `ben --help`, with the API key in the operating system's credential store. An earlier preview of a separate chat screen is to be removed: Ben has no conversations. Ben's direction is command generation on the Bash line: type a plain-language request at the prompt, press Ctrl+] (or another key you choose), and a recommended command appears on that line, ready to edit or run. The rest of the milestones below are planned.

| Product milestone | What users gain | Engineering phases |
|---|---|---|
| Ben Setup (complete) | A guided first run: provider, hidden API key entry, a model chosen from those the key may use with the cheapest highlighted, and a test request before anything is saved. | Configuration, started early from 9 |
| Shell foundation | Prompt-aware shell integration, support for vi bindings and private session storage. | 1 |
| Commands from plain words | Type a request at the Bash prompt and press Ctrl+], the AI shortcut; `ben set ai-shortcut` offers other keys in a menu. It stays on the line while Ben shows `Thinking, please wait...`, and nothing typed meanwhile reaches the shell. Only the line and a small, documented description of the system (OS, distribution, kernel, architecture, Bash version) are sent, and each request stands alone. | 2 |
| Suggestions on the command line | The best command replaces the request on the editable line, never run. `Suggestion 1 of 3 · Ctrl+↑/↓ to cycle` beneath the prompt, Ctrl+Up and Ctrl+Down for the ranked alternatives, and Enter to run the one you choose. The AI shortcut switches between the request and the command chosen without asking again; Up and Down keep browsing history. | 4 |
| Session history | `Ctrl+]` on an empty line brings back earlier requests, with `Ctrl+Up` and `Ctrl+Down`. Each request is classified first, from the line alone. Ask why something failed: Ben prepares your recent commands and their output, shows exactly what would be sent, and sends it only when you choose Send, after Review if you like, or Cancel. Commands Bash leaves out of its history are never kept. | Session History (P0 to P8) |
| Preferences | Configure keys and other supported preferences through `~/.config/ben/settings.toml`. | 9 |
| Deferred | Script recommendations, only in a form that keeps Bash first. The Chat screen and conversations are withdrawn. | 8 |

Later platform milestones include native zsh integration on macOS and Windows support through ConPTY. Windows shell choice and platform-specific private storage remain open. macOS needs a newer Bash than the system one.
