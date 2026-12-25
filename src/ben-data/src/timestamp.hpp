// How ben-data stores a point in time. Private to ben-data.

#pragma once

#include <chrono>
#include <string>

namespace ben::data
{

// `value` as RFC 3339 text in UTC, for example
// `2026-12-09T14:03:27.123456789+00:00`. The fraction has no digits when the nanoseconds
// are zero, and otherwise 3, 6 or 9, the fewest that hold it exactly.
//
// Stored timestamps vary in length, so code that needs time order uses sequence numbers or
// row ids, never the order of this text.
//
// It takes nanoseconds whatever the clock's own precision: `system_clock::time_point` is
// nanoseconds with libstdc++ (Linux) and microseconds with libc++ (macOS), and converts to
// this type without loss on both.
[[nodiscard]] std::string timestamp_text(std::chrono::sys_time<std::chrono::nanoseconds> value);

} // namespace ben::data
