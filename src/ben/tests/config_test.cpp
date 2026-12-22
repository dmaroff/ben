#include "config.hpp"

#include <chrono>
#include <gtest/gtest.h>

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{

using namespace ben::app;
namespace fs = std::filesystem;

// A new, empty directory, removed when destroyed.
class TestDir
{
public:
    explicit TestDir(std::string_view name)
        : path_(fs::temp_directory_path() / std::format("ben-config-{}-{}", ::getpid(), name))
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
    std::ofstream(path, std::ios::binary) << text;
}

mode_t mode_of(const fs::path& path)
{
    struct stat status{};
    EXPECT_EQ(::lstat(path.c_str(), &status), 0);
    return status.st_mode & 07777;
}

std::vector<std::string> names_in(const fs::path& directory)
{
    std::vector<std::string> names;
    for (const fs::directory_entry& entry : fs::directory_iterator(directory))
    {
        names.push_back(entry.path().filename().string());
    }
    std::ranges::sort(names);
    return names;
}

std::string load_error(const fs::path& path)
{
    const auto file = ConfigFile::load(path);
    if (file)
    {
        ADD_FAILURE() << path << " loaded";
        return {};
    }
    return to_string(file.error());
}

// Writes `before`, sets each property in turn, and returns the file's text after.
std::string after_setting(
    const fs::path& path,
    std::string_view before,
    const std::vector<std::pair<Property, std::string_view>>& changes)
{
    write(path, before);
    for (const auto& [property, value] : changes)
    {
        auto file = ConfigFile::load(path);
        if (!file)
        {
            ADD_FAILURE() << to_string(file.error());
            return {};
        }
        if (auto saved = file->set(property, value); !saved)
        {
            ADD_FAILURE() << to_string(saved.error());
            return {};
        }
        EXPECT_EQ(file->get(property), value);
    }
    const auto reloaded = ConfigFile::load(path);
    EXPECT_TRUE(reloaded.has_value()) << "the saved file must load";
    if (reloaded)
    {
        for (const auto& [property, value] : changes)
        {
            EXPECT_EQ(reloaded->get(property), value);
        }
    }
    return read(path);
}

// Saving through a symbolic link is covered by `RefusesToSaveThroughALink`.
TEST(ConfigFile, SetChangesOneKeyAndKeepsTheRestOfTheFile)
{
    const TestDir dir("set");
    const fs::path path = dir.path() / kConfigFileName;

    // No file: nothing is set. The new file also names the AI shortcut (D-39).
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    EXPECT_FALSE(file->exists());
    EXPECT_EQ(file->get(Property::Provider), std::nullopt);
    ASSERT_TRUE(file->set(Property::Provider, "local").has_value());
    EXPECT_EQ(read(path), "provider = \"local\"\nai-shortcut = \"Ctrl+]\"\n");
    EXPECT_TRUE(file->exists());
    EXPECT_EQ(file->get(Property::AiShortcut), "Ctrl+]");

    // The user's own comment and layout survive a later change.
    write(path, "# Chosen for testing.\nprovider = \"local\"\n");
    file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::DefaultModel, "claude-haiku-5-5").has_value());
    ASSERT_TRUE(file->set(Property::Provider, "anthropic").has_value());
    EXPECT_EQ(read(path), "# Chosen for testing.\nprovider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n");
    EXPECT_EQ(ConfigFile::load(path)->get(Property::DefaultModel), "claude-haiku-5-5");
}

TEST(ConfigFile, ABadFileOrValueIsReportedAndTheFileIsLeftAsItWas)
{
    const TestDir dir("bad");
    const fs::path path = dir.path() / kConfigFileName;
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"provider = \"anthropic", "is not valid TOML: TOML parse error at line 1"},
        {"default-model = 5", "`default-model` must be a quoted string"},
        {"provider = \"openai\"", "`provider` must be `anthropic` or `local`"},
        {"editor = \"vi\"", "unknown setting `editor`. Settings: provider, default-model"},
        {"api-key = \"sk-ant-x\"", "API keys are never stored in this file"},
        {"[provider]\nname = \"x\"", "`provider` must be a quoted string"},
    };
    for (const auto& [contents, expected] : cases)
    {
        write(path, contents);
        const std::string message = load_error(path);
        EXPECT_NE(message.find(expected), std::string::npos) << contents << ": " << message;
        EXPECT_TRUE(message.starts_with(path.string())) << message;
        EXPECT_EQ(read(path), contents);
    }

    // A value that cannot be saved is refused before anything is written: an escape
    // sequence would be shown in Chat's title.
    fs::remove(path);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    for (const auto& [property, value] : std::vector<std::pair<Property, std::string_view>>{
             {Property::Provider, "openai"},
             {Property::DefaultModel, "x\x1b[2J"},
             {Property::DefaultModel, ""},
         })
    {
        const auto saved = file->set(property, value);
        ASSERT_FALSE(saved.has_value()) << value;
        EXPECT_TRUE(std::holds_alternative<config_error::Value>(saved.error()));
    }
    EXPECT_FALSE(fs::exists(path));
}

TEST(ConfigFile, ReplacingAValueKeepsEverythingAroundIt)
{
    const TestDir dir("replace");
    const fs::path path = dir.path() / kConfigFileName;
    const std::pair<std::string_view, std::string_view> cases[] = {
        // Comments and spacing are kept.
        {"provider = \"local\"   # chosen\n", "provider = \"anthropic\"   # chosen\n"},
        {"  provider   =   \"local\"\t\n", "  provider   =   \"anthropic\"\t\n"},
        // The last setting's line gets a newline if it had none.
        {"provider=\"local\"", "provider=\"anthropic\"\n"},
        {"provider = \"local\"  # c", "provider = \"anthropic\"  # c\n"},
        // Quoted keys, literal strings, escapes and multiline strings: only the value's
        // text changes, and becomes a basic string.
        {"\"provider\" = 'local'\n", "\"provider\" = \"anthropic\"\n"},
        {"'provider' = \"l\\u006fcal\"\n", "'provider' = \"anthropic\"\n"},
        {"provider = '''local'''\n", "provider = \"anthropic\"\n"},
        {"provider = \"\"\"\nloc\\\n   al\"\"\"  # c\n# after\n", "provider = \"anthropic\"  # c\n# after\n"},
        // Characters of more than one byte before the value, and in comments.
        {"# h\xC3\xA9llo w\xC3\xB6rld \xE4\xB8\x96\nprovider = \"local\" # \xC3\xBC\xF0\x9F\x98\x80\n",
         "# h\xC3\xA9llo w\xC3\xB6rld \xE4\xB8\x96\nprovider = \"anthropic\" # \xC3\xBC\xF0\x9F\x98\x80\n"},
        // CRLF line endings and a byte order mark are kept.
        {"provider = \"local\"\r\n# c\r\n", "provider = \"anthropic\"\r\n# c\r\n"},
        {"\xEF\xBB\xBFprovider = \"local\"\n", "\xEF\xBB\xBFprovider = \"anthropic\"\n"},
    };
    for (const auto& [before, expected] : cases)
    {
        EXPECT_EQ(after_setting(path, before, {{Property::Provider, "anthropic"}}), expected) << before;
    }
}

