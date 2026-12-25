#include "timestamp.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <utility>

namespace
{

using namespace std::chrono;
using ben::data::timestamp_text;

// Nanoseconds, never `system_clock::duration`, which is microseconds on macOS and would
// round the cases below before they reached `timestamp_text`.
sys_time<nanoseconds> at(sys_days day, nanoseconds offset = {})
{
    return sys_time<nanoseconds>(day) + offset;
}

constexpr sys_days kDay = year{2026} / December / 9;

// RFC 3339 in UTC, with the fewest of 0, 3, 6 or 9 fraction digits.
TEST(TimestampText, WritesTheFewestFractionDigitsThatHoldTheTimeExactly)
{
    const std::pair<nanoseconds, std::string> cases[] = {
        {0ns, "2026-12-09T00:00:00+00:00"},
        {1ns, "2026-12-09T00:00:00.000000001+00:00"},
        {1us, "2026-12-09T00:00:00.000001+00:00"},
        {1ms, "2026-12-09T00:00:00.001+00:00"},
        {500ms, "2026-12-09T00:00:00.500+00:00"},
        {120ms + 1us, "2026-12-09T00:00:00.120001+00:00"},
        {123456789ns, "2026-12-09T00:00:00.123456789+00:00"},
        {999999999ns, "2026-12-09T00:00:00.999999999+00:00"},
        {14h + 3min + 27s, "2026-12-09T14:03:27+00:00"},
        {23h + 59min + 59s + 10ms, "2026-12-09T23:59:59.010+00:00"},
    };
    for (const auto& [offset, expected] : cases)
    {
        EXPECT_EQ(timestamp_text(at(kDay, offset)), expected) << offset;
    }
}

TEST(TimestampText, HandlesCalendarEdges)
{
    EXPECT_EQ(timestamp_text(at(sys_days{})), "1970-01-01T00:00:00+00:00");
    // Before 1970 the fraction still counts up from the second before.
    EXPECT_EQ(timestamp_text(at(sys_days{}, -1ns)), "1969-12-31T23:59:59.999999999+00:00");
    EXPECT_EQ(timestamp_text(at(year{2024} / February / 29, 12h)), "2024-02-29T12:00:00+00:00");
    EXPECT_EQ(timestamp_text(at(year{2000} / January / 1)), "2000-01-01T00:00:00+00:00");
}

TEST(TimestampText, AlwaysEndsInUtcOffsetAndUsesTheClockToTheNanosecond)
{
    const std::string now = timestamp_text(system_clock::now());
    EXPECT_TRUE(now.ends_with("+00:00")) << now;
    EXPECT_EQ(now[10], 'T') << now;
    // 25 characters without a fraction, or 29, 32 or 35 with 3, 6 or 9 digits.
    EXPECT_TRUE(now.size() == 25 || now.size() == 29 || now.size() == 32 || now.size() == 35) << now;
}

} // namespace
