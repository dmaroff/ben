// What Execution History keeps of a command's output (HIST-6, HIST-9, HIST-17; ARCHITECTURE.md,
// "Output"). Private to ben-shell.
//
// The bytes a command writes to the terminal pass through three stages, each a streaming
// state machine that takes the output in whatever pieces it arrives:
//   1. `OutputSanitizer` turns terminal output into text: escape sequences are removed,
//      carriage return and backspace are applied within a line, other control characters
//      are dropped, bytes that are not UTF-8 become U+FFFD, and nothing written to the
//      alternate screen is kept.
//   2. `TokenRedactor` replaces the session token with a placeholder, wherever the pieces
//      split it. It runs on the sanitized text, so a token pieced together by a removed
//      escape sequence or a carriage return is caught too.
//   3. `BoundedText` keeps the first quarter and the last three quarters of the limit (D-49).
// `CapturedOutput` joins them for one execution. Each stage holds a bounded amount, so a
// command that prints without end cannot make Ben's memory grow without end.
//
// Everything is bytes in `std::string`. The text that leaves the sanitizer is valid UTF-8.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ben::shell
{

// The most characters one line may hold before it is kept as it is. A carriage return can
// then no longer change what was kept. Bounds the sanitizer's memory.
inline constexpr std::size_t kMaxSanitizedLine = 16 * 1024;

class OutputSanitizer
{
public:
    // Appends the text of `bytes`, the next output, to `text`. Text is appended a line at a
    // time, when the line ends or reaches `kMaxSanitizedLine`.
    void push(std::string_view bytes, std::string& text);
    // Ends the output: appends the line still open, and drops an unfinished sequence.
    void finish(std::string& text);
    // Whether the output switched to the alternate screen at any point.
    [[nodiscard]] bool used_alternate_screen() const
    {
        return used_alternate_screen_;
    }

private:
    enum class State
    {
        Text,
        // After ESC.
        Escape,
        // After ESC and one or more intermediate bytes (0x20 to 0x2F), such as `ESC ( B`.
        EscapeIntermediate,
        // A control sequence: ESC [ parameters, intermediates, final byte.
        Csi,
        // An OSC, DCS, APC, PM or SOS string, up to its terminator.
        String,
        // An ESC inside a string, which may start the terminator `ESC \`.
        StringEscape,
    };

    void feed(unsigned char byte, std::string& text);
    // Decodes UTF-8 one byte at a time. A byte that cannot continue a character ends it as one
    // U+FFFD, and is then read on its own, as `to_utf8_lossy` does.
    void decode(unsigned char byte, std::string& text);
    void character(char32_t c, std::string& text);
    void end_sequence();
    void end_control_sequence(unsigned char final_byte);
    void commit_line(std::string& text);

    State state_ = State::Text;
    // An OSC string also ends at BEL; the others only at `ESC \`.
    bool string_is_osc_ = false;
    // A control sequence's parameter and intermediate bytes, up to a small limit, to
    // recognize the alternate screen's modes.
    std::string csi_;
    bool csi_overflow_ = false;
    bool alternate_screen_ = false;
    bool used_alternate_screen_ = false;
    // The UTF-8 character being decoded: its value so far, the continuation bytes still to
    // come, and the range the next one must lie in (RFC 3629: no overlong forms, surrogates or
    // values above U+10FFFF).
    char32_t partial_ = 0;
    int remaining_ = 0;
    unsigned char next_low_ = 0x80;
    unsigned char next_high_ = 0xBF;
    // The line being written, and the column the next character goes to.
    std::u32string line_;
    std::size_t column_ = 0;
};

// Replaces every occurrence of a token in streamed text, matched without regard to the case of
// ASCII letters, with `kRedactedToken`.
inline constexpr std::string_view kRedactedToken = "[session token]";

class TokenRedactor
{
public:
    // `token` must not be empty.
    explicit TokenRedactor(std::string token);
    // Appends `text`, redacted, to `out`. Holds back an end of `text` that could be the start
    // of a token, at most one byte less than the token.
    void push(std::string_view text, std::string& out);
    // Appends what was held back.
    void finish(std::string& out);

private:
    std::string token_;
    std::string held_;
};

// The size of an execution's output that Execution History keeps (HIST-4, D-49).
inline constexpr std::size_t kMaxExecutionOutput = std::size_t{1024} * 1024;
// A cut moves to a line boundary when one lies within this distance (D-49).
inline constexpr std::size_t kLineBoundarySearch = 1024;

// Keeps the first quarter of `limit` and the last three quarters of everything after it. If the
// whole text fits in `limit`, it is kept whole; otherwise the two parts are joined by a line
// saying how many bytes were left out, and the result fits in `limit`.
class BoundedText
{
public:
    explicit BoundedText(std::size_t limit = kMaxExecutionOutput);
    void push(std::string_view text);
    // The text kept, and whether anything was left out.
    struct Result
    {
        std::string text;
        bool truncated = false;
    };
    [[nodiscard]] Result take();

private:
    std::size_t head_limit_;
    std::size_t tail_limit_;
    std::string head_;
    // Set once text has gone past the head, which then takes nothing more.
    bool head_done_ = false;
    // Holds at least the last `tail_limit_` bytes after the head, and at most twice that.
    std::string tail_;
    std::uint64_t total_ = 0;
};

// One execution's output, from the bytes written to the terminal to the text kept.
class CapturedOutput
{
public:
    // `token`: the session token, never kept in the output.
    explicit CapturedOutput(std::string token, std::size_t limit = kMaxExecutionOutput);
    void push(std::string_view bytes);

    struct Result
    {
        std::string text;
        bool truncated = false;
        // The bytes the command wrote, before anything was removed or cut.
        std::uint64_t original_size = 0;
        bool used_alternate_screen = false;
    };
    // Ends the output.
    [[nodiscard]] Result finish();

private:
    OutputSanitizer sanitizer_;
    TokenRedactor redactor_;
    BoundedText bounded_;
    std::uint64_t original_size_ = 0;
    // Reused between pushes.
    std::string sanitized_;
    std::string redacted_;
};

} // namespace ben::shell
