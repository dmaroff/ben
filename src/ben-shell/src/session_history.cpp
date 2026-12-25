#include "session_history.hpp"

#include "ben/data/repositories.hpp"
#include "ben/models/enums.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <pwd.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/param.h>
#endif

#include <array>
#include <climits>
#include <utility>
#include <variant>

namespace ben::shell
{

namespace
{

constexpr std::string_view kReplacement = "\xEF\xBF\xBD";

data::Timestamp now()
{
    return std::chrono::system_clock::now();
}

// This process's user name, or nothing. Execution History records it (HIST-2); it is never
// sent anywhere (D-56, FP-1).
std::string user_name()
{
    std::array<char, 4096> buffer{};
    passwd entry{};
    passwd* found = nullptr;
    if (getpwuid_r(geteuid(), &entry, buffer.data(), buffer.size(), &found) != 0 || found == nullptr ||
        found->pw_name == nullptr)
    {
        return {};
    }
    return found->pw_name;
}

// The longest host name: `HOST_NAME_MAX` on Linux; macOS has only `MAXHOSTNAMELEN`, which
// counts the terminating null.
#if defined(HOST_NAME_MAX)
constexpr std::size_t kHostNameMax = HOST_NAME_MAX;
#else
constexpr std::size_t kHostNameMax = MAXHOSTNAMELEN - 1;
#endif

std::string host_name()
{
    std::array<char, kHostNameMax + 1> buffer{};
    if (gethostname(buffer.data(), buffer.size() - 1) != 0)
    {
        return {};
    }
    return buffer.data();
}

models::OutputAttribution to_model(Attribution attribution)
{
    switch (attribution)
    {
        case Attribution::Certain:
            return models::OutputAttribution::Certain;
        case Attribution::Uncertain:
            return models::OutputAttribution::Uncertain;
        case Attribution::Unattributable:
            return models::OutputAttribution::Unattributable;
    }
    return models::OutputAttribution::Unattributable;
}

models::MessageStatus to_model(RequestEnd::Status status)
{
    switch (status)
    {
        case RequestEnd::Status::Succeeded:
            return models::MessageStatus::Succeeded;
        case RequestEnd::Status::Unable:
            return models::MessageStatus::Unable;
        case RequestEnd::Status::Failed:
            return models::MessageStatus::Failed;
        case RequestEnd::Status::Cancelled:
            return models::MessageStatus::Cancelled;
    }
    std::unreachable();
}

} // namespace

std::string storable_text(std::string_view text)
{
    return storable_text(text, LineBreaks::Replaced);
}

std::string storable_text(std::string_view text, LineBreaks line_breaks)
{
    const bool keep_breaks = line_breaks == LineBreaks::Kept;
    std::string stored;
    stored.reserve(text.size());
    std::size_t offset = 0;
    while (offset < text.size())
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
        if (!decoded)
        {
            stored += kReplacement;
            ++offset;
            continue;
        }
        const bool kept_break = keep_breaks && (decoded->character == '\n' || decoded->character == '\t');
        if (is_prohibited(decoded->character) && !kept_break)
        {
            stored += kReplacement;
        }
        else
        {
            stored.append(text.substr(offset, decoded->size));
        }
        offset += decoded->size;
    }
    return stored;
}

std::expected<SessionHistory, std::string> SessionHistory::open()
{
    std::expected<data::Database, data::DataError> database = data::Database::open_in_memory();
    if (!database)
    {
        return std::unexpected("the session history could not be opened: " + database.error().message);
    }
    const std::string uid = database->next_uid();
    const std::expected<std::int64_t, data::DataError> session =
        data::session_repository::create(*database, uid, now());
    if (!session)
    {
        return std::unexpected("the session history could not be opened: " + session.error().message);
    }
    return SessionHistory(std::move(*database), *session, storable_text(user_name()), storable_text(host_name()));
}

void SessionHistory::execution_finished(const FinishedExecution& execution)
{
    if (stopped_)
    {
        return;
    }
    // The command and directories are bash's, the output the command's: untrusted text, kept
    // as valid UTF-8 that cannot move the cursor when shown. A command keeps its line breaks.
    const std::string command = storable_text(execution.command, LineBreaks::Kept);
    const std::string directory = storable_text(execution.working_directory);
    const std::optional<std::string> final_directory =
        execution.final_working_directory
            ? std::optional<std::string>(storable_text(*execution.final_working_directory))
            : std::nullopt;
    std::string pipe_status;
    for (const int status : execution.pipe_status)
    {
        pipe_status += (pipe_status.empty() ? "" : " ") + std::to_string(status);
    }
    std::optional<std::string> output_text;
    std::optional<data::bash_execution_repository::Output> output;
    if (execution.output)
    {
        output_text = storable_text(execution.output->text, LineBreaks::Kept);
        output = data::bash_execution_repository::Output{
            .text = *output_text,
            .is_truncated = execution.output->truncated,
            .original_size = static_cast<std::int64_t>(execution.output->original_size),
            .attribution = to_model(execution.output->attribution),
        };
    }
    const data::bash_execution_repository::NewExecution record{
        .session_id = session_id_,
        .command = command,
        .working_directory = directory,
        .final_working_directory = final_directory ? std::optional<std::string_view>(*final_directory) : std::nullopt,
        .user_name = user_name_,
        .host_name = host_name_,
        .started_at = execution.started_at,
        .completed_at = execution.completed_at,
        .exit_code = execution.exit_code,
        .pipe_status = execution.exit_code ? std::optional<std::string_view>(pipe_status) : std::nullopt,
        .used_full_screen = execution.used_full_screen,
        .output = output,
    };
    // Written once, when it ends (HIST-17), then the oldest beyond the limits are removed.
    if (!data::bash_execution_repository::create(database_, record) ||
        !data::bash_execution_repository::evict(database_, session_id_))
    {
        stopped_ = true;
    }
}

