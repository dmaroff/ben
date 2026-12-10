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

// The lifecycle state of a `Chat`.
enum class ChatStatus
{
    Active,
    Completed,
    Cancelled,
    Failed,
};

inline constexpr std::array kAllChatStatuses{
    ChatStatus::Active,
    ChatStatus::Completed,
    ChatStatus::Cancelled,
    ChatStatus::Failed,
};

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

// The kind of work a `ShellInteraction` represents. An interaction is exactly one of these.
enum class InteractionType
{
    BashExecution,
    Chat,
};

inline constexpr std::array kAllInteractionTypes{
    InteractionType::BashExecution,
    InteractionType::Chat,
};

// The kind of structured answer an `AiResponse` contains.
enum class ResponseType
{
    Clarification,
    RecommendedCommand,
    Information,
};

inline constexpr std::array kAllResponseTypes{
    ResponseType::Clarification,
    ResponseType::RecommendedCommand,
    ResponseType::Information,
};

// The value's name, as stored in the database.
[[nodiscard]] std::string_view to_string(ChatStatus value);
[[nodiscard]] std::string_view to_string(EmbeddingEntityType value);
[[nodiscard]] std::string_view to_string(InteractionType value);
[[nodiscard]] std::string_view to_string(ResponseType value);

} // namespace ben::models
