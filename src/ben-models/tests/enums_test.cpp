#include "ben/models/enums.hpp"

#include <gtest/gtest.h>

#include <string_view>
#include <vector>

namespace
{

using namespace ben::models;

// The stored names must never change, so existing rows stay readable.
TEST(Enums, StoredNamesAreFixed)
{
    std::vector<std::string_view> chat_statuses;
    for (ChatStatus value : kAllChatStatuses)
    {
        chat_statuses.push_back(to_string(value));
    }
    EXPECT_EQ(chat_statuses, (std::vector<std::string_view>{"Active", "Completed", "Cancelled", "Failed"}));

    std::vector<std::string_view> entity_types;
    for (EmbeddingEntityType value : kAllEmbeddingEntityTypes)
    {
        entity_types.push_back(to_string(value));
    }
    EXPECT_EQ(entity_types, (std::vector<std::string_view>{"BashExecution", "Message"}));

    std::vector<std::string_view> interaction_types;
    for (InteractionType value : kAllInteractionTypes)
    {
        interaction_types.push_back(to_string(value));
    }
    EXPECT_EQ(interaction_types, (std::vector<std::string_view>{"BashExecution", "Chat"}));

    std::vector<std::string_view> response_types;
    for (ResponseType value : kAllResponseTypes)
    {
        response_types.push_back(to_string(value));
    }
    EXPECT_EQ(response_types, (std::vector<std::string_view>{"Clarification", "RecommendedCommand", "Information"}));
}

} // namespace
