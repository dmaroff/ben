#include "cli.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "ben/fingerprint.hpp"
#include "ben/shell/fingerprint.hpp"
#include "ben/shell/run.hpp"
#include "test_store.hpp"

extern char** environ;

namespace
{

using namespace ben::app;
namespace fs = std::filesystem;

// A new, empty directory, removed when destroyed.
class TestDir
{
public:
    explicit TestDir(std::string_view name)
        : path_(fs::temp_directory_path() / std::format("ben-cli-{}-{}", ::getpid(), name))
    {
        fs::remove_all(path_);
        fs::create_directory(path_);
    }
    TestDir(const TestDir&) = delete;
    TestDir& operator=(const TestDir&) = delete;
    ~TestDir()
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }

    [[nodiscard]] const fs::path& path() const
    {
        return path_;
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

TestStore with_key(std::string key)
{
    return TestStore(ben::ai::ApiKey::create(std::move(key)).value());
}

TestStore no_key()
{
    return TestStore(std::optional<ben::ai::ApiKey>());
}

TestStore unreachable()
{
    return TestStore(std::unexpected(StoreError{.reason = "no Secret Service"}));
}

std::expected<Command, std::string> parsed(std::vector<std::string> arguments)
{
    return parse(arguments);
}

// Exit status, then standard output and standard error together.
struct Result
{
    int status = 0;
    std::string text;

    bool operator==(const Result&) const = default;
};

Result get(const KeyStore& store)
{
    std::ostringstream output;
    std::ostringstream errors;
    int status = get_api_key(store, output, errors);
    return {.status = status, .text = output.str() + errors.str()};
}

Result set(KeyStore& store, std::expected<Outcome, std::string> outcome)
{
    std::ostringstream output;
    std::ostringstream errors;
    int status = set_api_key(
        store,
        [&outcome]
        {
            return outcome;
        },
        output, errors);
    return {.status = status, .text = output.str() + errors.str()};
}

TEST(Cli, EachInvocationIsRecognizedAndAnythingElseIsRefused)
{
    EXPECT_EQ(parsed({}), Command(command::Launch{}));
    EXPECT_EQ(parsed({"--help"}), Command(command::Help{}));
    EXPECT_EQ(parsed({"fingerprint"}), Command(command::Fingerprint{}));
    EXPECT_EQ(parsed({"get", "provider"}), Command(command::Get{.property = Property::Provider}));
    EXPECT_EQ(
        parsed({"set", "default-model"}),
        Command(command::Set{.property = Property::DefaultModel, .value = std::nullopt}));
    EXPECT_EQ(
        parsed({"set", "provider", "local"}), Command(command::Set{.property = Property::Provider, .value = "local"}));
    EXPECT_EQ(
        parsed({"set", "review-editor", "code --wait"}),
        Command(command::Set{.property = Property::ReviewEditor, .value = "code --wait"}));
    EXPECT_EQ(parsed({"get", "review-editor"}), Command(command::Get{.property = Property::ReviewEditor}));
    EXPECT_EQ(parsed({"unset", "review-editor"}), Command(command::Unset{.property = Property::ReviewEditor}));
    EXPECT_EQ(parsed({"unset", "provider"}), Command(command::Unset{.property = Property::Provider}))
        << "refused later, by the file, as it is required";
    EXPECT_EQ(parsed({"get", "api-key"}), Command(command::GetApiKey{}));
    EXPECT_EQ(parsed({"set", "api-key"}), Command(command::SetApiKey{}));
    // The key itself is never taken from the command line.
    ASSERT_FALSE(parsed({"set", "api-key", "sk-ant-x"}));
    EXPECT_TRUE(parsed({"set", "api-key", "sk-ant-x"})
                    .error()
                    .starts_with(
                        "`api-key` is not accepted on the "
                        "command line"));
    const std::vector<std::pair<std::vector<std::string>, std::string>> refused = {
        {{"get", "colour"},
         "unknown property `colour`. Properties: provider, default-model, ai-shortcut, review-editor, api-key"},
        {{"get"}, "a property is needed. Properties: provider, default-model, ai-shortcut, review-editor, api-key"},
        {{"set", "provider", "local", "extra"}, "unexpected arguments"},
        {{"unset"}, "a property is needed. Properties: provider, default-model, ai-shortcut, review-editor, api-key"},
        {{"unset", "review-editor", "vim"}, "unexpected arguments"},
        {{"unset", "colour"},
         "unknown property `colour`. Properties: provider, default-model, ai-shortcut, review-editor, api-key"},
        {{"unset", "api-key"}, "`api-key` is kept in the credential store, and `ben unset` does not remove it"},
        {{"--version"}, "unexpected arguments"},
        {{"fingerprint", "extra"}, "unexpected arguments"},
        {{"get", "fingerprint"},
         "unknown property `fingerprint`. Properties: provider, default-model, ai-shortcut, review-editor, api-key"},
    };
    for (const auto& [arguments, message] : refused)
    {
        EXPECT_EQ(parsed(arguments), std::unexpected(message)) << arguments.size() << " arguments";
    }
}

TEST(Cli, GetPrintsTheSavedValueOrNotSetAndSetAsksWhenNoValueIsGiven)
{
    TestDir dir("configure");
    const fs::path path = dir.path() / kConfigFileName;
    auto run = [&path](const Command& command, const std::string& input)
    {
        std::istringstream typed(input);
        std::ostringstream output;
        std::ostringstream errors;
        int status = configure(command, path, typed, output, errors);
        return std::tuple{status, output.str(), errors.str()};
    };

    EXPECT_EQ(run(command::Get{.property = Property::DefaultModel}, ""), std::tuple(0, "<Not Set>\n", ""));
    auto [status, output, errors] =
        run(command::Set{.property = Property::DefaultModel, .value = std::nullopt}, " claude-haiku-5-5\n");
    EXPECT_EQ(status, 0);
    EXPECT_TRUE(output.starts_with("default-model: Saved default-model in ")) << output;
    EXPECT_EQ(run(command::Get{.property = Property::DefaultModel}, ""), std::tuple(0, "claude-haiku-5-5\n", ""));
    // Nothing typed: nothing saved.
    EXPECT_EQ(
        std::get<2>(run(command::Set{.property = Property::Provider, .value = std::nullopt}, "\n")),
        "ben: no value was given; nothing was saved\n");
    EXPECT_EQ(std::get<0>(run(command::Set{.property = Property::Provider, .value = std::nullopt}, "\n")), kExitError);
    EXPECT_EQ(std::get<1>(run(command::Get{.property = Property::Provider}, "")), "<Not Set>\n");
}

TEST(Cli, TheReviewEditorIsViewedChangedAndClearedThroughTheSettingsCommands)
{
    TestDir dir("review-editor");
    const fs::path path = dir.path() / kConfigFileName;
    auto run = [&path](const Command& command, const std::string& input = "")
    {
        std::istringstream typed(input);
        std::ostringstream output;
        std::ostringstream errors;
        int status = configure(command, path, typed, output, errors);
        return std::tuple{status, output.str(), errors.str()};
    };
    const Command get = command::Get{.property = Property::ReviewEditor};
    const Command unset = command::Unset{.property = Property::ReviewEditor};
    const auto set_to = [](std::string value)
    {
        return Command(command::Set{.property = Property::ReviewEditor, .value = std::move(value)});
    };

    // Not set: nothing to show, and clearing it changes nothing, not even a missing file.
    EXPECT_EQ(run(get), std::tuple(0, "<Not Set>\n", ""));
    EXPECT_EQ(run(unset), std::tuple(0, "review-editor was not set; nothing was changed.\n", ""));
    EXPECT_FALSE(fs::exists(path));

    // Changed: from the command line, with arguments, then from a typed line.
    EXPECT_EQ(
        run(set_to("code --wait")),
        std::tuple(0, std::format("Saved review-editor in {}.\n", path.string()), std::string()));
    EXPECT_EQ(run(get), std::tuple(0, "code --wait\n", ""));
    EXPECT_EQ(
        std::get<1>(
            run(Command(command::Set{.property = Property::ReviewEditor, .value = std::nullopt}), "  vim -u NONE \n")),
        std::format("review-editor: Saved review-editor in {}.\n", path.string()));
    EXPECT_EQ(run(get), std::tuple(0, "vim -u NONE\n", ""));
    EXPECT_EQ(read(path), "review-editor = \"vim -u NONE\"\nai-shortcut = \"Ctrl+]\"\n");

    // An unusable value is refused, and the saved one is kept.
    for (const std::string& value : {std::string(""), std::string("  "), std::string("a\nb")})
    {
        const auto [status, output, errors] = run(set_to(value));
        EXPECT_EQ(status, kExitError);
        EXPECT_TRUE(errors.starts_with("ben: `review-editor` ")) << errors;
        EXPECT_EQ(output, "");
    }
    EXPECT_EQ(run(get), std::tuple(0, "vim -u NONE\n", ""));

    // Cleared: the setting and its line go, the rest of the file stays.
    EXPECT_EQ(run(unset), std::tuple(0, std::format("Cleared review-editor in {}.\n", path.string()), std::string()));
    EXPECT_EQ(run(get), std::tuple(0, "<Not Set>\n", ""));
    EXPECT_EQ(read(path), "ai-shortcut = \"Ctrl+]\"\n");

    // A required setting is never cleared, and the file is kept.
    const auto refused = run(command::Unset{.property = Property::AiShortcut});
    EXPECT_EQ(std::get<0>(refused), kExitError);
    EXPECT_EQ(
        std::get<2>(refused), "ben: `ai-shortcut` is required, so it cannot be cleared. Run `ben set ai-shortcut`\n");
    EXPECT_EQ(read(path), "ai-shortcut = \"Ctrl+]\"\n");

    // A broken saved value is repaired by `set` or removed by `unset`, never a reason to edit the file.
    write(path, "provider = \"local\"\nreview-editor = \"\"\n");
    EXPECT_EQ(std::get<0>(run(get)), kExitError);
    EXPECT_EQ(std::get<0>(run(unset)), 0);
    EXPECT_EQ(read(path), "provider = \"local\"\n");
    write(path, "provider = \"local\"\nreview-editor = 7\n");
    EXPECT_EQ(std::get<0>(run(set_to("nano"))), 0);
    EXPECT_EQ(read(path), "provider = \"local\"\nreview-editor = \"nano\"\n");

    // A file that is broken some other way is reported, and left alone.
    write(path, "review-editor = \"vim\"\nprovider = \"nonsense\"\n");
    const std::string before = read(path);
    EXPECT_EQ(std::get<0>(run(unset)), kExitError);
    EXPECT_EQ(read(path), before);
}

TEST(Cli, ALaunchPassesTheReviewEditorToTheSessionAndRefusesABrokenOne)
{
    TestDir dir("launch-review-editor");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string complete = "provider = \"local\"\ndefault-model = \"claude-haiku-5-5\"\nai-shortcut = \"F5\"\n";
    write(path, complete);
    const TestStore store = no_key();
    EXPECT_EQ(launch_settings(path, store)->review_editor, std::nullopt) << "optional: a launch does not need it";
    write(path, complete + "review-editor = \"code --wait\"\n");
    ASSERT_TRUE(launch_settings(path, store));
    EXPECT_EQ(launch_settings(path, store)->review_editor, "code --wait");
    write(path, complete + "review-editor = \"\"\n");
    const auto broken = launch_settings(path, store);
    ASSERT_FALSE(broken);
    ASSERT_EQ(broken.error().size(), 1U);
    EXPECT_NE(broken.error().front().find("`review-editor` needs an editor command"), std::string::npos);
    EXPECT_NE(broken.error().front().find("ben set review-editor"), std::string::npos);
}

TEST(Cli, ALaunchNeedsEveryRequiredSettingAndSaysHowToSetEachUp)
{
    TestDir dir("launch");
    const fs::path path = dir.path() / kConfigFileName;
    auto check = [&path](std::string_view contents, const TestStore& store)
    {
        write(path, contents);
        return launch_settings(path, store);
    };
    const TestStore key = with_key("sk-ant-test");
    const std::string anthropic = "provider = \"anthropic\"\n";
    const std::string model = "default-model = \"claude-haiku-5-5\"\n";
    const std::string shortcut = "ai-shortcut = \"Ctrl+Space\"\n";
    const std::string complete = anthropic + model + shortcut;
    const std::string no_shortcut = missing_ai_shortcut(path);
    using Problems = std::vector<std::string>;

    EXPECT_EQ(
        no_shortcut, path.string() + ": the required setting `ai-shortcut` is missing.\n"
                                     "Run `ben set ai-shortcut Ctrl+]` to add it.");

    // Each missing setting, in order. With no provider, the key's need is unknown, and the
    // store is not read: Anthropic is never assumed (D-39).
    EXPECT_EQ(
        check("", no_key()).error(), (Problems{std::string(kProviderNotSet), std::string(kModelNotSet), no_shortcut}));
    EXPECT_EQ(check(model + shortcut, unreachable()).error(), Problems{std::string(kProviderNotSet)});
    EXPECT_EQ(check(anthropic + model + shortcut, no_key()).error(), Problems{std::string(kKeyNotSet)});
    EXPECT_EQ(check(anthropic + shortcut, key).error(), Problems{std::string(kModelNotSet)});
    EXPECT_EQ(check(anthropic + model, key).error(), Problems{no_shortcut});
    // An unreachable store has its own message, not "not set".
    EXPECT_EQ(
        check(complete, unreachable()).error(), Problems{"cannot use the OS credential store: no Secret Service"});
    EXPECT_NE(check("default-model = [", key).error().at(0).find("is not valid TOML"), std::string::npos);
    // An invalid value is the file's error, which names the supported keys.
    EXPECT_EQ(
        check(anthropic + model + "ai-shortcut = \"Alt+Enter\"\n", key).error(),
        Problems{
            path.string() +
            ": `ai-shortcut` must be one of: Ctrl+], Ctrl+Space, Ctrl+^, F2, F3, F4, F5, F6, F7, F8, F9. Run "
            "`ben set ai-shortcut` to replace it"});

    auto settings = check(complete, key);
    ASSERT_TRUE(settings);
    EXPECT_EQ(settings->provider, ben::shell::ChatProvider::Anthropic);
    EXPECT_EQ(settings->model, "claude-haiku-5-5");
    EXPECT_EQ(settings->api_key->secret(), "sk-ant-test");
    EXPECT_EQ(settings->ai_shortcut, ben::shell::AiShortcut::CtrlSpace);
    EXPECT_EQ(check(anthropic + model + "ai-shortcut = \"f5\"\n", key)->ai_shortcut, ben::shell::AiShortcut::F5);

    // The local stand-in needs no key, and does not read the store, but still needs the
    // model and the shortcut.
    const std::string local = "provider = \"local\"\n";
    for (const TestStore& store : {no_key(), unreachable(), key})
    {
        auto local_settings = check(local + model + shortcut, store);
        ASSERT_TRUE(local_settings);
        EXPECT_EQ(local_settings->provider, ben::shell::ChatProvider::Local);
        EXPECT_EQ(local_settings->api_key, std::nullopt);
    }
    EXPECT_EQ(check(local, no_key()).error(), (Problems{std::string(kModelNotSet), no_shortcut}));

    // The prompt mark's colour, which is optional: Ben's default, or the file's.
    EXPECT_EQ(check(complete, key)->hint_color, ben::shell::kDefaultHintColor);
    EXPECT_EQ(
        check(complete + "[appearance]\nhint_color = \"#102030\"\n", key)->hint_color,
        (ben::shell::Rgb{.red = 0x10, .green = 0x20, .blue = 0x30}));
    EXPECT_NE(
        check(complete + "[appearance]\nhint_color = \"red\"\n", key).error().at(0).find("must be a quoted colour"),
        std::string::npos);

    // Reading the settings for a launch never writes the file.
    write(path, model);
    EXPECT_FALSE(launch_settings(path, key));
    EXPECT_EQ(read(path), model);
}

TEST(Cli, TheApiKeyIsReportedOnlyAsSetOrNotAndSavedOnlyWhenTyped)
{
    TestStore store = no_key();
    EXPECT_EQ(get(store), (Result{.status = 0, .text = "<Not Set>\n"}));
    // Cancelled, by a key or a signal, or nothing typed: nothing is saved.
    EXPECT_EQ(set(store, outcome::Cancelled{}).status, kExitError);
    EXPECT_EQ(
        set(store, outcome::Signalled{.signal = SIGTERM}),
        (Result{.status = 143, .text = "ben: cancelled; nothing was saved.\n"}));
    EXPECT_EQ(set(store, outcome::Entered{}).status, kExitError);
    EXPECT_EQ(get(store).text, "<Not Set>\n");

    EXPECT_EQ(set(store, outcome::Entered{.text = "sk-ant-dummy-a7K2"}).status, 0);
    EXPECT_EQ(get(store), (Result{.status = 0, .text = "<Set> (ends in a7K2)\n"}));

    // Only the last four characters, and only when they are not the whole key.
    const std::vector<std::pair<std::string, std::string>> shown = {
        {"sk-ant-dummy-a7K2", "<Set> (ends in a7K2)"},
        {"x1234", "<Set> (ends in 1234)"},
        {"1234", "<Set>"},
        {"a7", "<Set>"},
        {"sk-ant-dummy-a7\x1b[", "<Set>"},
    };
    for (const auto& [key, description] : shown)
    {
        EXPECT_EQ(get(with_key(key)).text, description + "\n") << "key of " << key.size() << " bytes";
    }

    // An unreachable store is reported before anything is asked.
    TestStore broken = unreachable();
    bool asked = false;
    std::ostringstream output;
    std::ostringstream errors;
    int status = set_api_key(
        broken,
        [&asked]
        {
            asked = true;
            return Outcome(outcome::Cancelled{});
        },
        output, errors);
    EXPECT_EQ(status, kExitError);
    EXPECT_FALSE(asked);
    EXPECT_EQ(
        get(broken),
        (Result{.status = kExitError, .text = "ben: cannot use the OS credential store: no Secret Service\n"}));
}

TEST(Cli, ArgumentsThatAreNotUtf8OrOutOfPlaceAreRefused)
{
    EXPECT_EQ(parsed({"-h"}), Command(command::Help{}));
    EXPECT_EQ(parsed({"get", "provider\xFF"}), std::unexpected("arguments must be valid UTF-8"));
    EXPECT_EQ(parsed({"set", "default-model", "claude\xC0\xAF"}), std::unexpected("arguments must be valid UTF-8"));
    EXPECT_EQ(
        parsed({"set"}),
        std::unexpected(
            "a property is needed. Properties: provider, default-model, ai-shortcut, review-editor, api-key"));
    for (const std::vector<std::string>& arguments : std::vector<std::vector<std::string>>{
             {"--help", "get"},
             {"get", "provider", "anthropic"},
             {"get", "api-key", "extra"},
             {"set", "api-key", "sk-ant-x", "extra"},
             {"provider"},
             {"Get", "provider"},
             {""},
         })
    {
        EXPECT_EQ(parsed(arguments), std::unexpected("unexpected arguments")) << arguments.at(0);
    }
    // Property names are exact.
    EXPECT_EQ(
        parsed({"get", "Provider"}),
        std::unexpected(
            "unknown property `Provider`. Properties: provider, default-model, ai-shortcut, review-editor, api-key"));
}

TEST(Cli, AKeyOnTheCommandLineIsNeverRepeated)
{
    const std::string key = "sk-ant-api03-secret-value-Zq9w";
    std::expected<Command, std::string> result = parsed({"set", "api-key", key});
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().find(key), std::string::npos);
    EXPECT_EQ(result.error().find("Zq9w"), std::string::npos);
}

TEST(Cli, TheTypedKeyIsSavedButNeverPrinted)
{
    const std::string key = "sk-ant-api03-secret-value-Zq9w";
    TestStore store = no_key();
    Result saved = set(store, outcome::Entered{.text = key});
    EXPECT_EQ(saved, (Result{.status = 0, .text = "Saved the API key in the OS credential store.\n"}));
    ASSERT_TRUE(store.get().value());
    EXPECT_TRUE(store.get().value()->secret() == key);
    EXPECT_EQ(get(store), (Result{.status = 0, .text = "<Set> (ends in Zq9w)\n"}));
    // Whitespace only is no key. A signal gives 128 plus its number.
    EXPECT_EQ(
        set(store, outcome::Entered{.text = " \t"}),
        (Result{.status = kExitError, .text = "ben: no key was given; nothing was saved.\n"}));
    EXPECT_EQ(set(store, outcome::Signalled{.signal = SIGINT}).status, 130);
    EXPECT_EQ(set(store, outcome::Signalled{.signal = SIGHUP}).status, 129);
    EXPECT_TRUE(store.get().value()->secret() == key);
    // A prompt that cannot run is reported as it says.
    EXPECT_EQ(
        set(store, std::unexpected("a terminal is needed to type the key")),
        (Result{.status = kExitError, .text = "ben: a terminal is needed to type the key\n"}));
}

TEST(Cli, AStoreThatFailsToSaveIsReported)
{
    // A store that reads but cannot save.
    class ReadOnlyStore final : public KeyStore
    {
    public:
        [[nodiscard]] std::expected<std::optional<ben::ai::ApiKey>, StoreError> get() const override
        {
            return std::nullopt;
        }
        [[nodiscard]] std::expected<void, StoreError> set(const ben::ai::ApiKey&) override
        {
            return std::unexpected(StoreError{.reason = "the collection is locked"});
        }
    };
    ReadOnlyStore store;
    EXPECT_EQ(
        set(store, outcome::Entered{.text = "sk-ant-dummy-a7K2"}),
        (Result{
            .status = kExitError,
            .text = "ben: cannot use the OS credential store: the collection is "
                    "locked\n"}));
}

TEST(Cli, ATypedValueIsTrimmedAndAnUnusableLineSavesNothing)
{
    TestDir dir("typed");
    const fs::path path = dir.path() / kConfigFileName;
    auto set_typed = [&path](Property property, const std::string& input)
    {
        std::istringstream typed(input);
        std::ostringstream output;
        std::ostringstream errors;
        int status = configure(command::Set{.property = property, .value = std::nullopt}, path, typed, output, errors);
        return std::tuple{status, output.str(), errors.str()};
    };
    auto saved = [&path](Property property)
    {
        std::ostringstream output;
        std::ostringstream errors;
        std::istringstream none;
        EXPECT_EQ(configure(command::Get{.property = property}, path, none, output, errors), 0);
        return output.str();
    };

    // Unicode whitespace too; only the first line is read; the end of
    // input ends the line.
    EXPECT_EQ(
        std::get<0>(set_typed(
            Property::DefaultModel, "\xE3\x80\x80"
                                    "claude-haiku-5-5\t\r\nnext\n")),
        0);
    EXPECT_EQ(saved(Property::DefaultModel), "claude-haiku-5-5\n");
    EXPECT_EQ(std::get<0>(set_typed(Property::Provider, "local")), 0);
    EXPECT_EQ(saved(Property::Provider), "local\n");

    const std::string no_value = "ben: no value was given; nothing was saved\n";
    for (const std::string& input : {std::string(), std::string(" \t\n"), std::string("claude\xFF\n")})
    {
        auto [status, output, errors] = set_typed(Property::DefaultModel, input);
        EXPECT_EQ(status, kExitError);
        EXPECT_EQ(output, "default-model: ");
        EXPECT_EQ(errors, no_value);
    }
    EXPECT_EQ(saved(Property::DefaultModel), "claude-haiku-5-5\n");

    // A value that cannot be saved is refused, and the file is kept.
    std::string before = read(path);
    auto [status, output, errors] = set_typed(Property::Provider, "openai\n");
    EXPECT_EQ(status, kExitError);
    EXPECT_TRUE(errors.starts_with("ben: ")) << errors;
    EXPECT_EQ(read(path), before);
}

TEST(Cli, ABrokenSettingsFileIsReportedBeforeAnythingIsAsked)
{
    TestDir dir("broken");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string broken = "default-model = [\n";
    write(path, broken);

    std::istringstream typed("claude-haiku-5-5\n");
    std::ostringstream output;
    std::ostringstream errors;
    EXPECT_EQ(
        configure(command::Set{.property = Property::DefaultModel, .value = std::nullopt}, path, typed, output, errors),
        kExitError);
    // No prompt, and nothing read.
    EXPECT_EQ(output.str(), "");
    EXPECT_EQ(typed.tellg(), 0);
    EXPECT_TRUE(errors.str().starts_with(std::format("ben: {} is not valid TOML: ", path.string()))) << errors.str();
    EXPECT_EQ(read(path), broken);

    std::ostringstream get_output;
    std::ostringstream get_errors;
    std::istringstream none;
    EXPECT_EQ(configure(command::Get{.property = Property::Provider}, path, none, get_output, get_errors), kExitError);
    EXPECT_EQ(get_output.str(), "");
    EXPECT_EQ(get_errors.str(), errors.str());

    // An unknown setting is invalid too.
    write(path, "colour = \"blue\"\n");
    std::ostringstream unknown;
    EXPECT_EQ(configure(command::Get{.property = Property::Provider}, path, none, get_output, unknown), kExitError);
    EXPECT_TRUE(unknown.str().starts_with(std::format("ben: {}: ", path.string()))) << unknown.str();
}

TEST(Cli, OnlyTheExactMarkerValueMeansBenIsInsideABenSession)
{
    EXPECT_TRUE(inside_ben_session("1"));
    EXPECT_FALSE(inside_ben_session(std::nullopt));
    for (std::string_view value : {"", "0", "true", "yes", " 1", "1 ", "11", "01", "1\n"})
    {
        EXPECT_FALSE(inside_ben_session(value)) << '"' << value << '"';
    }
}

TEST(Cli, ALaunchThatIsSetUpStartsTheShellWithTheSettings)
{
    TestDir dir("launch");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+Space\"\n");

