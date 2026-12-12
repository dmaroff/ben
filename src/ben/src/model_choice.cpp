#include "model_choice.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <ranges>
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

// The families Ben ranks, in the order shown. This is Ben's preferred display order, not a
// claim about how capable the models are.
constexpr std::array<std::string_view, 5> kFamilyOrder = {"fable", "mythos", "opus", "sonnet", "haiku"};

// A model ID taken apart: `claude-opus-4-5-20251101` is family "opus", version 4.5 and date
// 20251101. The older form, `claude-3-5-sonnet-20241022`, gives the same parts.
struct ModelName
{
    std::string_view family;
    std::vector<std::uint32_t> version;
    // 0 when the ID has no date.
    std::uint32_t date = 0;
};

constexpr std::size_t kDateLength = 8;

std::optional<std::uint32_t> parse_number(std::string_view text)
{
    std::uint32_t value = 0;
    const char* const end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (text.empty() || error != std::errc{} || stop != end)
    {
        return std::nullopt;
    }
    return value;
}

bool is_word(std::string_view text)
{
    return !text.empty() && std::ranges::all_of(
                                text,
                                [](char letter)
                                {
                                    return letter >= 'a' && letter <= 'z';
                                });
}

// `std::nullopt` unless the ID is "claude", one lowercase family word and numbers, with an
// eight-digit date allowed as the last number.
std::optional<ModelName> parse_model_id(std::string_view model_id)
{
    std::vector<std::string_view> parts;
    for (const auto part : std::views::split(model_id, '-'))
    {
        parts.emplace_back(part.begin(), part.end());
    }
    if (parts.size() < 2 || parts.front() != "claude")
    {
        return std::nullopt;
    }
    ModelName name;
    for (std::size_t index = 1; index < parts.size(); ++index)
    {
        const std::string_view part = parts[index];
        if (is_word(part))
        {
            if (!name.family.empty())
            {
                return std::nullopt;
            }
            name.family = part;
            continue;
        }
        const std::optional<std::uint32_t> number = parse_number(part);
        if (!number)
        {
            return std::nullopt;
        }
        if (index + 1 == parts.size() && part.size() == kDateLength)
        {
            name.date = *number;
        }
        else
        {
            name.version.push_back(*number);
        }
    }
    if (name.family.empty())
    {
        return std::nullopt;
    }
    return name;
}

// Where a family goes: the ranked families in their order, then any other family.
std::size_t family_rank(std::string_view family)
{
    return static_cast<std::size_t>(std::ranges::find(kFamilyOrder, family) - kFamilyOrder.begin());
}

// -1, 0 or 1 as `left` is an older, the same or a newer version than `right`, by number:
// 5.5 is newer than 5.2, and 5 is the same as 5.0.
int compare_versions(const std::vector<std::uint32_t>& left, const std::vector<std::uint32_t>& right)
{
    const std::size_t length = std::max(left.size(), right.size());
    for (std::size_t index = 0; index < length; ++index)
    {
        const std::uint32_t left_part = index < left.size() ? left[index] : 0;
        const std::uint32_t right_part = index < right.size() ? right[index] : 0;
        if (left_part != right_part)
        {
            return left_part < right_part ? -1 : 1;
        }
    }
    return 0;
}

// Whether `left` is shown before `right`. Ranked families come first in their order, then
// other families in alphabetical order; within a family, the highest version first, then
// the latest date. IDs that do not parse come last.
bool shown_before(const std::optional<ModelName>& left, const std::optional<ModelName>& right)
{
    if (!left || !right)
    {
        return left.has_value() && !right.has_value();
    }
    const std::size_t left_rank = family_rank(left->family);
    const std::size_t right_rank = family_rank(right->family);
    if (left_rank != right_rank)
    {
        return left_rank < right_rank;
    }
    if (left->family != right->family)
    {
        return left->family < right->family;
    }
    if (const int order = compare_versions(left->version, right->version); order != 0)
    {
        return order > 0;
    }
    return left->date > right->date;
}

// Whether `left` costs less than `right` for Ben. A Chat reply has many more output tokens
// than input tokens, so the output price counts first.
bool costs_less(const ModelPrice& left, const ModelPrice& right)
{
    return std::pair(left.output_cents, left.input_cents) < std::pair(right.output_cents, right.input_cents);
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
    struct Offered
    {
        const ben::ai::ModelInfo* model;
        std::optional<ModelName> name;
        std::optional<ModelPrice> price;
    };
    std::vector<Offered> offered;
    for (const ben::ai::ModelInfo& model : models)
    {
        if (model.structured_outputs)
        {
            offered.push_back({.model = &model, .name = parse_model_id(model.id), .price = known_price(model.id)});
        }
    }
    if (offered.empty())
    {
        return std::nullopt;
    }

    // Stable, so models that cannot be told apart keep the API's order.
    std::ranges::stable_sort(
        offered,
        [](const Offered& left, const Offered& right)
        {
            return shown_before(left.name, right.name);
        });

    ModelMenu menu;
    std::optional<ModelPrice> cheapest;
    for (const Offered& entry : offered)
    {
        // The first of the cheapest in the order shown; with no known price, the first model.
        if (entry.price && (!cheapest || costs_less(*entry.price, *cheapest)))
        {
            cheapest = entry.price;
            menu.default_index = menu.choices.size();
        }
        menu.choices.push_back({.model = *entry.model, .price_known = entry.price.has_value()});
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
