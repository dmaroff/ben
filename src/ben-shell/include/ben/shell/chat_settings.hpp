// What Ben was set up with, read before bash starts (CFG-1): who answers, the model, the API
// key from the OS credential store, the AI shortcut, and the colour of Ben's prompt mark.
//
// Plain data. `run` chooses the session's provider from them.

#pragma once

#include "ben/ai.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ben::shell
{

// Who answers requests made with the AI shortcut.
enum class ChatProvider
{
    // Anthropic's Messages API: the default once Ben is set up.
    Anthropic,
    // The local stand-in, an explicit choice for testing. Nothing is sent.
    Local,
};

// The keys that may send the Bash line for command generation (`ai-shortcut`, CFG-10, D-42).
// The list is fixed: each key was measured in xterm, Konsole, `tmux` and `screen`, arrives
// in one read, sends no `CR`, `LF` or other byte that could submit the line in any keymap,
// and differs from every other key Ben acts on. `kAiShortcuts` describes each one.
enum class AiShortcut
{
    // `0x1D`, which Ctrl+5 also sends. The default written into new settings files.
    CtrlBracket,
    // NUL, which Ctrl+2 and Ctrl+@ also send.
    CtrlSpace,
    // `0x1E`, which Ctrl+6 also sends.
    CtrlCaret,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
};

// One supported AI shortcut.
struct AiShortcutKey
{
    AiShortcut shortcut;
    // As the settings file, `ben set` and the menu spell it.
    std::string_view name;
    // What the terminal sends: Ben recognizes exactly these bytes, in one read.
    std::string_view bytes;
    // The same key in readline's notation, for bash's binding (`bind -x`).
    std::string_view readline;
};

// Every supported AI shortcut, in the order the menu shows them: the one source of the
// names, the bytes and the bindings. F1, F10, F11 and F12 are left out because terminals
// and desktops commonly take them (help, the menu bar, full screen, drop-down terminals);
// Alt+Enter because its `ESC CR` runs the line in vi modes if it reaches bash; Ctrl+\ because
// it sends SIGQUIT to a running program; Ctrl+_ because it is readline's undo; Alt with a
// letter because readline binds most of them and vi modes take `ESC` and the letter apart.
inline constexpr std::array kAiShortcuts = {
    AiShortcutKey{.shortcut = AiShortcut::CtrlBracket, .name = "Ctrl+]", .bytes = "\x1d", .readline = "\\C-]"},
    AiShortcutKey{
        .shortcut = AiShortcut::CtrlSpace,
        .name = "Ctrl+Space",
        .bytes = std::string_view("\0", 1),
        .readline = "\\C-@"},
    AiShortcutKey{.shortcut = AiShortcut::CtrlCaret, .name = "Ctrl+^", .bytes = "\x1e", .readline = "\\C-^"},
    AiShortcutKey{.shortcut = AiShortcut::F2, .name = "F2", .bytes = "\x1bOQ", .readline = "\\eOQ"},
    AiShortcutKey{.shortcut = AiShortcut::F3, .name = "F3", .bytes = "\x1bOR", .readline = "\\eOR"},
    AiShortcutKey{.shortcut = AiShortcut::F4, .name = "F4", .bytes = "\x1bOS", .readline = "\\eOS"},
    AiShortcutKey{.shortcut = AiShortcut::F5, .name = "F5", .bytes = "\x1b[15~", .readline = "\\e[15~"},
    AiShortcutKey{.shortcut = AiShortcut::F6, .name = "F6", .bytes = "\x1b[17~", .readline = "\\e[17~"},
    AiShortcutKey{.shortcut = AiShortcut::F7, .name = "F7", .bytes = "\x1b[18~", .readline = "\\e[18~"},
    AiShortcutKey{.shortcut = AiShortcut::F8, .name = "F8", .bytes = "\x1b[19~", .readline = "\\e[19~"},
    AiShortcutKey{.shortcut = AiShortcut::F9, .name = "F9", .bytes = "\x1b[20~", .readline = "\\e[20~"},
};

// The AI shortcut of a new settings file and of `ben set ai-shortcut`'s first choice.
inline constexpr AiShortcut kDefaultAiShortcut = AiShortcut::CtrlBracket;

// The entry of `kAiShortcuts` for `shortcut`.
[[nodiscard]] constexpr const AiShortcutKey& ai_shortcut_key(AiShortcut shortcut)
{
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        if (key.shortcut == shortcut)
        {
            return key;
        }
    }
    std::unreachable();
}

// The shortcut `text` names: a name from `kAiShortcuts`, compared without regard to case,
// with optional spaces around `+`, so `ctrl + space` is Ctrl+Space. Nothing for any other
// text.
[[nodiscard]] std::optional<AiShortcut> ai_shortcut_from_name(std::string_view text);