    std::vector<std::string> started;
    const ShellStarter shell = [&started](const ben::shell::ChatSettings& settings) -> std::expected<void, std::string>
    {
        started.push_back(settings.model + " " + settings.api_key->secret());
        return {};
    };
    std::ostringstream errors;
    EXPECT_EQ(launch(path, with_key("sk-ant-dummy-a7K2"), shell, errors), 0);
    EXPECT_EQ(errors.str(), "");
    EXPECT_EQ(started, std::vector<std::string>{"claude-haiku-5-5 sk-ant-dummy-a7K2"});

    // The shell's own error is reported, and the launch fails.
    const ShellStarter failing = [](const ben::shell::ChatSettings&) -> std::expected<void, std::string>
    {
        return std::unexpected("bash is too old");
    };
    std::ostringstream failed;
    EXPECT_EQ(launch(path, with_key("sk-ant-dummy-a7K2"), failing, failed), kExitError);
    EXPECT_EQ(failed.str(), "ben: bash is too old\n");

    // Otherwise each problem, on its own line, and the shell never starts (CFG-1).
    started.clear();
    std::ostringstream problems;
    fs::remove(path);
    EXPECT_EQ(launch(path, no_key(), shell, problems), kExitError);
    EXPECT_EQ(
        problems.str(),
        std::format("ben: {}\nben: {}\nben: {}\n", kProviderNotSet, kModelNotSet, missing_ai_shortcut(path)));

