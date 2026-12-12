#include "readline/activation.hpp"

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

} // namespace

std::optional<ActivationMessage> parse_activation_message(const AuthenticatedPayload& payload)
{
    const std::string_view fields = payload.fields();
    if (fields == "activation-available")
    {
        return activation_message::Available{};
    }
    if (fields == "model-activation-available")
    {
        return activation_message::ModelAvailable{};
    }
    constexpr std::string_view kSeparator = ";id=";
    constexpr std::string_view kAtEnd = ";at-end";
    const std::size_t separator = fields.find(kSeparator);
    if (separator == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::string_view kind = fields.substr(0, separator);
    std::string_view number = fields.substr(separator + kSeparator.size());
    const bool at_end = kind == "focused" && number.ends_with(kAtEnd);
    if (at_end)
    {
        number.remove_suffix(kAtEnd.size());
    }
    const std::optional<std::uint32_t> id = parse_id(number);
    if (!id)
    {
        return std::nullopt;
    }
    if (kind == "activate")
    {
        return activation_message::Activate{.id = *id};
    }
    if (kind == "focused")
    {
        return activation_message::Focused{.id = *id, .at_line_end = at_end};
    }
    if (kind == "declined")
    {
        return activation_message::Declined{.id = *id};
    }
    return std::nullopt;
}

std::string Answer::command() const
{
    return std::format("{} {}", kind == Kind::Focus ? "focus" : "decline", id);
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
            decision.forward.push_back(byte);
            if (!at_prompt || paste.in_paste())
            {
                continue;
            }
            // `ESC m` in this read, and not `ESC ESC m`, which readline reads differently.
            const bool model_key = byte == kModelKey && index > 0 && bytes[index - 1] == '\x1b' &&
                                   (index < 2 || bytes[index - 2] != '\x1b');
            if ((byte == kActivationKey && available_) || (model_key && model_available_))
            {
                state_ = Holding{
                    .held = {},
                    .deadline = now + kActivationTimeout,
                    .target = model_key ? Target::ModelDialog : Target::Chat,
                    .answered = std::nullopt,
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
    if (std::holds_alternative<activation_message::Available>(message))
    {
        available_ = true;
    }
    else if (std::holds_alternative<activation_message::ModelAvailable>(message))
    {
        model_available_ = true;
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
            if (holding->answered != focused->id)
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
                decision.resolution =
                    resolution::Granted{.target = target, .held = std::move(held), .at_line_end = focused->at_line_end};
            }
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
