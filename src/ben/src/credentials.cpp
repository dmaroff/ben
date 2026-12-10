#include "credentials.hpp"

#include <libsecret/secret.h>

#include <format>
#include <memory>
#include <utility>

namespace ben::app
{

namespace
{

// The content type of each saved secret.
constexpr const char* kContentType = "application/octet-stream";

// Releases each GLib and libsecret object, so `Owned<T>` below can hold any of them.
struct Release
{
    void operator()(GError* error) const noexcept
    {
        g_error_free(error);
    }
    void operator()(SecretService* service) const noexcept
    {
        g_object_unref(service);
    }
    void operator()(SecretCollection* collection) const noexcept
    {
        g_object_unref(collection);
    }
    void operator()(SecretItem* item) const noexcept
    {
        g_object_unref(item);
    }
    void operator()(SecretValue* value) const noexcept
    {
        secret_value_unref(value);
    }
    void operator()(GHashTable* table) const noexcept
    {
        g_hash_table_unref(table);
    }
    // A list of items found by a search, each holding a reference.
    void operator()(GList* items) const noexcept
    {
        g_list_free_full(items, g_object_unref);
    }
};

// One reference to a GLib object, released when destroyed.
template <typename T> using Owned = std::unique_ptr<T, Release>;

// The store's message, or `fallback` if it gave none. libsecret and D-Bus messages
// describe the call that failed; they never hold the secret.
StoreError store_error(GError* raw, std::string_view fallback)
{
    const Owned<GError> error(raw);
    if (error && error->message != nullptr)
    {
        return StoreError{.reason = error->message};
    }
    return StoreError{.reason = std::string(fallback)};
}

StoreError locked_error()
{
    return StoreError{.reason = "the credential store is locked; unlock it and try again"};
}

StoreError ambiguous_error()
{
    return StoreError{.reason = "more than one saved API key was found; remove the extra entries in the credential "
                                "store and try again"};
}

std::expected<Owned<SecretService>, StoreError> connect()
{
    GError* error = nullptr;
    Owned<SecretService> service(secret_service_get_sync(SECRET_SERVICE_OPEN_SESSION, nullptr, &error));
    if (!service)
    {
        const StoreError cause = store_error(error, "no reason was given");
        return std::unexpected(
            StoreError{.reason = std::format("the Secret Service is not available ({})", cause.reason)});
    }
    return service;
}

// The attributes Ben's entry is searched and saved with. The table points into `service`
// and `user`, which must outlive it.
Owned<GHashTable> attributes(const std::string& service, const std::string& user)
{
    Owned<GHashTable> table(g_hash_table_new(g_str_hash, g_str_equal));
    // GLib takes untyped pointers; the strings are only read.
    g_hash_table_insert(table.get(), const_cast<char*>("service"), const_cast<char*>(service.c_str()));
    g_hash_table_insert(table.get(), const_cast<char*>("username"), const_cast<char*>(user.c_str()));
    return table;
}

// Every entry with these attributes, in any collection. Locked ones are unlocked first,
// and their secrets are loaded. With no schema, libsecret matches the attributes alone, so
// an entry made by any program with the same attributes is found.
std::expected<Owned<GList>, StoreError> find(SecretService* service, GHashTable* table)
{
    GError* error = nullptr;
    const auto flags =
        static_cast<SecretSearchFlags>(SECRET_SEARCH_ALL | SECRET_SEARCH_UNLOCK | SECRET_SEARCH_LOAD_SECRETS);
    Owned<GList> items(secret_service_search_sync(service, nullptr, table, flags, nullptr, &error));
    if (error != nullptr)
    {
        return std::unexpected(store_error(error, "the credential store could not be searched"));
    }
    return items;
}

} // namespace

std::string label(CredentialIdentity identity)
{
    return std::format("keyring:{}@{}", identity.user, identity.service);
}

std::string to_string(const StoreError& error)
{
    return std::format("cannot use the OS credential store: {}", error.reason);
}

OsKeyStore::OsKeyStore(CredentialIdentity identity) : service_(identity.service), user_(identity.user)
{
}

std::expected<std::optional<ben::ai::ApiKey>, StoreError> OsKeyStore::get() const
{
    std::expected<Owned<SecretService>, StoreError> service = connect();
    if (!service)
    {
        return std::unexpected(std::move(service.error()));
    }
    const Owned<GHashTable> table = attributes(service_, user_);
    std::expected<Owned<GList>, StoreError> items = find(service->get(), table.get());
    if (!items)
    {
        return std::unexpected(std::move(items.error()));
    }
    switch (g_list_length(items->get()))
    {
        case 0:
            return std::nullopt;
        case 1:
            break;
        default:
            return std::unexpected(ambiguous_error());
    }

    SecretItem* item = SECRET_ITEM(items->get()->data);
    if (secret_item_get_locked(item))
    {
        return std::unexpected(locked_error());
    }
    Owned<SecretValue> value(secret_item_get_secret(item));
    if (!value)
    {
        GError* error = nullptr;
        if (!secret_item_load_secret_sync(item, nullptr, &error))
        {
            return std::unexpected(store_error(error, "the saved API key could not be read"));
        }
        value.reset(secret_item_get_secret(item));
    }
    if (!value)
    {
        return std::unexpected(StoreError{.reason = "the saved API key could not be read"});
    }
    gsize length = 0;
    const gchar* bytes = secret_value_get(value.get(), &length);
    // A secret that is not UTF-8 is an error, not a missing key.
    if (!g_utf8_validate_len(bytes, length, nullptr))
    {
        return std::unexpected(StoreError{.reason = "the saved API key is not valid UTF-8"});
    }
    // An empty or blank saved key is no key.
    return ben::ai::ApiKey::create(std::string(bytes, length));
}

std::expected<void, StoreError> OsKeyStore::set(const ben::ai::ApiKey& key)
{
    std::expected<Owned<SecretService>, StoreError> service = connect();
    if (!service)
    {
        return std::unexpected(std::move(service.error()));
    }
    const Owned<GHashTable> table = attributes(service_, user_);
    std::expected<Owned<GList>, StoreError> items = find(service->get(), table.get());
    if (!items)
    {
        return std::unexpected(std::move(items.error()));
    }
    // libsecret copies the key into its own memory.
    const Owned<SecretValue> value(
        secret_value_new(key.secret().data(), static_cast<gssize>(key.secret().size()), kContentType));
    GError* error = nullptr;

    switch (g_list_length(items->get()))
    {
        case 0:
            break;
        case 1:
        {
            // The existing entry's secret changes, so no second entry
            // is made, and its label and attributes stay as they were.
            SecretItem* item = SECRET_ITEM(items->get()->data);
            if (secret_item_get_locked(item))
            {
                return std::unexpected(locked_error());
            }
            if (!secret_item_set_secret_sync(item, value.get(), nullptr, &error))
            {
                return std::unexpected(store_error(error, "the API key could not be saved"));
            }
            return {};
        }
        default:
            return std::unexpected(ambiguous_error());
    }

    // No entry yet: a new one in the default collection, unlocked first if needed.
    const Owned<SecretCollection> collection(secret_collection_for_alias_sync(service->get(), SECRET_COLLECTION_DEFAULT,
                                                                              SECRET_COLLECTION_NONE, nullptr, &error));
    if (!collection)
    {
        return std::unexpected(store_error(error, "the credential store has no default collection"));
    }
    if (secret_collection_get_locked(collection.get()))
    {
        // A one-element list on the stack: libsecret only reads it.
        GList locked{.data = collection.get(), .next = nullptr, .prev = nullptr};
        GList* unlocked = nullptr;
        const gint count = secret_service_unlock_sync(service->get(), &locked, nullptr, &unlocked, &error);
        const Owned<GList> unlocked_owner(unlocked);
        if (error != nullptr)
        {
            return std::unexpected(store_error(error, "the credential store could not be unlocked"));
        }
        // Dismissing the unlock prompt leaves it locked.
        if (count == 0)
        {
            return std::unexpected(locked_error());
        }
    }
    // No schema, so libsecret adds no attribute of its own: the entry has exactly Ben's
    // two attributes.
    const std::string entry_label = label({.service = service_, .user = user_});
    const Owned<SecretItem> created(secret_item_create_sync(collection.get(), nullptr, table.get(), entry_label.c_str(),
                                                            value.get(), SECRET_ITEM_CREATE_REPLACE, nullptr, &error));
    if (!created)
    {
        return std::unexpected(store_error(error, "the API key could not be saved"));
    }
    return {};
}

} // namespace ben::app