    std::ostringstream no_home;
    EXPECT_EQ(
        launch(std::unexpected(config_error::NoHome{}), with_key("sk-ant-dummy-a7K2"), shell, no_home), kExitError);
    EXPECT_TRUE(started.empty());
    EXPECT_EQ(no_home.str(), std::format("ben: {}\n", to_string(ConfigError(config_error::NoHome{}))));
}

// The `ben` executable itself, run with its own home directory, no inherited
// `XDG_CONFIG_HOME` and a session bus address that leads nowhere, so it never reaches the
// user's settings or credential store.

// The settings file of a run with this home directory and no `XDG_CONFIG_HOME`.
fs::path settings_in(const fs::path& home)
{
    return home / ".config" / kConfigDirectoryName / kConfigFileName;
}

// The home directory a run could reach, assuming the worst: `HOME` when it is set and not
// empty; otherwise the account's home directory from the password database, as programs
// that treat an empty `HOME` as unset would use. Ben reports no home for an empty `HOME`,
// but this check does not rely on that.
fs::path reachable_home(const std::optional<std::string>& home)
{
    if (home && !home->empty())
    {
        return *home;
    }
    const passwd* entry = ::getpwuid(::getuid());
    return entry != nullptr && entry->pw_dir != nullptr ? fs::path(entry->pw_dir) : fs::path("/");
}

// Whether `path`, with links followed, is `directory` or inside it.
bool is_inside(const fs::path& path, const fs::path& directory)
{
    std::error_code path_error;
    std::error_code directory_error;
    const fs::path resolved = fs::weakly_canonical(path, path_error);
    const fs::path base = fs::weakly_canonical(directory, directory_error);
    if (path_error || directory_error)
    {
        return false;
    }
    const fs::path relative = resolved.lexically_relative(base);
    return !relative.empty() && *relative.begin() != "..";
}

// Why `ben` must not run with these arguments, this `HOME` and this `XDG_CONFIG_HOME`, if it
// must not. Only `get`, `fingerprint` and `--help` never change anything; every other command, including a
// launch, must have a home directory inside the test's own directory, and a configuration
// directory there too when one is given.
std::optional<std::string> isolation_problem(
    const std::vector<std::string>& arguments,
    const fs::path& directory,
    const std::optional<std::string>& home,
    const std::optional<std::string>& config_home = std::nullopt)
{
#if defined(__APPLE__)
    // The session bus address `run_ben` sets keeps `ben` from the Secret Service on Linux, but
    // nothing keeps it from the user's Keychain on macOS, so `get api-key` and `set api-key`
    // could read or replace Ben's real entry. Refused, never skipped, until they can be kept
    // from it.
    if (arguments.size() == 2 && (arguments[0] == "get" || arguments[0] == "set") && arguments[1] == "api-key")
    {
        return std::format(
            "refusing to run ben: `{} api-key` would use the user's real Keychain on macOS", arguments[0]);
    }
#endif
    const bool reads_only = !arguments.empty() && (arguments[0] == "get" || arguments[0] == "fingerprint" ||
                                                   arguments[0] == "--help" || arguments[0] == "-h");
    if (reads_only)
    {
        return std::nullopt;
    }
    if (config_home && !is_inside(*config_home, directory))
    {
        return std::format(
            "refusing to run ben: its configuration directory {} is outside the test directory {}", *config_home,
            directory.string());
    }
    const fs::path reachable = reachable_home(home);
    if (is_inside(reachable, directory))
    {
        return std::nullopt;
    }
    return std::format(
        "refusing to run ben: its home directory could be {}, outside the test directory {}", reachable.string(),
        directory.string());
}

struct BenRun
{
    int status = -1;
    std::string output;
    std::string errors;
};

