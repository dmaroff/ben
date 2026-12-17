#include "troubleshooting.hpp"

#include "suggestions.hpp"

#include <utility>

namespace ben::shell
{

Route route_submission(const Submission& submission)
{
    if (submission.line.empty())
    {
        return route::Recall{};
    }
    if (submission.conversation_active)
    {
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
