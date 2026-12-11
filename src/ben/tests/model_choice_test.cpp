#include "model_choice.hpp"

#include <gtest/gtest.h>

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

TEST(ModelMenu, KnownPricesGoFromTheMostExpensiveToTheCheapestAndTheCheapestIsChosen)
{
    // In the API's order, newest first.
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-sonnet-5-5"),
        model("claude-haiku-5-5"),
        model("claude-fable-5-2"),
        model("claude-opus-5-5"),
        model("claude-haiku-4-5-20251001"),
        model("claude-fable-5-1"),
        model("claude-sonnet-4-6"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), (std::vector<std::string>{
                                 "claude-fable-5-1",
                                 "claude-fable-5-2",
                                 "claude-opus-5-5",
                                 "claude-sonnet-4-6",
                                 "claude-sonnet-5-5",
                                 "claude-haiku-4-5-20251001",
                                 "claude-haiku-5-5",
                             }));
    EXPECT_EQ(menu->default_index, 6U);
    for (const ModelChoice& choice : menu->choices)
    {
        EXPECT_TRUE(choice.price_known) << choice.model.id;
    }
}

TEST(ModelMenu, ModelsOfTheSamePriceKeepTheApisOrderAndTheNewestCheapestIsChosen)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-opus-5"),
        model("claude-sonnet-5-5"),
        model("claude-opus-4-8"),
        model("claude-sonnet-5"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), (std::vector<std::string>{
                                 "claude-opus-5",
                                 "claude-opus-4-8",
                                 "claude-sonnet-5-5",
                                 "claude-sonnet-5",
                             }));
    EXPECT_EQ(menu->default_index, 2U);
}

TEST(ModelMenu, UnknownPricesComeLastInTheApisOrderAndAreNeverChosenFirst)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-next-1"),
        model("claude-sonnet-5-5"),
        model("claude-mini"),
        model("claude-haiku-5-5"),
    });
    ASSERT_TRUE(menu.has_value());
    EXPECT_EQ(ids_of(*menu), (std::vector<std::string>{
                                 "claude-sonnet-5-5",
                                 "claude-haiku-5-5",
                                 "claude-next-1",
                                 "claude-mini",
                             }));
    EXPECT_EQ(menu->default_index, 1U);
    EXPECT_TRUE(menu->choices[1].price_known);
    EXPECT_FALSE(menu->choices[2].price_known);
    EXPECT_FALSE(menu->choices[3].price_known);
}

TEST(ModelMenu, WithNoKnownPriceTheFirstModelIsChosen)
{
    const std::optional<ModelMenu> menu = model_menu({
        model("claude-old", false),
        model("claude-next-2"),
        model("claude-next-1"),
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
