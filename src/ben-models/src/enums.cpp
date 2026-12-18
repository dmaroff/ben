#include "ben/models/enums.hpp"

#include <utility>

// Each switch lists every value and has no `default`, so -Wswitch reports a value added to
// an enum but not here.

namespace ben::models
{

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
        case InteractionType::Message:
            return "Message";
    }
    std::unreachable();
}

std::string_view to_string(RequestClassification value)
{
    switch (value)
    {
        case RequestClassification::CommandAssistance:
            return "CommandAssistance";
        case RequestClassification::SessionTroubleshooting:
            return "SessionTroubleshooting";
        case RequestClassification::SessionTroubleshootingWithHistory:
            return "SessionTroubleshootingWithHistory";
        case RequestClassification::Refinement:
            return "Refinement";
        case RequestClassification::FollowUp:
            return "FollowUp";
    }
    std::unreachable();
}

std::string_view to_string(MessageStatus value)
{
    switch (value)
    {
        case MessageStatus::Pending:
            return "Pending";
        case MessageStatus::Succeeded:
            return "Succeeded";
        case MessageStatus::Unable:
            return "Unable";
        case MessageStatus::Failed:
            return "Failed";
        case MessageStatus::Cancelled:
            return "Cancelled";
    }
    std::unreachable();
}

std::string_view to_string(OutputAttribution value)
{
    switch (value)
    {
        case OutputAttribution::Certain:
            return "Certain";
        case OutputAttribution::Uncertain:
            return "Uncertain";
        case OutputAttribution::Unattributable:
            return "Unattributable";
    }
    std::unreachable();
}

} // namespace ben::models