// The names of every supported shortcut, for messages: `Ctrl+], Ctrl+Space, ..., F9`.
[[nodiscard]] std::string ai_shortcut_names();

// A colour: red, green and blue, 0 to 255 each.
struct Rgb
{
    std::uint8_t red = 0;
    std::uint8_t green = 0;
    std::uint8_t blue = 0;

    bool operator==(const Rgb&) const = default;
};

// The colour of Ben's prompt mark when the settings file sets none: `#788A9B`.
inline constexpr Rgb kDefaultHintColor{.red = 0x78, .green = 0x8A, .blue = 0x9B};

// The colour of the shelf's separator while it has focus when the settings file sets none:
// `#C5A344`, a muted amber.
inline constexpr Rgb kDefaultShelfFocusColor{.red = 0xC5, .green = 0xA3, .blue = 0x44};

// The AI shelf's settings (CFG-11 to CFG-13): the key that moves the focus, the key that
// closes the shelf while it has focus, and the shelf's height in rows, its separator
// and header included.
inline constexpr AiShortcut kDefaultFocusShortcut = AiShortcut::F7;
inline constexpr char kDefaultShelfDismissKey = 'q';
inline constexpr std::uint16_t kDefaultShelfRows = 22;

// The most answered exchanges a troubleshooting conversation holds unless `conversation-limit`
// says otherwise, and the most it may say (CFG-14).
inline constexpr std::size_t kDefaultConversationLimit = 100;
inline constexpr std::size_t kMaxConversationLimit = 1000;
inline constexpr std::uint16_t kMinShelfRows = 3;

// Whether `shortcut` may be the focus shortcut (D-60).
[[nodiscard]] constexpr bool is_focus_shortcut(AiShortcut shortcut)
{
    return shortcut == AiShortcut::F2 || shortcut == AiShortcut::F3 || shortcut == AiShortcut::F4 ||
           shortcut == AiShortcut::F7 || shortcut == AiShortcut::F8 || shortcut == AiShortcut::F9 ||
           shortcut == AiShortcut::CtrlCaret;
}

// `command-insert-delay-ms`: how long each character of a placed command takes to appear, 0
// for all of it at once.
inline constexpr std::chrono::milliseconds kDefaultCommandInsertDelay{15};
inline constexpr std::chrono::milliseconds kMaxCommandInsertDelay{1000};

// The words of an editor command line: the program, then its arguments. Ben starts the program itself and
// never gives the text to a shell, so nothing in it is evaluated. Blanks separate words. Single quotes
// keep everything between them. Inside double quotes a backslash only protects `"` and `\`. Outside
// quotes a backslash protects the next character. Every other character, `$`, a backtick, `~`, `;`, `|`,
// `*` and the rest, is an ordinary character of its word. An unclosed quote, a backslash at the end or no
// word at all is an error.
[[nodiscard]] std::expected<std::vector<std::string>, std::string> split_editor_command(std::string_view command);

struct ChatSettings
{
    ChatProvider provider;
    std::string model;
    // Empty for the local stand-in, which sends nothing.
    std::optional<ben::ai::ApiKey> api_key;
    // The colour of the mark Ben puts in front of the prompt (`[appearance] hint_color`).
    Rgb hint_color = kDefaultHintColor;
    // Read from the settings file, where it is required (D-39). The initializer only keeps
    // the aggregate complete: no setting is ever filled in from it.
    AiShortcut ai_shortcut = kDefaultAiShortcut;
    // The colour of the AI shelf's separator while the shelf has focus
    // (`[appearance] shelf_focus_color`).
    Rgb shelf_focus_color = kDefaultShelfFocusColor;
    // `focus-shortcut`, `shelf-dismiss-key` and `shelf-height`.
    AiShortcut focus_shortcut = kDefaultFocusShortcut;
    char shelf_dismiss_key = kDefaultShelfDismissKey;
    std::uint16_t shelf_height = kDefaultShelfRows;
    // `conversation-limit`.
    std::size_t conversation_limit = kDefaultConversationLimit;
    // `command-insert-delay-ms`.
    std::chrono::milliseconds command_insert_delay = kDefaultCommandInsertDelay;
    // `review-editor`: the editor command Review uses before `$VISUAL`, `$EDITOR`, `nano` and `vi`.
    std::optional<std::string> review_editor{};
};

// `Anthropic` or `Local`.
std::ostream& operator<<(std::ostream& stream, ChatProvider provider);

// The shortcut's name, as the settings file spells it.
std::ostream& operator<<(std::ostream& stream, AiShortcut shortcut);

// The settings for diagnostics, with the key hidden:
// `ChatSettings { provider: Anthropic, model: "claude-haiku-5-5", api_key: ApiKey(hidden) }`,
// or `api_key: none` without a key.
std::ostream& operator<<(std::ostream& stream, const ChatSettings& settings);

} // namespace ben::shell
