// A thread-safe queue of values, with an optional capacity and an explicit end. Private to
// ben-shell.
//
// Producers `push`, one consumer `pop`s. With a capacity, `push` waits while the queue is
// full, so a producer that is faster than the consumer is held back instead of using more
// and more memory. Without one, `push` never waits.
//
// `close` ends the queue: every waiting `push` returns at once, later ones fail, and `pop`
// returns the values still queued, then reports the end. This is how Ben shuts its threads
// down: once the queue is closed, no producer can stay blocked on it.
//
// A template, because the same queue carries events to the core and byte strings to the PTY
// writer. Its only requirement on `T` is that it can be moved.

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>

namespace ben::shell
{

// How a `pop` ended.
enum class PopStatus
{
    // A value was taken.
    Value,
    // The deadline passed first.
    TimedOut,
    // The queue is closed, and empty.
    Closed,
};

template <typename T> class Queue
{
public:
    // A queue holding at most `capacity` values, or any number without one.
    explicit Queue(std::optional<std::size_t> capacity) : capacity_(capacity)
    {
    }

    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;

    // Adds `value`, waiting while the queue is full. Returns false, dropping the value, if
    // the queue is closed.
    bool push(T value)
    {
        std::unique_lock lock(mutex_);
        not_full_.wait(lock,
                       [this]
                       {
                           return closed_ || !capacity_ || values_.size() < *capacity_;
                       });
        if (closed_)
        {
            return false;
        }
        values_.push_back(std::move(value));
        not_empty_.notify_one();
        return true;
    }

    // Takes the oldest value into `value`, waiting for one until `deadline`, or without a
    // limit if there is none.
    PopStatus pop(T& value, std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt)
    {
        std::unique_lock lock(mutex_);
        const auto ready = [this]
        {
            return closed_ || !values_.empty();
        };
        if (deadline)
        {
            if (!not_empty_.wait_until(lock, *deadline, ready))
            {
                return PopStatus::TimedOut;
            }
        }
        else
        {
            not_empty_.wait(lock, ready);
        }
        if (values_.empty())
        {
            return PopStatus::Closed;
        }
        value = std::move(values_.front());
        values_.pop_front();
        not_full_.notify_one();
        return PopStatus::Value;
    }

    // Ends the queue. Safe to call more than once.
    void close()
    {
        const std::scoped_lock lock(mutex_);
        closed_ = true;
        not_full_.notify_all();
        not_empty_.notify_all();
    }

private:
    const std::optional<std::size_t> capacity_;
    std::mutex mutex_;
    std::condition_variable not_full_;
    std::condition_variable not_empty_;
    std::deque<T> values_;
    bool closed_ = false;
};

} // namespace ben::shell