TEST(ConfigFile, ANewSettingGoesOnTheLineAfterTheLastOne)
{
    const TestDir dir("append");
    const fs::path path = dir.path() / kConfigFileName;
    // Line endings and a byte order mark are kept.
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"", "default-model = \"m1\"\n"},
        {"provider = \"local\"", "provider = \"local\"\ndefault-model = \"m1\"\n"},
        {"provider = \"local\"\n# end\n", "provider = \"local\"\ndefault-model = \"m1\"\n# end\n"},
        {"provider = \"local\"\n\n\n", "provider = \"local\"\ndefault-model = \"m1\"\n\n\n"},
        {"provider = \"local\" # p\n", "provider = \"local\" # p\ndefault-model = \"m1\"\n"},
        // No settings yet: first, before any comment.
        {"# just a comment", "default-model = \"m1\"\n# just a comment"},
        {"provider = \"\"\"\nlocal\"\"\" # c\n# end\n",
         "provider = \"\"\"\nlocal\"\"\" # c\ndefault-model = \"m1\"\n# end\n"},
        {"provider = \"local\"\r\n# c\r\n", "provider = \"local\"\r\ndefault-model = \"m1\"\r\n# c\r\n"},
        {"\xEF\xBB\xBF# c\n", "\xEF\xBB\xBF"
                              "default-model = \"m1\"\n# c\n"},
    };
    for (const auto& [before, expected] : cases)
    {
        EXPECT_EQ(after_setting(path, before, {{Property::DefaultModel, "m1"}}), expected) << before;
    }

    // After the setting that comes last in the file, whichever property it is.
    EXPECT_EQ(
        after_setting(path, "default-model = \"a\"\n# x\n", {{Property::Provider, "local"}}),
        "default-model = \"a\"\nprovider = \"local\"\n# x\n");
    EXPECT_EQ(
        after_setting(
            path, "# top\nprovider = \"local\" # p\n\n# mid\ndefault-model = \"a\"  # m\n# bottom\n",
            {{Property::DefaultModel, "b"}, {Property::Provider, "anthropic"}}),
        "# top\nprovider = \"anthropic\" # p\n\n# mid\ndefault-model = \"b\"  # m\n# bottom\n");
}

TEST(ConfigFile, TheAppearanceTableSetsTheHintColour)
{
    const TestDir dir("appearance");
    const fs::path path = dir.path() / kConfigFileName;

    // Not set: no colour, so Ben uses its default.
    write(path, "provider = \"local\"\n");
    EXPECT_EQ(ConfigFile::load(path)->hint_color(), std::nullopt);

    const std::pair<std::string_view, ben::shell::Rgb> cases[] = {
        {"[appearance]\nhint_color = \"#788A9B\"\n", {.red = 0x78, .green = 0x8A, .blue = 0x9B}},
        {"[appearance]\nhint_color = \"#00ff7f\"\n", {.red = 0x00, .green = 0xFF, .blue = 0x7F}},
        {"provider = \"local\"\n\n[appearance]\nhint_color = \"#FFFFFF\"\n", {.red = 255, .green = 255, .blue = 255}},
        {"appearance = { hint_color = \"#010203\" }\n", {.red = 1, .green = 2, .blue = 3}},
        {"appearance.hint_color = \"#0A0B0C\"\n", {.red = 10, .green = 11, .blue = 12}},
    };
    for (const auto& [contents, expected] : cases)
    {
        write(path, contents);
        const auto file = ConfigFile::load(path);
        ASSERT_TRUE(file.has_value()) << contents << ": " << load_error(path);
        EXPECT_EQ(file->hint_color(), expected) << contents;
    }

    // An empty table sets nothing.
    write(path, "[appearance]\n");
    EXPECT_EQ(ConfigFile::load(path)->hint_color(), std::nullopt);
}

TEST(ConfigFile, ABadAppearanceTableIsReported)
{
    const TestDir dir("bad-appearance");
    const fs::path path = dir.path() / kConfigFileName;
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"appearance = \"dark\"", "`appearance` must be a table"},
        {"[appearance]\ntheme = \"dark\"",
         "unknown setting `appearance.theme`. Settings in [appearance]: hint_color, shelf_focus_color"},
        {"[appearance]\nhint_color = 0x788A9B", "`appearance.hint_color` must be a quoted colour such as \"#788A9B\""},
        {"[appearance]\nhint_color = \"788A9B\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nhint_color = \"#788A9\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nhint_color = \"#788A9BF\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nhint_color = \"#78 A9B\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nhint_color = \"#GG8A9B\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nhint_color = \"blue\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nhint_color = \"\"", "`appearance.hint_color` must be a quoted colour"},
        {"[appearance]\nprovider = \"local\"", "unknown setting `appearance.provider`"},
    };
    for (const auto& [contents, expected] : cases)
    {
        write(path, contents);
        const std::string message = load_error(path);
        EXPECT_NE(message.find(expected), std::string::npos) << contents << ": " << message;
        EXPECT_EQ(read(path), contents);
    }
}

TEST(ConfigFile, ANewSettingNeverGoesInsideTheAppearanceTable)
{
    const TestDir dir("set-before-table");
    const fs::path path = dir.path() / kConfigFileName;

    // Only the table: the setting goes at the start of the file.
    write(path, "# Colours.\n[appearance]\nhint_color = \"#788A9B\"\n");
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::DefaultModel, "claude-haiku-5-5").has_value());
    EXPECT_EQ(read(path), "default-model = \"claude-haiku-5-5\"\n# Colours.\n[appearance]\nhint_color = \"#788A9B\"\n");

    // A top-level setting and the table last: the new one follows the top-level setting.
    write(path, "provider = \"local\"\n\n[appearance]\nhint_color = \"#788A9B\"");
    file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::DefaultModel, "claude-haiku-5-5").has_value());
    ASSERT_TRUE(file->set(Property::Provider, "anthropic").has_value());
    EXPECT_EQ(
        read(path),
        "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n\n[appearance]\nhint_color = \"#788A9B\"");

    // Both are read back as top-level settings, and the colour is kept.
    const auto reloaded = ConfigFile::load(path);
    ASSERT_TRUE(reloaded.has_value()) << load_error(path);
    EXPECT_EQ(reloaded->get(Property::Provider), "anthropic");
    EXPECT_EQ(reloaded->get(Property::DefaultModel), "claude-haiku-5-5");
    EXPECT_EQ(reloaded->hint_color(), (ben::shell::Rgb{.red = 0x78, .green = 0x8A, .blue = 0x9B}));
}

TEST(ConfigFile, ProblemsAreReportedInTheOrderTheyAreWritten)
{
    const TestDir dir("order");
    const fs::path path = dir.path() / kConfigFileName;
    // toml++ sorts keys, so `api-key` would otherwise come first.
    write(path, "editor = \"vi\"\napi-key = \"x\"\n");
    EXPECT_NE(load_error(path).find("unknown setting `editor`"), std::string::npos);
}