BenRun run_ben(
    const std::vector<std::string>& arguments,
    const fs::path& dir,
    std::optional<std::string> home,
    std::string_view input = "",
    std::optional<std::string> config_home = std::nullopt,
    const std::vector<std::string>& extra_environment = {})
{
    // Checked before anything runs: a failure here means the test itself is wrong.
    if (std::optional<std::string> problem = isolation_problem(arguments, dir, home, config_home))
    {
        ADD_FAILURE() << *problem;
        return {};
    }
    write(dir / "stdin", input);
    std::vector<std::string> argument_text = {BEN_EXECUTABLE};
    argument_text.insert(argument_text.end(), arguments.begin(), arguments.end());
    std::vector<std::string> environment_text;
    // A variable in `extra_environment`, such as PATH, replaces the inherited one, so `ben` never sees two.
    auto overridden = [&extra_environment](std::string_view entry)
    {
        for (const std::string& extra : extra_environment)
        {
            const std::string_view name = std::string_view(extra).substr(0, extra.find('=') + 1);
            if (entry.starts_with(name))
            {
                return true;
            }
        }
        return false;
    };
    for (char** variable = environ; *variable != nullptr; ++variable)
    {
        std::string_view entry(*variable);
        // The nested-session marker too, so the tests behave the same when run inside Ben.
        if (!entry.starts_with("HOME=") && !entry.starts_with("XDG_CONFIG_HOME=") &&
            !entry.starts_with("DBUS_SESSION_BUS_ADDRESS=") && !entry.starts_with("__BEN_SHELL_ACTIVE_SESSION__=") &&
            !overridden(entry))
        {
            environment_text.emplace_back(entry);
        }
    }
    if (home)
    {
        environment_text.push_back("HOME=" + *home);
    }
    if (config_home)
    {
        environment_text.push_back("XDG_CONFIG_HOME=" + *config_home);
    }
    environment_text.emplace_back("DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent/ben-test-bus");
    environment_text.insert(environment_text.end(), extra_environment.begin(), extra_environment.end());

    // Everything the child needs is made before `fork`.
    auto pointers = [](std::vector<std::string>& texts)
    {
        std::vector<char*> result;
        for (std::string& text : texts)
        {
            result.push_back(text.data());
        }
        result.push_back(nullptr);
        return result;
    };
    std::vector<char*> argv = pointers(argument_text);
    std::vector<char*> envp = pointers(environment_text);
    const int stdin_fd = ::open((dir / "stdin").c_str(), O_RDONLY | O_CLOEXEC);
    const int stdout_fd = ::open((dir / "stdout").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    const int stderr_fd = ::open((dir / "stderr").c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    EXPECT_TRUE(stdin_fd >= 0 && stdout_fd >= 0 && stderr_fd >= 0);

    BenRun run;
    const pid_t child = ::fork();
    if (child == 0)
    {
        // No controlling terminal, so a key prompt could never wait on the real one.
        ::setsid();
        ::dup2(stdin_fd, STDIN_FILENO);
        ::dup2(stdout_fd, STDOUT_FILENO);
        ::dup2(stderr_fd, STDERR_FILENO);
        ::execve(argv[0], argv.data(), envp.data());
        ::_exit(127);
    }
    ::close(stdin_fd);
    ::close(stdout_fd);
    ::close(stderr_fd);
    int status = 0;
    EXPECT_EQ(::waitpid(child, &status, 0), child);
    if (WIFEXITED(status))
    {
        run.status = WEXITSTATUS(status);
    }
    run.output = read(dir / "stdout");
    run.errors = read(dir / "stderr");
    return run;
}

TEST(BenExecutable, NothingRunsThatCouldChangeSettingsOutsideTheTestDirectory)
{
    const TestDir dir("isolation");
    const TestDir outside("isolation-outside");
    const std::vector<std::string> set = {"set", "provider", "local"};
    EXPECT_EQ(isolation_problem(set, dir.path(), dir.path().string()), std::nullopt);
    EXPECT_EQ(isolation_problem({}, dir.path(), (dir.path() / "home").string()), std::nullopt);

    // An empty or missing `HOME` could reach the account's real home directory.
    fs::create_directory_symlink(outside.path(), dir.path() / "link");
    for (const std::optional<std::string>& home : std::vector<std::optional<std::string>>{
             std::string(),
             std::nullopt,
             outside.path().string(),
             (dir.path() / "..").string(),
             (dir.path() / "link").string(),
             "/",
         })
    {
        EXPECT_NE(isolation_problem(set, dir.path(), home), std::nullopt) << home.value_or("(unset)");
        EXPECT_NE(isolation_problem({}, dir.path(), home), std::nullopt) << home.value_or("(unset)");
    }
    // A configuration directory outside the test directory, even with a home inside it.
    EXPECT_EQ(isolation_problem(set, dir.path(), dir.path().string(), (dir.path() / "config").string()), std::nullopt);
    for (const fs::path& config_home : {outside.path(), dir.path() / "link", dir.path() / ".."})
    {
        EXPECT_NE(isolation_problem(set, dir.path(), dir.path().string(), config_home.string()), std::nullopt)
            << config_home;
    }
    // `get` and `--help` change nothing, so they may run without a home.
    EXPECT_EQ(isolation_problem({"get", "provider"}, dir.path(), std::string()), std::nullopt);
    EXPECT_EQ(isolation_problem({"--help"}, dir.path(), std::nullopt), std::nullopt);
#if defined(__APPLE__)
    // On macOS the real Keychain is reachable, so the key commands never run.
    EXPECT_NE(isolation_problem({"get", "api-key"}, dir.path(), dir.path().string()), std::nullopt);
    EXPECT_NE(isolation_problem({"set", "api-key"}, dir.path(), dir.path().string()), std::nullopt);
#endif

    // A refused run fails the test and never starts `ben`.
    BenRun run;
    EXPECT_NONFATAL_FAILURE(run = run_ben(set, dir.path(), outside.path().string()), "refusing to run ben");
    EXPECT_EQ(run.status, -1);
    EXPECT_FALSE(fs::exists(settings_in(outside.path())));
    EXPECT_FALSE(fs::exists(dir.path() / "stdin"));
}

TEST(BenExecutable, HelpIsPrintedWithoutReadingTheSettings)
{
    TestDir dir("exe-help");
    // A broken settings file is never read for help.
    write(settings_in(dir.path()), "default-model = [\n");
    for (const char* flag : {"--help", "-h"})
    {
        BenRun run = run_ben({flag}, dir.path(), dir.path().string());
        EXPECT_EQ(run.status, 0);
        EXPECT_EQ(run.output, kHelp);
        EXPECT_EQ(run.errors, "");
    }
}

TEST(BenExecutable, FingerprintPrintsTheSystemBlockWithoutReadingTheSettings)
{
    TestDir dir("exe-fingerprint");
    // A broken settings file is never read for the fingerprint.
    write(settings_in(dir.path()), "default-model = [\n");
    const BenRun run = run_ben({"fingerprint"}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.errors, "");

    // Exactly the block a request would send: this machine's facts through the same formatter.
    const std::string expected =
        ben::ai::format_fingerprint(ben::ai::MachineFingerprint(ben::shell::collect_platform_facts()));
    EXPECT_EQ(run.output, expected);
    // No Bash is running, so its version is unknown; no other Bash is started to ask.
    EXPECT_TRUE(run.output.ends_with("\nBash: unknown\n")) << run.output;
    EXPECT_TRUE(run.output.starts_with("System:\nOS: ")) << run.output;
    EXPECT_EQ(std::ranges::count(run.output, '\n'), 6);
    // The settings file is left as it was.
    EXPECT_EQ(read(settings_in(dir.path())), "default-model = [\n");
}

TEST(BenExecutable, ArgumentErrorsExitWithTheUsageStatus)
{
    TestDir dir("exe-usage");
    BenRun run = run_ben({"--version"}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitUsage);
    EXPECT_EQ(run.output, "");
    EXPECT_EQ(run.errors, "ben: unexpected arguments. Run `ben --help` for usage.\n");

    run = run_ben({"get", "colour"}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitUsage);
    EXPECT_EQ(
        run.errors, "ben: unknown property `colour`. Properties: provider, default-model, ai-shortcut, review-editor, "
                    "api-key. Run `ben "
                    "--help` for usage.\n");

    run = run_ben({"get", "\xFF"}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitUsage);
    EXPECT_EQ(run.errors, "ben: arguments must be valid UTF-8. Run `ben --help` for usage.\n");

    // The key is refused, never echoed, and never reaches the store or the file.
    const std::string key = "sk-ant-api03-secret-value-Zq9w";
    run = run_ben({"set", "api-key", key}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitUsage);
    EXPECT_TRUE(run.errors.starts_with("ben: `api-key` is not accepted on the command line")) << run.errors;
    EXPECT_EQ((run.output + run.errors).find("Zq9w"), std::string::npos);
    EXPECT_FALSE(fs::exists(settings_in(dir.path())));
}

TEST(BenExecutable, GetAndSetUseTheSettingsFileInTheXdgConfigDirectory)
{
    TestDir dir("exe-xdg");
    const std::string home = (dir.path() / "home").string();
    const fs::path config_home = dir.path() / "config";
    BenRun run = run_ben({"set", "provider", "local"}, dir.path(), home, "", config_home.string());
    EXPECT_EQ(run.status, 0) << run.errors;
    const fs::path path = config_home / kConfigDirectoryName / kConfigFileName;
    EXPECT_EQ(run.output, std::format("Saved provider in {}.\n", path.string()));
    EXPECT_EQ(read(path), "provider = \"local\"\nai-shortcut = \"Ctrl+]\"\n");
    EXPECT_FALSE(fs::exists(home));
    EXPECT_EQ(run_ben({"get", "provider"}, dir.path(), home, "", config_home.string()).output, "local\n");
    // Without it, the file under the home directory, which does not exist.
    EXPECT_EQ(run_ben({"get", "provider"}, dir.path(), home).output, "<Not Set>\n");
}

TEST(BenExecutable, GetAndSetUseTheSettingsFileInTheHomeDirectory)
{
    TestDir dir("exe-configure");
    const std::string home = dir.path().string();
    BenRun run = run_ben({"get", "default-model"}, dir.path(), home);
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.output, "<Not Set>\n");

    run = run_ben({"set", "default-model", "claude-haiku-5-5"}, dir.path(), home);
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.output, std::format("Saved default-model in {}.\n", (settings_in(dir.path())).string()));
    run = run_ben({"set", "provider"}, dir.path(), home, "local\n");
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.output, std::format("provider: Saved provider in {}.\n", (settings_in(dir.path())).string()));
    // The new file got the default shortcut with its first setting.
    EXPECT_EQ(
        read(settings_in(dir.path())),
        "default-model = \"claude-haiku-5-5\"\nai-shortcut = \"Ctrl+]\"\nprovider = \"local\"\n");
    EXPECT_EQ(run_ben({"get", "default-model"}, dir.path(), home).output, "claude-haiku-5-5\n");
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), home).output, "Ctrl+]\n");
    run = run_ben({"set", "ai-shortcut", "ctrl + SPACE"}, dir.path(), home);
    EXPECT_EQ(run.status, 0) << run.errors;
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), home).output, "Ctrl+Space\n");
    run = run_ben({"set", "ai-shortcut", "f9"}, dir.path(), home);
    EXPECT_EQ(run.status, 0) << run.errors;
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), home).output, "F9\n");
    // A value outside the list is refused, and the file keeps the last one.
    for (const char* value : {"Alt+Enter", "F1", "F10", "Ctrl+_"})
    {
        run = run_ben({"set", "ai-shortcut", value}, dir.path(), home);
        EXPECT_EQ(run.status, kExitError) << value;
        EXPECT_EQ(
            run.errors,
            "ben: `ai-shortcut` must be one of: Ctrl+], Ctrl+Space, Ctrl+^, F2, F3, F4, F5, F6, F7, F8, F9\n")
            << value;
    }
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), home).output, "F9\n");
    // Without a terminal, `set` without a value reads one, which is checked the same way.
    run = run_ben({"set", "ai-shortcut"}, dir.path(), home, "f3\n");
    EXPECT_EQ(run.status, 0) << run.errors;
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), home).output, "F3\n");
    run = run_ben({"set", "ai-shortcut"}, dir.path(), home, "Alt+Enter\n");
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), home).output, "F3\n");

    // An invalid value or file: the settings error status, and the file is kept.
    run = run_ben({"set", "default-model", "claude haiku"}, dir.path(), home);
    EXPECT_EQ(run.status, kExitError);
    EXPECT_TRUE(run.errors.starts_with("ben: ")) << run.errors;
    write(settings_in(dir.path()), "provider = 3\n");
    run = run_ben({"get", "provider"}, dir.path(), home);
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.output, "");
    EXPECT_TRUE(run.errors.starts_with("ben: ")) << run.errors;
    EXPECT_EQ(read(settings_in(dir.path())), "provider = 3\n");

    // A file that is not UTF-8 is a read error, and `set` keeps it.
    write(settings_in(dir.path()), "provider = \"\xFF\"\n");
    run = run_ben({"set", "provider", "local"}, dir.path(), home);
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(
        run.errors, std::format("ben: {}: stream did not contain valid UTF-8\n", (settings_in(dir.path())).string()));
    EXPECT_EQ(read(settings_in(dir.path())), "provider = \"\xFF\"\n");

    // An empty home is no home, never the account's home directory.
    // Only `get` runs this way: the isolation check refuses anything else.
    run = run_ben({"get", "provider"}, dir.path(), "");
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.errors, std::format("ben: {}\n", to_string(ConfigError(config_error::NoHome{}))));
}

TEST(BenExecutable, AnUnreachableCredentialStoreIsAnErrorAndNotAMissingKey)
{
    TestDir dir("exe-store");
    const std::string home = dir.path().string();
    BenRun run = run_ben({"get", "api-key"}, dir.path(), home);
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.output, "");
    EXPECT_TRUE(run.errors.starts_with("ben: cannot use the OS credential store: ")) << run.errors;

    // Checked before the prompt, so nothing is asked.
    run = run_ben({"set", "api-key"}, dir.path(), home, "sk-ant-dummy-a7K2\n");
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.output, "");
    EXPECT_TRUE(run.errors.starts_with("ben: cannot use the OS credential store: ")) << run.errors;
    EXPECT_EQ(run.errors.find("a7K2"), std::string::npos);
}

