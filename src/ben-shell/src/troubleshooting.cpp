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

ChoiceLine choice_line(const ConversationChoice& choice)
{
    // The selected option has brackets, so that it shows without colour; the other has blanks
    // in their place, so that nothing moves when Tab is pressed.
    const std::string continuing = choice.start_new ? " Continue " : "[Continue]";
    const std::string starting = choice.start_new ? "[Start new]" : " Start new ";
    ChoiceLine line{.text = "Conversation: "};
    const std::size_t continue_at = line.text.size();
    line.text += continuing;
    line.text += "  ";
    const std::size_t start_at = line.text.size();
    line.text += starting;
    line.selected_begin = choice.start_new ? start_at : continue_at;
    line.selected_end = line.selected_begin + (choice.start_new ? starting.size() : continuing.size());
    line.text += "   Tab switches, Enter confirms, Esc cancels";
    return line;
}

void TroubleshootingSession::answered(ai::TroubleshootingTurn turn)
{
    turns_.push_back(std::move(turn));
}

} // namespace ben::shell
