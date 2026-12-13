#include "ben/ai.hpp"

#include <array>
#include <condition_variable>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <mutex>
#include <ostream>
#include <thread>

namespace ben::ai
{

namespace
{

// The UTF-8 encoding of every Unicode White_Space character, the set `trim` removes.
constexpr std::array<std::string_view, 25> kWhitespace = {
    "\t",           "\n",           "\v",           "\f",           "\r",           " ",
    "\xC2\x85",     "\xC2\xA0",     "\xE1\x9A\x80", "\xE2\x80\x80", "\xE2\x80\x81", "\xE2\x80\x82",
    "\xE2\x80\x83", "\xE2\x80\x84", "\xE2\x80\x85", "\xE2\x80\x86", "\xE2\x80\x87", "\xE2\x80\x88",
    "\xE2\x80\x89", "\xE2\x80\x8A", "\xE2\x80\xA8", "\xE2\x80\xA9", "\xE2\x80\xAF", "\xE2\x81\x9F",
    "\xE3\x80\x80",
};

// The whitespace character `text` starts with, or ends with, if any.
std::string_view leading_space(std::string_view text)
{
    for (std::string_view space : kWhitespace)
    {
        if (text.starts_with(space))
        {
            return space;
        }
    }
    return {};
}

std::string_view trailing_space(std::string_view text)
{
    for (std::string_view space : kWhitespace)
    {
        if (text.ends_with(space))
        {
            return space;
        }
    }
    return {};
}

bool is_model_id_character(char character)
{
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '-' || character == '.' || character == '_';
}

} // namespace

std::string_view trim(std::string_view text)
{
    // A UTF-8 encoding cannot start or end inside another character's, so matching whole
    // encodings at either end finds only real characters.
    for (std::string_view space = leading_space(text); !space.empty(); space = leading_space(text))
    {
        text.remove_prefix(space.size());
    }
    for (std::string_view space = trailing_space(text); !space.empty(); space = trailing_space(text))
    {
        text.remove_suffix(space.size());
    }
    return text;
}

bool is_valid_utf8(std::string_view text)
{
    std::size_t index = 0;
    while (index < text.size())
    {
        const auto byte = [&](std::size_t offset)
        {
            return static_cast<unsigned char>(text[index + offset]);
        };
        const unsigned char lead = byte(0);
        std::size_t size = 0;
        unsigned char low = 0x80;
        unsigned char high = 0xBF;
        if (lead < 0x80)
        {
            size = 1;
        }
        else if (lead >= 0xC2 && lead <= 0xDF)
        {
            size = 2;
        }
        else if (lead >= 0xE0 && lead <= 0xEF)
        {
            size = 3;
            // E0 would be overlong below A0; ED above 9F would be a surrogate.
            low = lead == 0xE0 ? 0xA0 : 0x80;
            high = lead == 0xED ? 0x9F : 0xBF;
        }
        else if (lead >= 0xF0 && lead <= 0xF4)
        {
            size = 4;
            // F0 would be overlong below 90; F4 above 8F would be past U+10FFFF.
            low = lead == 0xF0 ? 0x90 : 0x80;
            high = lead == 0xF4 ? 0x8F : 0xBF;
        }
        else
        {
            return false;
        }
        if (text.size() - index < size)
        {
            return false;
        }
        for (std::size_t offset = 1; offset < size; ++offset)
        {
            const unsigned char continuation = byte(offset);
            const unsigned char minimum = offset == 1 ? low : 0x80;
            const unsigned char maximum = offset == 1 ? high : 0xBF;
            if (continuation < minimum || continuation > maximum)
            {
                return false;
            }
        }
        index += size;
    }
    return true;
}

bool is_valid_model_id(std::string_view id)
{
    if (id.empty())
    {
        return false;
    }
    for (char character : id)
    {
        if (!is_model_id_character(character))
        {
            return false;
        }
    }
    return true;
}

std::optional<ApiKey> ApiKey::create(std::string key)
{
    if (!is_valid_utf8(key) || trim(key).empty())
    {
        return std::nullopt;
    }
    return ApiKey(std::move(key));
}

std::ostream& operator<<(std::ostream& stream, const ApiKey& /*key*/)
{
    return stream << "ApiKey(hidden)";
}

std::string reply_text(const Turn& turn)
{
    std::string text = turn.explanation;
    if (turn.choices.empty())
    {
        return text;
    }
    if (!text.empty())
    {
        text += "\n\n";
    }
    text += "Commands offered:";
    for (std::size_t index = 0; index < turn.choices.size(); ++index)
    {
        const CommandChoice& choice = turn.choices[index];
        text += std::format("\n{}. {}\n   {}", index + 1, choice.label, choice.command);
    }
    return text;
}

std::size_t turn_chars(const Turn& turn)
{
    std::size_t count = 0;
    for (const std::string& text : {turn.question, reply_text(turn)})
    {
        for (const char character : text)
        {
            // Every byte but a UTF-8 continuation byte starts a character.
            if ((static_cast<unsigned char>(character) & 0xC0U) != 0x80U)
            {
                ++count;
            }
        }
    }
    return count;
}

std::vector<Turn> recent_turns(std::vector<Turn> turns, std::size_t budget)
{
    std::size_t used = 0;
    std::size_t first = turns.size();
    while (first > 0)
    {
        const std::size_t size = turn_chars(turns[first - 1]);
        if (size > budget - used)
        {
            break;
        }
        used += size;
        --first;
    }
    turns.erase(turns.begin(), turns.begin() + static_cast<std::ptrdiff_t>(first));
    return turns;
}

ReplySource LocalStandIn::source() const
{
    return reply_source::LocalStandIn{};
}

ReplyResult LocalStandIn::reply(ChatRequest request) const
{
    std::this_thread::sleep_for(delay);
    // Two fixed choices, so the chooser can be tried without the API.
    return Reply{
        .source = reply_source::LocalStandIn{},
        .text = request.history().empty() ? "You asked: " + request.message()
                                          : std::format(
                                                "You asked: {}\nEarlier questions in this conversation: {}",
                                                request.message(), request.history().size()),
        .choices =
            {
                {.label = "Show the current directory", .command = "pwd"},
                {.label = "List files, including hidden ones", .command = "ls -la"},
            },
    };
}

CommandReplyResult LocalStandIn::generate_commands(CommandRequest /*request*/, std::stop_token stop) const
{
    // Nothing notifies `wake`: the wait ends after `delay`, or at once when `stop` is
    // requested, which `condition_variable_any` watches for.
    std::mutex mutex;
    std::condition_variable_any wake;
    std::unique_lock lock(mutex);
    static_cast<void>(wake.wait_for(
        lock, stop, delay,
        []
        {
            return false;
        }));
    if (stop.stop_requested())
    {
        return std::unexpected(ProviderError{.message = "the request was stopped"});
    }
    // Two fixed commands, so the inline flow can be tried without the API.
    return CommandReply{
        .source = reply_source::LocalStandIn{},
        .outcome =
            command_reply::Success{
                .commands =
                    {
                        {.command = "ls -la", .description = "List files, including hidden ones"},
                        {.command = "pwd", .description = "Show the current directory"},
                    },
            },
    };
}

} // namespace ben::ai
