#include "bash_startup.hpp"
#include "ben/shell/run.hpp"

#include "session_token.hpp"

#include <cstdint>
#include <format>
#include <limits>
#include <system_error>
#include <utility>

namespace ben::shell
{

namespace
{

// Colour `index` of the 256-colour palette, from 16: the 6x6x6 cube, then 24 greys.
Rgb palette_color(int index)
{
    constexpr int kCubeStart = 16;
    constexpr int kGreyStart = 232;
    if (index >= kGreyStart)
    {
        const auto grey = static_cast<std::uint8_t>(8 + (10 * (index - kGreyStart)));
        return {.red = grey, .green = grey, .blue = grey};
    }
    const int cube = index - kCubeStart;
    const auto level = [](int step)
    {
        return static_cast<std::uint8_t>(step == 0 ? 0 : 55 + (40 * step));
    };
    return {.red = level(cube / 36), .green = level((cube / 6) % 6), .blue = level(cube % 6)};
}

// The palette colour closest to `color`, by squared distance; the lowest index on a tie.
// The first 16 are left out: terminals often redefine them.
int nearest_palette_index(Rgb color)
{
    int nearest = 16;
    int best = std::numeric_limits<int>::max();
    for (int index = 16; index < 256; ++index)
    {
        const Rgb candidate = palette_color(index);
        const int red = candidate.red - color.red;
        const int green = candidate.green - color.green;
        const int blue = candidate.blue - color.blue;
        const int distance = (red * red) + (green * green) + (blue * blue);
        if (distance < best)
        {
            best = distance;
            nearest = index;
        }
    }
    return nearest;
}

} // namespace

std::string hint_style(Rgb color, const ChildCommand& command)
{
    const std::string_view no_color = command.environment_value("NO_COLOR").value_or("");
    const std::string_view term = command.environment_value("TERM").value_or("");
    const std::string_view colorterm = command.environment_value("COLORTERM").value_or("");
    if (!no_color.empty() || term.empty() || term == "dumb")
    {
        return {};
    }
    if (colorterm == "truecolor" || colorterm == "24bit")
    {
        return std::format(
            "38;2;{};{};{}", static_cast<int>(color.red), static_cast<int>(color.green), static_cast<int>(color.blue));
    }
    if (term.contains("256color"))
    {
        return std::format("38;5;{}", nearest_palette_index(color));
    }
    return "90";
}

SeparatorColors separator_colors(Rgb focus_color, const ChildCommand& command)
{
    constexpr Rgb kGrey{.red = 0x80, .green = 0x80, .blue = 0x80};
    SeparatorColors colors{.bash = hint_style(kGrey, command), .shelf = hint_style(focus_color, command)};
    // `hint_style`'s 16-colour answer is grey whatever the colour.
    if (colors.shelf == "90")
    {
        colors.shelf = "33";
    }
    return colors;
}

void bash_environment(ChildCommand& command, const ChatSettings& settings)
{
    if (settings.provider == ChatProvider::Anthropic)
    {
        command.environment.erase("ANTHROPIC_API_KEY");
    }
}

ChildCommand bash_command(
    const std::filesystem::path& script,
    const std::filesystem::path& pipe,
    const std::filesystem::path& token_file,
    const ChatSettings& settings,
    bool shelf)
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
    command.environment.insert_or_assign(std::string(kHintStyleEnvVar), hint_style(settings.hint_color, command));
    // Always set, from the one list of supported keys, so an inherited value never chooses the key.
    const AiShortcutKey& shortcut = ai_shortcut_key(settings.ai_shortcut);
    command.environment.insert_or_assign(std::string(kAiShortcutEnvVar), std::string(shortcut.readline));
    command.environment.insert_or_assign(std::string(kAiShortcutNameEnvVar), std::string(shortcut.name));
    if (shelf)
    {
        const AiShortcutKey& focus = ai_shortcut_key(settings.focus_shortcut);
        command.environment.insert_or_assign(std::string(kFocusKeyEnvVar), std::string(focus.readline));
        command.environment.insert_or_assign(std::string(kFocusKeyNameEnvVar), std::string(focus.name));
    }
    else
    {
        command.environment.erase(std::string(kFocusKeyEnvVar));
        command.environment.erase(std::string(kFocusKeyNameEnvVar));
    }
    command.environment.insert_or_assign(std::string(kTokenFileEnvVar), token_file.string());
    // Bash and every program it runs inherit the marker, so a `ben` started there refuses to
    // start (SH-12). Set in the child's copy of the environment only, never in Ben's own.
    command.environment.insert_or_assign(std::string(kActiveSessionEnvVar), std::string(kActiveSessionValue));
    return command;
}

} // namespace ben::shell
