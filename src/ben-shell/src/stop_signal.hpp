// A one-way "stop now" flag that a thread blocked in `poll` can wait on, next to the
// descriptors it reads. Private to ben-shell.
//
// Each of Ben's threads waits in `poll` for its input and for this signal, so the thread
// that owns it can stop it at any time, even while it waits for input that may never come.
// The signal is a Linux eventfd, or on macOS, which has none, a pipe: raising it makes the
// descriptor readable, and it stays readable, so every later wait returns at once. Nothing
// ever reads from it.

#pragma once

#include "file_descriptor.hpp"
#include "io_error.hpp"

#include <expected>

namespace ben::shell
{

class StopSignal
{
public:
    [[nodiscard]] static std::expected<StopSignal, IoError> create();

    // Asks the waiting thread to stop. Safe to call from any thread, more than once.
    void raise() const;

    // Whether `raise` has been called.
    [[nodiscard]] bool is_raised() const;

    // The descriptor to `poll` for `POLLIN`. Owned by this object.
    [[nodiscard]] int descriptor() const
    {
        return descriptor_.get();
    }

private:
    StopSignal(FileDescriptor descriptor, FileDescriptor raise_end)
        : descriptor_(std::move(descriptor)), raise_end_(std::move(raise_end))
    {
    }

    FileDescriptor descriptor_;
    // The pipe's write end on macOS. None on Linux, where `raise` writes to `descriptor_`.
    FileDescriptor raise_end_;
};

} // namespace ben::shell
