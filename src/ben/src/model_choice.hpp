// Which models setup offers, in what order, and which one is chosen at first. Private to the
// `ben` program. No terminal and no keys: setup's menu shows the result.
//
// Only models the Models API says support structured outputs are offered, since every Chat
// reply needs them. Models whose price Ben knows come first, the most expensive at the top
// and the cheapest at the bottom; the cheapest is chosen at first. Models whose price Ben
// does not know follow, in the API's order, marked as such; an unknown price is never taken
// to be low. Prices only order the list: they are never shown.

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
