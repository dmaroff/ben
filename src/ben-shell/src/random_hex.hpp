// Random bytes from the operating system's secure random number generator, as lowercase
// hex. Private to ben-shell.

#pragma once

#include "io_error.hpp"

#include <cstddef>
#include <expected>
#include <string>

namespace ben::shell
{

// `byte_count` random bytes as `2 * byte_count` lowercase hex characters. Fails only if
// the system cannot supply random bytes.
[[nodiscard]] std::expected<std::string, IoError> random_hex(std::size_t byte_count);

} // namespace ben::shell