TEST(BenExecutable, ALaunchReportsEachMissingSettingAndExitsWithAnError)
{
    TestDir dir("exe-launch");
    BenRun run = run_ben({}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.output, "");
    // No file: every required setting is named, and the store is not read, since no
    // provider says a key is needed.
    EXPECT_EQ(
        run.errors, std::format(
                        "ben: {}\nben: {}\nben: {}\n", kProviderNotSet, kModelNotSet,
                        missing_ai_shortcut(settings_in(dir.path()))));
    EXPECT_FALSE(fs::exists(settings_in(dir.path())));

    // An existing file without the shortcut: reported with the approved two lines, and the
    // file is never changed. The store is unreachable here, so its error comes first.
    const std::string old = "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n";
    write(settings_in(dir.path()), old);
    run = run_ben({}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitError);
    EXPECT_TRUE(run.errors.starts_with("ben: cannot use the OS credential store: ")) << run.errors;
    EXPECT_TRUE(run.errors.ends_with(
        std::format(
            "\nben: {}: the required setting `ai-shortcut` is missing.\nRun `ben set ai-shortcut Ctrl+]` to "
            "add it.\n",
            settings_in(dir.path()).string())))
        << run.errors;
    EXPECT_EQ(read(settings_in(dir.path())), old);

    // `--help`, `get`, `set` and `fingerprint` still work with the file incomplete.
    EXPECT_EQ(run_ben({"--help"}, dir.path(), dir.path().string()).status, 0);
    EXPECT_EQ(run_ben({"fingerprint"}, dir.path(), dir.path().string()).status, 0);
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), dir.path().string()).output, "<Not Set>\n");
    EXPECT_EQ(run_ben({"set", "ai-shortcut", "Ctrl+Space"}, dir.path(), dir.path().string()).status, 0);
    EXPECT_EQ(read(settings_in(dir.path())), old + "ai-shortcut = \"Ctrl+Space\"\n");

    // An invalid shortcut is the file's error, before anything else is checked.
    write(settings_in(dir.path()), old + "ai-shortcut = \"F1\"\n");
    run = run_ben({}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(
        run.errors,
        std::format(
            "ben: {}: `ai-shortcut` must be one of: Ctrl+], Ctrl+Space, Ctrl+^, F2, F3, F4, F5, F6, F7, F8, F9. "
            "Run `ben set ai-shortcut` to replace it\n",
            settings_in(dir.path()).string()));

    // The obsolete shortcut a file may hold from before the list changed (CFG-8): the launch
    // refuses it, `set` with a value replaces it, and nothing else in the file changes.
    const std::string obsolete = "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n";
    write(settings_in(dir.path()), obsolete + "ai-shortcut = \"Alt+Enter\"\n");
    EXPECT_EQ(run_ben({}, dir.path(), dir.path().string()).status, kExitError);
    EXPECT_EQ(run_ben({"get", "ai-shortcut"}, dir.path(), dir.path().string()).status, kExitError);
    // Another setting is not saved past it: the problem is not overlooked.
    run = run_ben({"set", "provider", "local"}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitError);
    EXPECT_NE(run.errors.find("Run `ben set ai-shortcut` to replace it"), std::string::npos) << run.errors;
    EXPECT_EQ(read(settings_in(dir.path())), obsolete + "ai-shortcut = \"Alt+Enter\"\n");
    run = run_ben({"set", "ai-shortcut", "Ctrl+]"}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, 0) << run.errors;
    EXPECT_EQ(read(settings_in(dir.path())), obsolete + "ai-shortcut = \"Ctrl+]\"\n");
    // Without a terminal, the value `set` reads replaces it the same way.
    write(settings_in(dir.path()), obsolete + "ai-shortcut = \"Alt+Enter\"\n");
    run = run_ben({"set", "ai-shortcut"}, dir.path(), dir.path().string(), "F5\n");
    EXPECT_EQ(run.status, 0) << run.errors;
    EXPECT_EQ(read(settings_in(dir.path())), obsolete + "ai-shortcut = \"F5\"\n");

    write(settings_in(dir.path()), "default-model = [\n");
    run = run_ben({}, dir.path(), dir.path().string());
    EXPECT_EQ(run.status, kExitError);
    EXPECT_TRUE(run.errors.starts_with(std::format("ben: {} is not valid TOML: ", (settings_in(dir.path())).string())))
        << run.errors;
}

// The marker as a shell Ben started sets it (SH-12).
std::vector<std::string> marked(std::string_view value = "1")
{
    return {std::format("{}={}", ben::shell::kActiveSessionEnvVar, value)};
}

TEST(BenExecutable, ANestedLaunchIsRefusedBeforeAnythingIsRead)
{
    TestDir dir("exe-nested");
    // A broken settings file would be reported if it were read.
    write(settings_in(dir.path()), "default-model = [\n");
    const BenRun run = run_ben({}, dir.path(), dir.path().string(), "", std::nullopt, marked());
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.output, "");
    EXPECT_EQ(run.errors, "ben: Nested Ben sessions are not supported.\n");
    EXPECT_EQ(read(settings_in(dir.path())), "default-model = [\n");
    // Nothing was created in the home directory, such as a session or Setup's files.
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator()), 4)
        << "only .config and the run's stdin, stdout and stderr";
}

TEST(BenExecutable, ABashBenCannotUseIsReportedBeforeAnySettingIsReadOrSetUp)
{
    TestDir dir("exe-old-bash");
    // A stand-in for an old bash, such as the one macOS ships, first on PATH.
    const fs::path bin = dir.path() / "bin";
    fs::create_directories(bin);
    write(bin / "bash", "#!/bin/sh\nprintf '3 2 3.2.57(1)-release'\n");
    fs::permissions(bin / "bash", fs::perms::owner_all);
    const std::vector<std::string> old_bash_first = {std::format("PATH={}:/usr/bin:/bin", bin.string())};
    const std::string too_old = "ben: bash 3.2.57(1)-release is too old. Ben needs bash 4.4 or later. Install a "
                                "newer bash and put it first on PATH.\n";

    // No settings file: the missing settings would be listed, or on a terminal set up, if
    // they were checked first (PLAT-3).
    BenRun run = run_ben({}, dir.path(), dir.path().string(), "", std::nullopt, old_bash_first);
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.output, "");
    EXPECT_EQ(run.errors, too_old);
    EXPECT_FALSE(fs::exists(settings_in(dir.path())));

    // A broken settings file would be reported if it were read.
    write(settings_in(dir.path()), "default-model = [\n");
    run = run_ben({}, dir.path(), dir.path().string(), "", std::nullopt, old_bash_first);
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.errors, too_old);
    EXPECT_EQ(read(settings_in(dir.path())), "default-model = [\n");

    // No bash on PATH at all.
    const fs::path empty = dir.path() / "empty";
    fs::create_directories(empty);
    run = run_ben({}, dir.path(), dir.path().string(), "", std::nullopt, {"PATH=" + empty.string()});
    EXPECT_EQ(run.status, kExitError);
    EXPECT_EQ(run.errors, "ben: bash was not found. Ben needs bash 4.4 or later on PATH.\n");

    // The other commands do not need bash.
    run = run_ben({"get", "provider"}, dir.path(), dir.path().string(), "", std::nullopt, old_bash_first);
    EXPECT_NE(run.errors.find("is not valid TOML"), std::string::npos) << run.errors;
    EXPECT_EQ(run_ben({"--help"}, dir.path(), dir.path().string(), "", std::nullopt, old_bash_first).status, 0);
}

TEST(BenExecutable, TheOtherCommandsWorkInsideABenSession)
{
    TestDir dir("exe-nested-commands");
    const std::string home = dir.path().string();
    BenRun run = run_ben({"--help"}, dir.path(), home, "", std::nullopt, marked());
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.output, kHelp);
    run = run_ben({"fingerprint"}, dir.path(), home, "", std::nullopt, marked());
    EXPECT_EQ(run.status, 0);
    EXPECT_TRUE(run.output.starts_with("System:\n")) << run.output;
    run = run_ben({"set", "provider", "local"}, dir.path(), home, "", std::nullopt, marked());
    EXPECT_EQ(run.status, 0) << run.errors;
    run = run_ben({"set", "default-model"}, dir.path(), home, "claude-haiku-5-5\n", std::nullopt, marked());
    EXPECT_EQ(run.status, 0) << run.errors;
    run = run_ben({"get", "provider"}, dir.path(), home, "", std::nullopt, marked());
    EXPECT_EQ(run.status, 0);
    EXPECT_EQ(run.output, "local\n");
    // The store is unreachable here: its own error, not the nested-session one.
    run = run_ben({"get", "api-key"}, dir.path(), home, "", std::nullopt, marked());
    EXPECT_TRUE(run.errors.starts_with("ben: cannot use the OS credential store: ")) << run.errors;
    // A usage error is still a usage error.
    run = run_ben({"--version"}, dir.path(), home, "", std::nullopt, marked());
    EXPECT_EQ(run.status, kExitUsage);
}

TEST(BenExecutable, OnlyTheExactMarkerRefusesALaunch)
{
    TestDir dir("exe-not-nested");
    // A terminal without the marker, as in another terminal, or with any other value: the
    // launch goes on to check the settings, and reports the missing ones.
    const std::string missing = std::format(
        "ben: {}\nben: {}\nben: {}\n", kProviderNotSet, kModelNotSet, missing_ai_shortcut(settings_in(dir.path())));
    for (const std::vector<std::string>& environment :
         {std::vector<std::string>{}, marked(""), marked("0"), marked("true"), marked(" 1"), marked("1 "), marked("11"),
          std::vector<std::string>{"__BEN_SHELL_ACTIVE_SESSION=1"}})
    {
        const BenRun run = run_ben({}, dir.path(), dir.path().string(), "", std::nullopt, environment);
        EXPECT_EQ(run.status, kExitError);
        EXPECT_EQ(run.errors, missing) << (environment.empty() ? "(unset)" : environment[0]);
    }
}

// Plays the menus of `ben set ai-shortcut`: each call records what was shown and gives the
// next of `results`.
struct FakeMenus
{
    struct Shown
    {
        std::string title;
        std::vector<std::string> labels;
        std::size_t selected = 0;
        EscapeLabel escape = EscapeLabel::Back;
    };

    std::vector<std::expected<MenuResult, std::string>> results;
    std::vector<Shown> shown;

    [[nodiscard]] MenuChooser chooser()
    {
        return [this](
                   std::string_view title, const std::vector<std::string>& labels, std::size_t selected,
                   EscapeLabel escape)
        {
            shown.push_back(
                Shown{.title = std::string(title), .labels = labels, .selected = selected, .escape = escape});
            if (shown.size() > results.size())
            {
                ADD_FAILURE() << "an unexpected menu: " << title;
                return std::expected<MenuResult, std::string>(menu_result::Cancelled{});
            }
            return results.at(shown.size() - 1);
        };
    }
};

// The first menu's choices, and the full list with `current` marked.
const std::vector<std::string> kFirstMenu = {"Use default (Ctrl+])", "Choose another shortcut..."};
std::vector<std::string> shortcut_list(std::string_view current = {})
{
    std::vector<std::string> labels;
    for (const ben::shell::AiShortcutKey& key : ben::shell::kAiShortcuts)
    {
        labels.push_back(key.name == current ? std::format("{} (current)", key.name) : std::string(key.name));
    }
    return labels;
}

TEST(ChooseAiShortcut, TheListIsTheSharedOneAndTheFirstMenuNamesTheDefault)
{
    EXPECT_EQ(use_default_shortcut_label(), kFirstMenu[0]);
    EXPECT_EQ(kChooseAnotherShortcut, kFirstMenu[1]);
    EXPECT_EQ(
        shortcut_list(),
        (std::vector<std::string>{"Ctrl+]", "Ctrl+Space", "Ctrl+^", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9"}));
}

TEST(ChooseAiShortcut, UseDefaultSavesCtrlRightBracket)
{
    const TestDir dir("choose-default");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "provider = \"local\"\nai-shortcut = \"F5\"\n");
    FakeMenus menus{.results = {MenuResult(menu_result::Chosen{.index = 0})}, .shown = {}};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), 0);
    ASSERT_EQ(menus.shown.size(), 1U);
    EXPECT_EQ(menus.shown[0].title, "AI shortcut (currently F5)");
    EXPECT_EQ(menus.shown[0].labels, kFirstMenu);
    EXPECT_EQ(menus.shown[0].selected, 0U);
    EXPECT_EQ(menus.shown[0].escape, EscapeLabel::Cancel) << "Esc leaves without saving";
    EXPECT_EQ(read(path), "provider = \"local\"\nai-shortcut = \"Ctrl+]\"\n");
    EXPECT_EQ(
        output.str(),
        std::format("Saved ai-shortcut in {}. It applies to Ben sessions started from now on.\n", path.string()));
    EXPECT_EQ(errors.str(), "");
}

