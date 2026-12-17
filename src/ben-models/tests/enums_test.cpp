#include "ben/models/enums.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <string_view>
#include <vector>

namespace
{

using namespace ben::models;

template <typename Enum, std::size_t Count> std::vector<std::string_view> names(const std::array<Enum, Count>& values)
{
    std::vector<std::string_view> result;
    for (Enum value : values)
    {
        result.push_back(to_string(value));
    }
    return result;
}

// The stored names must never change, so existing rows stay readable.
TEST(Enums, StoredNamesAreFixed)
{
    EXPECT_EQ(names(kAllEmbeddingEntityTypes), (std::vector<std::string_view>{"BashExecution", "Message"}));
    EXPECT_EQ(names(kAllInteractionTypes), (std::vector<std::string_view>{"BashExecution", "Message"}));
    EXPECT_EQ(
        names(kAllRequestClassifications), (std::vector<std::string_view>{
                                               "CommandAssistance", "SessionTroubleshooting",
                                               "SessionTroubleshootingWithHistory", "Refinement", "FollowUp"}));
    EXPECT_EQ(
        names(kAllMessageStatuses),
        (std::vector<std::string_view>{"Pending", "Succeeded", "Unable", "Failed", "Cancelled"}));
    EXPECT_EQ(names(kAllOutputAttributions), (std::vector<std::string_view>{"Certain", "Uncertain", "Unattributable"}));
}

} // namespace
