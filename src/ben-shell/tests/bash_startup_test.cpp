#include "bash_startup.hpp"
#include "ben/shell/run.hpp"
#include "integration_script.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace
{

using ben::ai::ApiKey;
using ben::shell::ChatProvider;
using ben::shell::ChatSettings;
using ben::shell::ChildCommand;

ChatSettings settings(ChatProvider provider)
{
    return ChatSettings{
        .provider = provider,
        .model = "claude-haiku-5-5",
        .api_key = ApiKey::create("sk-ant-from-the-store").value(),
    };
}

TEST(BashStartup, WithAnthropicSelectedBashNeverInheritsAnApiKey)
{
    for (const auto& [provider, inherited] :
         {std::pair{ChatProvider::Anthropic, std::optional<std::string_view>{}},
          std::pair{ChatProvider::Local, std::optional<std::string_view>{"dummy"}}})
    {
        ChildCommand command;
        command.program = "bash";
        command.environment["ANTHROPIC_API_KEY"] = "dummy";
        ben::shell::bash_environment(command, settings(provider));
        EXPECT_EQ(command.environment_value("ANTHROPIC_API_KEY"), inherited);
    }
}

TEST(BashStartup, CommandRunsTheIntegrationScriptWithThePipeAndTokenFile)
{
    const ChildCommand command = ben::shell::bash_command(
        "/run/s/readline-integration.bash", "/run/s/commands.fifo", "/run/s/session-token",
        settings(ChatProvider::Local));
    EXPECT_EQ(command.program, "bash");
    EXPECT_EQ(command.arguments, (std::vector<std::string>{"--init-file", "/run/s/readline-integration.bash"}));
    EXPECT_EQ(command.environment_value("BEN_COMMAND_FIFO"), "/run/s/commands.fifo");
    EXPECT_EQ(command.environment_value("BEN_SESSION_TOKEN_FILE"), "/run/s/session-token");
    EXPECT_EQ(command.directory, std::filesystem::current_path());
    EXPECT_TRUE(command.environment_value("SHELL").has_value());
}

// The hint style for `color` with these terminal variables, the rest unset.
std::string style_for(
    ben::shell::Rgb color,
    std::optional<std::string> term,
    std::optional<std::string> colorterm = std::nullopt,
    std::optional<std::string> no_color = std::nullopt)
{
    ChildCommand command;
    const std::pair<std::string, std::optional<std::string>> variables[] = {
        {"TERM", std::move(term)}, {"COLORTERM", std::move(colorterm)}, {"NO_COLOR", std::move(no_color)}};
    for (const auto& [name, value] : variables)
    {
        if (value)
        {
            command.environment.insert_or_assign(name, *value);
        }
    }
    return ben::shell::hint_style(color, command);
}

TEST(BashStartup, TheHintStyleFollowsTheTerminalsColourSupport)
{
    constexpr ben::shell::Rgb kDefault = ben::shell::kDefaultHintColor;
    EXPECT_EQ(style_for(kDefault, "xterm-256color", "truecolor"), "38;2;120;138;155");
    EXPECT_EQ(style_for(kDefault, "xterm-kitty", "24bit"), "38;2;120;138;155");
    // #788A9B is nearest grey 245, (138, 138, 138), of the 256 colours.
    EXPECT_EQ(style_for(kDefault, "xterm-256color"), "38;5;245");
    EXPECT_EQ(style_for(kDefault, "screen-256color", "yes"), "38;5;245");
    EXPECT_EQ(style_for(kDefault, "xterm"), "90");
    EXPECT_EQ(style_for(kDefault, "linux", "something"), "90");

    // No colour at all.
    EXPECT_EQ(style_for(kDefault, "xterm-256color", "truecolor", "1"), "");
    EXPECT_EQ(style_for(kDefault, "dumb", "truecolor"), "");
    EXPECT_EQ(style_for(kDefault, "", "truecolor"), "");
    EXPECT_EQ(style_for(kDefault, std::nullopt, "truecolor"), "");
    // An empty NO_COLOR does not count.
    EXPECT_EQ(style_for(kDefault, "xterm", std::nullopt, ""), "90");
}

TEST(BashStartup, TheNearestOfThe256ColoursIsChosen)
{
    EXPECT_EQ(style_for({.red = 0, .green = 0, .blue = 0}, "xterm-256color"), "38;5;16");
    EXPECT_EQ(style_for({.red = 255, .green = 0, .blue = 0}, "xterm-256color"), "38;5;196");
    EXPECT_EQ(style_for({.red = 255, .green = 255, .blue = 255}, "xterm-256color"), "38;5;231");
    EXPECT_EQ(style_for({.red = 128, .green = 128, .blue = 128}, "xterm-256color"), "38;5;244");
    EXPECT_EQ(style_for({.red = 95, .green = 135, .blue = 175}, "xterm-256color"), "38;5;67");
}

TEST(BashStartup, TheHintColourIsPassedAsAStyleAndAnInheritedOneIsReplaced)
{
    // This process's terminal variables, restored afterwards.
    const auto saved = [](const char* name)
    {
        const char* value = std::getenv(name);
        return value == nullptr ? std::nullopt : std::optional<std::string>(value);
    };
    const std::optional<std::string> term = saved("TERM");
    const std::optional<std::string> colorterm = saved("COLORTERM");
    const std::optional<std::string> no_color = saved("NO_COLOR");
    ::setenv("BEN_HINT_SGR", "1;31", 1);
    ::setenv("TERM", "xterm-256color", 1);
    ::setenv("COLORTERM", "truecolor", 1);
    ::unsetenv("NO_COLOR");
    ChatSettings colored = settings(ChatProvider::Local);
    colored.hint_color = {.red = 1, .green = 2, .blue = 3};
    const ChildCommand command = ben::shell::bash_command("/s/script", "/s/pipe", "/s/token", colored);
    ::unsetenv("BEN_HINT_SGR");
    const std::pair<const char*, const std::optional<std::string>*> restore[] = {
        {"TERM", &term}, {"COLORTERM", &colorterm}, {"NO_COLOR", &no_color}};
    for (const auto& [name, value] : restore)
    {
        if (*value)
        {
            ::setenv(name, (*value)->c_str(), 1);
        }
        else
        {
            ::unsetenv(name);
        }
    }
    EXPECT_EQ(command.environment_value("BEN_HINT_SGR"), "38;2;1;2;3");
    EXPECT_EQ(settings(ChatProvider::Local).hint_color, ben::shell::kDefaultHintColor);
}

TEST(BashStartup, TheAiShortcutIsPassedFromTheListAndAnInheritedOneIsReplaced)
{
    ::setenv("BEN_AI_SHORTCUT", "\\e\\C-m", 1);
    ::setenv("BEN_AI_SHORTCUT_NAME", "Alt+Enter", 1);
    const ChildCommand inherited =
        ben::shell::bash_command("/s/script", "/s/pipe", "/s/token", settings(ChatProvider::Local));
    ::unsetenv("BEN_AI_SHORTCUT");
    ::unsetenv("BEN_AI_SHORTCUT_NAME");
    // The settings' default, not the inherited value.
    EXPECT_EQ(inherited.environment_value("BEN_AI_SHORTCUT"), "\\C-]");
    EXPECT_EQ(inherited.environment_value("BEN_AI_SHORTCUT_NAME"), "Ctrl+]");
    for (const ben::shell::AiShortcutKey& key : ben::shell::kAiShortcuts)
    {
        ChatSettings configured = settings(ChatProvider::Local);
        configured.ai_shortcut = key.shortcut;
        const ChildCommand command = ben::shell::bash_command("/s/script", "/s/pipe", "/s/token", configured);
        EXPECT_EQ(command.environment_value("BEN_AI_SHORTCUT"), key.readline) << key.name;
        EXPECT_EQ(command.environment_value("BEN_AI_SHORTCUT_NAME"), key.name);
    }
}

TEST(BashStartup, BashIsMarkedAsBensShellWithoutChangingBensOwnEnvironment)
{
    const std::string name(ben::shell::kActiveSessionEnvVar);
    EXPECT_EQ(name, "__BEN_SHELL_ACTIVE_SESSION__");
    // Whatever Ben inherited, bash gets exactly `1`, and Ben's own environment is unchanged.
    for (const char* inherited : {static_cast<const char*>(nullptr), "0", "", "1"})
    {
        if (inherited == nullptr)
        {
            ::unsetenv(name.c_str());
        }
        else
        {
            ::setenv(name.c_str(), inherited, 1);
        }
        const ChildCommand command =
            ben::shell::bash_command("/s/script", "/s/pipe", "/s/token", settings(ChatProvider::Local));
        EXPECT_EQ(command.environment_value(name), "1") << (inherited == nullptr ? "(unset)" : inherited);
        const char* own = std::getenv(name.c_str());
        if (inherited == nullptr)
        {
            EXPECT_EQ(own, nullptr);
        }
        else
        {
            EXPECT_STREQ(own, inherited);
        }
    }
    ::unsetenv(name.c_str());
}

TEST(BashStartup, TheCompiledScriptIsTheScriptFile)
{
    std::ifstream file(BEN_INTEGRATION_SCRIPT_FILE, std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    ASSERT_FALSE(contents.empty());
    EXPECT_EQ(ben::shell::kIntegrationScript, contents);
}

TEST(SeparatorColors, FollowsTheTerminalsColorsAndKeepsTheTwoApart)
{
    const auto colors = [](const std::string& term, const std::string& colorterm, const std::string& no_color)
    {
        ben::shell::ChildCommand command;
        command.environment.insert_or_assign("TERM", term);
        command.environment.insert_or_assign("COLORTERM", colorterm);
        command.environment.insert_or_assign("NO_COLOR", no_color);
        return ben::shell::separator_colors(ben::shell::kDefaultShelfFocusColor, command);
    };
    EXPECT_EQ(colors("xterm-256color", "truecolor", "").shelf, "38;2;197;163;68");
    EXPECT_EQ(colors("xterm-256color", "", "").shelf, "38;5;179");
    EXPECT_NE(colors("xterm-256color", "", "").bash, "38;5;179");
    EXPECT_EQ(colors("xterm", "", "").bash, "90");
    EXPECT_EQ(colors("xterm", "", "").shelf, "33");
    EXPECT_EQ(colors("xterm-256color", "truecolor", "1").shelf, "");
    EXPECT_EQ(colors("dumb", "", "").bash, "");
}

} // namespace