TEST(ChooseAiShortcut, AnotherShortcutIsChosenFromTheListWithTheCurrentOneHighlightedAndMarked)
{
    const TestDir dir("choose-another");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "# mine\nai-shortcut = \"Ctrl+Space\"\n");
    FakeMenus menus{
        .results = {MenuResult(menu_result::Chosen{.index = 1}), MenuResult(menu_result::Chosen{.index = 6})},
        .shown = {}};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), 0);
    ASSERT_EQ(menus.shown.size(), 2U);
    EXPECT_EQ(menus.shown[1].title, "AI shortcut (currently Ctrl+Space)");
    EXPECT_EQ(menus.shown[1].labels, shortcut_list("Ctrl+Space"));
    EXPECT_EQ(menus.shown[1].selected, 1U);
    EXPECT_EQ(menus.shown[1].escape, EscapeLabel::Back) << "Esc returns to the first menu";
    EXPECT_EQ(read(path), "# mine\nai-shortcut = \"F5\"\n");
    EXPECT_EQ(errors.str(), "");
}

TEST(ChooseAiShortcut, WithoutASavedShortcutTheTitleSaysSoAndANewFileHoldsTheChoice)
{
    const TestDir dir("choose-new");
    const fs::path path = dir.path() / kConfigFileName;
    FakeMenus menus{
        .results = {MenuResult(menu_result::Chosen{.index = 1}), MenuResult(menu_result::Chosen{.index = 3})},
        .shown = {}};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), 0);
    ASSERT_EQ(menus.shown.size(), 2U);
    EXPECT_EQ(menus.shown[0].title, "AI shortcut (currently <Not Set>)");
    EXPECT_EQ(menus.shown[1].labels, shortcut_list());
    EXPECT_EQ(menus.shown[1].selected, 0U);
    EXPECT_EQ(read(path), "ai-shortcut = \"F2\"\n");
}

TEST(ChooseAiShortcut, EscInTheListGoesBackAndEscThenSavesNothing)
{
    const TestDir dir("choose-escape");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string contents = "ai-shortcut = \"F9\"\n";
    write(path, contents);
    FakeMenus menus{
        .results =
            {MenuResult(menu_result::Chosen{.index = 1}), MenuResult(menu_result::Back{}),
             MenuResult(menu_result::Back{})},
        .shown = {}};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), kExitError);
    ASSERT_EQ(menus.shown.size(), 3U);
    EXPECT_EQ(menus.shown[2].labels, kFirstMenu);
    EXPECT_EQ(menus.shown[2].selected, 1U) << "back at the choice that led to the list";
    EXPECT_EQ(menus.shown[2].escape, EscapeLabel::Cancel);
    EXPECT_EQ(read(path), contents);
    EXPECT_EQ(output.str(), "");
    EXPECT_EQ(errors.str(), "ben: cancelled; nothing was saved.\n");
}

TEST(ChooseAiShortcut, CtrlCASignalOrAMenuErrorSavesNothing)
{
    const TestDir dir("choose-cancel");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string contents = "ai-shortcut = \"F9\"\n";
    const std::string cancelled = "ben: cancelled; nothing was saved.\n";
    const struct
    {
        std::vector<std::expected<MenuResult, std::string>> results;
        int status;
        std::string error;
    } cases[] = {
        {{MenuResult(menu_result::Cancelled{})}, kExitError, cancelled},
        {{MenuResult(menu_result::Chosen{.index = 1}), MenuResult(menu_result::Cancelled{})}, kExitError, cancelled},
        {{MenuResult(menu_result::Signalled{.signal = SIGTERM})}, 128 + SIGTERM, cancelled},
        {{std::unexpected(std::string("the terminal cannot be used"))},
         kExitError,
         "ben: the terminal cannot be used\n"},
    };
    for (const auto& test : cases)
    {
        write(path, contents);
        FakeMenus menus{.results = test.results, .shown = {}};
        std::ostringstream output;
        std::ostringstream errors;
        EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), test.status) << test.error;
        EXPECT_EQ(read(path), contents);
        EXPECT_EQ(output.str(), "");
        EXPECT_EQ(errors.str(), test.error);
    }
}

TEST(ChooseAiShortcut, AnObsoleteShortcutIsNamedAndTheDefaultIsOfferedFirst)
{
    const TestDir dir("choose-obsolete");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string before = "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n";
    write(path, before + "ai-shortcut = \"Alt+Enter\"\n");
    FakeMenus menus{
        .results =
            {MenuResult(menu_result::Chosen{.index = 1}), MenuResult(menu_result::Back{}),
             MenuResult(menu_result::Chosen{.index = 0})},
        .shown = {}};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), 0) << errors.str();
    ASSERT_EQ(menus.shown.size(), 3U);
    EXPECT_EQ(menus.shown[0].title, "AI shortcut (currently \"Alt+Enter\", not supported)");
    EXPECT_EQ(menus.shown[0].labels, kFirstMenu);
    EXPECT_EQ(menus.shown[0].selected, 0U) << "Use default (Ctrl+]) comes first";
    // The list marks nothing as current, and starts on the default.
    EXPECT_EQ(menus.shown[1].labels, shortcut_list());
    EXPECT_EQ(menus.shown[1].selected, 0U);
    EXPECT_EQ(read(path), before + "ai-shortcut = \"Ctrl+]\"\n");
    EXPECT_EQ(errors.str(), "");
}

TEST(ChooseAiShortcut, AnObsoleteValueIsShownSafelyAndCutShort)
{
    const TestDir dir("choose-shown");
    const fs::path path = dir.path() / kConfigFileName;
    // A multi-line string may hold line feeds and tabs, which must not reach the terminal.
    write(path, "ai-shortcut = '''\nAlt\t+Enter\n'''\n");
    FakeMenus menus{.results = {MenuResult(menu_result::Cancelled{})}, .shown = {}};
    std::ostringstream output;
    std::ostringstream errors;
    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), kExitError);
    ASSERT_EQ(menus.shown.size(), 1U);
    EXPECT_EQ(menus.shown[0].title, "AI shortcut (currently '''?Alt?+Enter?''', not supported)");

    write(path, std::format("ai-shortcut = \"{}\"\n", std::string(60, 'x')));
    menus = FakeMenus{.results = {MenuResult(menu_result::Cancelled{})}, .shown = {}};
    EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), kExitError);
    ASSERT_EQ(menus.shown.size(), 1U);
    EXPECT_EQ(
        menus.shown[0].title, std::format("AI shortcut (currently \"{}..., not supported)", std::string(39, 'x')));
}

TEST(ChooseAiShortcut, ABrokenFileIsReportedBeforeAnyMenu)
{
    const TestDir dir("choose-broken");
    const fs::path path = dir.path() / kConfigFileName;
    // Problems other than the shortcut itself.
    for (const std::string_view contents : {
             "provider = \"openai\"\nai-shortcut = \"Alt+Enter\"\n",
             "editor = \"vi\"\n",
             "ai-shortcut = \"Alt+Enter\n",
         })
    {
        write(path, contents);
        FakeMenus menus;
        std::ostringstream output;
        std::ostringstream errors;

        EXPECT_EQ(choose_ai_shortcut(path, menus.chooser(), output, errors), kExitError) << contents;
        EXPECT_TRUE(menus.shown.empty()) << contents;
        EXPECT_EQ(read(path), contents);
        EXPECT_TRUE(errors.str().starts_with("ben: " + path.string())) << errors.str();
    }
}

} // namespace

namespace
{

// The AI shelf's placeholder in a real terminal. tmux, on a socket of the test's own, is the
// terminal and runs `ben`; Ben itself never uses tmux. The tests are skipped without tmux.
std::optional<fs::path> find_tmux()
{
    const char* path = std::getenv("PATH");
    std::string_view rest = path != nullptr ? path : "";
    while (!rest.empty())
    {
        const std::size_t end = std::min(rest.find(':'), rest.size());
        const fs::path candidate = fs::path(rest.substr(0, end)) / "tmux";
        if (!rest.substr(0, end).empty() && ::access(candidate.c_str(), X_OK) == 0)
        {
            return candidate;
        }
        rest.remove_prefix(std::min(end + 1, rest.size()));
    }
    return std::nullopt;
}

constexpr std::string_view kShelfText = "Ben AI Shelf";

class TmuxBen
{
public:
    // Starts `ben` in a new 80-by-24 tmux window, its requests answered by the local stand-in.
    TmuxBen(const fs::path& tmux, const TestDir& dir) : tmux_(tmux), directory_(dir.path()), home_(dir.path() / "home")
    {
        fs::create_directory(home_);
        write(home_ / ".bashrc", "PS1='$ '\n");
        for (const auto& [name, value] :
             {std::pair{"provider", "local"}, {"default-model", "claude-haiku-5-5"}, {"ai-shortcut", "Ctrl+]"}})
        {
            EXPECT_EQ(run_ben({"set", name, value}, dir.path(), home_.string()).status, 0) << name;
        }
        // Ten rows, so Bash keeps 14 of the 24, whatever the default is.
        {
            std::ofstream settings(settings_in(home_), std::ios::app);
            settings << "shelf-height = 10\n";
        }
        if (std::optional<std::string> problem = isolation_problem({}, dir.path(), home_.string()))
        {
            ADD_FAILURE() << *problem;
            return;
        }
        for (char** variable = environ; *variable != nullptr; ++variable)
        {
            const std::string_view entry(*variable);
            if (!entry.starts_with("HOME=") && !entry.starts_with("XDG_CONFIG_HOME=") &&
                !entry.starts_with("DBUS_SESSION_BUS_ADDRESS=") &&
                !entry.starts_with("__BEN_SHELL_ACTIVE_SESSION__=") && !entry.starts_with("TMUX=") &&
                !entry.starts_with("TMUX_PANE="))
            {
                environment_.emplace_back(entry);
            }
        }
        environment_.push_back("HOME=" + home_.string());
        environment_.emplace_back("DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent/ben-test-bus");
        const std::string started = run({"new-session", "-d", "-x", "80", "-y", "24", "-s", "ben", BEN_EXECUTABLE});
        EXPECT_EQ(started, "") << "tmux could not start";
        started_ = true;
        run({"set-option", "-g", "window-size", "manual"});
    }

    TmuxBen(const TmuxBen&) = delete;
    TmuxBen& operator=(const TmuxBen&) = delete;

    ~TmuxBen()
    {
        if (started_)
        {
            run({"kill-server"});
        }
    }

    // The visible rows, as text.
    [[nodiscard]] std::vector<std::string> rows() const
    {
        return lines(run({"capture-pane", "-p", "-t", "ben"}));
    }

    // Every row, the scrollback's first.
    [[nodiscard]] std::vector<std::string> history() const
    {
        return lines(run({"capture-pane", "-p", "-S", "-", "-t", "ben"}));
    }

    // The cursor's row and column, counted from 0.
    [[nodiscard]] std::pair<int, int> cursor() const
    {
        const std::string place = run({"display-message", "-p", "-t", "ben", "#{cursor_y} #{cursor_x}"});
        std::istringstream in(place);
        std::pair<int, int> result{-1, -1};
        in >> result.first >> result.second;
        return result;
    }

    // Types `text` as it is.
    void type(std::string_view text) const
    {
        std::ignore = run({"send-keys", "-l", "-t", "ben", std::string(text)});
    }

    // Presses a key tmux names, such as `Enter` or `F7`.
    void press(std::string_view key) const
    {
        std::ignore = run({"send-keys", "-t", "ben", std::string(key)});
    }

    // Resizes the terminal, then gives Ben time to see the signal.
    void resize(int columns, int rows) const
    {
        std::ignore = run({"resize-window", "-t", "ben", "-x", std::to_string(columns), "-y", std::to_string(rows)});
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }

