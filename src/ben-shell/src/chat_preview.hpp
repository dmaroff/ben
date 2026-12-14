// A temporary, local Chat preview (ARCHITECTURE.md, "Execution Capture"). Private to
// ben-shell. No key opens it in a session any more (D-42): the class and its tests are kept
// while D-29 is open. It was shown on the terminal's alternate screen. Enter submits the text as
// a question, which the core passes to a provider on a worker thread: `LocalStandIn`, which
// answers on this machine, or `AnthropicProvider`. The title names the provider, and the
// model when the question is sent to Anthropic, before anything is submitted. Chat stays
// open and editable while it waits, and accepts one question at a time. The Chat Component
// replaces it in Phase 2.
//
// A reply may offer command choices, kept apart from its explanation (AIR-1, AIR-3). They are
// listed below the answer, numbered. Tab moves between the input and the list. In the list,
// Up and Down move the highlight, the number keys jump to a choice, and Enter shows the whole
// command, exactly as it would be placed, scrolled with Up and Down; Enter returns to the
// list. While the list or a command has focus, the input line is hidden and its draft kept.
// The key hints are always shown, wrapped to the screen, and the highlighted choice is kept
// in view. In the input and the list, Page Up and Page Down scroll the conversation without
// changing the highlight or the draft; picking a choice again, Tab into the list, a question
// and a reply bring the view back. Placing is off in this preview (SH-8): nothing is ever
// sent to bash from the list. In the input, number keys are text. Each command is checked as
// a `CommandLine` when the reply arrives; one that fails is listed with the reason, and can
// never be placed (CMD-6).
//
// Its keys come from the core's raw keyboard input, decoded here (a preview deviation from
// D-20). Only text, Backspace, Delete, Tab, Enter, Up, Down, Left, Right, Home, End, Page Up,
// Page Down, Escape and `Ctrl+]` do anything. Other escape sequences are skipped, as are these
// keys with modifiers. In the input, Left, Right, Home and End move the cursor a character at a
// time or to either end, text is inserted at the cursor, Backspace deletes the character before
// it and Delete the one at it. A character is one Unicode code point, and the cursor is always
// between two. The input scrolls sideways to keep the cursor in view. An arrow key starts with the same byte as
// Escape (ESC), so an ESC at the end of a read is the Escape key only if nothing follows
// within `kEscapeTimeout`; a sequence split across reads is still recognized. Inside a
// bracketed paste, ESC is never the Escape key. Text is kept only if it is safe to display:
// control characters, bidirectional formatting and the other characters `CommandLine`
// rejects are dropped, so neither typed nor pasted text can move the cursor or disguise what
// is shown. Inside a bracketed paste, line breaks and tabs become spaces, so a paste never
// submits. Replies are untrusted, and are filtered the same way before they are shown; a
// reply keeps its line breaks as separate lines, and long lines are wrapped to the screen's
// width.
//
// Chat also keeps the conversation as the provider is reminded of it: each question that got
// a reply, with the reply's explanation and commands, kept apart (`ai::Turn`). The core sends
// these earlier turns with each question, within `ai::kMaxHistoryChars`, so the conversation
// goes on (CHAT-2, CHAT-5). A question that got no reply is not kept. The turns hold only what
// the user typed and what the provider answered, never captured shell context. They last for
// the session, in memory: closing Chat, reopening it and changing the model keep them.
//
// `ChatPreview` does no I/O: the core passes it input and replies, and writes what `render`
// returns.

#pragma once