TEST(ConfigFile, ReportsInvalidTomlAndFilesThatCannotBeRead)
{
    const TestDir dir("unreadable");
    const fs::path path = dir.path() / kConfigFileName;

    write(path, "provider = \"local\"\nprovider = \"anthropic\"\n");
    EXPECT_NE(load_error(path).find("is not valid TOML: TOML parse error at line 2"), std::string::npos);
    // Bytes that are not UTF-8 are a read error, not a TOML error.
    const std::string not_utf8 = "provider = \"\xFF\"\n";
    write(path, not_utf8);
    EXPECT_EQ(ConfigFile::load(path).error(), ConfigError(config_error::Encoding{.path = path}));
    EXPECT_EQ(load_error(path), path.string() + ": stream did not contain valid UTF-8");
    write(path, "# caf\xC3\xA9 \xED\xA0\x80\n");
    EXPECT_EQ(load_error(path), path.string() + ": stream did not contain valid UTF-8");

    fs::remove(path);
    fs::create_directory(path);
    EXPECT_EQ(load_error(path), path.string() + ": Is a directory (os error 21)");
    fs::remove(path);

    if (::geteuid() != 0)
    {
        write(path, "provider = \"local\"\n");
        fs::permissions(path, fs::perms::none);
        EXPECT_EQ(load_error(path), path.string() + ": Permission denied (os error 13)");
    }
}

TEST(ConfigFile, ASavedFileIsAlwaysPrivate)
{
    const TestDir dir("modes");
    const fs::path path = dir.path() / kConfigFileName;

    // A new file, whatever the umask.
    const mode_t previous = ::umask(0);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::Provider, "local").has_value());
    EXPECT_EQ(mode_of(path), 0600);
    ::umask(0277);
    ASSERT_TRUE(file->set(Property::Provider, "anthropic").has_value());
    ::umask(previous);
    EXPECT_EQ(mode_of(path), 0600);

    // An existing file that others could read or write, or with set-ID bits, becomes 0600.
    for (const mode_t mode : {0644, 0666, 0640, 0400, 04755})
    {
        ASSERT_EQ(::chmod(path.c_str(), mode), 0);
        file = ConfigFile::load(path);
        ASSERT_TRUE(file.has_value());
        ASSERT_TRUE(file->set(Property::DefaultModel, std::format("m{:o}", mode)).has_value());
        EXPECT_EQ(mode_of(path), 0600) << std::format("{:o}", mode);
    }
    EXPECT_EQ(names_in(dir.path()), std::vector<std::string>{std::string(kConfigFileName)});
}

TEST(ConfigFile, SavesAFileInTheCurrentDirectory)
{
    // A bare file name has no parent path; the directory synced is the current one.
    const TestDir dir("relative");
    const fs::path previous = fs::current_path();
    fs::current_path(dir.path());
    auto file = ConfigFile::load(kConfigFileName);
    ASSERT_TRUE(file.has_value());
    const auto saved = file->set(Property::Provider, "local");
    fs::current_path(previous);
    ASSERT_TRUE(saved.has_value()) << to_string(saved.error());
    EXPECT_EQ(read(dir.path() / kConfigFileName), "provider = \"local\"\nai-shortcut = \"Ctrl+]\"\n");
}

TEST(ConfigFile, RefusesToSaveThroughALink)
{
    const TestDir dir("link");
    const fs::path target = dir.path() / "real.rc";
    const fs::path link = dir.path() / kConfigFileName;
    write(target, "provider = \"local\"\n");
    fs::create_symlink(target, link);

    // Read through the link.
    auto file = ConfigFile::load(link);
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file->get(Property::Provider), "local");

    const auto saved = file->set(Property::Provider, "anthropic");
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error(), ConfigError(config_error::SymbolicLink{.path = link}));
    EXPECT_EQ(
        to_string(saved.error()),
        link.string() + " is a symbolic link, and Ben does not save settings through links, so nothing was "
                        "saved. Replace the link with the file it points to.");
    EXPECT_TRUE(fs::is_symlink(link));
    EXPECT_EQ(read(target), "provider = \"local\"\n");
    // The value in memory is unchanged too.
    EXPECT_EQ(file->get(Property::Provider), "local");

    // A dangling link: nothing is created at either end.
    const fs::path dangling = dir.path() / "dangling.rc";
    fs::create_symlink(dir.path() / "missing.rc", dangling);
    file = ConfigFile::load(dangling);
    ASSERT_TRUE(file.has_value());
    EXPECT_TRUE(std::holds_alternative<config_error::SymbolicLink>(file->set(Property::Provider, "local").error()));
    EXPECT_FALSE(fs::exists(dir.path() / "missing.rc"));
    EXPECT_EQ(names_in(dir.path()), (std::vector<std::string>{"dangling.rc", "real.rc", std::string(kConfigFileName)}));
}

TEST(ConfigFile, AFailedSaveLeavesTheFileAndNoTemporaryFile)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root can write to a read-only directory";
    }
    const TestDir dir("readonly");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "provider = \"local\"\n");
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    fs::permissions(dir.path(), fs::perms::owner_read | fs::perms::owner_exec);

    const auto saved = file->set(Property::Provider, "anthropic");
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(to_string(saved.error()), path.string() + ": Permission denied (os error 13)");
    EXPECT_EQ(file->get(Property::Provider), "local");
    EXPECT_EQ(read(path), "provider = \"local\"\n");
    EXPECT_EQ(names_in(dir.path()), std::vector<std::string>{std::string(kConfigFileName)});
}

TEST(Property, NamesAndChecks)
{
    EXPECT_EQ(name(Property::Provider), "provider");
    EXPECT_EQ(name(Property::DefaultModel), "default-model");
    EXPECT_EQ(property_from_name("default-model"), Property::DefaultModel);
    EXPECT_EQ(property_from_name("api-key"), std::nullopt);
    EXPECT_EQ(name(Property::AiShortcut), "ai-shortcut");
    EXPECT_EQ(property_from_name("ai-shortcut"), Property::AiShortcut);
    EXPECT_EQ(property_names(), "provider, default-model, ai-shortcut, review-editor");
    EXPECT_TRUE(check(Property::Provider, "local").has_value());
    EXPECT_EQ(check(Property::Provider, "Local").error(), "`provider` must be `anthropic` or `local`");
    EXPECT_EQ(
        check(Property::DefaultModel, "a b").error(),
        "`default-model` may hold only letters, digits, `-`, `.` and `_`");
}

// What an unsupported AI shortcut is refused with: the supported ones, in the list's order.
const std::string kShortcutError =
    "`ai-shortcut` must be one of: Ctrl+], Ctrl+Space, Ctrl+^, F2, F3, F4, F5, F6, F7, F8, F9";

