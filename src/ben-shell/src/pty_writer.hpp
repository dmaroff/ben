// The only way to send bytes to bash. Private to ben-shell.
//
// Writing to bash can block: the terminal holds only about 17 KB of unread input, and a
// running program may not read it. So `send` only queues the bytes, and a thread of the
// writer's own writes them, in the order they were sent. A blocked write then stalls that
// thread alone, and the core keeps displaying output.
//
// The core owns the single `PtyWriter`, so it is the single writer: nothing else holds the
// queue or writes to the PTY. Move-only. The queue is on the heap, so the thread's reference
// to it stays valid when the writer moves; a moved-from writer sends nothing.
//
// The thread stops when bash's input fails (bash is gone), or when the writer is destroyed,
// even in the middle of a blocked write. Bytes still queued then are dropped: bash has
// exited, or is about to be stopped.

#pragma once

#include "event_queue.hpp"
#include "io_error.hpp"
#include "stop_signal.hpp"

#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace ben::shell
{

class PtyWriter
{
public:
    // Starts writing to `descriptor`, which must be non-blocking and outlive the writer.
    [[nodiscard]] static std::expected<PtyWriter, IoError> start(int descriptor);

    PtyWriter(const PtyWriter&) = delete;
    PtyWriter& operator=(const PtyWriter&) = delete;
    PtyWriter(PtyWriter&&) noexcept = default;
    PtyWriter& operator=(PtyWriter&&) = delete;
    ~PtyWriter();

    // Queues `bytes` for bash, without waiting for them to be written. Returns false once
    // bash's input has failed, or the writer is stopping.
    bool send(std::string_view bytes);

private:
    explicit PtyWriter(StopSignal stop) : stop_(std::move(stop))
    {
    }

    StopSignal stop_;
    std::unique_ptr<Queue<std::string>> queue_ = std::make_unique<Queue<std::string>>(std::nullopt);
    // Declared last, so it is destroyed first: it never runs after the members it uses.
    std::jthread thread_;
};

} // namespace ben::shell
