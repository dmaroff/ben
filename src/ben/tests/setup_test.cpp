#include "setup.hpp"

#include "test_store.hpp"
#include "transport.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>

namespace
{

using namespace ben::app;
using ben::ai::ApiKey;
using ben::ai::ModelInfo;
using ben::ai::ProviderError;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

// Made-up keys. They never leave the test process.
constexpr std::string_view kNewKey = "sk-ant-test-new-key-N3w9";
constexpr std::string_view kOtherKey = "sk-ant-test-other-key-0th3";
constexpr std::string_view kSavedKey = "sk-ant-test-saved-key-S4v3";

ApiKey key(std::string_view text)
{
    return ApiKey::create(std::string(text)).value();
}

// A new, empty directory, removed when destroyed.
class TestDir
{
public:
    explicit TestDir(std::string_view name)
        : path_(fs::temp_directory_path() / std::format("ben-setup-{}-{}", ::getpid(), name))
    {
        fs::remove_all(path_);
        fs::create_directory(path_);
    }
    TestDir(const TestDir&) = delete;
    TestDir& operator=(const TestDir&) = delete;
    ~TestDir()
    {
        std::error_code ignored;
        fs::permissions(path_, fs::perms::owner_all, ignored);
        fs::remove_all(path_, ignored);
    }

    [[nodiscard]] const fs::path& path() const
    {
        return path_;
    }