TEST(Property, TheAiShortcutIsOneOfTheListInAnyCaseWithSpacesAroundThePlus)
{
    const std::pair<std::string_view, std::string_view> accepted[] = {
        {"Ctrl+]", "Ctrl+]"},
        {"ctrl+]", "Ctrl+]"},
        {"CTRL + ]", "Ctrl+]"},
        {"Ctrl+Space", "Ctrl+Space"},
        {"ctrl+space", "Ctrl+Space"},
        {"Ctrl +Space", "Ctrl+Space"},
        {"ctrl+^", "Ctrl+^"},
        {"F2", "F2"},
        {"f5", "F5"},
        {"F9", "F9"},
    };
    for (const auto& [value, expected] : accepted)
    {
        EXPECT_TRUE(check(Property::AiShortcut, value).has_value()) << value;
        EXPECT_EQ(normalized(Property::AiShortcut, value), expected) << value;
    }
    EXPECT_EQ(ai_shortcut_from("ctrl+]"), ben::shell::AiShortcut::CtrlBracket);
    EXPECT_EQ(ai_shortcut_from("ctrl + space"), ben::shell::AiShortcut::CtrlSpace);
    EXPECT_EQ(ai_shortcut_from("f7"), ben::shell::AiShortcut::F7);

    // Only the keys in the list, with nothing around them. Alt+Enter is no longer one.
    for (const std::string_view value :
         {"",
          "Ctrl",
          "Space",
          "Ctrl+",
          "+Space",
          " Ctrl+Space",
          "Ctrl+Space ",
          "Ctrl+Space+Alt",
          "Ctrl-Space",
          "Ctrl+Enter",
          "Alt+Space",
          "Control+Space",
          "Ctrl+\tSpace",
          "Alt+Enter",
          "Alt+M",
          "F1",
          "F10",
          "F12",
          "F 5",
          "Ctrl+\\",
          "Ctrl+_",
          "Ctrl+[",
          "Ctrl+]]"})
    {
        EXPECT_EQ(check(Property::AiShortcut, value).error(), kShortcutError) << value;
        EXPECT_EQ(normalized(Property::AiShortcut, value), std::nullopt) << value;
        EXPECT_EQ(ai_shortcut_from(value), std::nullopt) << value;
    }
    // The other properties are saved as given.
    EXPECT_EQ(normalized(Property::Provider, "local"), "local");
    EXPECT_EQ(normalized(Property::Provider, "Local"), std::nullopt);
}

TEST(ConfigFile, TheAiShortcutIsReadAndSavedNormalized)
{
    const TestDir dir("shortcut");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "ai-shortcut = \"ctrl + ^\" # mine\n");
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    EXPECT_TRUE(file->exists());
    EXPECT_EQ(file->get(Property::AiShortcut), "Ctrl+^");

    ASSERT_TRUE(file->set(Property::AiShortcut, "CTRL+space").has_value());
    EXPECT_EQ(read(path), "ai-shortcut = \"Ctrl+Space\" # mine\n");
    EXPECT_EQ(file->get(Property::AiShortcut), "Ctrl+Space");

    // An invalid value in the file is an error that names the supported keys, and `set`
    // refuses one before anything is written.
    write(path, "ai-shortcut = \"Alt+Enter\"\n");
    const std::string message = load_error(path);
    EXPECT_EQ(message, path.string() + ": " + kShortcutError + ". Run `ben set ai-shortcut` to replace it");
    write(path, "provider = \"local\"\n");
    file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    const auto refused = file->set(Property::AiShortcut, "F1");
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(to_string(refused.error()), kShortcutError);
    EXPECT_EQ(read(path), "provider = \"local\"\n");
}

// CFG-8: a value that is no longer valid, such as a shortcut removed from the list, can be
// replaced with `set` without editing the file first. Nothing else is overlooked.
TEST(ConfigFile, TheValueBeingReplacedMayBeInvalidButNothingElse)
{
    const TestDir dir("replace-invalid");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string obsolete = "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n"
                                 "ai-shortcut = \"Alt+Enter\" # was the default\n";
    write(path, obsolete);

    // A launch, or `get`, still refuses the file.
    EXPECT_FALSE(ConfigFile::load(path).has_value());

    // Replacing the shortcut: the old value is kept as written, not taken as a setting.
    auto file = ConfigFile::load_to_replace(path, Property::AiShortcut);
    ASSERT_TRUE(file.has_value()) << to_string(file.error());
    EXPECT_EQ(file->get(Property::AiShortcut), std::nullopt);
    EXPECT_EQ(file->invalid_value(Property::AiShortcut), "\"Alt+Enter\"");
    EXPECT_EQ(file->get(Property::Provider), "anthropic");
    EXPECT_EQ(file->invalid_value(Property::Provider), std::nullopt);
    // A value that is not supported either is still refused, and nothing is written.
    ASSERT_FALSE(file->set(Property::AiShortcut, "F1").has_value());
    EXPECT_EQ(read(path), obsolete);
    // A supported one goes where the old one was, and the file loads again.
    ASSERT_TRUE(file->set(Property::AiShortcut, "ctrl+]").has_value());
    EXPECT_EQ(
        read(path), "provider = \"anthropic\"\ndefault-model = \"claude-haiku-5-5\"\n"
                    "ai-shortcut = \"Ctrl+]\" # was the default\n");
    EXPECT_EQ(file->get(Property::AiShortcut), "Ctrl+]");
    EXPECT_EQ(file->invalid_value(Property::AiShortcut), std::nullopt);
    EXPECT_EQ(ConfigFile::load(path)->get(Property::AiShortcut), "Ctrl+]");

    // The same for each setting, and for a single value of the wrong type.
    const std::pair<Property, std::string_view> repairable[] = {
        {Property::Provider, "provider = \"openai\"\n"},
        {Property::DefaultModel, "default-model = \"x y\"\n"},
        {Property::DefaultModel, "default-model = 5\n"},
        {Property::AiShortcut, "ai-shortcut = true\n"},
    };
    for (const auto& [property, contents] : repairable)
    {
        write(path, contents);
        file = ConfigFile::load_to_replace(path, property);
        ASSERT_TRUE(file.has_value()) << contents;
        const std::string_view value = property == Property::Provider     ? "local"
                                       : property == Property::AiShortcut ? "F5"
                                                                          : "claude-haiku-5-5";
        ASSERT_TRUE(file->set(property, value).has_value()) << contents;
        EXPECT_EQ(read(path), std::format("{} = \"{}\"\n", name(property), value));
    }

    // Any other problem is still reported, and the file is left as it was: another setting's
    // invalid value, an unknown key, a table or an array, broken TOML.
    const std::pair<Property, std::string_view> unrelated[] = {
        {Property::Provider, "provider = \"local\"\nai-shortcut = \"Alt+Enter\"\n"},
        {Property::AiShortcut, "provider = \"openai\"\nai-shortcut = \"Alt+Enter\"\n"},
        {Property::AiShortcut, "editor = \"vi\"\nai-shortcut = \"Alt+Enter\"\n"},
        {Property::AiShortcut, "ai-shortcut = [\"Alt+Enter\"]\n"},
        {Property::AiShortcut, "[ai-shortcut]\nkey = \"Alt+Enter\"\n"},
        {Property::AiShortcut, "ai-shortcut = \"Alt+Enter\n"},
        {Property::AiShortcut, "api-key = \"sk-ant-x\"\nai-shortcut = \"Alt+Enter\"\n"},
        {Property::AiShortcut, "[appearance]\nhint_color = \"red\"\n"},
    };
    for (const auto& [property, contents] : unrelated)
    {
        write(path, contents);
        EXPECT_FALSE(ConfigFile::load_to_replace(path, property).has_value()) << contents;
        EXPECT_EQ(read(path), contents);
    }
}