    // Waits until `ready` holds for the visible rows, for up to ten seconds.
    bool wait_until(const std::function<bool(const std::vector<std::string>&)>& ready) const
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (ready(rows()))
            {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        return ready(rows());
    }

    // Waits until a visible row contains `text`.
    bool wait_for(std::string_view text) const
    {
        return wait_until(
            [text](const std::vector<std::string>& rows)
            {
                return std::ranges::any_of(
                    rows,
                    [text](const std::string& row)
                    {
                        return row.contains(text);
                    });
            });
    }

    // Waits for bash's prompt, `$ ` with nothing after it; tmux leaves out the space.
    bool wait_for_prompt() const
    {
        return wait_until(
            [](const std::vector<std::string>& rows)
            {
                return std::ranges::any_of(
                    rows,
                    [](const std::string& row)
                    {
                        return row.ends_with(" $");
                    });
            });
    }

    // Runs `command` at the prompt and waits for `marker` in what it shows, then, unless the
    // command keeps running, for the next prompt: the last row in use above the shelf.
    bool run_line(std::string_view command, std::string_view marker, bool then_prompt = true) const
    {
        type(command);
        press("Enter");
        if (!wait_for(marker))
        {
            return false;
        }
        return !then_prompt || wait_until(
                                   [](const std::vector<std::string>& rows)
                                   {
                                       // Bash's rows are those above the separator.
                                       auto above = std::ranges::find_if(
                                           rows,
                                           [](const std::string& row)
                                           {
                                               return row.starts_with("─") || row.contains(kShelfText);
                                           });
                                       const auto in_use = std::find_if(
                                           std::make_reverse_iterator(above), rows.rend(),
                                           [](const std::string& row)
                                           {
                                               return !row.empty();
                                           });
                                       return in_use != rows.rend() && in_use->ends_with(" $");
                                   });
    }

private:
    static std::vector<std::string> lines(const std::string& text)
    {
        std::vector<std::string> result;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);)
        {
            result.push_back(line);
        }
        return result;
    }

    // Runs tmux with `arguments` on the test's socket and returns what it printed.
    std::string run(std::vector<std::string> arguments) const
    {
        // The socket is named from the test's directory, where tmux runs: its full path could be
        // longer than a socket's name may be.
        std::vector<std::string> argument_text = {tmux_.string(), "-S", "tmux.sock", "-f", "/dev/null"};
        argument_text.insert(argument_text.end(), arguments.begin(), arguments.end());
        std::vector<std::string> environment = environment_;
        auto pointers = [](std::vector<std::string>& texts)
        {
            std::vector<char*> result;
            for (std::string& text : texts)
            {
                result.push_back(text.data());
            }
            result.push_back(nullptr);
            return result;
        };
        std::vector<char*> argv = pointers(argument_text);
        std::vector<char*> envp = pointers(environment);
        int ends[2];
        if (::pipe2(ends, O_CLOEXEC) != 0)
        {
            ADD_FAILURE() << "no pipe for tmux";
            return {};
        }
        const pid_t child = ::fork();
        if (child == 0)
        {
            ::dup2(ends[1], STDOUT_FILENO);
            ::dup2(ends[1], STDERR_FILENO);
            if (::chdir(directory_.c_str()) != 0)
            {
                ::_exit(127);
            }
            ::execve(argv[0], argv.data(), envp.data());
            ::_exit(127);
        }
        ::close(ends[1]);
        std::string output;
        char buffer[4096];
        for (ssize_t count = 0; (count = ::read(ends[0], buffer, sizeof buffer)) > 0;)
        {
            output.append(buffer, static_cast<std::size_t>(count));
        }
        ::close(ends[0]);
        int status = 0;
        ::waitpid(child, &status, 0);
        return output;
    }

    fs::path tmux_;
    fs::path directory_;
    fs::path home_;
    std::vector<std::string> environment_;
    bool started_ = false;
};

// Whether the shelf is drawn below `bash_rows` rows, its rule first and its header next, and
// nothing of it above.
bool shelf_below(const std::vector<std::string>& rows, std::size_t bash_rows)
{
    if (rows.size() < bash_rows + 3 || !rows[bash_rows].starts_with("─") || rows[bash_rows].contains(' ') ||
        !rows[bash_rows + 1].contains(kShelfText))
    {
        return false;
    }
    return std::ranges::none_of(
        rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(bash_rows),
        [](const std::string& row)
        {
            return row.contains("─") || row.contains(kShelfText);
        });
}

// Whether no row shows the shelf.
bool no_shelf(const std::vector<std::string>& rows)
{
    return std::ranges::none_of(
        rows,
        [](const std::string& row)
        {
            return row.contains("─") || row.contains(kShelfText);
        });
}

// Whether the separator below `bash_rows` rows names `focus`.
bool focus_is(const std::vector<std::string>& rows, std::string_view focus, std::size_t bash_rows = 14)
{
    return shelf_below(rows, bash_rows) && rows[bash_rows + 1].contains(focus);
}

// Presses F7 on an 80-by-24 terminal and waits until the shelf is drawn with the focus.
bool focus_shelf(const TmuxBen& ben, std::size_t bash_rows = 14)
{
    ben.press("F7");
    return ben.wait_until(
        [bash_rows](const std::vector<std::string>& rows)
        {
            return focus_is(rows, "Viewer active", bash_rows);
        });
}

// Opens the shelf, which takes the focus, and gives the focus back to bash.
bool open_shelf(const TmuxBen& ben)
{
    if (!focus_shelf(ben))
    {
        return false;
    }
    // A terminal too small for the shelf hides it and gives Bash the keys; grown again, the shelf
    // returns with the keys still Bash's.
    ben.resize(80, 9);
    if (!ben.wait_until(no_shelf))
    {
        return false;
    }
    ben.resize(80, 24);
    return ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return focus_is(rows, "Bash active");
        });
}

// Closes the shelf from bash's prompt: the focus key, then `key` in the shelf, which is the
// dismiss key or the focus key again.
bool close_shelf(const TmuxBen& ben, std::size_t bash_rows = 14, const std::string& key = "q")
{
    if (!focus_shelf(ben, bash_rows))
    {
        return false;
    }
    ben.press(key);
    return ben.wait_until(no_shelf);
}

TEST(ShelfInTmux, APartlyTypedLineAndTheCursorSurviveOpeningAndClosing)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-line");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ben.type("clear");
    ben.press("Enter");
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return !rows.empty() && rows.front().ends_with(" $");
        }));
    ben.type("echo par");
    ASSERT_TRUE(ben.wait_for("echo par"));
    const std::pair<int, int> before = ben.cursor();
    ASSERT_TRUE(focus_shelf(ben)) << ::testing::PrintToString(ben.rows());
    EXPECT_EQ(ben.cursor(), before);
    // Closed from inside, by the focus key: the line is bash's to go on with.
    ben.press("F7");
    ASSERT_TRUE(ben.wait_until(
        [before, &ben](const std::vector<std::string>& rows)
        {
            return no_shelf(rows) && ben.cursor() == before;
        }))
        << ::testing::PrintToString(ben.rows());
    ben.type("tial");
    ASSERT_TRUE(ben.wait_for("echo partial"));
    ben.press("Enter");
    EXPECT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return std::ranges::count(rows, std::string("partial")) == 1;
        }))
        << ::testing::PrintToString(ben.rows());
}

TEST(ShelfInTmux, BelowTheMinimumHeightTheFocusKeySaysWhyAndTheLineIsUntouched)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-too-small");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ben.type("echo par");
    ASSERT_TRUE(ben.wait_for("echo par"));
    for (const int rows : {9, 10})
    {
        SCOPED_TRACE(rows);
        // A fresh session: no model dialog has been opened.
        ben.resize(80, rows);
        const std::pair<int, int> before = ben.cursor();
        ben.press("F7");
        ASSERT_TRUE(ben.wait_for("AI shelf unavailable: the terminal is too small."))
            << ::testing::PrintToString(ben.rows());
        EXPECT_TRUE(no_shelf(ben.rows())) << ::testing::PrintToString(ben.rows());
        // The line and the cursor are as they were: F7 was not sent to Bash.
        EXPECT_EQ(ben.cursor(), before);
        EXPECT_TRUE(ben.wait_for("echo par"));
        // The message fades away.
        EXPECT_TRUE(ben.wait_until(
            [](const std::vector<std::string>& rows)
            {
                return std::ranges::none_of(
                    rows,
                    [](const std::string& row)
                    {
                        return row.contains("AI shelf unavailable");
                    });
            }));
    }
    // Enlarged to the minimum, the shelf opens.
    ben.resize(80, 11);
    ben.press("F7");
    EXPECT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return std::ranges::any_of(
                rows,
                [](const std::string& row)
                {
                    return row.contains(kShelfText);
                });
        }))
        << ::testing::PrintToString(ben.rows());
}

TEST(ShelfInTmux, BashGetsTheRowsAboveTheShelfAndKeepsItsScrollback)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-scrollback");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(open_shelf(ben));
    ASSERT_TRUE(ben.run_line("stty size", "14 80"));
    ASSERT_TRUE(ben.run_line(
        "seq 1 60; echo seq-"
        "done",
        "seq-done"));
    EXPECT_TRUE(shelf_below(ben.rows(), 14)) << ::testing::PrintToString(ben.rows());
    // Each number once, in order, in the scrollback and the rows below it, and the shelf once.
    const std::vector<std::string> history = ben.history();
    std::vector<std::string> numbers;
    std::ranges::copy_if(
        history, std::back_inserter(numbers),
        [](const std::string& row)
        {
            return !row.empty() && std::ranges::all_of(row, ::isdigit);
        });
    std::vector<std::string> expected;
    for (int number = 1; number <= 60; ++number)
    {
        expected.push_back(std::to_string(number));
    }
    EXPECT_EQ(numbers, expected);
    EXPECT_EQ(
        std::ranges::count_if(
            history,
            [](const std::string& row)
            {
                return row.contains(kShelfText);
            }),
        1);
}

TEST(ShelfInTmux, ClearResetAndEscapesThatReachBelowStayAboveTheShelf)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-clear");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(open_shelf(ben));
    const std::vector<std::pair<std::string, std::string>> commands = {
        {"clear; echo cleared", "cleared"},
        {"reset; echo was-"
         "reset",
         "was-reset"},
        {"printf '\\e[r'; seq 1 30; echo region-"
         "reset",
         "region-reset"},
        {"printf '\\e[99;1Hlow\\n'; echo moved-"
         "down",
         "moved-down"},
        {"printf '\\e[2J\\e[30;1Hbottom\\n'", "bottom"},
        {"printf '\\ec'; echo full-"
         "reset",
         "full-reset"},
        // Sequences that reach Ben in two reads, split after the Escape and inside the numbers.
        {"printf '\\e'; sleep 0.3; printf '[r'; seq 1 25; printf '\\e[9'; sleep 0.3; printf '9;1Hsplit\\n'", "split"},
    };
    for (const auto& [command, marker] : commands)
    {
        ASSERT_TRUE(ben.run_line(command, marker)) << command << ::testing::PrintToString(ben.rows());
        EXPECT_TRUE(ben.wait_until(
            [](const std::vector<std::string>& rows)
            {
                return shelf_below(rows, 14);
            }))
            << command << ::testing::PrintToString(ben.rows());
    }
    ASSERT_TRUE(ben.run_line("stty size", "14 80"));
}

