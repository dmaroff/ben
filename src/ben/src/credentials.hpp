// Where Ben keeps the Anthropic API key: the operating system's credential store, never
// the settings file (CFG-5). On Linux, the Secret Service (GNOME Keyring, KWallet and
// others), through libsecret; on macOS, the user's Keychain, through the Security
// framework. Private to the `ben` program.
//
// Ben's entry has a fixed form, so a saved key is always found again: attributes `service`
// and `username` only, the label `keyring:<user>@<service>`, and a new entry in the default
// collection.
//
// `KeyStore` is the seam: commands and the launch check use it, and tests use an in-memory
// store instead of the real one.

#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include "ben/ai.hpp"

namespace ben::app
{

// The entry's service and user names in the credential store.
struct CredentialIdentity
{
    std::string_view service;
    std::string_view user;
};

// Ben's own entry.
inline constexpr CredentialIdentity kBenCredential{.service = "ben", .user = "anthropic-api-key"};

// The label shown in the store's own windows:
// `keyring:anthropic-api-key@ben` for Ben's entry.
[[nodiscard]] std::string label(CredentialIdentity identity);

// The credential store could not be used. This is never reported as "not set". The
// reason never holds a key.
struct StoreError
{
    std::string reason;

    bool operator==(const StoreError&) const = default;
};

// `cannot use the OS credential store: <reason>`.
[[nodiscard]] std::string to_string(const StoreError& error);

class KeyStore
{
public:
    virtual ~KeyStore() = default;

    // The saved key, or `std::nullopt` if there is none.
    [[nodiscard]] virtual std::expected<std::optional<ben::ai::ApiKey>, StoreError> get() const = 0;
    // Saves `key`, replacing any saved key.
    [[nodiscard]] virtual std::expected<void, StoreError> set(const ben::ai::ApiKey& key) = 0;

protected:
    KeyStore() = default;
    KeyStore(const KeyStore&) = default;
    KeyStore& operator=(const KeyStore&) = default;
};

// The operating system's credential store. Each call connects to the Secret Service on
// Linux, or searches the Keychain on macOS. A locked entry, collection or keychain is
// unlocked first, which can show the store's own unlock prompt; if it stays locked, the call
// fails.
class OsKeyStore final : public KeyStore
{
public:
    // Tests pass an identity of their own, so they never touch Ben's entry.
    explicit OsKeyStore(CredentialIdentity identity = kBenCredential);

    [[nodiscard]] std::expected<std::optional<ben::ai::ApiKey>, StoreError> get() const override;
    [[nodiscard]] std::expected<void, StoreError> set(const ben::ai::ApiKey& key) override;

private:
    std::string service_;
    std::string user_;
};

} // namespace ben::app
