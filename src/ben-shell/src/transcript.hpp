// The AI shelf's conversation: the requests made with the AI shortcut and what became of them
// (SHF-6). Plain data with no knowledge of the terminal; transcript_view.hpp draws it. Its
// text is untrusted and is kept as received: the view sanitizes it (SEC-11). Private to
// ben-shell.

#pragma once

#include "suggestions.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <variant>
#include <vector>

namespace ben::shell
{

// The most exchanges kept, as AI History keeps 1,000 requests (AIH-4).
inline constexpr std::size_t kMaxExchanges = 1000;

// What became of a request.
struct Thinking
{
};

struct AssistantReply
{
    std::string text{};
    // Each passed `CommandLine`, with the reply's description of it.
    std::vector<Suggestion> commands{};
    // Ben's own words about the reply, under it.
    std::vector<std::string> notes{};
};

struct Failed
{
    std::string message{};
    // Ben's own words on what to do next, under the message. Empty: none.
    std::string hint{};
};

struct Cancelled
{
};

using Outcome = std::variant<Thinking, AssistantReply, Failed, Cancelled>;

struct Exchange
{
    // Counts from 1 and is never used again, so a place in the transcript stays nameable after
    // older exchanges are removed.
    std::uint64_t id = 0;
    std::string request{};
    Outcome outcome{};
};

// Whether the shelf's requests are part of a troubleshooting conversation now (TRB-20).
enum class ConversationState
{
    None,
    Active,
    Ended,
};

class Transcript
{
public:
    // Keeps the most recent `limit` exchanges, at least 1.
    explicit Transcript(std::size_t limit = kMaxExchanges) : limit_(limit > 0 ? limit : 1)
    {
    }

    // Adds a request, being thought about, and returns its id.
    std::uint64_t submit(std::string request);

    // Gives a pending request its outcome. False, and nothing changes, when `id` is not
    // pending: a reply that comes after a cancellation is ignored.
    bool resolve(std::uint64_t id, Outcome outcome);

    // Set by the core, so the shelf says it and offers `End conversation`.
    void set_conversation(ConversationState state)
    {
        conversation_ = state;
    }
    [[nodiscard]] ConversationState conversation() const
    {
        return conversation_;
    }

    [[nodiscard]] const std::deque<Exchange>& exchanges() const
    {
        return exchanges_;
    }
    // Whether older exchanges have been removed, which the shelf says (SHF-6).
    [[nodiscard]] bool removed_earlier() const
    {
        return removed_earlier_;
    }

private:
    std::deque<Exchange> exchanges_;
    std::size_t limit_;
    std::uint64_t next_id_ = 1;
    bool removed_earlier_ = false;
    ConversationState conversation_ = ConversationState::None;
};

} // namespace ben::shell