TEST(ShelfInTmux, FullScreenProgramsUseTheRowsAboveAndTheShelfComesBack)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-programs");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(open_shelf(ben));
    // Each program, a row it shows once started, and the keys that end it.
    struct Program
    {
        std::string command;
        std::string started;
        std::string quit;
        // A program on the alternate screen has every row; the others keep to bash's.
        bool alternate_screen = false;
    };
    const std::vector<Program> programs = {
        {.command = "vim -u NONE -N -i NONE", .started = "0,0-1", .quit = ":q\r", .alternate_screen = true},
        {.command = "seq 1 100 | less", .started = "17", .quit = "q", .alternate_screen = true},
        {.command = "top -d 0.5", .started = "PID", .quit = "q"},
    };
    for (const Program& program : programs)
    {
        if (program.command.starts_with("vim") && ::access("/usr/bin/vim", X_OK) != 0)
        {
            continue;
        }
        ASSERT_TRUE(ben.run_line(program.command, program.started, false)) << ::testing::PrintToString(ben.rows());
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        const std::vector<std::string> running = ben.rows();
        if (program.alternate_screen)
        {
            EXPECT_TRUE(no_shelf(running)) << program.command << ::testing::PrintToString(running);
        }
        else
        {
            EXPECT_TRUE(shelf_below(running, 14)) << program.command << ::testing::PrintToString(running);
        }
        ben.type(program.quit);
        EXPECT_TRUE(ben.wait_until(
            [](const std::vector<std::string>& rows)
            {
                return shelf_below(rows, 14);
            }))
            << program.command << ::testing::PrintToString(ben.rows());
        ASSERT_TRUE(ben.run_line(
            "echo after-"
            "program",
            "after-program"));
    }
}

TEST(ShelfInTmux, AProgramsSavedCursorIsNeverUsedByBen)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-cursor");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    // Saved and restored with the shelf open. Bash's next prompt is then written over the
    // command's line, so only the restored row is awaited.
    ben.type("clear");
    ben.press("Enter");
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return !rows.empty() && rows.front().ends_with(" $");
        }));
    ASSERT_TRUE(open_shelf(ben));
    ASSERT_TRUE(ben.run_line("printf 'ma''rk\\e7\\n'", "mark"));
    ASSERT_TRUE(ben.run_line("printf '\\e8Y\\n'", "markY", false)) << ::testing::PrintToString(ben.rows());
    // Saved with the shelf open, then a redraw at a new size and a close, then restored.
    ben.type("clear");
    ben.press("Enter");
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return !rows.empty() && rows.front().ends_with(" $");
        }));
    ASSERT_TRUE(ben.run_line("printf 'MA''RK\\e7\\n'", "MARK"));
    ben.resize(80, 30);
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return shelf_below(rows, 20);
        }))
        << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(close_shelf(ben, 20)) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(ben.run_line("printf '\\e8Z\\n'", "MARKZ", false)) << ::testing::PrintToString(ben.rows());
}

TEST(ShelfInTmux, ResizingRedrawsTheShelfAndTooFewRowsGiveThemAllToBash)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-resize");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(open_shelf(ben));
    ben.type("echo " + std::string(100, 'w'));
    ASSERT_TRUE(ben.wait_for("wwwwwwwwww"));
    // Narrower: the terminal reflows the old shelf; nothing of it is left above the new one.
    ben.resize(50, 24);
    EXPECT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return shelf_below(rows, 14) && rows[14].size() <= 3 * 50;
        }))
        << ::testing::PrintToString(ben.rows());
    ben.press("C-u");
    ASSERT_TRUE(ben.run_line("stty size", "14 50"));
    ben.resize(50, 10);
    ASSERT_TRUE(ben.wait_until(no_shelf)) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(ben.run_line("stty size", "10 50"));
    // Hidden, not closed: it comes back with the rows.
    ben.resize(80, 24);
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return shelf_below(rows, 14);
        }))
        << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(ben.run_line("stty size", "14 80"));
    ASSERT_TRUE(close_shelf(ben)) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(ben.run_line("stty size", "24 80"));
}

// Types `request` at the prompt and submits it with the AI shortcut.
void ask_for(const TmuxBen& ben, std::string_view request)
{
    ben.type(request);
    ASSERT_TRUE(ben.wait_for(request)) << ::testing::PrintToString(ben.rows());
    ben.press("C-]");
}

TEST(ShelfInTmux, ACommandIsPlacedOnTheLineWithoutOpeningTheShelfOrRunningIt)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("inline-command");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ben.type("clear");
    ben.press("Enter");
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return !rows.empty() && rows.front().ends_with(" $");
        }));
    ASSERT_NO_FATAL_FAILURE(ask_for(ben, "list files"));
    // One command on the line, what to do next beneath it, and no shelf.
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return no_shelf(rows) && rows.size() > 1 && rows.front().ends_with("$ ls -la") &&
                   rows[1].find("Ctrl+] shows your request") != std::string::npos;
        }))
        << ::testing::PrintToString(ben.rows());
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    EXPECT_FALSE(ben.rows()[1].starts_with("total")) << "placed, not run";
    ben.press("Enter");
    EXPECT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return rows.size() > 1 && rows[1].starts_with("total");
        }))
        << ::testing::PrintToString(ben.rows());
}

// The rows, and the scrollback above them, that are not blank.
std::vector<std::string> written(const std::vector<std::string>& rows)
{
    std::vector<std::string> result;
    std::ranges::copy_if(
        rows, std::back_inserter(result),
        [](const std::string& row)
        {
            return !row.empty();
        });
    return result;
}

TEST(ShelfInTmux, RepeatedCyclesPutThePromptBackAndAddNothingToTheScrollback)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-cycles");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(ben.run_line("seq 1 60; echo fil''led", "filled"));
    ben.type("echo par");
    ASSERT_TRUE(ben.wait_for("echo par"));
    const std::vector<std::string> before = ben.rows();
    const std::vector<std::string> history_before = written(ben.history());
    const std::pair<int, int> cursor = ben.cursor();
    ASSERT_EQ(cursor.first, 23) << "the prompt is on the last row";

    // The rows above the ten the shelf took stay blank; every other row is where it was.
    std::vector<std::string> expected(10);
    expected.insert(expected.end(), before.begin() + 10, before.end());
    std::size_t history_rows = 0;
    for (int cycle = 0; cycle < 5; ++cycle)
    {
        ASSERT_TRUE(focus_shelf(ben)) << cycle << ::testing::PrintToString(ben.rows());
        ben.press("q");
        EXPECT_TRUE(ben.wait_until(
            [&expected](const std::vector<std::string>& rows)
            {
                return rows == expected;
            }))
            << cycle << ::testing::PrintToString(ben.rows());
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        EXPECT_EQ(ben.cursor(), cursor) << cycle;
        EXPECT_EQ(written(ben.history()), history_before) << cycle;
        if (cycle == 0)
        {
            history_rows = ben.history().size();
        }
        EXPECT_EQ(ben.history().size(), history_rows) << "blank rows must not pile up, cycle " << cycle;
    }
    ben.type("tial");
    ben.press("Enter");
    EXPECT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return std::ranges::count(rows, std::string("partial")) == 1 && rows.back().ends_with(" $");
        }))
        << ::testing::PrintToString(ben.rows());
}

TEST(ShelfInTmux, ClosingAfterCommandsRanWithTheShelfOpenPutsThePromptAtTheBottom)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-after");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    // A screen that is not yet full: the commands fill it while the shelf is open.
    ASSERT_TRUE(open_shelf(ben));
    ASSERT_TRUE(ben.run_line("seq 1 40; echo fil''led", "filled"));
    ASSERT_TRUE(focus_shelf(ben));
    ben.press("q");
    EXPECT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return no_shelf(rows) && rows.size() == 24 && rows.back().ends_with(" $") && rows[22] == "filled";
        }))
        << ::testing::PrintToString(ben.rows());

    // On a cleared screen nothing was pushed up, so nothing moves.
    ben.type("clear");
    ben.press("Enter");
    ASSERT_TRUE(ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return !rows.empty() && rows.front().ends_with(" $");
        }));
    ASSERT_TRUE(open_shelf(ben));
    ASSERT_TRUE(close_shelf(ben));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(ben.cursor().first, 0) << ::testing::PrintToString(ben.rows());
}

// The numbers printed, in the order they appear in the scrollback and on the screen.
std::vector<int> printed_numbers(const TmuxBen& ben)
{
    std::vector<int> numbers;
    for (const std::string& row : ben.history())
    {
        if (!row.empty() && std::ranges::all_of(row, ::isdigit))
        {
            numbers.push_back(std::stoi(row));
        }
    }
    return numbers;
}

std::vector<int> numbers_up_to(int last)
{
    std::vector<int> numbers(static_cast<std::size_t>(last));
    std::iota(numbers.begin(), numbers.end(), 1);
    return numbers;
}

// Prints the next twenty numbers and waits for the prompt. The marker is quoted, so only the
// output shows it.
bool print_more(const TmuxBen& ben, int& last)
{
    const std::string command = std::format("seq {} {}; echo ma''rk{}", last + 1, last + 20, last);
    const std::string marker = std::format("mark{}", last);
    last += 20;
    return ben.run_line(command, marker);
}

// Closes the shelf and waits until the prompt is back on the last row.
bool close_to_the_bottom(const TmuxBen& ben, const std::string& key = "q")
{
    if (!focus_shelf(ben))
    {
        return false;
    }
    ben.press(key);
    return ben.wait_until(
        [](const std::vector<std::string>& rows)
        {
            return no_shelf(rows) && rows.size() == 24 && rows.back().ends_with(" $");
        });
}

TEST(ShelfInTmux, CyclesWithCommandsBetweenThemLoseRepeatAndReorderNothing)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-history");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    int last = 0;
    ASSERT_TRUE(print_more(ben, last));
    ASSERT_TRUE(print_more(ben, last));
    for (int cycle = 0; cycle < 4; ++cycle)
    {
        const std::string close = cycle % 2 == 0 ? "F7" : "q";
        ASSERT_TRUE(close_to_the_bottom(ben, close)) << cycle << ::testing::PrintToString(ben.rows());
        EXPECT_EQ(printed_numbers(ben), numbers_up_to(last)) << cycle;
        ASSERT_TRUE(open_shelf(ben)) << cycle << ::testing::PrintToString(ben.rows());
        ASSERT_TRUE(print_more(ben, last)) << cycle;
        ASSERT_TRUE(close_to_the_bottom(ben, close)) << cycle << ::testing::PrintToString(ben.rows());
        EXPECT_EQ(printed_numbers(ben), numbers_up_to(last)) << cycle;
        ASSERT_TRUE(print_more(ben, last)) << cycle;
        EXPECT_EQ(printed_numbers(ben), numbers_up_to(last)) << cycle << ::testing::PrintToString(ben.history());
    }
}

// Ben's own thinking line, toast and indicator scroll the screen when the prompt is on its
// last row. The blank rows left by closing have then moved, and must not be counted on.
TEST(ShelfInTmux, BensOwnLinesBelowThePromptNeverCostALineOfOutput)
{
    const std::optional<fs::path> tmux = find_tmux();
    if (!tmux)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    TestDir dir("shelf-overlay");
    TmuxBen ben(*tmux, dir);
    ASSERT_TRUE(ben.wait_for_prompt()) << ::testing::PrintToString(ben.rows());
    int last = 0;
    ASSERT_TRUE(print_more(ben, last));
    ASSERT_TRUE(print_more(ben, last));
    ASSERT_TRUE(close_to_the_bottom(ben)) << ::testing::PrintToString(ben.rows());
    // The AI shortcut on an empty line, with nothing to recall: a message below the last row,
    // which scrolls the screen one row, and nothing from bash that would show it.
    ben.press("C-]");
    ASSERT_TRUE(ben.wait_for("No requests to recall")) << ::testing::PrintToString(ben.rows());
    ASSERT_TRUE(close_shelf(ben)) << ::testing::PrintToString(ben.rows());
    EXPECT_EQ(printed_numbers(ben), numbers_up_to(last)) << ::testing::PrintToString(ben.history());
}

} // namespace
