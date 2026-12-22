#include "troubleshooting.hpp"

#include "suggestions.hpp"

#include <format>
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
    // in their place, so that nothing moves when the selection does.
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
    line.text += "   Tab/←/→ selects · Enter confirms · Esc cancels";
    return line;
}

std::string context_size(std::size_t bytes)
{
    constexpr std::size_t kKiB = 1024;
    return bytes < kKiB ? std::format("{} bytes", bytes) : std::format("{} KiB", (bytes + kKiB - 1) / kKiB);
}

std::string context_detail(
    std::string_view notice,
    bool edited,
    std::size_t bytes,
    std::size_t redactions,
    std::size_t removed_characters)
{
    if (!notice.empty())
    {
        return std::string(notice);
    }
    if (!edited)
    {
        return {};
    }
    if (redactions == 0 && removed_characters == 0)
    {
        return "edited, " + context_size(bytes);
    }
    // What Ben changed in what the user wrote, in few words: the line is not wide.
    std::string detail = "edited";
    if (redactions > 0)
    {
        detail += std::format("; {} {} hidden", redactions, redactions == 1 ? "secret" : "secrets");
    }
    if (removed_characters > 0)
    {
        detail += std::format("; {} chars removed", removed_characters);
    }
    return detail;
}

ChoiceLine context_choice_line(
    const ContextChoice& choice,
    std::size_t executions,
    std::size_t bytes,
    bool viewing,
    std::string_view detail)
{
    if (viewing)
    {
        return ChoiceLine{.text = "Reading the context to send: nothing is sent. Esc returns to the choice"};
    }
    using Option = ContextChoice::Option;
    ChoiceLine line{.text = "History: "};
    const auto add = [&](Option option, std::string_view name, bool last)
    {
        const bool selected = choice.selected == option;
        const std::size_t begin = line.text.size();
        line.text += selected ? "[" : " ";
        line.text += name;
        line.text += selected ? "]" : " ";
        if (selected)
        {
            line.selected_begin = begin;
            line.selected_end = line.text.size();
        }
        if (!last)
        {
            line.text += "  ";
        }
    };
    add(Option::Send, "Send", false);
    add(Option::Review, "Review", false);
    add(Option::Cancel, "Cancel", true);
    if (!detail.empty())
    {
        line.text += std::format("   {}   Tab/←/→ selects · Enter confirms · Esc cancels", detail);
        return line;
    }
    line.text += std::format(
        "   {} {}, {}   Tab/←/→ selects · Enter confirms · Esc cancels", executions,
        executions == 1 ? "command" : "commands", context_size(bytes));
    return line;
}

void TroubleshootingSession::answered(ai::TroubleshootingTurn turn)
{
    turns_.push_back(std::move(turn));
}

} // namespace ben::shell
