#include "readline/activation.hpp"

#include "readline/message.hpp"

#include <charconv>
#include <format>
#include <utility>

namespace ben::shell::readline
{

namespace
{

// `text` as an activation number: one or more decimal digits that fit in 32 bits.
std::optional<std::uint32_t> parse_id(std::string_view text)
{
    if (text.empty())
    {
        return std::nullopt;
    }
    for (char character : text)
    {
        if (character < '0' || character > '9')
        {
            return std::nullopt;
        }
    }
    std::uint32_t id = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
    if (error != std::errc() || end != text.data() + text.size())
    {
        return std::nullopt;
    }
    return id;
}

// The ask handler's confirmation after its number: `;line=<hex>;point=<n>`.
std::optional<ActivationMessage> parse_ask_confirmation(std::uint32_t id, std::string_view rest)
{
    constexpr std::string_view kLine = ";line=";
    constexpr std::string_view kPoint = ";point=";
    if (!rest.starts_with(kLine))
    {
        return std::nullopt;
    }
    rest.remove_prefix(kLine.size());
    const std::size_t point_start = rest.find(kPoint);
    if (point_start == std::string_view::npos)
    {
        return std::nullopt;
    }
    std::optional<std::string> line = decode_hex_bytes(rest.substr(0, point_start));
    const std::string_view point_text = rest.substr(point_start + kPoint.size());
    // Digits only, so nothing can follow the number.
    const std::optional<std::uint32_t> point = parse_id(point_text);
    if (!line || !point || *point > line->size())
    {
        return std::nullopt;
    }
    return activation_message::Focused{.id = id, .at_line_end = false, .line = std::move(line), .point = *point};
}

} // namespace

std::optional<ActivationMessage> parse_activation_message(const AuthenticatedPayload& payload)
{
    const std::string_view fields = payload.fields();
    if (fields == "model-activation-available")
    {
        return activation_message::ModelAvailable{};
    }
    if (fields == "ask-available")
    {
        return activation_message::AskAvailable{};
    }
    if (fields == "ask-conflict")
    {
        return activation_message::AskConflict{};
    }
    constexpr std::string_view kSeparator = ";id=";
    constexpr std::string_view kAtEnd = ";at-end";
    const std::size_t separator = fields.find(kSeparator);
    if (separator == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::string_view kind = fields.substr(0, separator);
    const std::string_view after_id = fields.substr(separator + kSeparator.size());
    const std::size_t number_end = after_id.find(';');
    const std::optional<std::uint32_t> id = parse_id(after_id.substr(0, number_end));
    const std::string_view rest =
        number_end == std::string_view::npos ? std::string_view() : after_id.substr(number_end);
    if (!id)
    {
        return std::nullopt;
    }
    if (kind == "focused")
    {
        if (rest.empty() || rest == kAtEnd)
        {
            return activation_message::Focused{.id = *id, .at_line_end = !rest.empty()};
        }
        return parse_ask_confirmation(*id, rest);
    }
    if (kind == "toggled")
    {
        if (rest == ";shown=question")
        {
            return activation_message::Toggled{.id = *id, .shown = Shown::Question};
        }
        if (rest == ";shown=command")
        {
            return activation_message::Toggled{.id = *id, .shown = Shown::Command};
        }
        return std::nullopt;
    }
    if (!rest.empty())
    {
        return std::nullopt;
    }
    if (kind == "activate")
    {
        return activation_message::Activate{.id = *id};
    }
    if (kind == "declined")
    {
        return activation_message::Declined{.id = *id};
    }
    return std::nullopt;
}

std::string Answer::command() const
{
    const std::string_view name = kind == Kind::Focus ? "focus" : kind == Kind::Shelf ? "shelf" : "decline";
    return std::format("{} {}", name, id);
}

InputDecision Handoff::input(std::string_view bytes, PasteTracker& paste, bool at_prompt, Clock::time_point now)
{
    InputDecision decision;
    for (std::size_t index = 0; index < bytes.size(); ++index)
    {
        const char byte = bytes[index];
        paste.observe(std::string_view(&byte, 1));
        if (std::holds_alternative<Idle>(state_))
        {
            if (at_prompt && ask_available_ && !after_enter_ && !paste.in_paste())
            {
                // The whole key in this read. A key that starts with `ESC` must not follow
                // another `ESC`, which readline would take as Alt with the key.
                const std::string_view key = ai_shortcut_key(ai_shortcut_).bytes;
                const bool shortcut = bytes.substr(index).starts_with(key) &&
                                      (!key.starts_with('\x1b') || index == 0 || bytes[index - 1] != '\x1b');
                if (shortcut)
                {
                    for (std::size_t rest = 1; rest < key.size(); ++rest)
                    {
                        ++index;
                        paste.observe(bytes.substr(index, 1));
                    }
                    // The shortcut itself never reaches bash (D-37).
                    decision.forward += kAskSequence;
                    state_ = Holding{
                        .held = {},
                        .deadline = now + kActivationTimeout,
                        .target = Target::Ask,
                        .answered = std::nullopt,
                        .paste = paste,
                    };
                    continue;
                }
            }
            decision.forward.push_back(byte);
            if ((byte == '\r' || byte == '\n') && !paste.in_paste())
            {
                after_enter_ = true;
            }
            if (!at_prompt || paste.in_paste())
            {
                continue;
            }
            // `ESC m` in this read, and not `ESC ESC m`, which readline reads differently.
            const bool model_key = byte == kModelKey && index > 0 && bytes[index - 1] == '\x1b' &&
                                   (index < 2 || bytes[index - 2] != '\x1b');
            if (model_key && model_available_)
            {
                state_ = Holding{
                    .held = {},
                    .deadline = now + kActivationTimeout,
                    .target = Target::ModelDialog,
                    .answered = std::nullopt,
                    .paste = paste,
                };
            }
        }
        else if (Holding* holding = std::get_if<Holding>(&state_))
        {
            if (holding->held.size() < kMaxHeldBytes)
            {
                holding->held.push_back(byte);
            }
            else
            {
                state_ = Discarding{.until = holding->deadline};
                decision.resolution = resolution::Discarded{.reason = DiscardReason::Overflow};
            }
        }
        // While discarding, the byte is dropped.
    }
    return decision;
}

MessageDecision Handoff::message(const ActivationMessage& message, Clock::time_point now)
{
    MessageDecision decision;
    if (std::holds_alternative<activation_message::ModelAvailable>(message))
    {
        model_available_ = true;
    }
    else if (std::holds_alternative<activation_message::AskAvailable>(message))
    {
        ask_available_ = true;
    }
    else if (const auto* activate = std::get_if<activation_message::Activate>(&message))
    {
        Holding* holding = std::get_if<Holding>(&state_);
        if (holding != nullptr && !holding->answered)
        {
            holding->answered = activate->id;
            holding->deadline = now + kConfirmationTimeout;
            decision.answer = Answer{.kind = Answer::Kind::Focus, .id = activate->id};
        }
        else if (holding != nullptr)
        {
            // A second activation while one is answered: which key is which is unclear.
            decision.answer = Answer{.kind = Answer::Kind::Decline, .id = activate->id};
            decision.resolution = discard(DiscardReason::Ambiguous);
        }
        else
        {
            decision.answer = Answer{.kind = Answer::Kind::Decline, .id = activate->id};
        }
    }
    else if (const auto* focused = std::get_if<activation_message::Focused>(&message))
    {
        if (Holding* holding = std::get_if<Holding>(&state_))
        {
            // Only the ask handler reports the line, and it always does.
            if (holding->answered != focused->id || (holding->target == Target::Ask) != focused->line.has_value())
            {
                decision.resolution = discard(DiscardReason::Ambiguous);
            }
            else if (now >= holding->deadline)
            {
                decision.resolution = discard(DiscardReason::TimedOut);
            }
            else
            {
                const Target target = holding->target;
                std::string held = std::move(holding->held);
                state_ = Idle{};
                decision.resolution = resolution::Granted{
                    .target = target,
                    .held = std::move(held),
                    .at_line_end = focused->at_line_end,
                    .line = focused->line,
                };
            }
        }
    }
    else if (const auto* toggled_message = std::get_if<activation_message::Toggled>(&message))
    {
        // Only for the AI shortcut's hold, before any activation: the handler that toggles
        // sends nothing else. A toggle from a key Ben did not hold changes nothing here.
        if (Holding* holding = std::get_if<Holding>(&state_);
            holding != nullptr && holding->target == Target::Ask && !holding->answered)
        {
            resolution::Toggled toggled{
                .held = std::move(holding->held), .paste = holding->paste, .shown = toggled_message->shown};
            state_ = Idle{};
            decision.resolution = std::move(toggled);
        }
    }
    else if (const auto* declined = std::get_if<activation_message::Declined>(&message))
    {
        // A decline of an earlier activation says nothing about this hold.
        const Holding* holding = std::get_if<Holding>(&state_);
        if (holding != nullptr && holding->answered == declined->id)
        {
            decision.resolution = discard(DiscardReason::Declined);
        }
    }
    return decision;
}

std::optional<Resolution> Handoff::command_started()
{
    if (std::holds_alternative<Holding>(state_))
    {
        return discard(DiscardReason::CommandStarted);
    }
    return std::nullopt;
}

std::optional<Resolution> Handoff::answer_not_sent()
{
    if (std::holds_alternative<Holding>(state_))
    {
        return discard(DiscardReason::AnswerNotSent);
    }
    return std::nullopt;
}

std::optional<Resolution> Handoff::check_timeout(Clock::time_point now)
{
    if (const Holding* holding = std::get_if<Holding>(&state_); holding != nullptr && now >= holding->deadline)
    {
        return discard(DiscardReason::TimedOut);
    }
    if (const Discarding* discarding = std::get_if<Discarding>(&state_);
        discarding != nullptr && now >= discarding->until)
    {
        state_ = Idle{};
    }
    return std::nullopt;
}

bool Handoff::holding_for_ask() const
{
    const Holding* holding = std::get_if<Holding>(&state_);
    return holding != nullptr && holding->target == Target::Ask;
}

std::optional<Clock::time_point> Handoff::deadline() const
{
    if (const Holding* holding = std::get_if<Holding>(&state_))
    {
        return holding->deadline;
    }
    if (const Discarding* discarding = std::get_if<Discarding>(&state_))
    {
        return discarding->until;
    }
    return std::nullopt;
}

Resolution Handoff::discard(DiscardReason reason)
{
    state_ = Idle{};
    return resolution::Discarded{.reason = reason};
}

} // namespace ben::shell::readline
