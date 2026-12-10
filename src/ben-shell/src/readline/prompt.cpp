#include "readline/prompt.hpp"

namespace ben::shell::readline
{

namespace
{

// Marks the start of a bracketed paste, sent by the terminal around pasted text.
constexpr std::string_view kPasteStart = "\x1b[200~";
// Marks the end of a bracketed paste.
constexpr std::string_view kPasteEnd = "\x1b[201~";

} // namespace

std::optional<ShellMessage> parse_shell_message(const AuthenticatedPayload& payload)
{
    if (payload.fields() == "prompt")
    {
        return ShellMessage::Prompt;
    }
    if (payload.fields() == "start")
    {
        return ShellMessage::Start;
    }
    return std::nullopt;
}

PromptState state_after(ShellMessage message)
{
    return message == ShellMessage::Prompt ? PromptState::AtPrompt : PromptState::Executing;
}

void PasteTracker::observe(std::string_view bytes)
{
    for (const char byte : bytes)
    {
        partial_.push_back(byte);
        if (partial_ == kPasteStart)
        {
            in_paste_ = true;
            partial_.clear();
        }
        else if (partial_ == kPasteEnd)
        {
            in_paste_ = false;
            partial_.clear();
        }
        else if (!kPasteStart.starts_with(partial_) && !kPasteEnd.starts_with(partial_))
        {
            // Not a marker. A marker starts with ESC, so an ESC may begin the next one.
            partial_.clear();
            if (byte == '\x1b')
            {
                partial_.push_back(byte);
            }
        }
    }
}

} // namespace ben::shell::readline
