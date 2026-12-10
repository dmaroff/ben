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

std::ostream& operator<<(std::ostream& stream, const ChatSettings& settings)
{
    // Model IDs are checked before they are saved, so quoting them needs no escaping.
    return stream << "ChatSettings { provider: " << settings.provider << ", model: \"" << settings.model
                  << "\", api_key: " << settings.api_key << " }";
}

} // namespace ben::shell
