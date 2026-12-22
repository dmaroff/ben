#include "cli.hpp"

#include "ben/fingerprint.hpp"
#include "ben/shell/fingerprint.hpp"
#include "ben/shell/run.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <istream>
#include <ostream>
#include <utility>

namespace ben::app
{
namespace
{

// A visitor made of several lambdas, one per alternative: `std::visit` calls the one that
// matches. C++20 deduces its template arguments from the lambdas, with no deduction guide.
template <class... Lambdas> struct Overloaded : Lambdas...
{
    using Lambdas::operator()...;
};

// The property names, for messages. Unlike `property_names()`, it includes `api-key`,
// which is not kept in the settings file.
constexpr std::string_view kPropertyNames = "provider, default-model, ai-shortcut, review-editor, api-key";

constexpr std::string_view kNotSet = "<Not Set>";
constexpr std::string_view kCancelled = "cancelled; nothing was saved.";

std::expected<Property, std::string> property(std::string_view name)
{
    std::optional<Property> found = property_from_name(name);
    if (!found)
    {
        return std::unexpected(std::format("unknown property `{}`. Properties: {}", name, kPropertyNames));
    }
    return *found;
}

// `<Set> (ends in a7K2)`, or only `<Set>` when the key has four characters or fewer, so the
// ending would be the whole key. The ending is also left out unless it is printable ASCII:
// a key saved by another program must not put control characters on the screen.
std::string describe_key(const ben::ai::ApiKey& key)
{
    const std::string& secret = key.secret();
    // The key is valid UTF-8, so each byte that is not a continuation byte starts a character.
    auto characters = std::ranges::count_if(
        secret,
        [](char byte)
        {
            return (static_cast<unsigned char>(byte) & 0xC0) != 0x80;
        });
    if (characters <= 4)
    {
        return "<Set>";
    }
    // Four printable ASCII bytes are four characters; anything else at the end is not shown.
    std::string_view ending = std::string_view(secret).substr(secret.size() - 4);
    bool printable = std::ranges::all_of(
        ending,
        [](char byte)
        {
            return byte >= '!' && byte <= '~';
        });
    if (!printable)
    {
        return "<Set>";
    }
    return std::format("<Set> (ends in {})", ending);
}

// Saves `value`, or the value the user types. The file is checked before asking, so a
// broken file is reported before anything is typed; an invalid saved value of `property`
// is not a broken file here, as this replaces it.
std::expected<void, ConfigError> set(
    Property property,
    const std::optional<std::string>& value,
    const std::filesystem::path& path,
    std::istream& input,
    std::ostream& output)
{
    std::expected<ConfigFile, ConfigError> file = ConfigFile::load_to_replace(path, property);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    std::string typed;
    if (!value)
    {
        output << name(property) << ": " << std::flush;
        std::string line;
        // A line that is not UTF-8 is a failed read.
        bool read = static_cast<bool>(std::getline(input, line)) && ben::ai::is_valid_utf8(line);
        if (!read || ben::ai::trim(line).empty())
        {
            return std::unexpected(config_error::Value{.message = "no value was given; nothing was saved"});
        }
        typed = ben::ai::trim(line);
    }
    std::expected<void, ConfigError> saved = file->set(property, value ? *value : typed);
    if (!saved)
    {
        return saved;
    }
    output << "Saved " << name(property) << " in " << path.string() << ".\n";
    return {};
}

// Removes the saved value of an optional setting. A saved value that is invalid is removed too, as that
// is how it is repaired; a setting that is not saved is reported and nothing is written.
std::expected<void, ConfigError> clear(Property property, const std::filesystem::path& path, std::ostream& output)
{
    std::expected<ConfigFile, ConfigError> file = ConfigFile::load_to_replace(path, property);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    const bool saved = file->get(property) || file->invalid_value(property);
    if (std::expected<void, ConfigError> cleared = file->clear(property); !cleared)
    {
        return cleared;
    }
    if (saved)
    {
        output << "Cleared " << name(property) << " in " << path.string() << ".\n";
    }
    else
    {
        output << name(property) << " was not set; nothing was changed.\n";
    }
    return {};
}

// A value from the settings file, as TOML text, for a menu's title: control characters,
// which a multi-line string may hold, become `?`, and a long value is cut short.
std::string shown_value(std::string_view text)
{
    constexpr std::size_t kMaxShown = 40;
    std::size_t length = std::min(text.size(), kMaxShown);
    // Not inside a UTF-8 character.
    while (length < text.size() && length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80)
    {
        --length;
    }
    std::string shown;
    for (const char character : text.substr(0, length))
    {
        const auto byte = static_cast<unsigned char>(character);
        shown.push_back(byte < 0x20 || byte == 0x7f ? '?' : character);
    }
    if (length < text.size())
    {
        shown += "...";
    }
    return shown;
}

} // namespace

std::expected<Command, std::string> parse(const std::vector<std::string>& arguments)
{
    if (!std::ranges::all_of(
            arguments,
            [](const std::string& argument)
            {
                return ben::ai::is_valid_utf8(argument);
            }))
    {
        return std::unexpected("arguments must be valid UTF-8");
    }
    std::size_t count = arguments.size();
    std::string_view first = count > 0 ? std::string_view(arguments[0]) : std::string_view();
    bool get_or_set = first == "get" || first == "set" || first == "unset";

    if (count == 0)
    {
        return command::Launch{};
    }
    if (count == 1 && (first == "--help" || first == "-h"))
    {
        return command::Help{};
    }
    if (count == 1 && first == "fingerprint")
    {
        return command::Fingerprint{};
    }
    if (count == 1 && get_or_set)
    {
        return std::unexpected(std::format("a property is needed. Properties: {}", kPropertyNames));
    }
    if (!get_or_set || count > 3 || (first != "set" && count == 3))
    {
        return std::unexpected("unexpected arguments");
    }

    const std::string& name = arguments[1];
    if (first == "unset")
    {
        if (name == "api-key")
        {
            return std::unexpected("`api-key` is kept in the credential store, and `ben unset` does not remove it");
        }
        std::expected<Property, std::string> optional = property(name);
        if (!optional)
        {
            return std::unexpected(optional.error());
        }
        return command::Unset{.property = *optional};
    }
    if (name == "api-key")
    {
        if (first == "get")
        {
            return command::GetApiKey{};
        }
        if (count == 2)
        {
            return command::SetApiKey{};
        }
        // The value is never repeated in the message.
        return std::unexpected(
            "`api-key` is not accepted on the command line, where your shell history would keep "
            "it. Run `ben set api-key` and type it at the prompt");
    }
    std::expected<Property, std::string> found = property(name);
    if (!found)
    {
        return std::unexpected(found.error());
    }
    if (first == "get")
    {
        return command::Get{.property = *found};
    }
    if (count == 2)
    {
        return command::Set{.property = *found, .value = std::nullopt};
    }
    return command::Set{.property = *found, .value = arguments[2]};
}

std::expected<ben::shell::ChatSettings, std::vector<std::string>> launch_settings(
    const std::expected<std::filesystem::path, ConfigError>& path,
    const KeyStore& store)
{
    if (!path)
    {
        return std::unexpected(std::vector{to_string(path.error())});
    }
    std::expected<ConfigFile, ConfigError> file = ConfigFile::load(*path);
    if (!file)
    {
        return std::unexpected(std::vector{to_string(file.error())});
    }

    std::vector<std::string> problems;
    const std::optional<std::string_view> provider = file->get(Property::Provider);
    if (!provider)
    {
        problems.emplace_back(kProviderNotSet);
    }
    // The local stand-in sends nothing, so it needs no key, and the store is not read.
    const bool local = provider == "local";
    std::optional<ben::ai::ApiKey> key;
    if (provider == "anthropic")
    {
        std::expected<std::optional<ben::ai::ApiKey>, StoreError> api_key = store.get();
        if (!api_key)
        {
            // Its own message: an unreachable store is not a missing key.
            problems.push_back(to_string(api_key.error()));
        }
        else if (!api_key->has_value())
        {
            problems.emplace_back(kKeyNotSet);
        }
        else
        {
            key = std::move(*api_key);
        }
    }
    std::optional<std::string_view> model = file->get(Property::DefaultModel);
    if (!model)
    {
        problems.emplace_back(kModelNotSet);
    }
    const std::optional<std::string_view> shortcut = file->get(Property::AiShortcut);
    if (!shortcut)
    {
        problems.push_back(missing_ai_shortcut(*path));
    }
    if (!problems.empty())
    {
        return std::unexpected(std::move(problems));
    }

    return ben::shell::ChatSettings{
        .provider = local ? ben::shell::ChatProvider::Local : ben::shell::ChatProvider::Anthropic,
        .model = std::string(*model),
        .api_key = std::move(key),
        .hint_color = file->hint_color().value_or(ben::shell::kDefaultHintColor),
        // Checked when the file was read.
        .ai_shortcut = *ai_shortcut_from(*shortcut),
        .shelf_focus_color = file->shelf_focus_color().value_or(ben::shell::kDefaultShelfFocusColor),
        .focus_shortcut = file->focus_shortcut().value_or(ben::shell::kDefaultFocusShortcut),
        .shelf_dismiss_key = file->shelf_dismiss_key().value_or(ben::shell::kDefaultShelfDismissKey),
        .shelf_height = file->shelf_height().value_or(ben::shell::kDefaultShelfRows),
        .conversation_limit = file->conversation_limit().value_or(ben::shell::kDefaultConversationLimit),
        .command_insert_delay = file->command_insert_delay().value_or(ben::shell::kDefaultCommandInsertDelay),
        .review_editor = file->get(Property::ReviewEditor)
                             .transform(
                                 [](std::string_view editor)
                                 {
                                     return std::string(editor);
                                 }),
    };
}

bool inside_ben_session(std::optional<std::string_view> marker)
{
    return marker == ben::shell::kActiveSessionValue;
}

std::string missing_ai_shortcut(const std::filesystem::path& path)
{
    return std::format(
        "{}: the required setting `{}` is missing.\nRun `ben set {} {}` to add it.", path.string(),
        name(Property::AiShortcut), name(Property::AiShortcut), kDefaultAiShortcut);
}

int launch(
    const std::expected<std::filesystem::path, ConfigError>& path,
    const KeyStore& store,
    const ShellStarter& start_shell,
    std::ostream& errors)
{
    std::expected<ben::shell::ChatSettings, std::vector<std::string>> settings = launch_settings(path, store);
    if (!settings)
    {
        for (const std::string& problem : settings.error())
        {
            errors << "ben: " << problem << '\n';
        }
        return kExitError;
    }
    return start_session(*settings, start_shell, errors);
}

int start_session(const ben::shell::ChatSettings& settings, const ShellStarter& start_shell, std::ostream& errors)
{
    const std::expected<void, std::string> result = start_shell(settings);
    if (!result)
    {
        errors << "ben: " << result.error() << '\n';
        return kExitError;
    }
    return 0;
}

int show_fingerprint(std::ostream& output)
{
    // The same formatter a request uses, so what is shown is what would be sent.
    output << ben::ai::format_fingerprint(ben::ai::MachineFingerprint(ben::shell::collect_platform_facts()));
    output.flush();
    return output ? 0 : kExitError;
}

int get_api_key(const KeyStore& store, std::ostream& output, std::ostream& errors)
{
    std::expected<std::optional<ben::ai::ApiKey>, StoreError> key = store.get();
    if (!key)
    {
        errors << "ben: " << to_string(key.error()) << '\n';
        return kExitError;
    }
    if (!key->has_value())
    {
        output << kNotSet << '\n';
    }
    else
    {
        output << describe_key(**key) << '\n';
    }
    return 0;
}

int set_api_key(KeyStore& store, const KeyReader& read_key, std::ostream& output, std::ostream& errors)
{
    auto fail = [&errors](std::string_view message, int status)
    {
        errors << "ben: " << message << '\n';
        return status;
    };
    if (std::expected<std::optional<ben::ai::ApiKey>, StoreError> saved = store.get(); !saved)
    {
        return fail(to_string(saved.error()), kExitError);
    }
    std::expected<Outcome, std::string> outcome = read_key();
    if (!outcome)
    {
        return fail(outcome.error(), kExitError);
    }
    if (std::holds_alternative<outcome::Cancelled>(*outcome))
    {
        return fail(kCancelled, kExitError);
    }
    if (const auto* signalled = std::get_if<outcome::Signalled>(&*outcome))
    {
        return fail(kCancelled, 128 + signalled->signal);
    }
    std::optional<ben::ai::ApiKey> key = ben::ai::ApiKey::create(std::get<outcome::Entered>(std::move(*outcome)).text);
    if (!key)
    {
        return fail("no key was given; nothing was saved.", kExitError);
    }
    if (std::expected<void, StoreError> stored = store.set(*key); !stored)
    {
        return fail(to_string(stored.error()), kExitError);
    }
    output << "Saved the API key in the OS credential store.\n";
    return 0;
}

std::string use_default_shortcut_label()
{
    return std::format("Use default ({})", ben::shell::ai_shortcut_key(ben::shell::kDefaultAiShortcut).name);
}

int choose_ai_shortcut(
    const std::filesystem::path& path,
    const MenuChooser& choose,
    std::ostream& output,
    std::ostream& errors)
{
    // A saved shortcut that is no longer supported is what this repairs, so it is no error.
    std::expected<ConfigFile, ConfigError> file = ConfigFile::load_to_replace(path, Property::AiShortcut);
    if (!file)
    {
        errors << "ben: " << to_string(file.error()) << '\n';
        return kExitError;
    }
    const std::optional<ben::shell::AiShortcut> current = file->get(Property::AiShortcut).and_then(ai_shortcut_from);
    std::string current_name = current ? std::string(ben::shell::ai_shortcut_key(*current).name) : std::string(kNotSet);
    if (const std::optional<std::string_view> unsupported = file->invalid_value(Property::AiShortcut))
    {
        current_name = std::format("{}, not supported", shown_value(*unsupported));
    }
    const std::string title = std::format("AI shortcut (currently {})", current_name);

    std::vector<std::string> names;
    std::size_t highlighted = 0;
    for (const ben::shell::AiShortcutKey& key : ben::shell::kAiShortcuts)
    {
        if (current == key.shortcut)
        {
            highlighted = names.size();
            names.push_back(std::format("{} (current)", key.name));
        }
        else
        {
            names.emplace_back(key.name);
        }
    }

    // The menu's outcome other than a choice: nothing is saved.
    auto stopped = [&errors](const MenuResult& result)
    {
        errors << "ben: " << kCancelled << '\n';
        const auto* signalled = std::get_if<menu_result::Signalled>(&result);
        return signalled != nullptr ? 128 + signalled->signal : kExitError;
    };

    std::size_t first_choice = 0;
    std::optional<ben::shell::AiShortcut> chosen;
    while (!chosen)
    {
        std::expected<MenuResult, std::string> first = choose(
            title, {use_default_shortcut_label(), std::string(kChooseAnotherShortcut)}, first_choice,
            EscapeLabel::Cancel);
        if (!first)
        {
            errors << "ben: " << first.error() << '\n';
            return kExitError;
        }
        const auto* first_chosen = std::get_if<menu_result::Chosen>(&*first);
        if (first_chosen == nullptr)
        {
            return stopped(*first);
        }
        if (first_chosen->index == 0)
        {
            chosen = ben::shell::kDefaultAiShortcut;
            break;
        }
        std::expected<MenuResult, std::string> second = choose(title, names, highlighted, EscapeLabel::Back);
        if (!second)
        {
            errors << "ben: " << second.error() << '\n';
            return kExitError;
        }
        if (const auto* second_chosen = std::get_if<menu_result::Chosen>(&*second))
        {
            chosen = ben::shell::kAiShortcuts.at(second_chosen->index).shortcut;
        }
        else if (std::holds_alternative<menu_result::Back>(*second))
        {
            // Esc: back to the first menu, at the choice that led here.
            first_choice = 1;
        }
        else
        {
            return stopped(*second);
        }
    }

    if (std::expected<void, ConfigError> saved =
            file->set(Property::AiShortcut, ben::shell::ai_shortcut_key(*chosen).name);
        !saved)
    {
        errors << "ben: " << to_string(saved.error()) << '\n';
        return kExitError;
    }
    output << "Saved " << name(Property::AiShortcut) << " in " << path.string()
           << ". It applies to Ben sessions started from now on.\n";
    return 0;
}

int configure(
    const Command& command,
    const std::filesystem::path& path,
    std::istream& input,
    std::ostream& output,
    std::ostream& errors)
{
    using Result = std::expected<void, ConfigError>;
    // Every command is listed, so a new one must be handled here before this compiles.
    const Result result = std::visit(
        Overloaded{
            [&](const command::Get& get) -> Result
            {
                return ConfigFile::load(path).transform(
                    [&](const ConfigFile& file)
                    {
                        output << file.get(get.property).value_or(kNotSet) << '\n';
                    });
            },
            [&](const command::Set& set_command) -> Result
            {
                return set(set_command.property, set_command.value, path, input, output);
            },
            [&](const command::Unset& unset_command) -> Result
            {
                return clear(unset_command.property, path, output);
            },
            // The caller's commands: nothing to do here.
            [](const command::Launch&) -> Result
            {
                return {};
            },
            [](const command::Help&) -> Result
            {
                return {};
            },
            [](const command::Fingerprint&) -> Result
            {
                return {};
            },
            [](const command::GetApiKey&) -> Result
            {
                return {};
            },
            [](const command::SetApiKey&) -> Result
            {
                return {};
            },
        },
        command);
    if (!result)
    {
        errors << "ben: " << to_string(result.error()) << '\n';
        return kExitError;
    }
    return 0;
}

} // namespace ben::app
