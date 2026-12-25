// The `ben` program. Everything it does is in `cli.hpp` and `setup.hpp`; this file only
// connects the commands to the real terminal, settings file and credential store.

#include <csignal>
#include <cstdlib>
#include <expected>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "ben/shell/run.hpp"
#include "cli.hpp"
#include "config.hpp"
#include "credentials.hpp"
#include "secret_prompt.hpp"
#include "setup.hpp"

int main(int argc, char** argv)
{
    // A reader that stops early, such as `head`, makes writes fail instead of killing Ben. Bash gets the default back
    // when ben-shell starts it.
    std::signal(SIGPIPE, SIG_IGN);

    std::vector<std::string> arguments(argv + (argc > 0 ? 1 : 0), argv + argc);
    std::expected<ben::app::Command, std::string> command = ben::app::parse(arguments);
    if (!command)
    {
        std::cerr << "ben: " << command.error() << ". Run `ben --help` for usage.\n";
        return ben::app::kExitUsage;
    }

    if (std::holds_alternative<ben::app::command::Help>(*command))
    {
        std::cout << ben::app::kHelp;
        return 0;
    }
    if (std::holds_alternative<ben::app::command::Fingerprint>(*command))
    {
        // Reads no settings: it works whatever their state.
        return ben::app::show_fingerprint(std::cout);
    }
    if (std::holds_alternative<ben::app::command::Launch>(*command))
    {
        // Inside a shell Ben started, nothing else is done: no settings, credential store,
        // provider, PTY or bash (SH-12). The other commands work there as anywhere.
        const char* marker = std::getenv(std::string(ben::shell::kActiveSessionEnvVar).c_str());
        if (ben::app::inside_ben_session(marker != nullptr ? std::optional<std::string_view>(marker) : std::nullopt))
        {
            std::cerr << "ben: " << ben::app::kNestedSession << '\n';
            return ben::app::kExitError;
        }
        // Before the settings, the credential store and setup, so a bash Ben cannot use is
        // reported before anything is asked for or read (PLAT-3).
        if (std::expected<void, std::string> bash = ben::shell::check_bash(); !bash)
        {
            std::cerr << "ben: " << bash.error() << '\n';
            return ben::app::kExitError;
        }
        // Checked before anything else, so bash never starts without them (CFG-1). Missing
        // ones are set up on the terminal when there is one.
        ben::app::OsKeyStore store;
        std::optional<ben::app::SetupIo> setup;
        if (ben::app::can_run_setup())
        {
            setup = ben::app::terminal_setup_io();
        }
        const std::expected<std::filesystem::path, ben::app::ConfigError> path = ben::app::default_config_path();
        // Alt+M in the session reads the models and saves the chosen one in the same file.
        ben::shell::ModelEditing editing;
        if (path)
        {
            editing = ben::app::session_model_editing(*path);
        }
        return ben::app::launch_or_set_up(
            path, store, setup,
            [&editing](const ben::shell::ChatSettings& settings)
            {
                return ben::shell::run(settings, editing);
            },
            std::cout, std::cerr);
    }
    if (std::holds_alternative<ben::app::command::GetApiKey>(*command))
    {
        return ben::app::get_api_key(ben::app::OsKeyStore{}, std::cout, std::cerr);
    }
    if (std::holds_alternative<ben::app::command::SetApiKey>(*command))
    {
        ben::app::OsKeyStore store;
        return ben::app::set_api_key(
            store,
            []
            {
                return ben::app::read_hidden("API key (input is hidden): ");
            },
            std::cout, std::cerr);
    }

    auto path = ben::app::default_config_path();
    if (!path)
    {
        std::cerr << "ben: " << ben::app::to_string(path.error()) << '\n';
        return ben::app::kExitError;
    }
    // `ben set ai-shortcut` without a value offers the supported keys in a menu on a
    // terminal. Without one, the value is read from standard input, as for other settings.
    if (const auto* set = std::get_if<ben::app::command::Set>(&*command);
        set != nullptr && set->property == ben::app::Property::AiShortcut && !set->value && ben::app::can_run_setup())
    {
        return ben::app::choose_ai_shortcut(*path, ben::app::choose, std::cout, std::cerr);
    }
    return ben::app::configure(*command, *path, std::cin, std::cout, std::cerr);
}
