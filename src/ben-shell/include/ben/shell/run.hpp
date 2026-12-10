// Starts the shell session: bash in a pseudo-terminal inside the user's terminal, with Ben's
// readline integration, until bash exits.

#pragma once

#include "ben/shell/chat_settings.hpp"

#include <expected>
#include <string>

namespace ben::shell
{

// Checks bash's version, starts bash with the integration script in a private session
// directory, puts the terminal in raw mode and relays keys and output until bash exits or a
// SIGTERM or SIGHUP stops it. Then restores the terminal and prints `Exiting Ben...`. The
// error is the message for the user; the terminal is restored and bash stopped on every
// path.
//
// `settings` are checked before bash starts (CFG-1). The Chat preview is not implemented
// yet, so they only decide what bash inherits.
[[nodiscard]] std::expected<void, std::string> run(const ChatSettings& settings);

} // namespace ben::shell