    // The settings file, under a configuration directory that does not exist yet.
    [[nodiscard]] fs::path settings() const
    {
        return path_ / "config" / "ben" / "settings.toml";
    }

private:
    fs::path path_;
};

std::string read(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void write(const fs::path& path, std::string_view text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

ModelInfo model(std::string id, std::string name, bool structured = true)
{
    return ModelInfo{.id = std::move(id), .display_name = std::move(name), .structured_outputs = structured};
}

// What the Models API lists in most tests, in its order.
std::vector<ModelInfo> listed_models()
{
    return {
        model("claude-opus-5-5", "Claude Opus 5.5"),
        model("claude-sonnet-legacy", "Claude Sonnet Legacy", false),
        model("claude-haiku-5-5", "Claude Haiku 5.5"),
        model("claude-next", "Claude Next"),
    };
}
// Their menu, by family: Opus, Haiku, then the family Ben does not rank.
const std::vector<std::string> kModelLabels = {"Claude Opus 5.5", "Claude Haiku 5.5", "Claude Next (price unknown)"};

// A menu shown, as setup asked for it.
struct ShownMenu
{
    std::string title;
    std::vector<std::string> labels;
    std::size_t selected = 0;
};

// Stands in for the terminal and Anthropic. Each call takes the next scripted answer, and
// is recorded. A call with no answer left fails the test and cancels setup.
class FakeIo
{
public:
    std::deque<std::expected<MenuResult, std::string>> menu_answers;
    std::deque<std::expected<Outcome, std::string>> key_answers;
    std::deque<ListedModels> model_answers;
    std::deque<Verification> verify_answers;
    // Runs before each test request answers, to look at what was saved by then.
    std::function<void()> before_verify;

    std::vector<ShownMenu> menus;
    std::vector<std::string> prompts;
    std::vector<std::string> listed_with;
    std::vector<std::pair<std::string, std::string>> verified_with;

    [[nodiscard]] SetupIo io()
    {
        return SetupIo{
            .choose =
                [this](std::string_view title, const std::vector<std::string>& labels, std::size_t selected)
            {
                menus.push_back({.title = std::string(title), .labels = labels, .selected = selected});
                return next(menu_answers, std::expected<MenuResult, std::string>(menu_result::Cancelled{}));
            },
            .read_key =
                [this](std::string_view prompt)
            {
                prompts.emplace_back(prompt);
                return next(key_answers, std::expected<Outcome, std::string>(outcome::Cancelled{}));
            },
            .list_models =
                [this](const ApiKey& api_key)
            {
                listed_with.push_back(api_key.secret());
                return next(model_answers, ListedModels(Interrupted{}));
            },
            .verify =
                [this](const ApiKey& api_key, const std::string& model_id)
            {
                verified_with.emplace_back(api_key.secret(), model_id);
                if (before_verify)
                {
                    before_verify();
                }
                return next(verify_answers, Verification(Interrupted{}));
            },
        };
    }

private:
    template <typename T> static T next(std::deque<T>& answers, T when_none)
    {
        if (answers.empty())
        {
            ADD_FAILURE() << "setup asked for more than the test scripted";
            return when_none;
        }
        T answer = std::move(answers.front());
        answers.pop_front();
        return answer;
    }
};

MenuResult chosen(std::size_t index)
{
    return menu_result::Chosen{.index = index};
}

Outcome entered(std::string_view text)
{
    return outcome::Entered{.text = std::string(text)};
}

// A store whose saved key can be read, but which cannot save one.
class ReadOnlyStore final : public KeyStore
{
public:
    [[nodiscard]] std::expected<std::optional<ApiKey>, StoreError> get() const override
    {
        return std::optional<ApiKey>();
    }
    [[nodiscard]] std::expected<void, StoreError> set(const ApiKey& /*key*/) override
    {
        return std::unexpected(StoreError{.reason = "the collection is locked"});
    }
};

std::optional<std::string> saved_key(const KeyStore& store)
{
    const auto saved = store.get();
    if (!saved || !*saved)
    {
        return std::nullopt;
    }
    return (*saved)->secret();
}

// Runs setup, expecting it to complete, and returns its settings.
ben::shell::ChatSettings completed(const std::expected<SetupResult, std::string>& result)
{
    EXPECT_TRUE(result.has_value()) << (result ? "" : result.error());
    if (!result || !std::holds_alternative<setup_result::Completed>(*result))
    {
        ADD_FAILURE() << "setup did not complete";
        return {.provider = ben::shell::ChatProvider::Local, .model = {}, .api_key = key("none")};
    }
    return std::get<setup_result::Completed>(*result).settings;
}

TEST(Setup, AFirstRunChoosesTestsAndSavesEverything)
{
    const TestDir dir("first-run");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    // Nothing is saved before the test works.
    fake.before_verify = [&]
    {
        EXPECT_EQ(saved_key(store), std::nullopt);
        EXPECT_FALSE(fs::exists(dir.settings()));
    };
    std::ostringstream messages;

    const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

    EXPECT_EQ(settings.provider, ben::shell::ChatProvider::Anthropic);
    EXPECT_EQ(settings.model, "claude-haiku-5-5");
    EXPECT_EQ(settings.api_key->secret(), kNewKey);
    EXPECT_EQ(settings.ai_shortcut, ben::shell::AiShortcut::CtrlBracket);
    EXPECT_EQ(saved_key(store), kNewKey);
    EXPECT_EQ(
        read(dir.settings()),
        "provider = \"anthropic\"\nai-shortcut = \"Ctrl+]\"\ndefault-model = \"claude-haiku-5-5\"\n");

    ASSERT_EQ(fake.menus.size(), 2U);
    EXPECT_EQ(fake.menus[0].title, "Choose an AI provider:");
    EXPECT_EQ(fake.menus[0].labels, std::vector<std::string>{"Anthropic"});
    EXPECT_EQ(fake.menus[1].title, "Choose a model:");
    EXPECT_EQ(fake.menus[1].labels, kModelLabels);
    // The cheapest known model is highlighted.
    EXPECT_EQ(fake.menus[1].selected, 1U);
    EXPECT_EQ(fake.prompts, std::vector<std::string>{"Anthropic API key (input is hidden; Enter alone goes back): "});
    EXPECT_EQ(fake.listed_with, std::vector<std::string>{std::string(kNewKey)});
    EXPECT_EQ(
        fake.verified_with,
        (std::vector<std::pair<std::string, std::string>>{{std::string(kNewKey), "claude-haiku-5-5"}}));
    EXPECT_EQ(
        messages.str(), std::format(
                            "Reading the models this key may use...\n"
                            "Testing selected model...\n"
                            "Setup complete. The API key is saved in the OS credential store, and the "
                            "provider and model in {}.\n",
                            dir.settings().string()));
}

TEST(Setup, TheSavedKeyCanBeKeptAndTheSavedModelIsHighlighted)
{
    const TestDir dir("saved");
    write(dir.settings(), "# my settings\ndefault-model = \"claude-opus-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");
    TestStore store(std::optional<ApiKey>(key(kSavedKey)));
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(0), chosen(0)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    std::ostringstream messages;

    const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

    EXPECT_EQ(settings.model, "claude-opus-5-5");
    EXPECT_EQ(settings.api_key->secret(), kSavedKey);
    EXPECT_EQ(settings.hint_color, ben::shell::kDefaultHintColor);
    ASSERT_EQ(fake.menus.size(), 3U);
    EXPECT_EQ(fake.menus[1].title, "API key:");
    EXPECT_EQ(fake.menus[1].labels, (std::vector<std::string>{"Use the saved API key", "Enter a new API key"}));
    EXPECT_EQ(fake.menus[2].selected, 0U) << "the saved model";
    EXPECT_TRUE(fake.prompts.empty());
    // The rest of the file is kept.
    EXPECT_EQ(
        read(dir.settings()),
        "# my settings\ndefault-model = \"claude-opus-5-5\"\nai-shortcut = \"Ctrl+Space\"\nprovider = \"anthropic\"\n");
}

TEST(Setup, ASavedModelThatIsNotOfferedLeavesTheCheapestHighlighted)
{
    const TestDir dir("saved-gone");
    write(dir.settings(), "default-model = \"claude-retired\"\nai-shortcut = \"Ctrl+Space\"\n");
    TestStore store(std::optional<ApiKey>(key(kSavedKey)));
    FakeIo fake;
    // Anthropic, a new key, and the highlighted model.
    fake.menu_answers = {chosen(0), chosen(1), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    std::ostringstream messages;

    const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

    EXPECT_EQ(settings.model, "claude-haiku-5-5");
    EXPECT_EQ(settings.api_key->secret(), kNewKey);
    EXPECT_EQ(fake.menus.back().selected, 1U);
    EXPECT_EQ(saved_key(store), kNewKey);
}

TEST(Setup, AnAppearanceTableIsKeptAndItsColourUsedAndTheSettingsGoAboveIt)
{
    const TestDir dir("appearance");
    write(dir.settings(), "ai-shortcut = \"Ctrl+Space\"\n[appearance]\nhint_color = \"#102030\"\n");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    std::ostringstream messages;

    const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

    EXPECT_EQ(settings.hint_color, (ben::shell::Rgb{.red = 0x10, .green = 0x20, .blue = 0x30}));
    EXPECT_EQ(
        read(dir.settings()), "ai-shortcut = \"Ctrl+Space\"\nprovider = \"anthropic\"\ndefault-model = "
                              "\"claude-haiku-5-5\"\n[appearance]\nhint_color = "
                              "\"#102030\"\n");
}

TEST(Setup, EscGoesBackAStepAndCancelsFromTheFirst)
{
    const TestDir dir("back");
    TestStore store(std::optional<ApiKey>(key(kSavedKey)));
    FakeIo fake;
    // Enter with no key goes back to the key menu.
    fake.key_answers = {entered(""), entered(kNewKey)};
    fake.model_answers = {listed_models()};
    std::ostringstream messages;

    fake.menu_answers = {
        chosen(0),           // Anthropic.
        chosen(1),           // Enter a new key: Enter alone goes back to this menu.
        chosen(1),           // Enter a new key: kNewKey, then the models.
        menu_result::Back{}, // Back at the model menu: the key menu again.
        menu_result::Back{}, // Back at the key menu: the providers.
        menu_result::Back{}, // Back at the first step: cancelled.
    };
    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_TRUE(result.has_value()) << result.error();
    EXPECT_TRUE(std::holds_alternative<setup_result::Cancelled>(*result));
    std::vector<std::string> titles;
    for (const ShownMenu& shown : fake.menus)
    {
        titles.push_back(shown.title);
    }
    EXPECT_EQ(
        titles, (std::vector<std::string>{
                    "Choose an AI provider:", "API key:", "API key:", "Choose a model:", "API key:",
                    "Choose an AI provider:"}));
    EXPECT_EQ(fake.prompts.size(), 2U);
    EXPECT_TRUE(fake.verified_with.empty());
    EXPECT_EQ(saved_key(store), kSavedKey) << "unchanged";
    EXPECT_FALSE(fs::exists(dir.settings()));
}

TEST(Setup, WithoutASavedKeyEnterAloneGoesBackToTheProviders)
{
    const TestDir dir("back-no-key");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), menu_result::Back{}};
    fake.key_answers = {entered("")};
    std::ostringstream messages;

    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_TRUE(result.has_value()) << result.error();
    EXPECT_TRUE(std::holds_alternative<setup_result::Cancelled>(*result));
    EXPECT_EQ(fake.menus.size(), 2U);
    EXPECT_EQ(fake.menus[1].title, "Choose an AI provider:");
}

TEST(Setup, CtrlCOrASignalAtAnyStepEndsSetupWithNothingSaved)
{
    struct Case
    {
        std::string name;
        std::function<void(FakeIo&)> script;
        SetupResult expected;
    };
    const std::vector<Case> cases = {
        {"provider menu",
         [](FakeIo& fake)
         {
             fake.menu_answers = {menu_result::Cancelled{}};
         },
         setup_result::Cancelled{}},
        {"key prompt",
         [](FakeIo& fake)
         {
             fake.menu_answers = {chosen(0)};
             fake.key_answers = {outcome::Cancelled{}};
         },
         setup_result::Cancelled{}},
        {"key prompt signal",
         [](FakeIo& fake)
         {
             fake.menu_answers = {chosen(0)};
             fake.key_answers = {outcome::Signalled{.signal = SIGHUP}};
         },
         setup_result::Signalled{.signal = SIGHUP}},
        {"model list",
         [](FakeIo& fake)
         {
             fake.menu_answers = {chosen(0)};
             fake.key_answers = {entered(kNewKey)};
             fake.model_answers = {Interrupted{.signal = 0}};
         },
         setup_result::Cancelled{}},
        {"model menu",
         [](FakeIo& fake)
         {
             fake.menu_answers = {chosen(0), menu_result::Signalled{.signal = SIGINT}};
             fake.key_answers = {entered(kNewKey)};
             fake.model_answers = {listed_models()};
         },
         setup_result::Signalled{.signal = SIGINT}},
        {"test",
         [](FakeIo& fake)
         {
             fake.menu_answers = {chosen(0), chosen(0)};
             fake.key_answers = {entered(kNewKey)};
             fake.model_answers = {listed_models()};
             fake.verify_answers = {Interrupted{.signal = SIGTERM}};
         },
         setup_result::Signalled{.signal = SIGTERM}},
        {"test cancelled",
         [](FakeIo& fake)
         {
             fake.menu_answers = {chosen(0), chosen(0)};
             fake.key_answers = {entered(kNewKey)};
             fake.model_answers = {listed_models()};
             fake.verify_answers = {Interrupted{.signal = 0}};
         },
         setup_result::Cancelled{}},
    };
    for (const Case& test_case : cases)
    {
        const TestDir dir("interrupted");
        TestStore store(std::optional<ApiKey>{});
        FakeIo fake;
        test_case.script(fake);
        std::ostringstream messages;
        const auto result = run_setup(dir.settings(), store, fake.io(), messages);
        ASSERT_TRUE(result.has_value()) << test_case.name << ": " << result.error();
        EXPECT_EQ(result->index(), test_case.expected.index()) << test_case.name;
        if (const auto* signalled = std::get_if<setup_result::Signalled>(&*result))
        {
            EXPECT_EQ(*signalled, std::get<setup_result::Signalled>(test_case.expected)) << test_case.name;
        }
        EXPECT_EQ(saved_key(store), std::nullopt) << test_case.name;
        EXPECT_FALSE(fs::exists(dir.settings())) << test_case.name;
        EXPECT_EQ(messages.str().find("Setup complete"), std::string::npos) << test_case.name;
    }
}

TEST(Setup, AFailedModelListOffersToTryAgainOrUseAnotherKey)
{
    const TestDir dir("list-failed");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {
        chosen(0), // Anthropic.
        chosen(0), // Try again.
        chosen(1), // Enter a different API key.
        chosen(0), // The first model offered.
    };
    fake.key_answers = {entered(kNewKey), entered(kOtherKey)};
    fake.model_answers = {
        ProviderError{.message = "could not reach Anthropic: Could not resolve host"},
        ProviderError{.message = "Anthropic rejected the API key (401)"},
        listed_models(),
    };
    fake.verify_answers = {Verified{}};
    std::ostringstream messages;

    const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

    EXPECT_EQ(settings.api_key->secret(), kOtherKey);
    EXPECT_EQ(settings.model, "claude-opus-5-5");
    EXPECT_EQ(
        fake.listed_with,
        (std::vector<std::string>{std::string(kNewKey), std::string(kNewKey), std::string(kOtherKey)}));
    EXPECT_EQ(fake.menus[1].title, "What next?");
    EXPECT_EQ(
        fake.menus[1].labels, (std::vector<std::string>{"Try again", "Enter a different API key", "Cancel setup"}));
    const std::string shown = messages.str();
    EXPECT_NE(
        shown.find("Could not read the models: could not reach Anthropic: Could not resolve host\n"),
        std::string::npos);
    EXPECT_NE(shown.find("Could not read the models: Anthropic rejected the API key (401)\n"), std::string::npos);
    EXPECT_EQ(shown.find(kNewKey), std::string::npos);
    EXPECT_EQ(shown.find(kOtherKey), std::string::npos);
}

TEST(Setup, EscAfterAFailedModelListGoesBackToTheKey)
{
    const TestDir dir("list-back");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), menu_result::Back{}, chosen(2)};
    fake.key_answers = {entered(kNewKey), entered(kOtherKey)};
    fake.model_answers = {
        ProviderError{.message = "Anthropic is rate limiting or overloaded (529); try again later"},
        ProviderError{.message = "Anthropic rejected the API key (401)"}};
    std::ostringstream messages;

    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_TRUE(result.has_value()) << result.error();
    EXPECT_TRUE(std::holds_alternative<setup_result::Cancelled>(*result)) << "Cancel setup";
    EXPECT_EQ(fake.prompts.size(), 2U);
    EXPECT_EQ(fake.listed_with.back(), kOtherKey);
}