std::optional<std::int64_t> SessionHistory::request_submitted(std::string_view request, const ai::ReplySource& source)
{
    if (stopped_)
    {
        return std::nullopt;
    }
    std::string provider = "Local";
    std::string model = "stand-in";
    if (const auto* anthropic = std::get_if<ai::reply_source::Anthropic>(&source))
    {
        provider = "Anthropic";
        model = anthropic->model;
    }
    const std::expected<std::int64_t, data::DataError> id = data::message_repository::create(
        database_,
        {.session_id = session_id_, .request = request, .provider = provider, .model = model, .created_at = now()});
    if (!id || !data::message_repository::evict(database_, session_id_))
    {
        stopped_ = true;
        return std::nullopt;
    }
    return *id;
}

void SessionHistory::request_classified(std::int64_t id, ai::RequestKind kind)
{
    if (stopped_)
    {
        return;
    }
    models::RequestClassification classification = models::RequestClassification::CommandAssistance;
    switch (kind)
    {
        case ai::RequestKind::CommandAssistance:
            classification = models::RequestClassification::CommandAssistance;
            break;
        case ai::RequestKind::SessionTroubleshooting:
            classification = models::RequestClassification::SessionTroubleshooting;
            break;
        case ai::RequestKind::SessionTroubleshootingWithHistory:
            classification = models::RequestClassification::SessionTroubleshootingWithHistory;
            break;
    }
    if (!data::message_repository::set_classification(database_, id, classification))
    {
        stopped_ = true;
    }
}

void SessionHistory::request_refinement(std::int64_t id)
{
    if (stopped_)
    {
        return;
    }
    if (!data::message_repository::set_classification(database_, id, models::RequestClassification::Refinement))
    {
        stopped_ = true;
    }
}

void SessionHistory::request_follow_up(std::int64_t id)
{
    if (stopped_)
    {
        return;
    }
    if (!data::message_repository::set_classification(database_, id, models::RequestClassification::FollowUp))
    {
        stopped_ = true;
    }
}

void SessionHistory::request_ended(std::int64_t id, const RequestEnd& end)
{
    if (stopped_)
    {
        return;
    }
    // The text and the commands come from the AI; the error message is Ben's own.
    std::vector<std::string> texts;
    texts.reserve(end.suggestions.size() * 2);
    std::vector<data::ai_response_repository::Suggestion> suggestions;
    suggestions.reserve(end.suggestions.size());
    for (const RequestEnd::Suggestion& suggestion : end.suggestions)
    {
        texts.push_back(storable_text(suggestion.command));
        texts.push_back(storable_text(suggestion.description));
    }
    for (std::size_t index = 0; index < end.suggestions.size(); ++index)
    {
        suggestions.push_back(
            {.command = texts[index * 2],
             .description = texts[index * 2 + 1],
             .placeable = end.suggestions[index].placeable});
    }
    const bool has_response = end.status == RequestEnd::Status::Succeeded || end.status == RequestEnd::Status::Unable ||
                              !end.suggestions.empty();
    if (has_response &&
        !data::ai_response_repository::create(database_, id, storable_text(end.text), suggestions, now()))
    {
        stopped_ = true;
        return;
    }
    const std::optional<std::string> error = end.status == RequestEnd::Status::Failed
                                                 ? std::optional<std::string>(storable_text(end.error_message))
                                                 : std::nullopt;
    if (!data::message_repository::complete(database_, id, to_model(end.status), now(), error))
    {
        stopped_ = true;
    }
}

std::vector<std::string> SessionHistory::recall()
{
    if (stopped_)
    {
        return {};
    }
    std::expected<std::vector<std::string>, data::DataError> requests =
        data::message_repository::recall(database_, session_id_);
    if (!requests)
    {
        stopped_ = true;
        return {};
    }
    return std::move(*requests);
}

std::optional<PreparedContext> SessionHistory::prepare_context(std::string_view request, std::string_view home)
{
    if (stopped_)
    {
        return std::nullopt;
    }
    const std::expected<std::vector<SelectableExecution>, data::DataError> executions =
        data::bash_execution_repository::recent(database_, session_id_);
    if (!executions)
    {
        stopped_ = true;
        return std::nullopt;
    }
    return ben::shell::prepare_context(*executions, rank_executions(*executions, request), home);
}

} // namespace ben::shell
