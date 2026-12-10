#include "credentials.hpp"

#include <gtest/gtest.h>

#include <libsecret/secret.h>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <format>
#include <map>
#include <optional>
#include <string>

#include "test_store.hpp"

namespace
{

using namespace ben::app;
using ben::ai::ApiKey;

ApiKey key(const char* text)
{
    return ApiKey::create(text).value();
}

TEST(Credentials, BensEntryHasAFixedServiceUserAndLabel)
{
    EXPECT_EQ(kBenCredential.service, "ben");
    EXPECT_EQ(kBenCredential.user, "anthropic-api-key");
    EXPECT_EQ(label(kBenCredential), "keyring:anthropic-api-key@ben");
}

TEST(Credentials, AStoreErrorSaysTheStoreCouldNotBeUsed)
{
    EXPECT_EQ(to_string(StoreError{.reason = "no Secret Service"}),
              "cannot use the OS credential store: no Secret Service");
}

// The in-memory store the command tests use.
TEST(Credentials, TheTestStoreKeepsAKeyOrFailsEveryCall)
{
    TestStore empty(std::optional<ApiKey>{});
    EXPECT_EQ(empty.get().value(), std::optional<ApiKey>{});
    ASSERT_TRUE(empty.set(key("sk-ant-one")).has_value());
    EXPECT_EQ(empty.get().value(), std::optional<ApiKey>(key("sk-ant-one")));
    ASSERT_TRUE(empty.set(key("sk-ant-two")).has_value());
    EXPECT_EQ(empty.get().value(), std::optional<ApiKey>(key("sk-ant-two")));

    TestStore unreachable(std::unexpected(StoreError{.reason = "no Secret Service"}));
    EXPECT_EQ(unreachable.get().error().reason, "no Secret Service");
    EXPECT_EQ(unreachable.set(key("sk-ant-one")).error().reason, "no Secret Service");
}

std::string hex(std::string_view bytes)
{
    std::string text;
    for (unsigned char byte : bytes)
    {
        text += std::format("{:02x}", byte);
    }
    return text;
}

// Without a Secret Service, both calls fail with the store's reason; neither reports "no
// key". Runs in a child process whose session bus address leads nowhere, so it cannot
// reach the user's real store whatever happens.
TEST(Credentials, AnUnavailableStoreIsAnErrorAndNeverShowsTheKey)
{
    int pipe_ends[2] = {-1, -1};
    ASSERT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        ::close(pipe_ends[0]);
        ::setenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/ben-test-bus", 1);
        OsKeyStore store({.service = "ben-test-unavailable", .user = "nobody"});
        const auto got = store.get();
        const auto saved = store.set(key("sk-ant-never-shown-a7K2"));
        const std::string report =
            std::format("{} {} {} {}\n", got.has_value() ? "value" : "error", got ? "" : hex(got.error().reason),
                        saved ? "saved" : "error", saved ? "" : hex(saved.error().reason));
        ::write(pipe_ends[1], report.data(), report.size());
        ::_exit(0);
    }
    ::close(pipe_ends[1]);
    std::string report;
    char buffer[4096];
    ssize_t count = 0;
    while ((count = ::read(pipe_ends[0], buffer, sizeof buffer)) > 0)
    {
        report.append(buffer, static_cast<std::size_t>(count));
    }
    ::close(pipe_ends[0]);
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    char got[16] = {};
    char got_reason[2048] = {};
    char saved[16] = {};
    char saved_reason[2048] = {};
    ASSERT_EQ(std::sscanf(report.c_str(), "%15s %2047s %15s %2047s", got, got_reason, saved, saved_reason), 4)
        << report;
    EXPECT_STREQ(got, "error");
    EXPECT_STREQ(saved, "error");
    EXPECT_TRUE(std::string(got_reason).starts_with(hex("the Secret Service is not available ("))) << got_reason;
    // The reason names the problem; the key is nowhere in it.
    EXPECT_EQ(std::string(saved_reason).find(hex("never-shown")), std::string::npos);
}

// Opt-in: against the real Secret Service, with an entry of its own, never Ben's. Run
// with BEN_TEST_SECRET_SERVICE=1. It removes its entries before and after.