TEST(Setup, NoCompatibleModelOffersAnotherKeyOrCancelling)
{
    const TestDir dir("no-models");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {std::vector<ModelInfo>{model("claude-old", "Claude Old", false)}};
    std::ostringstream messages;

    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_TRUE(result.has_value()) << result.error();
    EXPECT_TRUE(std::holds_alternative<setup_result::Cancelled>(*result));
    EXPECT_EQ(fake.menus[1].labels, (std::vector<std::string>{"Enter a different API key", "Cancel setup"}));
    EXPECT_NE(
        messages.str().find(
            "None of the models this key may use supports structured outputs, which Ben "
            "needs.\n"),
        std::string::npos);
    EXPECT_FALSE(fs::exists(dir.settings()));
}

TEST(Setup, AFailedTestSavesNothingAndOffersEveryWayOn)
{
    const TestDir dir("test-failed");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {
        chosen(0), // Anthropic.
        chosen(0), // Claude Opus 5.5.
        chosen(0), // Try again.
        chosen(1), // Choose a different model.
        chosen(2), // Claude Next.
        chosen(2), // Enter a different API key.
        chosen(1), // Claude Haiku 5.5; this test works.
    };
    fake.key_answers = {entered(kNewKey), entered(kOtherKey)};
    fake.model_answers = {listed_models(), listed_models()};
    fake.verify_answers = {
        ProviderError{.message = "Anthropic refused the request (404: model: claude-opus-5-5)"},
        ProviderError{.message = "the reply was cut off at its length limit"},
        ProviderError{.message = "Anthropic rejected the API key (403)"},
        Verified{},
    };
    fake.before_verify = [&]
    {
        EXPECT_EQ(saved_key(store), std::nullopt);
        EXPECT_FALSE(fs::exists(dir.settings()));
    };
    std::ostringstream messages;

    const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

    EXPECT_EQ(settings.model, "claude-haiku-5-5");
    EXPECT_EQ(settings.api_key->secret(), kOtherKey);
    EXPECT_EQ(
        fake.verified_with, (std::vector<std::pair<std::string, std::string>>{
                                {std::string(kNewKey), "claude-opus-5-5"},
                                {std::string(kNewKey), "claude-opus-5-5"},
                                {std::string(kNewKey), "claude-next"},
                                {std::string(kOtherKey), "claude-haiku-5-5"},
                            }));
    EXPECT_EQ(
        fake.menus[2].labels,
        (std::vector<std::string>{
            "Try again", "Choose a different model", "Enter a different API key", "Cancel setup"}));
    // Back at the model menu, the model just tried is highlighted.
    EXPECT_EQ(fake.menus[4].selected, 0U);
    EXPECT_NE(
        messages.str().find(
            "The test did not work: Anthropic refused the request (404: model: "
            "claude-opus-5-5)\n"),
        std::string::npos);
    EXPECT_EQ(saved_key(store), kOtherKey);
}

TEST(Setup, EscAfterAFailedTestGoesBackToTheModels)
{
    const TestDir dir("test-back");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1), menu_result::Back{}, menu_result::Cancelled{}};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {ProviderError{.message = "Anthropic declined to answer"}};
    std::ostringstream messages;

    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_TRUE(result.has_value()) << result.error();
    EXPECT_TRUE(std::holds_alternative<setup_result::Cancelled>(*result));
    ASSERT_EQ(fake.menus.size(), 4U);
    EXPECT_EQ(fake.menus[3].title, "Choose a model:");
    EXPECT_EQ(fake.menus[3].selected, 1U);
}

TEST(Setup, AnUnreachableStoreOrABrokenFileAsksNothing)
{
    {
        const TestDir dir("store");
        TestStore store(std::unexpected(StoreError{.reason = "no Secret Service"}));
        FakeIo fake;
        std::ostringstream messages;
        const auto result = run_setup(dir.settings(), store, fake.io(), messages);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), "cannot use the OS credential store: no Secret Service");
        EXPECT_TRUE(fake.menus.empty());
    }
    {
        const TestDir dir("broken");
        write(dir.settings(), "default-model = [\n");
        TestStore store(std::optional<ApiKey>{});
        FakeIo fake;
        std::ostringstream messages;
        const auto result = run_setup(dir.settings(), store, fake.io(), messages);
        ASSERT_FALSE(result.has_value());
        EXPECT_TRUE(result.error().starts_with(dir.settings().string() + " is not valid TOML: ")) << result.error();
        EXPECT_TRUE(fake.menus.empty());
        EXPECT_EQ(read(dir.settings()), "default-model = [\n");
    }
}

TEST(Setup, ATerminalErrorEndsSetup)
{
    const TestDir dir("terminal");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {std::unexpected(std::string("a terminal is needed to choose"))};
    std::ostringstream messages;
    const auto result = run_setup(dir.settings(), store, fake.io(), messages);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), "a terminal is needed to choose");
}

