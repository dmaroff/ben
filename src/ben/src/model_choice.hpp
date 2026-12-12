// Which models setup offers, in what order, and which one is chosen at first. Private to the
// `ben` program. No terminal and no keys: setup's menu shows the result.
//
// Only models the Models API says support structured outputs are offered, since every Chat
// reply needs them. They are grouped by family: Fable, Mythos, Opus, Sonnet, Haiku, then any
// other family in alphabetical order. This is Ben's preferred display order, not a claim
// about the models' relative capabilities. Within a family the highest version comes first,
// compared by number (5.5 before 5.2 before 5). IDs Ben cannot take apart come last, in the
// API's order.
//
// The cheapest model whose price Ben knows is chosen at first, wherever it is in the list.
// Models whose price Ben does not know are marked as such, and an unknown price is never
// taken to be low. Prices are never shown.

#pragma once

#include "ben/anthropic.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::app
{

// A model's list price, in US cents per million tokens: input, then output.
struct ModelPrice
{
    std::uint32_t input_cents = 0;
    std::uint32_t output_cents = 0;

    bool operator==(const ModelPrice&) const = default;
};

// The list price of the model with exactly this ID, if Ben knows it.
[[nodiscard]] std::optional<ModelPrice> known_price(std::string_view model_id);

// One line of the model menu.
struct ModelChoice
{
    ben::ai::ModelInfo model;
    // Ben knows its price.
    bool price_known = false;

    bool operator==(const ModelChoice&) const = default;
};

// The models setup offers, in the order shown, and the one chosen at first.
struct ModelMenu
{
    std::vector<ModelChoice> choices;
    // An index into `choices`.
    std::size_t default_index = 0;

    bool operator==(const ModelMenu&) const = default;
};

// The menu for the models in `models`, in the API's order. `std::nullopt` when none of them
// supports structured outputs.
[[nodiscard]] std::optional<ModelMenu> model_menu(const std::vector<ben::ai::ModelInfo>& models);

// The text of a menu line: the model's display name, marked when its price is unknown.
[[nodiscard]] std::string menu_label(const ModelChoice& choice);

} // namespace ben::app