struct Entry
{
    std::string label;
    std::map<std::string, std::string> attributes;
};

// The entries with this identity's attributes, read with libsecret directly.
std::vector<Entry> entries(CredentialIdentity identity)
{
    const std::string service(identity.service);
    const std::string user(identity.user);
    GHashTable* table = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(table, const_cast<char*>("service"), const_cast<char*>(service.c_str()));
    g_hash_table_insert(table, const_cast<char*>("username"), const_cast<char*>(user.c_str()));
    GList* found = secret_service_search_sync(nullptr, nullptr, table, SECRET_SEARCH_ALL, nullptr, nullptr);
    std::vector<Entry> result;
    for (GList* node = found; node != nullptr; node = node->next)
    {
        SecretItem* item = SECRET_ITEM(node->data);
        Entry entry;
        gchar* text = secret_item_get_label(item);
        entry.label = text;
        g_free(text);
        GHashTable* attributes = secret_item_get_attributes(item);
        GHashTableIter iterator;
        gpointer name = nullptr;
        gpointer value = nullptr;
        g_hash_table_iter_init(&iterator, attributes);
        while (g_hash_table_iter_next(&iterator, &name, &value))
        {
            entry.attributes[static_cast<const char*>(name)] = static_cast<const char*>(value);
        }
        g_hash_table_unref(attributes);
        result.push_back(entry);
    }
    g_list_free_full(found, g_object_unref);
    g_hash_table_unref(table);
    return result;
}

void remove_entries(CredentialIdentity identity)
{
    const std::string service(identity.service);
    const std::string user(identity.user);
    GHashTable* table = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(table, const_cast<char*>("service"), const_cast<char*>(service.c_str()));
    g_hash_table_insert(table, const_cast<char*>("username"), const_cast<char*>(user.c_str()));
    GList* found = secret_service_search_sync(nullptr, nullptr, table, SECRET_SEARCH_ALL, nullptr, nullptr);
    for (GList* node = found; node != nullptr; node = node->next)
    {
        secret_item_delete_sync(SECRET_ITEM(node->data), nullptr, nullptr);
    }
    g_list_free_full(found, g_object_unref);
    g_hash_table_unref(table);
}

// Removes the test's entries when created and when destroyed, also after a failure.
class TestEntry
{
public:
    explicit TestEntry(CredentialIdentity identity) : identity_(identity)
    {
        remove_entries(identity_);
    }
    TestEntry(const TestEntry&) = delete;
    TestEntry& operator=(const TestEntry&) = delete;
    ~TestEntry()
    {
        remove_entries(identity_);
    }

private:
    CredentialIdentity identity_;
};

TEST(Credentials, RealSecretServiceSavesOneEntryWithOnlyBensAttributes)
{
    const char* enabled = std::getenv("BEN_TEST_SECRET_SERVICE");
    if (enabled == nullptr || std::string_view(enabled) != "1")
    {
        GTEST_SKIP() << "set BEN_TEST_SECRET_SERVICE=1 to use the real Secret Service";
    }
    const std::string user = std::format("anthropic-api-key-test-{}", ::getpid());
    const CredentialIdentity identity{.service = "ben-test", .user = user};
    const TestEntry cleanup(identity);
    OsKeyStore store(identity);

    EXPECT_EQ(store.get().value(), std::optional<ApiKey>{});
    ASSERT_TRUE(store.set(key("sk-ant-dummy-first")).has_value());
    EXPECT_EQ(store.get().value(), std::optional<ApiKey>(key("sk-ant-dummy-first")));

    // Saving again changes the one entry rather than adding another.
    ASSERT_TRUE(store.set(key("sk-ant-dummy-second")).has_value());
    EXPECT_EQ(store.get().value(), std::optional<ApiKey>(key("sk-ant-dummy-second")));
    const std::vector<Entry> saved = entries(identity);
    ASSERT_EQ(saved.size(), 1U);
    EXPECT_EQ(saved[0].label, std::format("keyring:{}@ben-test", user));
    // Exactly Ben's two attributes: libsecret added none of its own.
    EXPECT_EQ(saved[0].attributes, (std::map<std::string, std::string>{{"service", "ben-test"}, {"username", user}}));
}

} // namespace
