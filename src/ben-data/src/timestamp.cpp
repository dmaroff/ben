#include "timestamp.hpp"

#include <format>

namespace ben::data
{

std::string timestamp_text(std::chrono::system_clock::time_point value)
{
    using namespace std::chrono;
    // `floor`, so a time before 1970 still has a fraction from 0 to 999999999.
    const sys_time<nanoseconds> instant = time_point_cast<nanoseconds>(value);
    const sys_seconds seconds = floor<std::chrono::seconds>(instant);
    const auto nanos = (instant - seconds).count();

    std::string fraction;
    if (nanos % 1'000'000'000 == 0)
    {
        fraction = "";
    }
    else if (nanos % 1'000'000 == 0)
    {
        fraction = std::format(".{:03}", nanos / 1'000'000);
    }
    else if (nanos % 1'000 == 0)
    {
        fraction = std::format(".{:06}", nanos / 1'000);
    }
    else
    {
        fraction = std::format(".{:09}", nanos);
    }
    return std::format("{:%Y-%m-%dT%H:%M:%S}{}+00:00", seconds, fraction);
}

} // namespace ben::data
