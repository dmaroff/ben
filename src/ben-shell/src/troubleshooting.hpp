// The troubleshooting session, and how a line submitted with the AI shortcut is read while
// there may be one (TRB-13, TRB-19, TRB-20, TRB-23). The core keeps the state and does the
// I/O; these are plain decisions, without either.
//
// Nothing here places, runs or sends anything.

#pragma once

#include "ben/ai.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ben::shell
{

// The alternatives of `Route`.
namespace route
{

// The line is exactly empty (AIH-5).
struct Recall
{
    bool operator==(const Recall&) const = default;
};

// One of the words that end the active conversation (TRB-18): handled by Ben, nothing sent.
struct EndConversation
{
    bool operator==(const EndConversation&) const = default;
};

// A follow-up of the active conversation, sent without being classified.
struct FollowUp
{
    bool operator==(const FollowUp&) const = default;
};

// A correction of the command Ben placed inline (SUG-13). Never part of the conversation.
struct Refinement
{
    std::string correction{};

    bool operator==(const Refinement&) const = default;
};

// Anything else: the classification decides.
struct Classify
{
    bool operator==(const Classify&) const = default;
};

} // namespace route

using Route = std::variant<route::Recall, route::EndConversation, route::FollowUp, route::Refinement, route::Classify>;

// Whether the whole line is `goodbye`, `exit` or `end`, with or without a leading `/`, in any case
// and with blanks around it (TRB-18). Where a conversation is active, these end it.
[[nodiscard]] bool is_end_word(std::string_view line);

// What is known when a line is submitted. The toggle of SUG-10 is not here: bash decides it,
// and a line it toggles is never submitted.
struct Submission
{
    std::string_view line{};
    // The shortcut was pressed while the shelf had the keyboard.
    bool from_shelf = false;
    bool conversation_active = false;
    // The step Ben placed from the shelf, and the command it placed inline, each only while
    // the line may still be taken for it: at this prompt, with no history or line-clearing key
    // since (SUG-13). At most one is set.
    std::optional<std::string_view> step{};
    std::optional<std::string_view> command{};
};

// The first rule of TRB-23 that applies.
[[nodiscard]] Route route_submission(const Submission& submission);

// The troubleshooting session: `none`, or `active` with the answered exchanges of its one
// conversation (TRB-13, TRB-20). Only `answered` starts one and only `end` ends it, so nothing
// about the screen, a failure or a cancellation can.
class TroubleshootingSession
{
public:
    [[nodiscard]] bool active() const noexcept
    {
        return !turns_.empty();
    }

    // The answered exchanges, oldest first: what a follow-up sends again.
    [[nodiscard]] const std::vector<ai::TroubleshootingTurn>& turns() const noexcept
    {
        return turns_;
    }

    // Whether no further follow-up may be sent (TRB-19).
    [[nodiscard]] bool full(std::size_t limit) const noexcept
    {
        return turns_.size() >= limit;
    }

    // A successful reply: the conversation's next turn, and its first if none was active.
    void answered(ai::TroubleshootingTurn turn);

    // Ends the conversation: the turns are dropped, and are never sent again (TRB-18).
    void end() noexcept
    {
        turns_.clear();
    }

private:
    std::vector<ai::TroubleshootingTurn> turns_{};
};

} // namespace ben::shell
