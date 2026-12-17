#include "troubleshooting.hpp"

#include "suggestions.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ben::shell
{

bool is_end_word(std::string_view line)
{
    constexpr std::string_view kBlanks = " \t";
    const std::size_t first = line.find_first_not_of(kBlanks);
    if (first == std::string_view::npos)
    {
        return false;
    }
    line = line.substr(first, line.find_last_not_of(kBlanks) - first + 1);
    if (line.starts_with('/'))
    {
        line.remove_prefix(1);
    }
    constexpr std::array<std::string_view, 3> kWords{"goodbye", "exit", "end"};
    return std::ranges::any_of(
        kWords,
        [line](std::string_view word)
        {
            return std::ranges::equal(
                line, word,
                [](char left, char right)
                {
                    return (left >= 'A' && left <= 'Z' ? static_cast<char>(left - 'A' + 'a') : left) == right;
                });
        });
}

Route route_submission(const Submission& submission)
{
    if (submission.line.empty())
    {
        return route::Recall{};
    }
    if (submission.conversation_active)
    {
        if (is_end_word(submission.line))
        {
            return route::EndConversation{};
        }
        if (submission.from_shelf || (submission.step && correction_of(submission.line, *submission.step)))
        {
            return route::FollowUp{};
        }
    }
    if (submission.command)
    {
        if (std::optional<std::string> correction = correction_of(submission.line, *submission.command))
        {
            return route::Refinement{.correction = std::move(*correction)};
        }
    }
    return route::Classify{};
}

void TroubleshootingSession::answered(ai::TroubleshootingTurn turn)
{
    turns_.push_back(std::move(turn));
}

} // namespace ben::shell