TEST(Setup, AKeyThatCannotBeSavedIsReportedAfterTheSettingsAreSaved)
{
    const TestDir dir("key-save");
    ReadOnlyStore store;
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    std::ostringstream messages;

    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(
        result.error(), "the test worked, but the API key could not be saved: cannot use the OS credential "
                        "store: the collection is locked. Setup is not complete.");
    // Saved first, and not undone.
    EXPECT_EQ(
        read(dir.settings()),
        "provider = \"anthropic\"\nai-shortcut = \"Ctrl+]\"\ndefault-model = \"claude-haiku-5-5\"\n");
    EXPECT_EQ(messages.str().find("Setup complete"), std::string::npos);
}

TEST(Setup, SettingsThatCannotBeSavedAreReportedAndTheKeyIsNotSaved)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root can write to a read-only directory";
    }
    const TestDir dir("settings-save");
    // The configuration directory cannot be created.
    fs::permissions(dir.path(), fs::perms::owner_read | fs::perms::owner_exec);
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    std::ostringstream messages;

    const auto result = run_setup(dir.settings(), store, fake.io(), messages);

    ASSERT_FALSE(result.has_value());
    EXPECT_TRUE(result.error().starts_with("the test worked, but the provider and model could not be saved: "))
        << result.error();
    EXPECT_TRUE(result.error().ends_with("Permission denied (os error 13). Setup is not complete.")) << result.error();
    EXPECT_EQ(saved_key(store), std::nullopt);
    EXPECT_EQ(messages.str().find("Setup complete"), std::string::npos);
}

// A store with a saved key that refuses to save another: setup succeeds with it only if it
// never tries.
class LockedStore final : public KeyStore
{
public:
    [[nodiscard]] std::expected<std::optional<ApiKey>, StoreError> get() const override
    {
        return std::optional<ApiKey>(key(kSavedKey));
    }
    [[nodiscard]] std::expected<void, StoreError> set(const ApiKey& /*key*/) override
    {
        ADD_FAILURE() << "the saved key was saved again";
        return std::unexpected(StoreError{.reason = "the collection is locked"});
    }
};

TEST(Setup, OnlyWhatChangedIsSaved)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root can write to read-only files";
    }
    const std::string saved =
        "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\n";
    {
        // The saved key and the saved model: neither the file nor the store is written,
        // which here would fail.
        const TestDir dir("unchanged");
        write(dir.settings(), saved);
        fs::permissions(dir.settings(), fs::perms::owner_read);
        fs::permissions(dir.settings().parent_path(), fs::perms::owner_read | fs::perms::owner_exec);
        LockedStore store;
        FakeIo fake;
        fake.menu_answers = {chosen(0), chosen(0), chosen(1)};
        fake.model_answers = {listed_models()};
        fake.verify_answers = {Verified{}};
        std::ostringstream messages;

        const ben::shell::ChatSettings settings = completed(run_setup(dir.settings(), store, fake.io(), messages));

        EXPECT_EQ(settings.model, "claude-haiku-5-5");
        EXPECT_EQ(settings.api_key->secret(), kSavedKey);
        EXPECT_EQ(read(dir.settings()), saved);
        fs::permissions(dir.settings().parent_path(), fs::perms::owner_all);
    }
    {
        // A new key with the saved model: only the key is saved.
        const TestDir dir("new-key");
        write(dir.settings(), saved);
        fs::permissions(dir.settings(), fs::perms::owner_read);
        fs::permissions(dir.settings().parent_path(), fs::perms::owner_read | fs::perms::owner_exec);
        TestStore store(std::optional<ApiKey>(key(kSavedKey)));
        FakeIo fake;
        fake.menu_answers = {chosen(0), chosen(1), chosen(1)};
        fake.key_answers = {entered(kNewKey)};
        fake.model_answers = {listed_models()};
        fake.verify_answers = {Verified{}};
        std::ostringstream messages;

        static_cast<void>(completed(run_setup(dir.settings(), store, fake.io(), messages)));

        EXPECT_EQ(saved_key(store), kNewKey);
        EXPECT_EQ(read(dir.settings()), saved);
        fs::permissions(dir.settings().parent_path(), fs::perms::owner_all);
    }
}

// `run_until_cancelled` on a real terminal: the child runs it with a pseudo-terminal as its
// controlling terminal, and the test types into the other end or signals the child.

constexpr std::chrono::seconds kTimeout{10};

// Waits until stopped, or `limit` passes. Reports whether it was stopped.
// The local flags a restore puts back. On macOS the kernel sets `PENDIN`, a state flag ("retype
// pending input"), whenever a terminal goes back to canonical mode, whatever was saved; every
// other flag must be as it was.
tcflag_t local_flags(const termios& settings)
{
#if defined(__APPLE__)
    return settings.c_lflag & ~static_cast<tcflag_t>(PENDIN);
#else
    return settings.c_lflag;
#endif
}

bool wait_for_stop(const std::stop_token& stop, std::chrono::milliseconds limit)
{
    std::mutex mutex;
    std::condition_variable_any changed;
    std::unique_lock lock(mutex);
    static_cast<void>(changed.wait_for(
        lock, stop, limit,
        []
        {
            return false;
        }));
    return stop.stop_requested();
}

// Runs in the child: waits on `run_until_cancelled` with work that takes `work_ms` unless
// stopped, then reports "<finished|interrupted> <signal> <stopped> <terminal restored>".
[[noreturn]] void run_child(int report, int work_ms)
{
    termios before{};
    ::tcgetattr(STDIN_FILENO, &before);
    bool stopped = false;
    const auto waited = run_until_cancelled(
        [&stopped, work_ms](std::stop_token stop)
        {
            stopped = wait_for_stop(stop, std::chrono::milliseconds(work_ms));
        });
    termios after{};
    const bool restored = ::tcgetattr(STDIN_FILENO, &after) == 0 && local_flags(before) == local_flags(after) &&
                          before.c_iflag == after.c_iflag;
    std::string line;
    if (!waited)
    {
        line = "error 0 0 0\n";
    }
    else
    {
        line = std::format(
            "{} {} {} {}\n", *waited ? "interrupted" : "finished", *waited ? (*waited)->signal : 0, stopped ? 1 : 0,
            restored ? 1 : 0);
    }
    static_cast<void>(::write(report, line.data(), line.size()));
    ::_exit(0);
}

// One run in a child on a pseudo-terminal. `act` types or signals once raw mode is on.
std::string run_on_terminal(int work_ms, const std::function<void(int master, pid_t child)>& act)
{
    int pipe_ends[2] = {-1, -1};
    EXPECT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    int master = -1;
    winsize size{.ws_row = 24, .ws_col = 80, .ws_xpixel = 0, .ws_ypixel = 0};
    const pid_t child = ::forkpty(&master, nullptr, nullptr, &size);
    if (child == 0)
    {
        ::close(pipe_ends[0]);
        run_child(pipe_ends[1], work_ms);
    }
    ::close(pipe_ends[1]);
    // Raw mode on: the watch has started.
    const int terminal = ::open(::ptsname(master), O_RDWR | O_NOCTTY | O_CLOEXEC);
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        termios settings{};
        if (::tcgetattr(terminal, &settings) == 0 && (settings.c_lflag & ICANON) == 0)
        {
            break;
        }
        std::this_thread::sleep_for(5ms);
    }
    ::close(terminal);
    act(master, child);
    std::string line;
    while (std::chrono::steady_clock::now() < deadline && !line.ends_with('\n'))
    {
        pollfd wanted{.fd = pipe_ends[0], .events = POLLIN, .revents = 0};
        if (::poll(&wanted, 1, 50) > 0)
        {
            char buffer[128];
            const ssize_t count = ::read(pipe_ends[0], buffer, sizeof buffer);
            if (count <= 0)
            {
                break;
            }
            line.append(buffer, static_cast<std::size_t>(count));
        }
        // Keep the terminal's output from filling up.
        char drain[256];
        pollfd output{.fd = master, .events = POLLIN, .revents = 0};
        while (::poll(&output, 1, 0) > 0 && ::read(master, drain, sizeof drain) > 0)
        {
        }
    }
    ::waitpid(child, nullptr, 0);
    ::close(master);
    ::close(pipe_ends[0]);
    return line;
}

