// An in-memory `KeyStore` for tests: a saved key, none,
// or the error every call gives. It never touches the real credential store.

#pragma once

#include <expected>
#include <optional>
#include <utility>

#include "credentials.hpp"

namespace ben::app
{

class TestStore final : public KeyStore
{
public:
    explicit TestStore(std::expected<std::optional<ben::ai::ApiKey>, StoreError> state) : state_(std::move(state))
    {
    }

    [[nodiscard]] std::expected<std::optional<ben::ai::ApiKey>, StoreError> get() const override
    {
        return state_;
    }

    [[nodiscard]] std::expected<void, StoreError> set(const ben::ai::ApiKey& key) override
    {
        if (!state_)
        {
            return std::unexpected(state_.error());
        }
        state_ = key;
        return {};
    }

private:
    std::expected<std::optional<ben::ai::ApiKey>, StoreError> state_;
};

} // namespace ben::app
