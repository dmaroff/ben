#include "ben/shell/chat_settings.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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

std::expected<std::vector<std::string>, std::string> split_editor_command(std::string_view command)
{
    std::vector<std::string> words;
    std::string word;
    bool in_word = false;
    for (std::size_t i = 0; i < command.size(); ++i)
    {
        const char character = command[i];
        if (character == ' ' || character == '\t')
        {
            if (in_word)
            {
                words.push_back(std::move(word));
                word.clear();
                in_word = false;
            }
        }
        else if (character == '\'')
        {
            const std::size_t end = command.find('\'', i + 1);
            if (end == std::string_view::npos)
            {
                return std::unexpected("a single quote is not closed");
            }
            word.append(command.substr(i + 1, end - i - 1));
            in_word = true;
            i = end;
        }
        else if (character == '"')
        {
            bool closed = false;
            for (++i; i < command.size(); ++i)
            {
                if (command[i] == '"')
                {
                    closed = true;
                    break;
                }
                const bool protects =
                    command[i] == '\\' && i + 1 < command.size() && (command[i + 1] == '"' || command[i + 1] == '\\');
                word += protects ? command[++i] : command[i];
            }
            if (!closed)
            {
                return std::unexpected("a double quote is not closed");
            }
            in_word = true;
        }
        else if (character == '\\')
        {
            if (++i == command.size())
            {
                return std::unexpected("a backslash ends the command");
            }
            word += command[i];
            in_word = true;
        }
        else
        {
            word += character;
            in_word = true;
        }
    }
    if (in_word)
    {
        words.push_back(std::move(word));
    }
    if (words.empty() || words.front().empty())
    {
        return std::unexpected("the command names no program");
    }
    return words;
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