TEST(RunUntilCancelled, WorkThatFinishesIsNotInterrupted)
{
    EXPECT_EQ(
        run_on_terminal(
            50,
            [](int /*master*/, pid_t /*child*/)
            {
            }),
        "finished 0 0 1\n");
}

TEST(RunUntilCancelled, CtrlCStopsTheWorkAndRestoresTheTerminal)
{
    const auto started = std::chrono::steady_clock::now();
    EXPECT_EQ(
        run_on_terminal(
            20'000,
            [](int master, pid_t /*child*/)
            {
                ASSERT_EQ(::write(master, "\x03", 1), 1);
            }),
        "interrupted 0 1 1\n");
    EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
}

TEST(RunUntilCancelled, ASignalStopsTheWork)
{
    for (int signal : {SIGTERM, SIGINT, SIGHUP})
    {
        EXPECT_EQ(
            run_on_terminal(
                20'000,
                [signal](int /*master*/, pid_t child)
                {
                    ASSERT_EQ(::kill(child, signal), 0);
                }),
            std::format("interrupted {} 1 1\n", signal));
    }
}

TEST(RunUntilCancelled, OtherKeysDoNotStopTheWork)
{
    EXPECT_EQ(
        run_on_terminal(
            300,
            [](int master, pid_t /*child*/)
            {
                ASSERT_EQ(::write(master, "q\r\x1b", 3), 3);
            }),
        "finished 0 0 1\n");
}

TEST(RunUntilCancelled, WithoutATerminalTheWorkSimplyRuns)
{
    int pipe_ends[2] = {-1, -1};
    ASSERT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        ::setsid();
        ::close(pipe_ends[0]);
        bool ran = false;
        const auto waited = run_until_cancelled(
            [&ran](std::stop_token stop)
            {
                ran = !stop.stop_possible();
            });
        const char* text = waited && !*waited && ran ? "ok\n" : "wrong\n";
        static_cast<void>(::write(pipe_ends[1], text, std::strlen(text)));
        ::_exit(0);
    }
    ::close(pipe_ends[1]);
    char buffer[16] = {};
    const ssize_t count = ::read(pipe_ends[0], buffer, sizeof buffer - 1);
    ::close(pipe_ends[0]);
    ::waitpid(child, nullptr, 0);
    EXPECT_EQ(std::string(buffer, count > 0 ? static_cast<std::size_t>(count) : 0), "ok\n");
}

// The real wrappers, with a fake transport standing in for Anthropic: nothing leaves the
// test process.

// One canned response.
struct CannedResponse
{
    int status = 200;
    std::string body;
};

// Answers every request with `response`, and records each request in `requests`, which
// the test owns.
class FakeTransport final : public ben::ai::Transport
{
public:
    FakeTransport(std::vector<ben::ai::HttpRequest>& requests, CannedResponse response)
        : requests_(requests), response_(std::move(response))
    {
    }

    [[nodiscard]] std::expected<int, ben::ai::TransportError> send(
        const ben::ai::HttpRequest& request,
        const ben::ai::BodySink& sink,
        std::stop_token /*stop*/) const override
    {
        requests_.push_back(request);
        static_cast<void>(sink(response_.status, response_.body));
        return response_.status;
    }

private:
    std::vector<ben::ai::HttpRequest>& requests_;
    CannedResponse response_;
};

// A page of the Models API with two models that support structured outputs.
const std::string kModelPage = R"({"data": [)"
                               R"({"id": "claude-opus-5-5", "display_name": "Claude Opus 5.5",)"
                               R"( "capabilities": {"structured_outputs": {"supported": true}}},)"
                               R"({"id": "claude-haiku-5-5", "display_name": "Claude Haiku 5.5",)"
                               R"( "capabilities": {"structured_outputs": {"supported": true}}}],)"
                               R"( "has_more": false})";

// A streamed reply that Ben reads as a classification.
const std::string kReplyStream =
    "event: content_block_delta\n"
    R"(data: {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": )"
    R"("{\"classification\": \"command_assistance\"}"}})"
    "\n\n"
    "event: message_delta\n"
    R"(data: {"type": "message_delta", "delta": {"stop_reason": "end_turn"}})"
    "\n\n"
    "event: message_stop\n"
    R"(data: {"type": "message_stop"})"
    "\n\n";

bool has_header(const ben::ai::HttpRequest& request, std::string_view name, std::string_view value)
{
    return std::ranges::any_of(
        request.headers,
        [name, value](const auto& header)
        {
            return header.first == name && header.second == value;
        });
}

TEST(SetupWrappers, TheModelListIsReadThroughTheTransport)
{
    std::vector<ben::ai::HttpRequest> requests;
    const FakeTransport transport(requests, {.status = 200, .body = kModelPage});

    const ListedModels listed = list_models_until_cancelled(key(kNewKey), transport);

    const auto* models = std::get_if<std::vector<ModelInfo>>(&listed);
    ASSERT_NE(models, nullptr);
    ASSERT_EQ(models->size(), 2U);
    EXPECT_EQ((*models)[0].id, "claude-opus-5-5");
    EXPECT_EQ((*models)[1].display_name, "Claude Haiku 5.5");
    EXPECT_TRUE((*models)[1].structured_outputs);
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests[0].method, ben::ai::HttpMethod::Get);
    EXPECT_TRUE(requests[0].url.starts_with("https://api.anthropic.com/v1/models")) << requests[0];
    EXPECT_TRUE(has_header(requests[0], "x-api-key", kNewKey)) << requests[0];
}

TEST(SetupWrappers, AModelListThatFailsGivesTheReasonWithoutTheKey)
{
    std::vector<ben::ai::HttpRequest> requests;
    const FakeTransport transport(
        requests, {.status = 401, .body = R"({"type": "error", "error": {"type": "authentication_error"}})"});

    const ListedModels listed = list_models_until_cancelled(key(kNewKey), transport);

    const auto* error = std::get_if<ProviderError>(&listed);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->message, "Anthropic rejected the API key (401)");
}

TEST(SessionModelEditing, ListsTheModelsInMenuOrderWithTheCheapestAsDefault)
{
    std::vector<ben::ai::HttpRequest> requests;
    const FakeTransport transport(requests, {.status = 200, .body = kModelPage});
    const TestDir dir("session-list");
    const ben::shell::ModelEditing editing = session_model_editing(dir.settings(), transport);

    const std::expected<ben::shell::ModelOptions, std::string> listed = editing.list(key(kNewKey), {});

    ASSERT_TRUE(listed.has_value()) << listed.error();
    ASSERT_EQ(listed->options.size(), 2U);
    EXPECT_EQ(listed->options[0].id, "claude-opus-5-5");
    EXPECT_EQ(listed->options[1].id, "claude-haiku-5-5");
    EXPECT_EQ(listed->options[1].label, "Claude Haiku 5.5");
    EXPECT_EQ(listed->default_index, 1U);
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_TRUE(has_header(requests[0], "x-api-key", kNewKey));
    EXPECT_FALSE(fs::exists(dir.settings())) << "listing saves nothing";
}