TEST(ConfigFile, OnlyANewFileGainsTheDefaultAiShortcut)
{
    const TestDir dir("new-file");
    const fs::path path = dir.path() / kConfigFileName;

    // An existing file without it is never given one: the user adds it (D-39).
    write(path, "provider = \"local\"\n");
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::DefaultModel, "claude-haiku-5-5").has_value());
    EXPECT_EQ(read(path), "provider = \"local\"\ndefault-model = \"claude-haiku-5-5\"\n");

    // An existing empty file is still an existing file.
    write(path, "");
    file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    EXPECT_TRUE(file->exists());
    ASSERT_TRUE(file->set(Property::Provider, "local").has_value());
    EXPECT_EQ(read(path), "provider = \"local\"\n");

    // A new file whose first setting is the shortcut holds just that, as chosen.
    fs::remove(path);
    file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::AiShortcut, "f5").has_value());
    EXPECT_EQ(read(path), "ai-shortcut = \"F5\"\n");

    // The default is written once: a later save leaves it as it is.
    fs::remove(path);
    file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->set(Property::Provider, "anthropic").has_value());
    ASSERT_TRUE(file->set(Property::DefaultModel, "claude-haiku-5-5").has_value());
    EXPECT_EQ(read(path), "provider = \"anthropic\"\nai-shortcut = \"Ctrl+]\"\ndefault-model = \"claude-haiku-5-5\"\n");
}

TEST(ConfigFile, ASaveCreatesMissingDirectoriesOnlyTheUserCanUse)
{
    const TestDir dir("directories");
    const fs::path path = dir.path() / ".config" / kConfigDirectoryName / kConfigFileName;
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    // Loading a missing file creates nothing.
    EXPECT_TRUE(names_in(dir.path()).empty());

    // 0700 whatever the umask allows others.
    const mode_t previous = ::umask(0);
    const auto saved = file->set(Property::Provider, "local");
    ::umask(previous);
    ASSERT_TRUE(saved.has_value()) << to_string(saved.error());
    EXPECT_EQ(read(path), "provider = \"local\"\nai-shortcut = \"Ctrl+]\"\n");
    EXPECT_EQ(mode_of(dir.path() / ".config"), 0700);
    EXPECT_EQ(mode_of(path.parent_path()), 0700);
    EXPECT_EQ(mode_of(path), 0600);

    // An existing directory is left as it is.
    fs::permissions(path.parent_path(), fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    ASSERT_TRUE(file->set(Property::Provider, "anthropic").has_value());
    EXPECT_EQ(mode_of(path.parent_path()), 0750);
}

TEST(ConfigFile, ASaveReportsADirectoryItCannotCreate)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root can write to a read-only directory";
    }
    const TestDir dir("cannot-create");
    const fs::path path = dir.path() / kConfigDirectoryName / kConfigFileName;
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    fs::permissions(dir.path(), fs::perms::owner_read | fs::perms::owner_exec);

    const auto saved = file->set(Property::Provider, "local");
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(to_string(saved.error()), path.parent_path().string() + ": Permission denied (os error 13)");
    EXPECT_EQ(file->get(Property::Provider), std::nullopt);
    EXPECT_TRUE(names_in(dir.path()).empty());
}

TEST(ConfigFile, APathThroughAFileIsAReadError)
{
    const TestDir dir("not-a-directory");
    write(dir.path() / ".config", "a file, not a directory\n");
    const fs::path path = dir.path() / ".config" / kConfigDirectoryName / kConfigFileName;
    EXPECT_EQ(load_error(path), path.string() + ": Not a directory (os error 20)");
    EXPECT_EQ(read(dir.path() / ".config"), "a file, not a directory\n");
}

// Sets or clears an environment variable, and restores it when destroyed.
class ScopedVariable
{
public:
    ScopedVariable(const char* name, const char* value) : name_(name)
    {
        if (const char* saved = std::getenv(name))
        {
            saved_ = saved;
        }
        set(value);
    }
    ScopedVariable(const ScopedVariable&) = delete;
    ScopedVariable& operator=(const ScopedVariable&) = delete;
    ~ScopedVariable()
    {
        set(saved_ ? saved_->c_str() : nullptr);
    }

    void set(const char* value)
    {
        if (value != nullptr)
        {
            ::setenv(name_, value, 1);
        }
        else
        {
            ::unsetenv(name_);
        }
    }

private:
    const char* name_;
    std::optional<std::string> saved_;
};

TEST(DefaultConfigPath, IsInTheXdgConfigDirectoryOrUnderTheHomeDirectory)
{
    ScopedVariable home("HOME", "/home/someone");
    ScopedVariable config_home("XDG_CONFIG_HOME", nullptr);

    EXPECT_EQ(default_config_path(), fs::path("/home/someone/.config/ben/settings.toml"));
    config_home.set("/elsewhere/config");
    EXPECT_EQ(default_config_path(), fs::path("/elsewhere/config/ben/settings.toml"));
    // Empty or relative: ignored, as the XDG Base Directory specification says.
    for (const char* ignored : {"", "relative/config", "."})
    {
        config_home.set(ignored);
        EXPECT_EQ(default_config_path(), fs::path("/home/someone/.config/ben/settings.toml")) << ignored;
    }

    // Empty is no home, never the password database.
    config_home.set(nullptr);
    home.set("");
    EXPECT_EQ(default_config_path(), std::unexpected(ConfigError(config_error::NoHome{})));
    EXPECT_EQ(to_string(config_error::NoHome{}), "cannot find the home directory for ben/settings.toml");
    // Not set: the password database.
    home.set(nullptr);
    const passwd* entry = ::getpwuid(::getuid());
    ASSERT_NE(entry, nullptr);
    EXPECT_EQ(default_config_path(), fs::path(entry->pw_dir) / ".config" / "ben" / "settings.toml");
    // An absolute `XDG_CONFIG_HOME` needs no home directory.
    home.set("");
    config_home.set("/elsewhere/config");
    EXPECT_EQ(default_config_path(), fs::path("/elsewhere/config/ben/settings.toml"));
}

TEST(ConfigFile, ReadsTheShelfFocusColorBesideTheHintColor)
{
    const TestDir dir("shelf-color");
    const auto path = dir.path() / "settings.toml";
    write(path, "[appearance]\nshelf_focus_color = \"#112233\"\n");
    EXPECT_EQ(ConfigFile::load(path)->shelf_focus_color(), (ben::shell::Rgb{.red = 0x11, .green = 0x22, .blue = 0x33}));
    EXPECT_EQ(ConfigFile::load(path)->hint_color(), std::nullopt);
    write(path, "[appearance]\nhint_color = \"#112233\"\n");
    EXPECT_EQ(ConfigFile::load(path)->shelf_focus_color(), std::nullopt);
    write(path, "[appearance]\nshelf_focus_color = \"amber\"\n");
    EXPECT_NE(load_error(path).find("`appearance.shelf_focus_color` must be a quoted colour"), std::string::npos);
}

