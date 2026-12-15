// The bash line message: what bash sends Ben after a read or replace key press. It holds
// the request number of the command that caused it, the command line, and the cursor
// position. Private to ben-shell.
//
// `BashLineMessage` is plain data. `parse_bash_line_message` accepts only an
// `AuthenticatedPayload`, so output that imitates a message without the session token can
// never become a `BashLineMessage`.

#pragma once

#include "session_token.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ben::shell::readline
{

// The command line and cursor, as bash sends them. The cursor is a byte offset.
struct BashLineMessage
{
    std::uint64_t request = 0;
    std::string line;
    std::size_t cursor = 0;

    bool operator==(const BashLineMessage&) const = default;
};

// Parses the fields `request=<n>;line=<hex>;point=<cursor>` that follow the token.
// Returns nothing if they are malformed, including when the line is not valid UTF-8.
[[nodiscard]] std::optional<BashLineMessage> parse_bash_line_message(const AuthenticatedPayload& payload);

// What bash did with a placement (SUG-9), as its reply says.
enum class PlacementResult
{
    // The line now holds the command, with the cursor at its end.
    Placed,
    // The request number had already been served.
    Used,
    // The request was malformed.
    Invalid,
    // The request had expired.
    Expired,
    // Input was queued behind the key.
    Typing,
    // The line was not the text Ben expected.
    Changed,
};

// Readline's editing mode when bash handled a placement.
enum class EditingMode
{
    Emacs,
    Vi,
};

// Bash's reply to a placement:
// `placement;request=<n>;outcome=<o>;mode=<emacs|vi>;line=<hex>;point=<n>`, with the line as
// bash leaves it and its cursor as a byte offset.
struct PlacementMessage
{
    std::uint64_t request = 0;
    PlacementResult result = PlacementResult::Invalid;
    EditingMode mode = EditingMode::Emacs;
    // The line's bytes, not checked as UTF-8: they may be anything bash's line held.
    std::string line;
    std::size_t cursor = 0;

    bool operator==(const PlacementMessage&) const = default;
};

// Parses a placement reply's fields after the token. Returns nothing if they are malformed.
[[nodiscard]] std::optional<PlacementMessage> parse_placement_message(const AuthenticatedPayload& payload);

// The Bash version that the integration script reports once, when it starts:
// `version=<value>` after the token, where the value is `$BASH_VERSION` of the Bash inside
// Ben (FP-3). Returns the value, unchecked, or nothing if the fields are not a version
// report or the value is empty. `ai::MachineFingerprint` checks the value.
[[nodiscard]] std::optional<std::string> parse_bash_version_message(const AuthenticatedPayload& payload);

// The bytes a line's hex encoding holds, decoded as `parse_bash_line_message` decodes them,
// but not checked as UTF-8: they may be anything bash's line held. Nothing if the text is
// not an encoding.
[[nodiscard]] std::optional<std::string> decode_hex_bytes(std::string_view hex);

// Takes the field `<key>=<value>` from the front of `rest`, with the `;` after it, and returns
// its value. Nothing if `rest` does not start with that key. Shared by the message parsers.
[[nodiscard]] std::optional<std::string_view> take_field(std::string_view& rest, std::string_view key);

// A decimal number with an optional leading `+`, such as `42` or `+42`, that fits in 64
// bits. Returns nothing for anything else, including an empty string. Shared by the
// message parsers.
[[nodiscard]] std::optional<std::uint64_t> parse_decimal(std::string_view text);

} // namespace ben::shell::readline