TEST(SessionModelEditing, AFailedListGivesTheReasonWithoutTheKey)
{
    std::vector<ben::ai::HttpRequest> requests;
    const FakeTransport transport(
        requests, {.status = 401, .body = R"({"type": "error", "error": {"type": "authentication_error"}})"});
    const TestDir dir("session-list-fails");

    const auto listed = session_model_editing(dir.settings(), transport).list(key(kNewKey), {});

    ASSERT_FALSE(listed.has_value());
    EXPECT_EQ(listed.error(), "Anthropic rejected the API key (401)");
}

TEST(SessionModelEditing, SavingChangesOnlyTheModelAndAFailureLeavesTheFileAsItWas)
{
    const TestDir dir("session-save");
    write(dir.settings(), "provider = \"anthropic\"\ndefault-model = \"claude-sonnet-5-5\"\n");
    std::vector<ben::ai::HttpRequest> requests;
    const FakeTransport transport(requests, {.status = 200, .body = kModelPage});
    const ben::shell::ModelEditing editing = session_model_editing(dir.settings(), transport);

    const std::expected<void, std::string> saved = editing.save("claude-haiku-5-5");

    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(read(dir.settings()), "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n");
    EXPECT_TRUE(requests.empty()) << "saving sends nothing";

    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root can write to read-only files";
    }
    const std::string before = read(dir.settings());
    fs::permissions(dir.settings(), fs::perms::owner_read);
    fs::permissions(dir.settings().parent_path(), fs::perms::owner_read | fs::perms::owner_exec);

    const std::expected<void, std::string> refused = editing.save("claude-opus-5-5");

    fs::permissions(dir.settings().parent_path(), fs::perms::owner_all);
    ASSERT_FALSE(refused.has_value());
    EXPECT_TRUE(refused.error().ends_with("Permission denied (os error 13)")) << refused.error();
    EXPECT_EQ(read(dir.settings()), before);
}

// D-53: the model is tested with a classification of a fixed text, and nothing else is sent.
TEST(SetupWrappers, TheTestClassifiesAFixedRequestWithTheChosenModel)
{
    std::vector<ben::ai::HttpRequest> requests;
    ben::ai::AnthropicProvider provider(
        key(kNewKey), "claude-haiku-5-5", ben::ai::kDefaultMaxTokens,
        std::make_unique<FakeTransport>(requests, CannedResponse{.status = 200, .body = kReplyStream}), kTimeout);

    const Verification verification = verify_until_cancelled(provider);

    EXPECT_TRUE(std::holds_alternative<Verified>(verification));
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests[0].method, ben::ai::HttpMethod::Post);
    EXPECT_EQ(requests[0].url, "https://api.anthropic.com/v1/messages");
    EXPECT_TRUE(has_header(requests[0], "x-api-key", kNewKey)) << requests[0];
    EXPECT_NE(requests[0].body.find(R"("model":"claude-haiku-5-5")"), std::string::npos) << requests[0];
    // Keys in byte order, no spaces: the exact bytes sent.
    EXPECT_NE(requests[0].body.find(R"("max_tokens":512,)"), std::string::npos) << requests[0];
    // The same request as every classification, thinking off for this model included.
    EXPECT_NE(requests[0].body.find(R"("thinking":{"type":"disabled"})"), std::string::npos) << requests[0];
    EXPECT_NE(
        requests[0].body.find(
            R"("messages":[{"content":[{"text":"list the files in this directory","type":"text"}],"role":"user"}])"),
        std::string::npos)
        << requests[0];
    EXPECT_EQ(kTestRequest, "list the files in this directory");
    // No fingerprint (FP-6).
    EXPECT_EQ(requests[0].body.find("Architecture: "), std::string::npos) << requests[0];
    EXPECT_EQ(requests[0].body.find("Kernel: "), std::string::npos) << requests[0];
}

TEST(SetupWrappers, ATestReplyThatIsNotAClassificationFails)
{
    std::vector<ben::ai::HttpRequest> requests;
    const std::string chat_reply = std::string(kReplyStream)
                                       .replace(
                                           kReplyStream.find(R"({\"classification\": \"command_assistance\"})"),
                                           std::string_view(R"({\"classification\": \"command_assistance\"})").size(),
                                           R"({\"explanation\": \"Hello!\", \"choices\": []})");
    ben::ai::AnthropicProvider provider(
        key(kNewKey), "claude-haiku-5-5", ben::ai::kDefaultMaxTokens,
        std::make_unique<FakeTransport>(requests, CannedResponse{.status = 200, .body = chat_reply}), kTimeout);

    const Verification verification = verify_until_cancelled(provider);

    const auto* error = std::get_if<ProviderError>(&verification);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->message, "Anthropic's reply was not in the expected form: an unknown field");
}

TEST(SetupWrappers, ATestThatFailsGivesTheReason)
{
    std::vector<ben::ai::HttpRequest> requests;
    ben::ai::AnthropicProvider provider(
        key(kNewKey), "claude-retired", ben::ai::kDefaultMaxTokens,
        std::make_unique<FakeTransport>(requests, CannedResponse{.status = 403, .body = "{}"}), kTimeout);

    const Verification verification = verify_until_cancelled(provider);

    const auto* error = std::get_if<ProviderError>(&verification);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->message, "Anthropic rejected the API key (403)");
}

// Plain `ben`, through `launch_or_set_up`, with the shell replaced by a recorder.

// Records each start of the shell. `check`, when set, runs at the start.
struct ShellRecorder
{
    std::vector<ben::shell::ChatSettings> started;
    std::function<void()> check;

    [[nodiscard]] ShellStarter starter()
    {
        return [this](const ben::shell::ChatSettings& settings) -> std::expected<void, std::string>
        {
            if (check)
            {
                check();
            }
            started.push_back(settings);
            return {};
        };
    }
};

TEST(FirstRun, BenWithoutSettingsRunsSetupAndThenStartsTheShellWithWhatItTested)
{
    const TestDir dir("launch-first");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    fake.menu_answers = {chosen(0), chosen(1)};
    fake.key_answers = {entered(kNewKey)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    ShellRecorder shell;
    // Saved before the shell starts.
    shell.check = [&]
    {
        EXPECT_EQ(saved_key(store), kNewKey);
        EXPECT_EQ(
            read(dir.settings()),
            "provider = \"anthropic\"\nai-shortcut = \"Ctrl+]\"\ndefault-model = \"claude-haiku-5-5\"\n");
    };
    std::ostringstream messages;
    std::ostringstream errors;

    const int status = launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors);

    EXPECT_EQ(status, 0);
    EXPECT_EQ(errors.str(), "");
    ASSERT_EQ(shell.started.size(), 1U);
    EXPECT_EQ(shell.started[0].provider, ben::shell::ChatProvider::Anthropic);
    EXPECT_EQ(shell.started[0].model, "claude-haiku-5-5");
    ASSERT_TRUE(shell.started[0].api_key.has_value());
    EXPECT_EQ(shell.started[0].api_key->secret(), kNewKey);
    EXPECT_EQ(fake.verified_with.size(), 1U);
    EXPECT_NE(messages.str().find("Setup complete."), std::string::npos);
    EXPECT_EQ(messages.str().find(kNewKey), std::string::npos);
}

TEST(FirstRun, CompleteSettingsStartTheShellWithoutSetupOrARequest)
{
    const TestDir dir("launch-complete");
    write(
        dir.settings(),
        "provider = \"anthropic\"\ndefault-model = \"claude-opus-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");
    TestStore store(std::optional<ApiKey>(key(kSavedKey)));
    // Nothing scripted: any question or request fails the test.
    FakeIo fake;
    ShellRecorder shell;
    std::ostringstream messages;
    std::ostringstream errors;

    const int status = launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors);

    EXPECT_EQ(status, 0);
    EXPECT_EQ(errors.str(), "");
    EXPECT_EQ(messages.str(), "");
    ASSERT_EQ(shell.started.size(), 1U);
    EXPECT_EQ(shell.started[0].model, "claude-opus-5-5");
    EXPECT_EQ(shell.started[0].api_key->secret(), kSavedKey);
    EXPECT_TRUE(fake.menus.empty());
    EXPECT_TRUE(fake.listed_with.empty());
    EXPECT_TRUE(fake.verified_with.empty());
}

