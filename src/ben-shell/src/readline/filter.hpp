// Removes Ben's messages from terminal output, leaving everything else untouched. Private
// to ben-shell.
//
// A message is `ESC ] 7777 ; <payload>` ended by BEL or `ESC \`. Bash prints these to
// send Ben data, such as the current command line, without it appearing on screen. The
// payload must be printable ASCII and no longer than `kMaxMessageLength` bytes including
// the prefix. Anything else that starts like a message (malformed, overlong, or cut off
// by the end of the stream) is passed through unchanged, so no output is ever silently
// lost.
//
// State: `MessageFilter` holds the current position in the message grammar (`state_`) and
// the bytes of any sequence still in progress (`pending_`). Those bytes are held back
// only until the sequence is known to be a message or not.
//
// Bytes are held in `std::string`, which here is a byte buffer, not text: output can be
// anything, including invalid UTF-8.

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell::readline
{

// Largest message accepted, counted from the start of its prefix.
inline constexpr std::size_t kMaxMessageLength = 16 * 1024;

struct FilterOutput
{
    // Output to display: every byte that was not part of a message.
    std::string display;
    // The payload of each complete message, without its prefix or terminator.
    std::vector<std::string> payloads;
    // For each payload, where its message was: the number of bytes of `display` before it.
    // Output before a message was written before it, so this keeps their order.
    std::vector<std::size_t> payload_offsets{};

    bool operator==(const FilterOutput&) const = default;
};

class MessageFilter
{
public:
    // Takes a chunk of output, which can end anywhere, including mid-sequence. Returns the
    // bytes to display and the payloads of any complete messages.
    [[nodiscard]] FilterOutput push(std::string_view chunk);

    // Ends the stream. Returns any unfinished sequence so it can be displayed unchanged.
    [[nodiscard]] std::string finish();

private:
    enum class State
    {
        Normal,
        // Seen ESC; deciding whether a message might follow.
        Escape,
        // Seen part of the message prefix.
        Prefix,
        // Inside the payload.
        Body,
        // Inside the payload, after an ESC that may start the `ESC \` terminator.
        BodyEscape,
    };

    // Processes one byte against the current state.
    void feed(char byte, FilterOutput& output);
    // Whether a message is still within `kMaxMessageLength`.
    [[nodiscard]] bool has_room() const;
    // Displays the held bytes, because the sequence is not a message.
    void abandon(FilterOutput& output);
    // Returns the payload of a finished message.
    void complete(std::size_t terminator_length, FilterOutput& output);

    State state_ = State::Normal;
    // Bytes of the sequence in progress. Kept so they can be displayed unchanged if the
    // sequence turns out not to be a valid message.
    std::string pending_;
};

} // namespace ben::shell::readline
