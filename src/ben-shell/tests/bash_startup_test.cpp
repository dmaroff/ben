#include "bash_startup.hpp"
#include "integration_script.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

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
    for (const auto& [provider, inherited] : {std::pair{ChatProvider::Anthropic, std::optional<std::string_view>{}},
                                              std::pair{ChatProvider::Local, std::optional<std::string_view>{"dummy"}}})
    {
        ChildCommand command;
        command.program = "bash";
        command.environment["ANTHROPIC_API_KEY"] = "dummy";
        command.environment["BEN_CHAT_PREVIEW"] = "1";
        ben::shell::bash_environment(command, settings(provider));
        EXPECT_EQ(command.environment_value("ANTHROPIC_API_KEY"), inherited);
        EXPECT_EQ(command.environment_value("BEN_CHAT_PREVIEW"), std::nullopt);
    }
}

TEST(BashStartup, CommandRunsTheIntegrationScriptWithThePipeAndTokenFile)
{
    const ChildCommand command = ben::shell::bash_command("/run/s/readline-integration.bash", "/run/s/commands.fifo",
                                                          "/run/s/session-token", settings(ChatProvider::Local), false);
    EXPECT_EQ(command.program, "bash");
    EXPECT_EQ(command.arguments, (std::vector<std::string>{"--init-file", "/run/s/readline-integration.bash"}));
    EXPECT_EQ(command.environment_value("BEN_COMMAND_FIFO"), "/run/s/commands.fifo");
    EXPECT_EQ(command.environment_value("BEN_SESSION_TOKEN_FILE"), "/run/s/session-token");
    EXPECT_EQ(command.directory, std::filesystem::current_path());
    EXPECT_TRUE(command.environment_value("SHELL").has_value());
}

TEST(BashStartup, TheActivationKeyIsRequestedOnlyForTheChatPreview)
{
    // Inherited values never turn the key on, and are never passed on.
    ::setenv("BEN_ACTIVATION", "1", 1);
    ::setenv("BEN_CHAT_PREVIEW", "1", 1);
    const ChildCommand without =
        ben::shell::bash_command("/s/script", "/s/pipe", "/s/token", settings(ChatProvider::Local), false);
    const ChildCommand with =
        ben::shell::bash_command("/s/script", "/s/pipe", "/s/token", settings(ChatProvider::Anthropic), true);
    ::unsetenv("BEN_ACTIVATION");
    ::unsetenv("BEN_CHAT_PREVIEW");
    EXPECT_EQ(without.environment_value("BEN_ACTIVATION"), std::nullopt);
    EXPECT_EQ(without.environment_value("BEN_CHAT_PREVIEW"), std::nullopt);
    EXPECT_EQ(with.environment_value("BEN_ACTIVATION"), "1");
    EXPECT_EQ(with.environment_value("BEN_CHAT_PREVIEW"), std::nullopt);
}

TEST(BashStartup, TheCompiledScriptIsTheScriptFile)
{
    std::ifstream file(BEN_INTEGRATION_SCRIPT_FILE, std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    ASSERT_FALSE(contents.empty());
    EXPECT_EQ(ben::shell::kIntegrationScript, contents);
}

} // namespace
