// The enumerations stored by ben-data.
//
// Each value is stored in the database as its name, exactly as `to_string` returns it, so
// these names must never change. Each enum also has
// a `kAll...` array listing every value in declaration order, which
// the schema uses to build its CHECK constraints. Adding a value means adding it to the
// enum, its array and its `to_string` case.

#pragma once

#include <array>
#include <string_view>

namespace ben::models
{

// The kind of entity an `Embedding` vector belongs to.
enum class EmbeddingEntityType
{
    BashExecution,
    Message,
};

inline constexpr std::array kAllEmbeddingEntityTypes{
    EmbeddingEntityType::BashExecution,
    EmbeddingEntityType::Message,
};

// The kind of entry a `ShellInteraction` is on the session timeline: an execution, or an
// AI request (a `message`). An interaction is exactly one of these (D-45).
enum class InteractionType
{
    BashExecution,
    Message,
};

inline constexpr std::array kAllInteractionTypes{
    InteractionType::BashExecution,
    InteractionType::Message,
};

// What kind of AI request a message is, as the RequestClassifier decided (CLS-1, D-50).
enum class RequestClassification
{
    CommandAssistance,
    SessionTroubleshooting,
    SessionTroubleshootingWithHistory,
    // Not the classifier's: a correction of Ben's placed command, never classified (SUG-13).
    Refinement,
    // Not the classifier's: a follow-up of a troubleshooting conversation sent unclassified
    // (TRB-23).
    FollowUp,
};

inline constexpr std::array kAllRequestClassifications{
    RequestClassification::CommandAssistance,
    RequestClassification::SessionTroubleshooting,
    RequestClassification::SessionTroubleshootingWithHistory,
    RequestClassification::Refinement,
    RequestClassification::FollowUp,
};

// Where an AI request stands (AIH-1, D-46). `Pending` until it ends, then exactly one of
// the others.
enum class MessageStatus
{
    Pending,
    Succeeded,
    Unable,
    Failed,
    Cancelled,
};

inline constexpr std::array kAllMessageStatuses{
    MessageStatus::Pending, MessageStatus::Succeeded, MessageStatus::Unable,
    MessageStatus::Failed,  MessageStatus::Cancelled,
};

// How surely captured output belongs to its execution (HIST-18, D-57). `Certain` only when
// no background or asynchronous output could have contributed.
enum class OutputAttribution
{
    Certain,
    Uncertain,
    Unattributable,
};

inline constexpr std::array kAllOutputAttributions{
    OutputAttribution::Certain,
    OutputAttribution::Uncertain,
    OutputAttribution::Unattributable,
};

// The value's name, as stored in the database.
[[nodiscard]] std::string_view to_string(EmbeddingEntityType value);
[[nodiscard]] std::string_view to_string(InteractionType value);
[[nodiscard]] std::string_view to_string(RequestClassification value);
[[nodiscard]] std::string_view to_string(MessageStatus value);
[[nodiscard]] std::string_view to_string(OutputAttribution value);

} // namespace ben::models
