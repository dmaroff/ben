// The macOS `OsKeyStore`: the user's Keychain, through the Security framework.
//
// Ben's entry is a generic password with the same names as on Linux: service `ben`, account
// `anthropic-api-key` and the label `keyring:anthropic-api-key@ben`. A search matches the
// service and account alone, in every keychain on the user's search list.

#include "credentials.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include <format>
#include <memory>
#include <type_traits>
#include <utility>

namespace ben::app
{

namespace
{

// Releases any Core Foundation object, so `Owned<T>` below can hold any of them.
struct Release
{
    void operator()(CFTypeRef object) const noexcept
    {
        CFRelease(object);
    }
};

// One reference to a Core Foundation object (`T` is its `...Ref` pointer type), released when
// destroyed. Only for objects from a Create or Copy call, which the caller owns.
template <typename T> using Owned = std::unique_ptr<std::remove_pointer_t<T>, Release>;

// A Core Foundation string with a copy of `text`, which is UTF-8.
Owned<CFStringRef> cf_string(std::string_view text)
{
    return Owned<CFStringRef>(CFStringCreateWithBytes(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(text.data()), static_cast<CFIndex>(text.size()),
        kCFStringEncodingUTF8, false));
}

// `text` as UTF-8, or `fallback` if it cannot be converted.
std::string to_utf8(CFStringRef text, std::string_view fallback)
{
    if (text == nullptr)
    {
        return std::string(fallback);
    }
    const CFIndex length = CFStringGetLength(text);
    const CFIndex capacity = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    std::string buffer(static_cast<std::size_t>(capacity), '\0');
    if (!CFStringGetCString(text, buffer.data(), capacity, kCFStringEncodingUTF8))
    {
        return std::string(fallback);
    }
    buffer.resize(std::char_traits<char>::length(buffer.c_str()));
    return buffer;
}

// The Security framework's description of `status`, or `fallback` with the code if it gives
// none. Its messages describe the call that failed; they never hold the secret.
StoreError store_error(OSStatus status, std::string_view fallback)
{
    const Owned<CFStringRef> message(SecCopyErrorMessageString(status, nullptr));
    const std::string text = to_utf8(message.get(), "");
    if (text.empty())
    {
        return StoreError{.reason = std::format("{} (error {})", fallback, status)};
    }
    return StoreError{.reason = text};
}

StoreError locked_error()
{
    return StoreError{.reason = "the credential store is locked; unlock it and try again"};
}

StoreError ambiguous_error()
{
    return StoreError{
        .reason = "more than one saved API key was found; remove the extra entries in the credential "
                  "store and try again"};
}

// A failure of a Keychain call: a locked keychain whose unlock prompt could not be shown is
// reported as locked, and anything else with the framework's own message.
StoreError call_error(OSStatus status, std::string_view fallback)
{
    if (status == errSecInteractionNotAllowed)
    {
        return locked_error();
    }
    return store_error(status, fallback);
}

// A new query that matches Ben's entry: a generic password with this service and account.
Owned<CFMutableDictionaryRef> query(const std::string& service, const std::string& user)
{
    Owned<CFMutableDictionaryRef> dictionary(CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
    const Owned<CFStringRef> service_text = cf_string(service);
    const Owned<CFStringRef> user_text = cf_string(user);
    CFDictionarySetValue(dictionary.get(), kSecClass, kSecClassGenericPassword);
    CFDictionarySetValue(dictionary.get(), kSecAttrService, service_text.get());
    CFDictionarySetValue(dictionary.get(), kSecAttrAccount, user_text.get());
    return dictionary;
}

// How many entries match: any number, since keychains on the search list can each hold one.
// Only their attributes are read, never their secrets.
std::expected<CFIndex, StoreError> count(const std::string& service, const std::string& user)
{
    const Owned<CFMutableDictionaryRef> search = query(service, user);
    CFDictionarySetValue(search.get(), kSecMatchLimit, kSecMatchLimitAll);
    CFDictionarySetValue(search.get(), kSecReturnAttributes, kCFBooleanTrue);
    CFTypeRef raw = nullptr;
    const OSStatus status = SecItemCopyMatching(search.get(), &raw);
    const Owned<CFTypeRef> found(raw);
    if (status == errSecItemNotFound)
    {
        return 0;
    }
    if (status != errSecSuccess)
    {
        return std::unexpected(call_error(status, "the credential store could not be searched"));
    }
    if (!found || CFGetTypeID(found.get()) != CFArrayGetTypeID())
    {
        return std::unexpected(StoreError{.reason = "the credential store gave an unexpected search result"});
    }
    return CFArrayGetCount(static_cast<CFArrayRef>(found.get()));
}

} // namespace

std::expected<std::optional<ben::ai::ApiKey>, StoreError> OsKeyStore::get() const
{
    const std::expected<CFIndex, StoreError> entries = count(service_, user_);
    if (!entries)
    {
        return std::unexpected(entries.error());
    }
    switch (*entries)
    {
        case 0:
            return std::nullopt;
        case 1:
            break;
        default:
            return std::unexpected(ambiguous_error());
    }

    // The one entry's secret. A locked keychain shows its own unlock prompt here.
    const Owned<CFMutableDictionaryRef> search = query(service_, user_);
    CFDictionarySetValue(search.get(), kSecMatchLimit, kSecMatchLimitOne);
    CFDictionarySetValue(search.get(), kSecReturnData, kCFBooleanTrue);
    CFTypeRef raw = nullptr;
    const OSStatus status = SecItemCopyMatching(search.get(), &raw);
    const Owned<CFTypeRef> value(raw);
    if (status == errSecItemNotFound)
    {
        return std::nullopt;
    }
    if (status != errSecSuccess)
    {
        return std::unexpected(call_error(status, "the saved API key could not be read"));
    }
    if (!value || CFGetTypeID(value.get()) != CFDataGetTypeID())
    {
        return std::unexpected(StoreError{.reason = "the saved API key could not be read"});
    }
    const auto data = static_cast<CFDataRef>(value.get());
    std::string text(
        reinterpret_cast<const char*>(CFDataGetBytePtr(data)), static_cast<std::size_t>(CFDataGetLength(data)));
    // A secret that is not UTF-8 is an error, not a missing key.
    if (!ben::ai::is_valid_utf8(text))
    {
        return std::unexpected(StoreError{.reason = "the saved API key is not valid UTF-8"});
    }
    // An empty or blank saved key is no key.
    return ben::ai::ApiKey::create(std::move(text));
}

std::expected<void, StoreError> OsKeyStore::set(const ben::ai::ApiKey& key)
{
    const std::expected<CFIndex, StoreError> entries = count(service_, user_);
    if (!entries)
    {
        return std::unexpected(entries.error());
    }
    // The Security framework copies the key into its own memory.
    const Owned<CFDataRef> value(CFDataCreate(
        kCFAllocatorDefault, reinterpret_cast<const UInt8*>(key.secret().data()),
        static_cast<CFIndex>(key.secret().size())));

    switch (*entries)
    {
        case 0:
            break;
        case 1:
        {
            // The existing entry's secret changes, so no second entry is made, and its label
            // and attributes stay as they were.
            const Owned<CFMutableDictionaryRef> search = query(service_, user_);
            const Owned<CFMutableDictionaryRef> changes(CFDictionaryCreateMutable(
                kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
            CFDictionarySetValue(changes.get(), kSecValueData, value.get());
            const OSStatus status = SecItemUpdate(search.get(), changes.get());
            if (status != errSecSuccess)
            {
                return std::unexpected(call_error(status, "the API key could not be saved"));
            }
            return {};
        }
        default:
            return std::unexpected(ambiguous_error());
    }

    // No entry yet: a new one in the default keychain, which shows its own unlock prompt if
    // it is locked.
    const Owned<CFMutableDictionaryRef> entry = query(service_, user_);
    const Owned<CFStringRef> entry_label = cf_string(label({.service = service_, .user = user_}));
    CFDictionarySetValue(entry.get(), kSecAttrLabel, entry_label.get());
    CFDictionarySetValue(entry.get(), kSecValueData, value.get());
    const OSStatus status = SecItemAdd(entry.get(), nullptr);
    if (status != errSecSuccess)
    {
        return std::unexpected(call_error(status, "the API key could not be saved"));
    }
    return {};
}

} // namespace ben::app