TEST(ConfigFile, ReadsTheShelfSettings)
{
    const TestDir dir("shelf-settings");
    const auto path = dir.path() / "settings.toml";
    write(path, "focus-shortcut = \"ctrl+^\"\nshelf-dismiss-key = \"x\"\nshelf-height = 12\n");
    const auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value()) << to_string(file.error());
    EXPECT_EQ(file->focus_shortcut(), ben::shell::AiShortcut::CtrlCaret);
    EXPECT_EQ(file->shelf_dismiss_key(), 'x');
    EXPECT_EQ(file->shelf_height(), 12);
    write(path, "");
    EXPECT_EQ(ConfigFile::load(path)->focus_shortcut(), std::nullopt);
    EXPECT_EQ(ConfigFile::load(path)->shelf_dismiss_key(), std::nullopt);
    EXPECT_EQ(ConfigFile::load(path)->shelf_height(), std::nullopt);
}

TEST(ConfigFile, RefusesInvalidShelfSettings)
{
    const TestDir dir("shelf-settings-invalid");
    const auto path = dir.path() / "settings.toml";
    const std::pair<std::string_view, std::string_view> cases[] = {
        {"focus-shortcut = \"F5\"", "`focus-shortcut` must be one of"},
        {"focus-shortcut = \"F6\"", "`focus-shortcut` must be one of"},
        {"focus-shortcut = \"Ctrl+]\"", "`focus-shortcut` must be one of"},
        {"focus-shortcut = 7", "`focus-shortcut` must be one of"},
        {"shelf-dismiss-key = \"Q\"", "`shelf-dismiss-key` must be one lowercase letter"},
        {"shelf-dismiss-key = \"qq\"", "`shelf-dismiss-key` must be one lowercase letter"},
        {"shelf-dismiss-key = \"\"", "`shelf-dismiss-key` must be one lowercase letter"},
        {"shelf-dismiss-key = \"Esc\"", "`shelf-dismiss-key` must be one lowercase letter"},
        {"shelf-height = 2", "`shelf-height` must be a whole number of rows, at least 3"},
        {"shelf-height = -9", "`shelf-height` must be"},
        {"shelf-height = 70000", "`shelf-height` must be"},
        {"shelf-height = 9.5", "`shelf-height` must be"},
        {"shelf-height = \"9\"", "`shelf-height` must be"},
        {"ai-shortcut = \"F8\"\nfocus-shortcut = \"F8\"", "are both F8, and must differ"},
    };
    for (const auto& [contents, expected] : cases)
    {
        write(path, contents);
        const std::string message = load_error(path);
        EXPECT_NE(message.find(expected), std::string::npos) << contents << ": " << message;
    }
}

TEST(ConfigFile, ReadsAndRangeChecksTheConversationLimit)
{
    const TestDir dir("conversation-limit");
    const auto path = dir.path() / "settings.toml";
    write(path, "conversation-limit = 25\n");
    EXPECT_EQ(ConfigFile::load(path)->conversation_limit(), 25U);
    write(path, "");
    EXPECT_EQ(ConfigFile::load(path)->conversation_limit(), std::nullopt);
    for (const std::string_view contents :
         {"conversation-limit = 0", "conversation-limit = 1001", "conversation-limit = 2.5",
          "conversation-limit = \"10\""})
    {
        write(path, contents);
        EXPECT_NE(load_error(path).find("`conversation-limit` must be"), std::string::npos) << contents;
    }
}

TEST(ConfigFile, ReadsAndRangeChecksTheCommandInsertDelay)
{
    const TestDir dir("insert-delay");
    const auto path = dir.path() / "settings.toml";
    write(path, "");
    EXPECT_EQ(ConfigFile::load(path)->command_insert_delay(), std::nullopt);
    for (const int delay : {0, 15, 1000})
    {
        write(path, std::format("command-insert-delay-ms = {}\n", delay));
        const auto file = ConfigFile::load(path);
        ASSERT_TRUE(file.has_value()) << to_string(file.error());
        EXPECT_EQ(file->command_insert_delay(), std::chrono::milliseconds(delay));
    }
    for (const std::string_view value : {"-1", "1001", "1.5", "\"15\"", "true", "9223372036854775807"})
    {
        write(path, std::format("command-insert-delay-ms = {}\n", value));
        EXPECT_NE(
            load_error(path).find("`command-insert-delay-ms` must be a whole number of milliseconds from 0 to 1000"),
            std::string::npos)
            << value;
    }
}

TEST(ConfigFile, TheDefaultFocusShortcutMayMeetTheAiShortcutButAWrittenOneMayNot)
{
    const TestDir dir("shelf-conflict");
    const auto path = dir.path() / "settings.toml";
    // The shelf is then unavailable, which Bash's setup says.
    write(path, "ai-shortcut = \"F7\"\n");
    EXPECT_TRUE(ConfigFile::load(path).has_value());

    const std::string written = "ai-shortcut = \"Ctrl+]\"\nfocus-shortcut = \"F8\"\n";
    write(path, written);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    EXPECT_FALSE(file->set(Property::AiShortcut, "F8").has_value());
    EXPECT_EQ(read(path), written);

    // `ben set ai-shortcut` repairs a file that has the conflict.
    write(path, "ai-shortcut = \"F8\"\nfocus-shortcut = \"F8\"\n");
    EXPECT_FALSE(ConfigFile::load(path).has_value());
    auto repaired = ConfigFile::load_to_replace(path, Property::AiShortcut);
    ASSERT_TRUE(repaired.has_value());
    EXPECT_TRUE(repaired->set(Property::AiShortcut, "F2").has_value());
    EXPECT_TRUE(ConfigFile::load(path).has_value());
}

TEST(ConfigFile, ANewSettingGoesAfterTheShelfSettings)
{
    const TestDir dir("shelf-order");
    const auto path = dir.path() / "settings.toml";
    write(path, "provider = \"local\"\nshelf-height = 6\n\n[appearance]\nhint_color = \"#112233\"\n");
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file->set(Property::DefaultModel, "claude-haiku-5-5").has_value());
    EXPECT_EQ(
        read(path), "provider = \"local\"\nshelf-height = 6\ndefault-model = \"claude-haiku-5-5\"\n\n[appearance]\n"
                    "hint_color = \"#112233\"\n");
}

// The `review-editor` setting (D-75): the editor command Review opens the prepared context in.

TEST(ReviewEditorSetting, ItIsAnOptionalPropertyNamedReviewEditor)
{
    EXPECT_EQ(name(Property::ReviewEditor), "review-editor");
    EXPECT_EQ(property_from_name("review-editor"), Property::ReviewEditor);
    EXPECT_TRUE(is_optional(Property::ReviewEditor));
    EXPECT_FALSE(is_optional(Property::Provider));
    EXPECT_FALSE(is_optional(Property::DefaultModel));
    EXPECT_FALSE(is_optional(Property::AiShortcut));
}