TEST(FirstRun, AnUnsetProviderOnATerminalRunsSetup)
{
    const TestDir dir("launch-no-provider");
    write(dir.settings(), "default-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");
    TestStore store(std::optional<ApiKey>(key(kSavedKey)));
    FakeIo fake;
    // Anthropic, the saved key, the saved model.
    fake.menu_answers = {chosen(0), chosen(0), chosen(1)};
    fake.model_answers = {listed_models()};
    fake.verify_answers = {Verified{}};
    ShellRecorder shell;
    std::ostringstream messages;
    std::ostringstream errors;

    const int status = launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors);

    EXPECT_EQ(status, 0);
    EXPECT_EQ(errors.str(), "");
    ASSERT_EQ(fake.menus.size(), 3U);
    EXPECT_EQ(fake.menus[0].title, "Choose an AI provider:");
    EXPECT_EQ(fake.menus[2].selected, 1U) << "the saved model";
    ASSERT_EQ(shell.started.size(), 1U);
    EXPECT_EQ(shell.started[0].provider, ben::shell::ChatProvider::Anthropic);
    EXPECT_EQ(shell.started[0].model, "claude-haiku-5-5");
    EXPECT_EQ(shell.started[0].api_key->secret(), kSavedKey);
    // The provider chosen is saved; the unchanged model is kept as it was.
    EXPECT_EQ(
        read(dir.settings()),
        "default-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\nprovider = \"anthropic\"\n");
}

TEST(FirstRun, AnUnsetProviderWithoutATerminalIsReportedAndNeverMeansAnthropic)
{
    const TestDir dir("launch-no-provider-no-terminal");
    write(dir.settings(), "default-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");
    TestStore store(std::optional<ApiKey>(key(kSavedKey)));
    ShellRecorder shell;
    std::ostringstream messages;
    std::ostringstream errors;

    const int status = launch_or_set_up(dir.settings(), store, std::nullopt, shell.starter(), messages, errors);

    EXPECT_EQ(status, kExitError);
    EXPECT_EQ(errors.str(), std::format("ben: {}\n", kProviderNotSet));
    EXPECT_TRUE(shell.started.empty());
    EXPECT_EQ(read(dir.settings()), "default-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");
}

TEST(FirstRun, AnExistingFileWithoutTheAiShortcutIsReportedBeforeSetupAsksAnything)
{
    // Complete but for the shortcut, and incomplete otherwise too: either way the shortcut is
    // reported first, nothing is asked or sent, and the file is never changed (D-39).
    for (const std::string& contents :
         {std::string("provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n"), std::string("# mine\n"),
          std::string()})
    {
        const TestDir dir("launch-no-shortcut");
        write(dir.settings(), contents);
        TestStore store(std::optional<ApiKey>(key(kSavedKey)));
        FakeIo fake;
        ShellRecorder shell;
        std::ostringstream messages;
        std::ostringstream errors;

        const int status = launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors);

        EXPECT_EQ(status, kExitError);
        EXPECT_EQ(
            errors.str(), std::format(
                              "ben: {}: the required setting `ai-shortcut` is missing.\nRun `ben set ai-shortcut "
                              "Ctrl+]` to add it.\n",
                              dir.settings().string()));
        EXPECT_EQ(messages.str(), "");
        EXPECT_TRUE(fake.menus.empty());
        EXPECT_TRUE(fake.listed_with.empty());
        EXPECT_TRUE(fake.verified_with.empty());
        EXPECT_TRUE(shell.started.empty());
        EXPECT_EQ(read(dir.settings()), contents);
    }
}

TEST(FirstRun, TheConfiguredAiShortcutReachesTheShell)
{
    const TestDir dir("launch-alt-enter");
    write(dir.settings(), "provider = \"local\"\ndefault-model = \"claude-haiku-5-5\"\nai-shortcut = \"f5\"\n");
    TestStore store(std::optional<ApiKey>{});
    FakeIo fake;
    ShellRecorder shell;
    std::ostringstream messages;
    std::ostringstream errors;

    EXPECT_EQ(launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors), 0);
    ASSERT_EQ(shell.started.size(), 1U);
    EXPECT_EQ(shell.started[0].ai_shortcut, ben::shell::AiShortcut::F5);
}

TEST(FirstRun, TheLocalProviderStartsWithoutAKeyOrSetup)
{
    const TestDir dir("launch-local");
    write(dir.settings(), "provider = \"local\"\ndefault-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");
    // Not even readable: the local stand-in never asks.
    TestStore store(std::unexpected(StoreError{.reason = "no Secret Service"}));
    FakeIo fake;
    ShellRecorder shell;
    std::ostringstream messages;
    std::ostringstream errors;

    const int status = launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors);

    EXPECT_EQ(status, 0);
    EXPECT_EQ(errors.str(), "");
    ASSERT_EQ(shell.started.size(), 1U);
    EXPECT_EQ(shell.started[0].provider, ben::shell::ChatProvider::Local);
    EXPECT_EQ(shell.started[0].api_key, std::nullopt);
    EXPECT_TRUE(fake.menus.empty());
}

TEST(FirstRun, WithoutATerminalTheMissingSettingsAreListedAsBefore)
{
    const TestDir dir("launch-no-terminal");
    TestStore store(std::optional<ApiKey>{});
    ShellRecorder shell;
    std::ostringstream messages;
    std::ostringstream errors;

    const int status = launch_or_set_up(dir.settings(), store, std::nullopt, shell.starter(), messages, errors);

    EXPECT_EQ(status, kExitError);
    EXPECT_EQ(
        errors.str(),
        std::format("ben: {}\nben: {}\nben: {}\n", kProviderNotSet, kModelNotSet, missing_ai_shortcut(dir.settings())));
    EXPECT_EQ(messages.str(), "");
    EXPECT_TRUE(shell.started.empty());
    EXPECT_FALSE(fs::exists(dir.settings()));
}

TEST(FirstRun, SetupThatDoesNotCompleteNeverStartsTheShell)
{
    {
        // Esc at the first step.
        const TestDir dir("launch-cancel");
        TestStore store(std::optional<ApiKey>{});
        FakeIo fake;
        fake.menu_answers = {menu_result::Back{}};
        ShellRecorder shell;
        std::ostringstream messages;
        std::ostringstream errors;
        EXPECT_EQ(launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors), kExitError);
        EXPECT_EQ(errors.str(), "ben: setup was cancelled; nothing was saved.\n");
        EXPECT_TRUE(shell.started.empty());
    }
    {
        // A signal at the key prompt: the usual 128 plus its number.
        const TestDir dir("launch-signal");
        TestStore store(std::optional<ApiKey>{});
        FakeIo fake;
        fake.menu_answers = {chosen(0)};
        fake.key_answers = {outcome::Signalled{.signal = SIGHUP}};
        ShellRecorder shell;
        std::ostringstream messages;
        std::ostringstream errors;
        EXPECT_EQ(launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors), 128 + SIGHUP);
        EXPECT_EQ(errors.str(), "ben: setup was cancelled; nothing was saved.\n");
        EXPECT_TRUE(shell.started.empty());
    }
    {
        // Tested, but the key could not be saved.
        const TestDir dir("launch-save");
        ReadOnlyStore store;
        FakeIo fake;
        fake.menu_answers = {chosen(0), chosen(1)};
        fake.key_answers = {entered(kNewKey)};
        fake.model_answers = {listed_models()};
        fake.verify_answers = {Verified{}};
        ShellRecorder shell;
        std::ostringstream messages;
        std::ostringstream errors;
        EXPECT_EQ(launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors), kExitError);
        EXPECT_EQ(
            errors.str(), "ben: the test worked, but the API key could not be saved: cannot use the OS "
                          "credential store: the collection is locked. Setup is not complete.\n");
        EXPECT_EQ(messages.str().find("Setup complete"), std::string::npos);
        EXPECT_TRUE(shell.started.empty());
    }
    {
        // A broken settings file is reported before anything is asked.
        const TestDir dir("launch-broken");
        write(dir.settings(), "default-model = [\n");
        TestStore store(std::optional<ApiKey>{});
        FakeIo fake;
        ShellRecorder shell;
        std::ostringstream messages;
        std::ostringstream errors;
        EXPECT_EQ(launch_or_set_up(dir.settings(), store, fake.io(), shell.starter(), messages, errors), kExitError);
        EXPECT_TRUE(errors.str().starts_with("ben: " + dir.settings().string() + " is not valid TOML: "))
            << errors.str();
        EXPECT_TRUE(fake.menus.empty());
        EXPECT_TRUE(shell.started.empty());
    }
}

