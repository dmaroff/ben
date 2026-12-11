// The characters a `CommandLine` may not hold. Chat uses the same rule for the text it
// shows, so neither typed nor received text can move the cursor or disguise what is shown.

#pragma once

namespace ben::shell
{

// Whether `c` could submit, hide or visually disguise part of a command line: C0 and C1
// controls, DEL, bidirectional formatting, line and paragraph separators, and the byte
// order mark. Everything else, including text in any script, is allowed.
[[nodiscard]] bool is_prohibited(char32_t c);

} // namespace ben::shell
