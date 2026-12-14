#include "cli.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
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
        {{"get", "colour"}, "unknown property `colour`. Properties: provider, default-model, ai-shortcut, api-key"},
        {{"get"}, "a property is needed. Properties: provider, default-model, ai-shortcut, api-key"},
        {{"set", "provider", "local", "extra"}, "unexpected arguments"},
        {{"--version"}, "unexpected arguments"},
        {{"fingerprint", "extra"}, "unexpected arguments"},
        {{"get", "fingerprint"},
         "unknown property `fingerprint`. Properties: provider, default-model, ai-shortcut, api-key"},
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
        std::unexpected("a property is needed. Properties: provider, default-model, ai-shortcut, api-key"));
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
        std::unexpected("unknown property `Provider`. Properties: provider, default-model, ai-shortcut, api-key"));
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
    for (char** variable = environ; *variable != nullptr; ++variable)
    {
        std::string_view entry(*variable);
        // The nested-session marker too, so the tests behave the same when run inside Ben.
        if (!entry.starts_with("HOME=") && !entry.starts_with("XDG_CONFIG_HOME=") &&
            !entry.starts_with("DBUS_SESSION_BUS_ADDRESS=") && !entry.starts_with("__BEN_SHELL_ACTIVE_SESSION__="))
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
        run.errors,
        "ben: unknown property `colour`. Properties: provider, default-model, ai-shortcut, api-key. Run `ben "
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
