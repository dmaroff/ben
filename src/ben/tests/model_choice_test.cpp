#include "model_choice.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace
{

using ben::ai::ModelInfo;
using namespace ben::app;

ModelInfo model(std::string id, bool structured_outputs = true)
{
    std::string name = "Name of " + id;
    return ModelInfo{.id = std::move(id), .display_name = std::move(name), .structured_outputs = structured_outputs};
}

std::vector<std::string> ids_of(const ModelMenu& menu)
{
    std::vector<std::string> ids;
    for (const ModelChoice& choice : menu.choices)
    {
        ids.push_back(choice.model.id);
    }
    return ids;
}

TEST(KnownPrice, IsLookedUpByTheExactId)
{
    EXPECT_EQ(known_price("claude-haiku-5-5"), (ModelPrice{.input_cents = 10, .output_cents = 50}));
    EXPECT_EQ(known_price("claude-opus-5-5"), (ModelPrice{.input_cents = 400, .output_cents = 2000}));
    // Older models are reported by their dated IDs.
    EXPECT_EQ(known_price("claude-haiku-4-5-20251001"), known_price("claude-haiku-4-5"));
    EXPECT_EQ(known_price("claude-haiku-4-5-20251001"), (ModelPrice{.input_cents = 100, .output_cents = 500}));
    // Never guessed from a similar name.
    EXPECT_EQ(known_price("claude-haiku-5-5-20270101"), std::nullopt);
    EXPECT_EQ(known_price("Claude-Haiku-5-5"), std::nullopt);
    EXPECT_EQ(known_price("claude-haiku"), std::nullopt);
    EXPECT_EQ(known_price(""), std::nullopt);
}

TEST(ModelMenu, OffersOnlyModelsWithStructuredOutputs)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-opus-5-5", false),
        model("claude-sonnet-5-5"),
        model("claude-haiku-5-5", false),
        model("new-model", false),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), std::vector<std::string>{"claude-sonnet-5-5"});
    EXPECT_EQ(menu->default_index, 0U);
}

TEST(ModelMenu, FamiliesGoFableMythosOpusSonnetHaikuAndTheCheapestIsChosen)
{
    // In the API's order, newest first.
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-sonnet-5-5"),
        model("claude-haiku-5-5"),
        model("claude-mythos-5-2"),
        model("claude-fable-5-2"),
        model("claude-opus-5-5"),
        model("claude-haiku-4-5-20251001"),
        model("claude-fable-5-1"),
        model("claude-sonnet-4-6"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(
        ids_of(*menu), (std::vector<std::string>{
                           "claude-fable-5-2",
                           "claude-fable-5-1",
                           "claude-mythos-5-2",
                           "claude-opus-5-5",
                           "claude-sonnet-5-5",
                           "claude-sonnet-4-6",
                           "claude-haiku-5-5",
                           "claude-haiku-4-5-20251001",
                       }));
    // Claude Haiku 5.5, wherever the cheapest model is in the list.
    EXPECT_EQ(menu->default_index, 6U);
    for (const ModelChoice& choice : menu->choices)
    {
        EXPECT_TRUE(choice.price_known) << choice.model.id;
    }
}

TEST(ModelMenu, TheCheapestIsChosenEvenWhenItIsNotLast)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-haiku-4-5"),
        model("claude-sonnet-5-5"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), (std::vector<std::string>{"claude-sonnet-5-5", "claude-haiku-4-5"}));
    // Claude Haiku 4.5 costs $5 per million output tokens, Claude Sonnet 5.5 $10.
    EXPECT_EQ(menu->default_index, 1U);

    const std::optional<ModelMenu> priced_above = model_menu({
        model("claude-sonnet-4-6"),
        model("claude-sonnet-5-5"),
        model("claude-opus-4-8"),
    });
    ASSERT_TRUE(priced_above.has_value());
    EXPECT_EQ(
        ids_of(*priced_above), (std::vector<std::string>{"claude-opus-4-8", "claude-sonnet-5-5", "claude-sonnet-4-6"}));
    EXPECT_EQ(priced_above->default_index, 1U);
}

TEST(ModelMenu, VersionsAreComparedAsNumbersNewestFirst)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-opus-5"),
        model("claude-opus-4-10"),
        model("claude-opus-5-5"),
        model("claude-opus-4-8"),
        model("claude-opus-5-2"),
        model("claude-opus-4-5-20251101"),
        model("claude-opus-5-1"),
        model("claude-opus-4-9"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(
        ids_of(*menu), (std::vector<std::string>{
                           "claude-opus-5-5",
                           "claude-opus-5-2",
                           "claude-opus-5-1",
                           "claude-opus-5",
                           "claude-opus-4-10",
                           "claude-opus-4-9",
                           "claude-opus-4-8",
                           "claude-opus-4-5-20251101",
                       }));
}