// The whole first run on a pseudo-terminal: the real menu, the real hidden prompt, and the
// real wrappers, with only HTTP faked.

// Runs in the child, on the pseudo-terminal: plain `ben` for a settings file that does not
// exist and an empty store. Reports "<can run setup> <status> <shell started with>
// <requests> <key saved>".
[[noreturn]] void run_first_launch(int report, const fs::path& settings)
{
    TestStore store(std::optional<ApiKey>{});
    std::vector<ben::ai::HttpRequest> list_requests;
    std::vector<ben::ai::HttpRequest> verify_requests;
    const FakeTransport models(list_requests, {.status = 200, .body = kModelPage});
    SetupIo io = terminal_setup_io();
    io.list_models = [&models](const ApiKey& api_key)
    {
        return list_models_until_cancelled(api_key, models);
    };
    io.verify = [&verify_requests](const ApiKey& api_key, const std::string& model_id)
    {
        ben::ai::AnthropicProvider provider(
            api_key, model_id, ben::ai::kDefaultMaxTokens,
            std::make_unique<FakeTransport>(verify_requests, CannedResponse{.status = 200, .body = kReplyStream}),
            kTimeout);
        return verify_until_cancelled(provider);
    };
    std::string started = "none";
    const ShellStarter shell = [&started](const ben::shell::ChatSettings& chat) -> std::expected<void, std::string>
    {
        started = std::format(
            "{}/{}/{}", chat.provider == ben::shell::ChatProvider::Anthropic ? "anthropic" : "local", chat.model,
            chat.api_key && chat.api_key->secret() == kNewKey ? "new-key" : "other-key");
        return {};
    };
    const bool can_run = can_run_setup();
    std::ostringstream ignored;
    const int status = launch_or_set_up(settings, store, io, shell, std::cout, ignored);
    std::cout << std::flush;
    const std::string line = std::format(
        "{} {} {} {}/{} {}\n", can_run ? 1 : 0, status, started, list_requests.size(), verify_requests.size(),
        saved_key(store) == kNewKey ? 1 : 0);
    static_cast<void>(::write(report, line.data(), line.size()));
    ::_exit(0);
}

// Reads the terminal's output into `screen` until it holds `marker`, or the time runs out.
bool read_until(int master, std::string& screen, std::string_view marker)
{
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (screen.find(marker) == std::string::npos)
    {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left <= 0ms)
        {
            return false;
        }
        pollfd ready{.fd = master, .events = POLLIN, .revents = 0};
        if (::poll(&ready, 1, static_cast<int>(left.count())) <= 0)
        {
            return false;
        }
        char buffer[512];
        const ssize_t count = ::read(master, buffer, sizeof buffer);
        if (count <= 0)
        {
            return false;
        }
        screen.append(buffer, static_cast<std::size_t>(count));
    }
    return true;
}

// Waits until the terminal is in raw mode, so typed keys reach the menu or prompt.
void wait_for_raw_mode(int master)
{
    const int terminal = ::open(::ptsname(master), O_RDWR | O_NOCTTY | O_CLOEXEC);
    const auto deadline = std::chrono::steady_clock::now() + kTimeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        termios settings{};
        if (::tcgetattr(terminal, &settings) == 0 && (settings.c_lflag & ICANON) == 0)
        {
            break;
        }
        std::this_thread::sleep_for(5ms);
    }
    ::close(terminal);
}

void type(int master, std::string_view text)
{
    ASSERT_EQ(::write(master, text.data(), text.size()), static_cast<ssize_t>(text.size()));
}

TEST(FirstRun, OnATerminalSetupRunsAndTheShellStarts)
{
    const TestDir dir("launch-terminal");
    int pipe_ends[2] = {-1, -1};
    ASSERT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    int master = -1;
    winsize size{.ws_row = 24, .ws_col = 80, .ws_xpixel = 0, .ws_ypixel = 0};
    const pid_t child = ::forkpty(&master, nullptr, nullptr, &size);
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        ::close(pipe_ends[0]);
        run_first_launch(pipe_ends[1], dir.settings());
    }
    ::close(pipe_ends[1]);

    std::string screen;
    EXPECT_TRUE(read_until(master, screen, "Choose an AI provider:")) << screen;
    wait_for_raw_mode(master);
    type(master, "\r");
    EXPECT_TRUE(read_until(master, screen, "Anthropic API key")) << screen;
    wait_for_raw_mode(master);
    type(master, std::format("{}\r", kNewKey));
    EXPECT_TRUE(read_until(master, screen, "Choose a model:")) << screen;
    wait_for_raw_mode(master);
    // The cheapest model is highlighted.
    type(master, "\r");
    EXPECT_TRUE(read_until(master, screen, "Setup complete.")) << screen;

    char buffer[256] = {};
    const ssize_t count = ::read(pipe_ends[0], buffer, sizeof buffer - 1);
    ::close(pipe_ends[0]);
    int status = -1;
    ::waitpid(child, &status, 0);
    ::close(master);

    EXPECT_EQ(
        std::string(buffer, count > 0 ? static_cast<std::size_t>(count) : 0),
        "1 0 anthropic/claude-haiku-5-5/new-key 1/1 1\n");
    EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    EXPECT_NE(screen.find("Testing selected model..."), std::string::npos);
    // The hidden prompt never shows the key.
    EXPECT_EQ(screen.find(kNewKey), std::string::npos);
    EXPECT_EQ(
        read(dir.settings()),
        "provider = \"anthropic\"\nai-shortcut = \"Ctrl+]\"\ndefault-model = \"claude-haiku-5-5\"\n");
}

TEST(FirstRun, WithoutATerminalSetupCannotRun)
{
    int pipe_ends[2] = {-1, -1};
    ASSERT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        // No controlling terminal, and standard input from nowhere.
        ::setsid();
        ::close(pipe_ends[0]);
        const int null = ::open("/dev/null", O_RDONLY);
        ::dup2(null, STDIN_FILENO);
        const char* text = can_run_setup() ? "yes\n" : "no\n";
        static_cast<void>(::write(pipe_ends[1], text, std::strlen(text)));
        ::_exit(0);
    }
    ::close(pipe_ends[1]);
    char buffer[16] = {};
    const ssize_t count = ::read(pipe_ends[0], buffer, sizeof buffer - 1);
    ::close(pipe_ends[0]);
    ::waitpid(child, nullptr, 0);
    EXPECT_EQ(std::string(buffer, count > 0 ? static_cast<std::size_t>(count) : 0), "no\n");
}

} // namespace
