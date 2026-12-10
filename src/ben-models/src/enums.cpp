#include "ben/models/enums.hpp"

#include <utility>

// Each switch lists every value and has no `default`, so -Wswitch reports a value added to
// an enum but not here.

namespace ben::models
{

std::string_view to_string(ChatStatus value)
{
    switch (value)
    {
        case ChatStatus::Active:
            return "Active";
        case ChatStatus::Completed:
            return "Completed";
        case ChatStatus::Cancelled:
            return "Cancelled";
        case ChatStatus::Failed:
            return "Failed";
    }
    std::unreachable();
}

std::string_view to_string(EmbeddingEntityType value)
{
    switch (value)
    {
        case EmbeddingEntityType::BashExecution:
            return "BashExecution";
        case EmbeddingEntityType::Message:
            return "Message";
    }
    std::unreachable();
}

std::string_view to_string(InteractionType value)
{
    switch (value)
    {
        case InteractionType::BashExecution:
            return "BashExecution";
        case InteractionType::Chat:
            return "Chat";
    }
    std::unreachable();
}

std::string_view to_string(ResponseType value)
{
    switch (value)
    {
        case ResponseType::Clarification:
            return "Clarification";
        case ResponseType::RecommendedCommand:
            return "RecommendedCommand";
        case ResponseType::Information:
            return "Information";
    }
    std::unreachable();
}

} // namespace ben::models
