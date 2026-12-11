#include "bash_startup.hpp"

#include "session_token.hpp"

#include <system_error>

namespace ben::shell
{

void bash_environment(ChildCommand& command, const ChatSettings& settings)
{
    command.environment.erase("BEN_CHAT_PREVIEW");
    if (settings.provider == ChatProvider::Anthropic)
    {
        command.environment.erase("ANTHROPIC_API_KEY");
    }
}

ChildCommand bash_command(const std::filesystem::path& script, const std::filesystem::path& pipe,
                          const std::filesystem::path& token_file, const ChatSettings& settings, bool chat_preview)
{
    ChildCommand command = ChildCommand::inherit(std::string(kBash));
    command.arguments = {"--init-file", script.string()};
    command.environment.insert_or_assign(std::string(kCommandPipeEnvVar), pipe.string());
    std::error_code error;
    std::filesystem::path directory = std::filesystem::current_path(error);
    if (!error)
    {
        command.directory = std::move(directory);
    }
    bash_environment(command, settings);
    // The Chat preview is opt-in: only `BEN_CHAT_PREVIEW=1` asks bash to bind its key. An
    // inherited value must not turn the key on.
    if (chat_preview)
    {
        command.environment.insert_or_assign("BEN_ACTIVATION", "1");
    }
    else
    {
        command.environment.erase("BEN_ACTIVATION");
    }
    command.environment.insert_or_assign(std::string(kTokenFileEnvVar), token_file.string());
    return command;
}

} // namespace ben::shell