TEST(ReviewEditorSetting, EveryCommandThatSplitsIntoAProgramAndArgumentsIsAccepted)
{
    const std::vector<std::string> accepted = {
        "vim",
        "nano",
        "code --wait",
        "emacsclient -t",
        "subl -w -n",
        "/usr/bin/vim",
        "\"/opt/my editor/bin/ed\" -w",
        "'/opt/my editor/bin/ed' -w",
        "/opt/my\\ editor/ed -w",
        "env TERM=xterm-256color vim -u NONE",
        "my-wrapper.sh --flag=\"a b\"",
        "editor-\xC3\xA9",
        "ed '$(not run)' ';' '|'",
        "not-installed-yet",
        std::string(kMaxReviewEditorBytes, 'v'),
    };
    for (const std::string& command : accepted)
    {
        EXPECT_TRUE(check(Property::ReviewEditor, command).has_value()) << command;
    }
}

TEST(ReviewEditorSetting, ABlankLongBinaryOrMultiLineCommandIsRefusedWithAReason)
{
    const std::vector<std::pair<std::string, std::string>> refused = {
        {"", "`review-editor` needs an editor command, such as `vim` or `code --wait`"},
        {"   \t ", "`review-editor` needs an editor command, such as `vim` or `code --wait`"},
        {std::string(kMaxReviewEditorBytes + 1, 'v'), "`review-editor` may be at most 1024 bytes"},
        {"vim\xFF", "`review-editor` must be valid UTF-8"},
        {"vim\nrm -rf x", "`review-editor` must be one line, with no control characters"},
        {"vim\r", "`review-editor` must be one line, with no control characters"},
        {"vi\tm", "`review-editor` must be one line, with no control characters"},
        {"vim\x1b[2J", "`review-editor` must be one line, with no control characters"},
        {"vim\x7f", "`review-editor` must be one line, with no control characters"},
        {"\"/opt/my editor/ed -w", "`review-editor` is not a valid command: a double quote is not closed"},
        {"ed 'unclosed", "`review-editor` is not a valid command: a single quote is not closed"},
        {"ed \\", "`review-editor` is not a valid command: a backslash ends the command"},
        {"\"\" -w", "`review-editor` is not a valid command: the command names no program"},
    };
    for (const auto& [command, message] : refused)
    {
        const auto result = check(Property::ReviewEditor, command);
        ASSERT_FALSE(result.has_value()) << command.size() << " bytes";
        EXPECT_EQ(result.error(), message);
        EXPECT_EQ(normalized(Property::ReviewEditor, command), std::nullopt);
    }
}

TEST(ReviewEditorSetting, TheBlanksAroundTheCommandAreNotSaved)
{
    EXPECT_EQ(normalized(Property::ReviewEditor, "  code --wait \t"), "code --wait");
    EXPECT_EQ(normalized(Property::ReviewEditor, "emacs  -nw"), "emacs  -nw") << "inside the command, as typed";
}

TEST(ReviewEditorSetting, AnEditorWithArgumentsAndQuotesIsSavedAndLoadedAsTyped)
{
    const TestDir dir("review-editor-saved");
    const fs::path path = dir.path() / kConfigFileName;
    const std::vector<std::string> commands = {
        std::string("code --wait"),
        std::string("\"/opt/my editor/bin/ed\" -w --name='it'\\''s'"),
        std::string("sh -c 'exec vim \"$0\"' --arg"),
        std::string("C:\\tools\\ed.exe /w"),
        std::string("editor-\xC3\xA9 \"\xE2\x82\xAC\""),
    };
    for (const std::string& command : commands)
    {
        write(path, "provider = \"local\"\n");
        auto file = ConfigFile::load(path);
        ASSERT_TRUE(file.has_value());
        ASSERT_TRUE(file->set(Property::ReviewEditor, command).has_value()) << command;
        EXPECT_EQ(file->get(Property::ReviewEditor), command);
        const auto reloaded = ConfigFile::load(path);
        ASSERT_TRUE(reloaded.has_value()) << to_string(reloaded.error()) << " for " << command;
        EXPECT_EQ(reloaded->get(Property::ReviewEditor), command);
        EXPECT_EQ(reloaded->get(Property::Provider), "local") << "the rest of the file is kept";
    }
}

TEST(ReviewEditorSetting, ASavedSettingGoesAfterTheLastOneKeepsTheFileAndIsPrivate)
{
    const TestDir dir("review-editor-place");
    const fs::path path = dir.path() / kConfigFileName;
    EXPECT_EQ(
        after_setting(
            path, "# mine\nprovider = \"local\"  # note\n\n[appearance]\nhint_color = \"#112233\"\n",
            {{Property::ReviewEditor, "code --wait"}}),
        "# mine\nprovider = \"local\"  # note\nreview-editor = \"code --wait\"\n\n[appearance]\n"
        "hint_color = \"#112233\"\n");
    EXPECT_EQ(mode_of(path), 0600);
    // Replaced where it is, around the comment, without the blanks it was typed with.
    write(path, "review-editor = \"vim\" # old\nprovider = \"local\"\n");
    auto replaced = ConfigFile::load(path);
    ASSERT_TRUE(replaced.has_value());
    ASSERT_TRUE(replaced->set(Property::ReviewEditor, "  nano \t").has_value());
    EXPECT_EQ(replaced->get(Property::ReviewEditor), "nano");
    EXPECT_EQ(read(path), "review-editor = \"nano\" # old\nprovider = \"local\"\n");
    // A new file also names the AI shortcut, as for any first save (D-39).
    fs::remove(path);
    auto fresh = ConfigFile::load(path);
    ASSERT_TRUE(fresh.has_value());
    ASSERT_TRUE(fresh->set(Property::ReviewEditor, "vim").has_value());
    EXPECT_EQ(read(path), "review-editor = \"vim\"\nai-shortcut = \"Ctrl+]\"\n");
}

TEST(ReviewEditorSetting, AnInvalidValueIsRefusedAndTheFileIsLeftAsItWas)
{
    const TestDir dir("review-editor-refused");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string before = "provider = \"local\"\nreview-editor = \"vim\"\n";
    write(path, before);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    for (const std::string& command : {std::string(""), std::string("  "), std::string("a\nb"), std::string("v\xFF")})
    {
        const auto saved = file->set(Property::ReviewEditor, command);
        ASSERT_FALSE(saved.has_value());
        EXPECT_TRUE(std::holds_alternative<config_error::Value>(saved.error()));
        EXPECT_EQ(read(path), before);
        EXPECT_EQ(file->get(Property::ReviewEditor), "vim");
    }
}

