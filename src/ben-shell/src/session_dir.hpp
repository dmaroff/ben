// The private session directory (TMP-1, TMP-6). Private to ben-shell.
//
// `SessionDir` owns a directory that only the current user can read, created with mode
// `0700` under the system temporary directory. Its name ends in random characters, so it
// cannot be predicted, and it is always created new. It holds the integration script, the
// named pipe that carries commands to bash and, until bash reads it, the session token
// file. Destroying the `SessionDir` removes the directory and everything in it.
//
// Move-only: two owners would both remove the directory. A moved-from `SessionDir` owns
// nothing and removes nothing.

#pragma once

#include "io_error.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace ben::shell
{

class SessionDir
{
public:
    // Creates a new directory named `ben-<process ID>-<32 random hex characters>` in the
    // temporary directory (`TMPDIR`, or `/tmp`). The process ID is there for finding
    // abandoned directories later (TMP-8); the random part, generated separately from the
    // session token, makes the name unpredictable.
    [[nodiscard]] static std::expected<SessionDir, IoError> create();

    // Creates the directory `name` in `parent`. It must not exist: an existing directory,
    // or a link to one, is never reused, so nobody else can choose where Ben's files go.
    [[nodiscard]] static std::expected<SessionDir, IoError> create_in(const std::filesystem::path& parent,
                                                                      std::string_view name);

    SessionDir(const SessionDir&) = delete;
    SessionDir& operator=(const SessionDir&) = delete;
    SessionDir(SessionDir&& other) noexcept;
    SessionDir& operator=(SessionDir&& other) noexcept;
    ~SessionDir();

    // Creates a new file that only the owner can read or write (`0600`), writes `contents`
    // to it, and returns its path. Fails if the file already exists, so it never writes
    // into a file, or through a link, that someone else put there. If writing fails, the
    // file is removed.
    [[nodiscard]] std::expected<std::filesystem::path, IoError> create_private_file(std::string_view name,
                                                                                    std::string_view contents) const;

    // Creates the named pipe `commands.fifo` (`0600`) and returns its path.
    [[nodiscard]] std::expected<std::filesystem::path, IoError> create_pipe() const;

    [[nodiscard]] const std::filesystem::path& path() const
    {
        return path_;
    }

private:
    explicit SessionDir(std::filesystem::path path) : path_(std::move(path))
    {
    }

    // Removes the directory and its contents, if this object owns one.
    void remove();

    std::filesystem::path path_;
};

} // namespace ben::shell
