#include "suggestions.hpp"

#include <expected>
#include <utility>

namespace ben::shell
{

std::vector<Suggestion> placeable_suggestions(const ai::command_reply::Success& success)
{
    std::vector<Suggestion> suggestions;
    for (const ai::CommandSuggestion& entry : success.commands)
    {
        std::expected<CommandLine, CommandLineError> command = CommandLine::create(entry.command);
        if (command)
        {
            suggestions.push_back(Suggestion{.command = std::move(*command), .description = entry.description});
        }
    }
    return suggestions;
}

} // namespace ben::shell
