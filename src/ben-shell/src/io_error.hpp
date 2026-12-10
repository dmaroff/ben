// A failed system operation: its error code, for callers that act on the kind of failure,
// and the message shown to the user. Private to ben-shell.

#pragma once

#include <cerrno>
#include <string>
#include <system_error>

namespace ben::shell
{

struct IoError
{
    std::error_code code;
    // What the user is told, for example `File exists (os error 17)`.
    std::string message;
};

// The error `errno_value` from the operating system, described as
// `<system description> (os error <number>)`.
[[nodiscard]] inline IoError os_error(int errno_value)
{
    const std::error_code code(errno_value, std::system_category());
    return IoError{
        .code = code,
        .message = code.message() + " (os error " + std::to_string(errno_value) + ")",
    };
}

// The current `errno`, described as above.
[[nodiscard]] inline IoError last_os_error()
{
    return os_error(errno);
}

} // namespace ben::shell
