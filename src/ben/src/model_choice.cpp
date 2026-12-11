#include "model_choice.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ben::app
{

namespace
{

struct PricedModel
{
    std::string_view id;
    ModelPrice price;
};

// Anthropic's standard list prices, from https://platform.claude.com/docs/en/about-claude/pricing
// (checked December 10, 2026), under the IDs the Models API reports. Older models are reported
// by their dated IDs, so those are listed as well. Claude Haiku 5.5 costs more for prompts over
// 100,000 tokens; Ben's prompts are far shorter, so its lower price is used. A model missing
// here is shown with an unknown price, so a stale entry costs only the order of the list.
constexpr std::array kPrices = {
    PricedModel{.id = "claude-fable-5-2", .price = {.input_cents = 800, .output_cents = 4000}},
    PricedModel{.id = "claude-mythos-5-2", .price = {.input_cents = 800, .output_cents = 4000}},
    PricedModel{.id = "claude-fable-5-1", .price = {.input_cents = 1000, .output_cents = 5000}},
    PricedModel{.id = "claude-mythos-5-1", .price = {.input_cents = 1000, .output_cents = 5000}},
    PricedModel{.id = "claude-fable-5", .price = {.input_cents = 1000, .output_cents = 5000}},
    PricedModel{.id = "claude-mythos-5", .price = {.input_cents = 1000, .output_cents = 5000}},
    PricedModel{.id = "claude-opus-5-5", .price = {.input_cents = 400, .output_cents = 2000}},
    PricedModel{.id = "claude-opus-5", .price = {.input_cents = 500, .output_cents = 2500}},
    PricedModel{.id = "claude-opus-4-8", .price = {.input_cents = 500, .output_cents = 2500}},
    PricedModel{.id = "claude-opus-4-7", .price = {.input_cents = 500, .output_cents = 2500}},
    PricedModel{.id = "claude-opus-4-6", .price = {.input_cents = 500, .output_cents = 2500}},
    PricedModel{.id = "claude-opus-4-5", .price = {.input_cents = 500, .output_cents = 2500}},
    PricedModel{.id = "claude-opus-4-5-20251101", .price = {.input_cents = 500, .output_cents = 2500}},
    PricedModel{.id = "claude-sonnet-5-5", .price = {.input_cents = 200, .output_cents = 1000}},
    PricedModel{.id = "claude-sonnet-5", .price = {.input_cents = 200, .output_cents = 1000}},
    PricedModel{.id = "claude-sonnet-4-6", .price = {.input_cents = 300, .output_cents = 1500}},
    PricedModel{.id = "claude-haiku-5-5", .price = {.input_cents = 10, .output_cents = 50}},
    PricedModel{.id = "claude-haiku-4-5", .price = {.input_cents = 100, .output_cents = 500}},
    PricedModel{.id = "claude-haiku-4-5-20251001", .price = {.input_cents = 100, .output_cents = 500}},
};

// Whether `left` costs more than `right` for Ben. A Chat reply has many more output tokens
// than input tokens, so the output price counts first.
bool costs_more(const ModelPrice& left, const ModelPrice& right)
{
    return std::pair(left.output_cents, left.input_cents) > std::pair(right.output_cents, right.input_cents);
}

} // namespace

std::optional<ModelPrice> known_price(std::string_view model_id)
{
    const auto found = std::ranges::find(kPrices, model_id, &PricedModel::id);
    if (found == kPrices.end())
    {
        return std::nullopt;
    }
    return found->price;
}

std::optional<ModelMenu> model_menu(const std::vector<ben::ai::ModelInfo>& models)
{
    struct Priced
    {
        const ben::ai::ModelInfo* model;
        ModelPrice price;
    };
    std::vector<Priced> priced;
    std::vector<const ben::ai::ModelInfo*> unpriced;
    for (const ben::ai::ModelInfo& model : models)
    {
        if (!model.structured_outputs)
        {
            continue;
        }
        if (const std::optional<ModelPrice> price = known_price(model.id))
        {
            priced.push_back({.model = &model, .price = *price});
        }
        else
        {
            unpriced.push_back(&model);
        }
    }
    if (priced.empty() && unpriced.empty())
    {
        return std::nullopt;
    }

    // The most expensive first. Stable, so models of the same price keep the API's order,
    // newest first.
    std::ranges::stable_sort(priced,
                             [](const Priced& left, const Priced& right)
                             {
                                 return costs_more(left.price, right.price);
                             });

    ModelMenu menu;
    for (const Priced& entry : priced)
    {
        menu.choices.push_back({.model = *entry.model, .price_known = true});
    }
    for (const ben::ai::ModelInfo* model : unpriced)
    {
        menu.choices.push_back({.model = *model, .price_known = false});
    }
    // The first of the cheapest, the newest if several cost the same; with no known price,
    // the first model offered.
    if (!priced.empty())
    {
        const ModelPrice cheapest = priced.back().price;
        const auto first_cheapest = std::ranges::find_if(priced,
                                                         [&cheapest](const Priced& entry)
                                                         {
                                                             return entry.price == cheapest;
                                                         });
        menu.default_index = static_cast<std::size_t>(first_cheapest - priced.begin());
    }
    return menu;
}

std::string menu_label(const ModelChoice& choice)
{
    if (choice.price_known)
    {
        return choice.model.display_name;
    }
    return choice.model.display_name + " (price unknown)";
}

} // namespace ben::app