TEST(ReviewEditorSetting, ASettingInTheFileThatIsNotAnEditorCommandIsAnErrorThatSetOrClearRepairs)
{
    const TestDir dir("review-editor-invalid");
    const fs::path path = dir.path() / kConfigFileName;
    const std::vector<std::string> invalid = {
        "review-editor = \"\"\n",      "review-editor = \"  \"\n",    "review-editor = 5\n",
        "review-editor = [\"vim\"]\n", "review-editor = \"a\\nb\"\n",
    };
    for (const std::string& text : invalid)
    {
        write(path, "provider = \"local\"\n" + text);
        const std::string error = load_error(path);
        EXPECT_NE(error.find("review-editor"), std::string::npos) << error;
        EXPECT_NE(error.find("Run `ben set review-editor` to replace it"), std::string::npos) << error;
    }
    // Replaced, where it is invalid but a single value.
    write(path, "provider = \"local\"\nreview-editor = \"\"\n");
    auto replacing = ConfigFile::load_to_replace(path, Property::ReviewEditor);
    ASSERT_TRUE(replacing.has_value());
    EXPECT_EQ(replacing->get(Property::ReviewEditor), std::nullopt);
    EXPECT_EQ(replacing->invalid_value(Property::ReviewEditor), "\"\"");
    ASSERT_TRUE(replacing->set(Property::ReviewEditor, "vim").has_value());
    EXPECT_EQ(read(path), "provider = \"local\"\nreview-editor = \"vim\"\n");
}

TEST(ReviewEditorSetting, ALiteralOrMultiLineTomlStringIsRead)
{
    const TestDir dir("review-editor-toml");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "review-editor = 'code --wait'\n");
    ASSERT_TRUE(ConfigFile::load(path).has_value());
    EXPECT_EQ(ConfigFile::load(path)->get(Property::ReviewEditor), "code --wait");
    write(path, "review-editor = \"\\\"/opt/a b/ed\\\" -w\"\n");
    EXPECT_EQ(ConfigFile::load(path)->get(Property::ReviewEditor), "\"/opt/a b/ed\" -w");
}

TEST(ReviewEditorSetting, ClearRemovesTheSettingsLineAndKeepsEverythingElse)
{
    const TestDir dir("review-editor-clear");
    const fs::path path = dir.path() / kConfigFileName;
    const auto cleared = [&path](std::string_view before)
    {
        write(path, before);
        auto file = ConfigFile::load(path);
        EXPECT_TRUE(file.has_value());
        if (!file)
        {
            return std::string();
        }
        const auto result = file->clear(Property::ReviewEditor);
        EXPECT_TRUE(result.has_value()) << (result ? "" : to_string(result.error()));
        EXPECT_EQ(file->get(Property::ReviewEditor), std::nullopt);
        EXPECT_TRUE(ConfigFile::load(path).has_value()) << "the saved file must load";
        return read(path);
    };
    EXPECT_EQ(
        cleared("# mine\nprovider = \"local\"\nreview-editor = \"code --wait\" # my editor\nai-shortcut = \"F5\"\n"),
        "# mine\nprovider = \"local\"\nai-shortcut = \"F5\"\n");
    EXPECT_EQ(cleared("review-editor = \"vim\"\nprovider = \"local\"\n"), "provider = \"local\"\n");
    EXPECT_EQ(cleared("provider = \"local\"\nreview-editor = \"vim\""), "provider = \"local\"\n");
    EXPECT_EQ(cleared("review-editor = \"vim\"\n"), "");
    EXPECT_EQ(
        cleared(
            "provider = \"local\"\r\n  review-editor   =   \"vim\"\r\n\r\n[appearance]\r\nhint_color = "
            "\"#112233\"\r\n"),
        "provider = \"local\"\r\n\r\n[appearance]\r\nhint_color = \"#112233\"\r\n");
    EXPECT_EQ(
        cleared("\xEF\xBB\xBFreview-editor = \"vim\"\nprovider = \"local\"\n"), "\xEF\xBB\xBF"
                                                                                "provider = \"local\"\n");
    EXPECT_EQ(
        cleared("provider = \"local\"\n\n[appearance]\nhint_color = \"#112233\"\n"),
        "provider = \"local\"\n\n[appearance]\nhint_color = \"#112233\"\n")
        << "nothing set: unchanged";
}

TEST(ReviewEditorSetting, ClearingASettingThatIsNotThereSavesNothingNotEvenAFile)
{
    const TestDir dir("review-editor-clear-none");
    const fs::path path = dir.path() / kConfigFileName;
    auto missing = ConfigFile::load(path);
    ASSERT_TRUE(missing.has_value());
    EXPECT_TRUE(missing->clear(Property::ReviewEditor).has_value());
    EXPECT_FALSE(fs::exists(path));

    write(path, "provider = \"local\"\n# kept\n");
    const auto before = fs::last_write_time(path);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    EXPECT_TRUE(file->clear(Property::ReviewEditor).has_value());
    EXPECT_EQ(read(path), "provider = \"local\"\n# kept\n");
    EXPECT_EQ(fs::last_write_time(path), before) << "not rewritten";
    EXPECT_EQ(names_in(dir.path()), std::vector<std::string>{std::string(kConfigFileName)});
}

TEST(ReviewEditorSetting, ARequiredSettingCannotBeCleared)
{
    const TestDir dir("review-editor-clear-required");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string before = "provider = \"local\"\ndefault-model = \"claude-haiku-5-5\"\nai-shortcut = \"F5\"\n";
    write(path, before);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    for (const Property property : {Property::Provider, Property::DefaultModel, Property::AiShortcut})
    {
        const auto result = file->clear(property);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(
            to_string(result.error()),
            std::format("`{0}` is required, so it cannot be cleared. Run `ben set {0}`", name(property)));
        EXPECT_EQ(read(path), before);
    }
}

TEST(ReviewEditorSetting, AnInvalidSavedSettingIsClearedThroughLoadToReplace)
{
    const TestDir dir("review-editor-clear-invalid");
    const fs::path path = dir.path() / kConfigFileName;
    write(path, "provider = \"local\"\nreview-editor = \"\"\nai-shortcut = \"F5\"\n");
    auto file = ConfigFile::load_to_replace(path, Property::ReviewEditor);
    ASSERT_TRUE(file.has_value());
    ASSERT_TRUE(file->clear(Property::ReviewEditor).has_value());
    EXPECT_EQ(read(path), "provider = \"local\"\nai-shortcut = \"F5\"\n");
    EXPECT_TRUE(ConfigFile::load(path).has_value());
}

TEST(ReviewEditorSetting, AFailedSaveWhileClearingLeavesTheFileAndTheValue)
{
    const TestDir dir("review-editor-clear-fail");
    const fs::path path = dir.path() / kConfigFileName;
    const std::string before = "review-editor = \"vim\"\n";
    write(path, before);
    auto file = ConfigFile::load(path);
    ASSERT_TRUE(file.has_value());
    ASSERT_EQ(::chmod(dir.path().c_str(), 0500), 0);
    const auto result = file->clear(Property::ReviewEditor);
    ::chmod(dir.path().c_str(), 0700);
    if (::geteuid() != 0)
    {
        EXPECT_FALSE(result.has_value());
        EXPECT_EQ(read(path), before);
        EXPECT_EQ(file->get(Property::ReviewEditor), "vim");
    }
}

} // namespace
