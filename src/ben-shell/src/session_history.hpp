// The session's history (ARCHITECTURE.md, "Session History"). Private to ben-shell.
//
// `SessionHistory` owns the session's in-memory database and is used only by the core
// thread, which is its only user: worker threads report to the core through events, and the
// core records what they report (D-44). It records the AI History of AIH-1 to AIH-4: each
// request made with the AI shortcut, its outcome and its suggestions, and keeps at most
// 1,000 requests. It records Execution History (HIST-1 to HIST-4): each execution that
// `ExecutionCapture` finished, written once, with the oldest removed beyond the limits.
//
// AI text is untrusted: what is stored is valid UTF-8 with every character `CommandLine`
// prohibits replaced by U+FFFD, so nothing stored can move the cursor when shown later.
//
// Normal shell use never depends on the history: when a read or write fails, the history is
// unavailable for the rest of the session (`stopped`, HIST-21), and the shell and command
// assistance go on as before (SH-9).

#pragma once

#include "ben/ai.hpp"
#include "ben/data/database.hpp"

#include "execution_capture.hpp"
#include "prepared_context.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

// How a request ended, as AI History records it.
struct RequestEnd
{
    enum class Status
    {
        Succeeded,
        Unable,
        Failed,
        Cancelled,
    };

    Status status = Status::Failed;
    // The reply's text: an `unable` reason, or empty.
    std::string text{};
    // Every command of a successful reply, in order, with whether it can be placed.
    struct Suggestion
    {
        std::string command;
        std::string description;
        bool placeable = false;
    };
    std::vector<Suggestion> suggestions{};
    // Ben's own description of a failure, as the status showed it. Never the reply's text.
    std::string error_message{};
};

class SessionHistory
{
public:
    // A new database holding one new session, started now.
    [[nodiscard]] static std::expected<SessionHistory, std::string> open();

    // Records a new pending request, exactly as submitted, and drops the oldest beyond
    // 1,000. Returns its id, or nothing once the history has stopped recording.
    [[nodiscard]] std::optional<std::int64_t> request_submitted(
        std::string_view request,
        const ai::ReplySource& source);

    // Records request `id`'s classification (AIH-1, CLS-8).
    void request_classified(std::int64_t id, ai::RequestKind kind);
    // Records that request `id` is a refinement, in place of a classification (AIH-1).
    void request_refinement(std::int64_t id);
    // Records that request `id` is a follow-up sent without being classified (AIH-1).
    void request_follow_up(std::int64_t id);
    // Records how request `id` ended, with its response.
    void request_ended(std::int64_t id, const RequestEnd& end);
    // Records a finished execution with its output, and removes the oldest executions and
    // output beyond the limits (HIST-4, D-49).
    void execution_finished(const FinishedExecution& execution);

    // The session's distinct requests, newest first (AIH-7). Empty once the history has
    // stopped recording.
    [[nodiscard]] std::vector<std::string> recall();

    // The shell context for `request` (S6a, S6b): the session's executions, ranked for the request
    // and prepared as one text. It only reads (HIST-11); nothing is changed or sent. `home` is
    // shown as `~`. Nothing once the history has stopped, or when the read fails, which stops it
    // (HIST-21, TRB-12). An empty `text` in the result means there is nothing to send (TRB-3).
    [[nodiscard]] std::optional<PreparedContext> prepare_context(std::string_view request, std::string_view home);

    // Whether a write has failed, and the history has stopped recording.
    [[nodiscard]] bool stopped() const
    {
        return stopped_;
    }

    // For tests: the database, to read what was recorded.
    [[nodiscard]] data::Database& database()
    {
        return database_;
    }

    [[nodiscard]] std::int64_t session_id() const
    {
        return session_id_;
    }

private:
    SessionHistory(data::Database database, std::int64_t session_id, std::string user_name, std::string host_name)
        : database_(std::move(database)), session_id_(session_id), user_name_(std::move(user_name)),
          host_name_(std::move(host_name))
    {
    }

    data::Database database_;
    std::int64_t session_id_;
    // Recorded with each execution (HIST-2). Never sent anywhere.
    std::string user_name_;
    std::string host_name_;
    bool stopped_ = false;
};

// `text` as AI History stores untrusted text: valid UTF-8, with each character `CommandLine`
// prohibits, and each byte that is not UTF-8, replaced by U+FFFD.
[[nodiscard]] std::string storable_text(std::string_view text);

// Whether `storable_text` keeps line feeds and tabs, as a multiline command or output needs.
enum class LineBreaks
{
    Replaced,
    Kept,
};
[[nodiscard]] std::string storable_text(std::string_view text, LineBreaks line_breaks);

} // namespace ben::shell
