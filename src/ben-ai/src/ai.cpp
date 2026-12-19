#include "ben/ai.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <format>
#include <initializer_list>
#include <mutex>
#include <ostream>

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

std::string_view to_string(RequestKind kind)
{
    switch (kind)
    {
        case RequestKind::CommandAssistance:
            return "command_assistance";
        case RequestKind::SessionTroubleshooting:
            return "session_troubleshooting";
        case RequestKind::SessionTroubleshootingWithHistory:
            return "session_troubleshooting_with_history";
    }
    return "unknown";
}

ClassificationResult RequestClassifier::classify(std::string line, std::stop_token stop, bool conversation_active) const
{
    // There is nothing to classify, and an empty text block is refused by the API.
    if (trim(line).empty())
    {
        return std::unexpected(ProviderError{.message = "there is no request on the line; nothing was sent"});
    }
    return provider_->classify(ClassificationRequest(std::move(line), conversation_active), std::move(stop));
}

ReplySource LocalStandIn::source() const
{
    return reply_source::LocalStandIn{};
}

std::size_t turn_bytes(const TroubleshootingTurn& turn)
{
    std::size_t bytes = turn.request.size() + turn.explanation.size();
    if (turn.step)
    {
        bytes += turn.step->command.size() + turn.step->description.size();
    }
    return bytes;
}

TroubleshootingRequest::TroubleshootingRequest(
    std::string line,
    std::vector<TroubleshootingTurn> earlier,
    MachineFingerprint fingerprint)
    : line_(std::move(line)), earlier_(std::move(earlier)), fingerprint_(std::move(fingerprint))
{
    // Counted from the newest, so what is left out is always the oldest.
    std::size_t bytes = 0;
    std::size_t first = earlier_.size();
    while (first > 0 && bytes + turn_bytes(earlier_[first - 1]) <= kMaxTurnBytes)
    {
        --first;
        bytes += turn_bytes(earlier_[first]);
    }
    left_out_ = first;
    earlier_.erase(earlier_.begin(), earlier_.begin() + static_cast<std::ptrdiff_t>(first));
}

std::expected<AuthorizedContext, std::string> AuthorizedContext::from_approved_text(std::string text)
{
    // The messages say what is wrong and never quote the text.
    if (trim(text).empty())
    {
        return std::unexpected("there is no shell context to send");
    }
    if (text.size() > kMaxContextBytes)
    {
        return std::unexpected(std::format("the shell context is over {} bytes", kMaxContextBytes));
    }
    if (!is_valid_utf8(text))
    {
        return std::unexpected("the shell context is not valid UTF-8");
    }
    // Only a line feed and a tab: any other control character, an escape sequence's first byte
    // among them, is refused, since the text may not be changed to remove it.
    const auto is_refused = [](char byte)
    {
        const auto value = static_cast<unsigned char>(byte);
        return (value < 0x20 && byte != '\n' && byte != '\t') || value == 0x7F;
    };
    // The C1 controls (U+0080 to U+009F) are two bytes in UTF-8: C2 80 to C2 9F.
    const bool has_c1 = std::ranges::adjacent_find(
                            text,
                            [](char first, char second)
                            {
                                return static_cast<unsigned char>(first) == 0xC2 &&
                                       static_cast<unsigned char>(second) >= 0x80 &&
                                       static_cast<unsigned char>(second) <= 0x9F;
                            }) != text.end();
    if (std::ranges::any_of(text, is_refused) || has_c1)
    {
        return std::unexpected("the shell context holds a control character");
    }
    return AuthorizedContext(std::move(text));
}

std::ostream& operator<<(std::ostream& stream, const AuthorizedContext& context)
{
    return stream << "AuthorizedContext(hidden, " << context.text().size() << " bytes)";
}

ClassificationResult LocalStandIn::classify(ClassificationRequest /*request*/, std::stop_token stop) const
{
    if (stop.stop_requested())
    {
        return std::unexpected(ProviderError{.message = "the request was stopped"});
    }
    // Every request is answered as command assistance (D-55), so the inline flow works
    // without the API.
    return RequestKind::CommandAssistance;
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
    // A fixed command, so the inline flow can be tried without the API.
    return CommandReply{
        .source = reply_source::LocalStandIn{},
        .outcome =
            command_reply::Success{
                .suggestion = {.command = "ls -la", .description = "List files, including hidden ones"},
            },
    };
}

CommandReplyResult LocalStandIn::refine_command(RefinementRequest request, std::stop_token stop) const
{
    CommandReplyResult reply =
        generate_commands(CommandRequest(request.original(), request.fingerprint()), std::move(stop));
    if (reply)
    {
        reply->outcome = command_reply::Success{
            .suggestion = {.command = "ls -laR", .description = "List files in every folder below"},
        };
    }
    return reply;
}

TroubleshootingReplyResult LocalStandIn::troubleshoot(TroubleshootingRequest request, std::stop_token stop) const
{
    // The same wait, and the same answer to `stop`, as a command request.
    const CommandReplyResult waited =
        generate_commands(CommandRequest(request.line(), request.fingerprint()), std::move(stop));
    if (!waited)
    {
        return std::unexpected(waited.error());
    }
    return TroubleshootingReply{
        .source = reply_source::LocalStandIn{},
        .explanation =
            std::format("This is the local stand-in. Earlier exchanges received: {}.", request.earlier().size()),
        .step = CommandSuggestion{.command = "uname -a", .description = "Show the kernel and system"},
    };
}

} // namespace ben::ai
