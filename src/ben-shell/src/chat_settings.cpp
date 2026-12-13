#include "ben/shell/chat_settings.hpp"

#include <ostream>
#include <utility>

namespace ben::shell
{

std::ostream& operator<<(std::ostream& stream, ChatProvider provider)
{
    switch (provider)
    {
        case ChatProvider::Anthropic:
            return stream << "Anthropic";
        case ChatProvider::Local:
            return stream << "Local";
    }
    std::unreachable();
}

std::ostream& operator<<(std::ostream& stream, AiShortcut shortcut)
{
    switch (shortcut)
    {
        case AiShortcut::CtrlSpace:
            return stream << "Ctrl+Space";
        case AiShortcut::AltEnter:
            return stream << "Alt+Enter";
    }
    std::unreachable();
}

std::ostream& operator<<(std::ostream& stream, const ChatSettings& settings)
{
    // Model IDs are checked before they are saved, so quoting them needs no escaping.
    stream << "ChatSettings { provider: " << settings.provider << ", model: \"" << settings.model << "\", api_key: ";
    if (settings.api_key)
    {
        stream << *settings.api_key;
    }
    else
    {
        stream << "none";
    }
    return stream << " }";
}

} // namespace ben::shell
