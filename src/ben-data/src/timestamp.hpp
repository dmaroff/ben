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
[[nodiscard]] std::string timestamp_text(std::chrono::system_clock::time_point value);

} // namespace ben::data
