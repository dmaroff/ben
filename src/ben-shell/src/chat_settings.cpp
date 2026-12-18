#include "ben/shell/chat_settings.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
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

namespace
{

char ascii_lower(char character)
{
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

} // namespace

std::optional<AiShortcut> ai_shortcut_from_name(std::string_view text)
{
    // Lower case, without the spaces next to a `+`. Any other space stays, so the text then
    // matches no name: ` F5` and `Ctrl+Sp ace` are not shortcuts.
    std::string compact;
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == ' ')
        {
            const std::size_t before = text.find_last_not_of(' ', index);
            const std::size_t after = text.find_first_not_of(' ', index);
            if ((before != std::string_view::npos && text[before] == '+') ||
                (after != std::string_view::npos && text[after] == '+'))
            {
                continue;
            }
        }
        compact.push_back(ascii_lower(text[index]));
    }
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        if (std::ranges::equal(key.name, compact, {}, ascii_lower))
        {
            return key.shortcut;
        }
    }
    return std::nullopt;
}

std::string ai_shortcut_names()
{
    std::string names;
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        if (!names.empty())
        {
            names += ", ";
        }
        names += key.name;
    }
    return names;
}

std::ostream& operator<<(std::ostream& stream, AiShortcut shortcut)
{
    return stream << ai_shortcut_key(shortcut).name;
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