TEST(ModelMenu, AHigherVersionDoesNotMoveAModelOutOfItsFamily)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-haiku-9"),
        model("claude-sonnet-7-1"),
        model("claude-opus-4-6"),
        model("claude-fable-5"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(
        ids_of(*menu),
        (std::vector<std::string>{"claude-fable-5", "claude-opus-4-6", "claude-sonnet-7-1", "claude-haiku-9"}));
}

TEST(ModelMenu, TheDateBreaksATieAndTheOlderIdFormIsUnderstood)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-3-5-sonnet-20240620"),
        model("claude-sonnet-4-6"),
        model("claude-3-5-sonnet-20241022"),
        model("claude-3-haiku-20240307"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(
        ids_of(*menu), (std::vector<std::string>{
                           "claude-sonnet-4-6",
                           "claude-3-5-sonnet-20241022",
                           "claude-3-5-sonnet-20240620",
                           "claude-3-haiku-20240307",
                       }));
}

TEST(ModelMenu, OtherFamiliesFollowAlphabeticallyAndUnreadableIdsComeLastInTheApisOrder)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("Claude-Opus-9"),
        model("claude-next-1"),
        model("claude-sonnet-5-5"),
        model("claude-mini"),
        model("claude-opus-5-x"),
        model("claude-next-2"),
        model("claude-haiku-5-5"),
        model("gpt-like-1"),
        model("claude-apex-3"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(
        ids_of(*menu), (std::vector<std::string>{
                           "claude-sonnet-5-5",
                           "claude-haiku-5-5",
                           "claude-apex-3",
                           "claude-mini",
                           "claude-next-2",
                           "claude-next-1",
                           "Claude-Opus-9",
                           "claude-opus-5-x",
                           "gpt-like-1",
                       }));
    // An unknown price is never taken to be low.
    EXPECT_EQ(menu->default_index, 1U);
    EXPECT_TRUE(menu->choices[1].price_known);
    for (std::size_t index = 2; index < menu->choices.size(); ++index)
    {
        EXPECT_FALSE(menu->choices[index].price_known) << menu->choices[index].model.id;
    }
}

TEST(ModelMenu, AModelOfARankedFamilyWithAnUnknownPriceKeepsItsPlace)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-haiku-5-5"),
        model("claude-opus-6"),
        model("claude-opus-5-5"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), (std::vector<std::string>{"claude-opus-6", "claude-opus-5-5", "claude-haiku-5-5"}));
    EXPECT_FALSE(menu->choices[0].price_known);
    EXPECT_EQ(menu->default_index, 2U);
}

TEST(ModelMenu, ModelsThatCannotBeToldApartKeepTheApisOrder)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-opus-5"),
        model("claude-opus-5-0"),
        model("claude-x-1"),
        model("claude-y-1-a"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(
        ids_of(*menu), (std::vector<std::string>{"claude-opus-5", "claude-opus-5-0", "claude-x-1", "claude-y-1-a"}));
}

TEST(ModelMenu, WithNoKnownPriceTheFirstModelIsChosen)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-old", false),
        model("claude-next-1"),
        model("claude-next-2"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), (std::vector<std::string>{"claude-next-2", "claude-next-1"}));
    EXPECT_EQ(menu->default_index, 0U);
}

TEST(ModelMenu, NoCompatibleModelMeansNoMenu)
{
    EXPECT_EQ(model_menu({}), std::nullopt);
    EXPECT_EQ(model_menu({model("claude-haiku-5-5", false), model("claude-next", false)}), std::nullopt);
}

TEST(ModelMenu, KeepsTheIdAndNameFromTheModelList)
{
    const ModelInfo listed{.id = "claude-haiku-5-5", .display_name = "Claude Haiku 5.5", .structured_outputs = true};
    const std::optional<ModelMenu> menu = model_menu({listed});
    ASSERT_TRUE(menu.has_value());
    ASSERT_EQ(menu->choices.size(), 1U);
    EXPECT_EQ(menu->choices[0].model, listed);
}

TEST(MenuLabel, IsTheNameAloneOrMarksAnUnknownPrice)
{
    const ModelInfo haiku{.id = "claude-haiku-5-5", .display_name = "Claude Haiku 5.5", .structured_outputs = true};
    const ModelInfo next{.id = "claude-next", .display_name = "Claude Next", .structured_outputs = true};
    EXPECT_EQ(menu_label({.model = haiku, .price_known = true}), "Claude Haiku 5.5");
    EXPECT_EQ(menu_label({.model = next, .price_known = false}), "Claude Next (price unknown)");
}

} // namespace