#include "ben/ai.hpp"
#include "ben/shell/command_line.hpp"
#include "readline/activation.hpp"
#include "readline/prompt.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ben::shell
{

// Switches to the alternate screen, saving the cursor. Leaving restores both, so the shell's
// screen and its command line reappear as they were.
inline constexpr std::string_view kEnterScreen = "\x1b[?1049h";
inline constexpr std::string_view kLeaveScreen = "\x1b[?1049l";

// How long after an ESC the rest of a terminal sequence may arrive. A terminal sends a
// sequence in one write, so a split one completes within a few milliseconds; a person takes
// far longer to press another key.
inline constexpr std::chrono::milliseconds kEscapeTimeout{100};

// The alternatives of `ChatAction`.
namespace chat_action
{

// Chat keeps focus. Redraw it.
struct Stay
{
    bool operator==(const Stay&) const = default;
};

// `Ctrl+]` or Escape was pressed: return to the shell. The first `consumed` bytes were
// Chat's; any after them were typed after the key.
struct Close
{
    std::size_t consumed = 0;

    bool operator==(const Close&) const = default;
};

} // namespace chat_action

// What the core does after Chat has handled input.
using ChatAction = std::variant<chat_action::Stay, chat_action::Close>;

class ChatPreview
{
public:
    // Chat for questions answered by `LocalStandIn`.
    ChatPreview() = default;

    // Chat for questions answered by `source`.
    explicit ChatPreview(ai::ReplySource source);

    // Handles keys typed while Chat has focus, read at `now`.
    [[nodiscard]] ChatAction input(std::string_view bytes, readline::Clock::time_point now);

    // When `check_escape_timeout` next has something to do.
    [[nodiscard]] std::optional<readline::Clock::time_point> escape_deadline() const
    {
        return escape_deadline_;
    }

    // Whether a pending ESC has become the Escape key, because nothing followed in time. If
    // so, Chat closes.
    [[nodiscard]] bool check_escape_timeout(readline::Clock::time_point now);

    // The screen: a title, the key hints, then the conversation and the input line, with the
    // terminal's cursor at the input's; or, with a command shown, that command. `cols` and
    // `rows` are the terminal's size. Not `const` only to keep the command's and the input's
    // scroll positions within what fits, which depends on the screen's width.
    [[nodiscard]] std::string render(std::uint16_t cols, std::uint16_t rows);

    // The question submitted since the last call, for the core to send. Only the text the
    // user typed, exactly as shown (CHAT-3).
    [[nodiscard]] std::optional<std::string> take_submitted();

    // The conversation's earlier turns, oldest first, for the core to send with the next
    // question: the most recent that fit within `ai::kMaxHistoryChars`.
    [[nodiscard]] const std::vector<ai::Turn>& history() const
    {
        return history_;
    }

    // Shows the provider's reply, or why there is none, and allows the next question. A
    // reply, with the question it answers, becomes the latest turn of the conversation.
    void show_reply(const ai::ReplyResult& result);
    // Who answers from the next question on, as the title shows it. The conversation stays.
    void set_source(ai::ReplySource source)
    {
        source_ = std::move(source);
    }

private:
    // Reads the private state in the unit tests, as the component's own tests need.
    friend struct ChatPreviewTestAccess;

    // Where the decoder is in an escape sequence.
    enum class Escape
    {
        None,
        // After ESC.
        Started,
        // Inside a control sequence (`ESC [`), until its final byte. `csi_parameter_` holds
        // what its parameters have been so far.
        Csi,
        // After `ESC O`, one more byte.
        Ss3,
    };

    // The parameters of a control sequence, as far as the keys Chat knows need: none, as in
    // Up (`ESC [ A`), or one digit, as in Page Up (`ESC [ 5 ~`) or Delete (`ESC [ 3 ~`).
    struct CsiParameter
    {
        enum class Kind
        {
            None,
            // One digit, in `digit`.
            Digit,
            // Anything else, such as `1;5` for Ctrl+Up. Another key.
            Other,
        };

        Kind kind = Kind::None;
        char digit = 0;
    };

    // What the escape decoder made of a byte.
    enum class Escaped
    {
        // Not part of a sequence.
        No,
        // Part of a sequence that does nothing.
        Skipped,
        Up,
        Down,
        Left,
        Right,
        Home,
        End,
        Delete,
        PageUp,
        PageDown,
    };

    // Which part of Chat takes the keys.
    enum class Focus
    {
        Input,
        Choices,
        // The highlighted choice's whole command.
        Command,
    };

    // Which way Page Up or Page Down scrolls.
    enum class Page
    {
        Up,
        Down,
    };

    // A command the latest reply offers: its label, safe to show, and the command, checked.
    struct Choice
    {
        std::string label;
        std::expected<CommandLine, CommandLineError> command;
    };

    // What the last render showed of the conversation: its first line, how many lines, and
    // of how many.
    struct ConversationView
    {
        std::size_t first = 0;
        std::size_t shown = 0;
        std::size_t total = 0;
    };

    // The keys that work where the focus is.
    [[nodiscard]] std::string_view hints() const;

    // The conversation, the latest reply's choices and the waiting line, as screen lines,
    // and with the list focused, the line of the highlighted choice's label.
    [[nodiscard]] std::pair<std::vector<std::string>, std::optional<std::size_t>> conversation_lines(
        std::size_t cols,
        std::string_view waiting) const;

    // The highlighted choice shown whole: its label, then its command exactly, broken only at
    // the screen's edge, or why it cannot be placed.
    [[nodiscard]] std::vector<std::string> command_lines(std::size_t cols) const;

    // Highlights choice `index`, if there is one, and only while the list has focus. Either
    // way, a key that picks a choice brings the highlighted one back into view.
    void highlight(std::size_t index);

    // Scrolls the conversation by a screen, less one line kept for context, from what the
    // last render showed. Only in the input and the list, and only when the conversation does
    // not fit. `render` stops it at either end.
    void page(Page page);

    // Decodes escape sequences: the arrows, Home and End (`ESC [ A` to `D`, `H` and `F`, or
    // with `ESC O` in application mode), Home and End also as `ESC [ 1 ~`, `7 ~` and `4 ~`,
    // `8 ~`, Delete (`ESC [ 3 ~`), Page Up and Page Down are recognized, and the rest are
    // skipped. Inside a paste, nothing is a key.
    [[nodiscard]] Escaped skip_escape(unsigned char byte);

    // Moves the cursor or deletes a character, for a key decoded in the input.
    void edit(Escaped key);

    // Collects the bytes of one UTF-8 character. Invalid bytes are dropped.
    void insert_byte(unsigned char byte);

    // Adds a character to the input at the cursor, and moves the cursor after it, if it is
    // safe to display and there is room.
    void insert(char32_t character);

    // Deletes the character before the cursor, if there is one.
    void delete_before_cursor();

    void submit();

    void push_line(std::string line);

    // Who answers, and so where a question goes. Shown in the title.
    ai::ReplySource source_;
    // The conversation as shown, one line each: questions and replies, labelled. A reply's
    // further lines follow its first.
    std::vector<std::string> messages_;
    // A question submitted and not yet taken by the core.
    std::optional<std::string> submitted_;
    // The question whose reply is awaited, to keep with that reply.
    std::optional<std::string> asked_;
    // The earlier turns, oldest first. Older turns that no longer fit are dropped as new ones
    // come, so the conversation's memory stays bounded.
    std::vector<ai::Turn> history_;
    // Whether a reply is awaited. Enter does not submit meanwhile.
    bool waiting_ = false;
    // The draft, in UTF-8. Holds only characters `insert` accepted.
    std::string input_;
    // Where the next character goes: a byte offset into `input_`, always at the start of a
    // character or at the end.
    std::size_t cursor_ = 0;
    // The input's first character in view, once the input is wider than the screen. `render`
    // moves it only as far as it must to show the cursor.
    std::size_t input_first_shown_ = 0;
    // The bytes of a UTF-8 character still incomplete.
    std::string partial_;
    Escape escape_ = Escape::None;
    CsiParameter csi_parameter_;
    // When a pending ESC becomes the Escape key, if no more of a sequence arrives first.
    std::optional<readline::Clock::time_point> escape_deadline_;
    // Pastes in Chat's own input. The core follows the whole input separately.
    readline::PasteTracker paste_;
    // The latest reply's choices. A new question clears them.
    std::vector<Choice> choices_;
    Focus focus_ = Focus::Input;
    // The highlighted choice, an index into `choices_`.
    std::size_t highlighted_ = 0;
    // With a command shown, the index of its first screen line in view. `render` keeps it
    // within the command's lines.
    std::size_t command_top_ = 0;
    // The conversation's first line in view, once Page Up or Page Down has moved it. Empty
    // shows the newest lines, or the highlighted choice. Picking a choice, a question and a
    // reply return to that.
    std::optional<std::size_t> page_top_;
    // Page Up and Page Down move from here.
    ConversationView conversation_view_;
};

// `text`, valid UTF-8, split into lines of at most `width` characters, at the last space that
// fits when there is one. `width` must not be zero.
[[nodiscard]] std::vector<std::string> wrap(std::string_view text, std::size_t width);

// `text`, valid UTF-8, split into lines of `width` characters, the last perhaps shorter.
// Nothing is added, dropped or moved, spaces included, so the lines read in order are
// exactly `text`. `width` must not be zero.
[[nodiscard]] std::vector<std::string> split_exact(std::string_view text, std::size_t width);

} // namespace ben::shell
