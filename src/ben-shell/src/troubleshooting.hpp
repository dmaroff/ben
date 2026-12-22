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

using Route = std::variant<route::Recall, route::FollowUp, route::Refinement, route::Classify>;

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

// The choice shown below the Bash line when a request is classified as troubleshooting while a
// conversation is active (TRB-27, D-71). Nothing is sent until it is confirmed.
struct ConversationChoice
{
    // Continue is the default.
    bool start_new = false;
    // The classification asked for session history: the Send step follows (S6d).
    bool wants_history = false;

    // Tab, the right arrow and the left arrow: with two options the next and the previous are the same
    // one, so each key goes to the other, and either way round wraps.
    void toggle() noexcept
    {
        start_new = !start_new;
    }
};

// The one line that shows the choice, and the part of it that is selected. The selected part is ASCII.
struct ChoiceLine
{
    std::string text{};
    std::size_t selected_begin = 0;
    std::size_t selected_end = 0;
};

[[nodiscard]] ChoiceLine choice_line(const ConversationChoice& choice);

// The Send step (S6d, D-75): after the classifier asked for session history and the context was
// prepared, the user chooses what happens to it. Nothing is sent until Send is confirmed.
struct ContextChoice
{
    enum class Option
    {
        Send,
        Review,
        Cancel,
    };

    // Cancel is the default, so a stray Enter sends nothing (decision 2).
    Option selected = Option::Cancel;

    // Tab and the right arrow: the options in the order they are drawn, Send, Review, Cancel, and
    // round again.
    void next() noexcept
    {
        selected = selected == Option::Send     ? Option::Review
                   : selected == Option::Review ? Option::Cancel
                                                : Option::Send;
    }

    // The left arrow: the same order backwards, from Send round to Cancel.
    void previous() noexcept
    {
        selected = selected == Option::Send     ? Option::Cancel
                   : selected == Option::Cancel ? Option::Review
                                                : Option::Send;
    }
};

// The narrowest terminal the Send step is drawn on: the options must be seen whole, and the
// selected one must not be cut. Below it the step is not offered and nothing is sent.
inline constexpr std::size_t kMinContextChoiceColumns = 40;

// `bytes` for the Send step's line: `512 bytes`, `18 KiB`.
[[nodiscard]] std::string context_size(std::size_t bytes);

// The line that shows the Send step, with the selected option bracketed, so it shows without
// colour, and its position. The options come first, so a narrow terminal cuts only the counts and
// the help. `executions` and `bytes` describe the text to send. While `viewing` the line says
// that nothing is being sent, as the keys are the viewer's. A non-empty `detail` takes the place of
// the counts, for what the counts no longer say (`context_detail`). The options and counts are ASCII;
// only the help at the end has the arrows and the middle dot, each one column wide.
[[nodiscard]] ChoiceLine context_choice_line(
    const ContextChoice& choice,
    std::size_t executions,
    std::size_t bytes,
    bool viewing,
    std::string_view detail = {});

// What the Send step's line says in place of the counts after Review (S6e): `notice` while there is
// one, the reason Review changed nothing; else, for text the user edited, its size and what Ben
// changed in it, so nothing done to the text is silent; else nothing.
[[nodiscard]] std::string context_detail(
    std::string_view notice,
    bool edited,
    std::size_t bytes,
    std::size_t redactions,
    std::size_t removed_characters);

// The troubleshooting session: `none`, or `active` with the answered exchanges of its one
// conversation (TRB-13, TRB-20). Only `answered` starts one and only `end` ends it, which the
// core does when the user starts a new conversation (TRB-18, D-71), so nothing about the
// screen, a failure or a cancellation can.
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
