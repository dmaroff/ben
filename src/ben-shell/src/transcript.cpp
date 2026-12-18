#include "transcript.hpp"

#include <algorithm>
#include <utility>

namespace ben::shell
{

std::uint64_t Transcript::submit(std::string request)
{
    const std::uint64_t id = next_id_++;
    exchanges_.push_back(Exchange{.id = id, .request = std::move(request), .outcome = Thinking{}});
    while (exchanges_.size() > limit_)
    {
        exchanges_.pop_front();
        removed_earlier_ = true;
    }
    return id;
}

bool Transcript::resolve(std::uint64_t id, Outcome outcome)
{
    const auto found = std::ranges::find(exchanges_, id, &Exchange::id);
    if (found == exchanges_.end() || !std::holds_alternative<Thinking>(found->outcome))
    {
        return false;
    }
    found->outcome = std::move(outcome);
    return true;
}

} // namespace ben::shell
