#include "config.hpp"

#include "ben/ai.hpp"

// Built header-only, with errors returned rather than thrown (TOML_HEADER_ONLY=1 and
// TOML_EXCEPTIONS=0, set in CMakeLists.txt). Only this file includes toml++.
#include <toml++/toml.hpp>

#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <sstream>
#include <utility>
#include <vector>

namespace ben::app
{

namespace
{

constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";

std::error_code last_error()
{
    return {errno, std::generic_category()};
}

// Closes a POSIX file descriptor when destroyed.
class Descriptor
{
public:
    explicit Descriptor(int descriptor) : descriptor_(descriptor)
    {
    }
    Descriptor(const Descriptor&) = delete;
    Descriptor& operator=(const Descriptor&) = delete;
    ~Descriptor()
    {
        close();
    }

    [[nodiscard]] int get() const
    {
        return descriptor_;
    }

    // Closes now, and reports whether that succeeded. Not retried on EINTR: on Linux the
    // descriptor is closed even then.
    bool close()
    {
        const int descriptor = std::exchange(descriptor_, -1);
        return descriptor < 0 || ::close(descriptor) == 0;
    }

private:
    int descriptor_;
};

// The whole file, or nothing if it does not exist.
std::expected<std::optional<std::string>, std::error_code> read_file(const std::filesystem::path& path)
{
    Descriptor file(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (file.get() < 0)
    {
        if (errno == ENOENT)
        {
            return std::nullopt;
        }
        return std::unexpected(last_error());
    }
    std::string text;
    char buffer[4096];
    while (true)
    {
        const ssize_t count = ::read(file.get(), buffer, sizeof buffer);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0)
        {
            return std::unexpected(last_error());
        }
        if (count == 0)
        {
            return text;
        }
        text.append(buffer, static_cast<std::size_t>(count));
    }
}

bool write_all(int descriptor, std::string_view text)
{
    while (!text.empty())
    {
        const ssize_t count = ::write(descriptor, text.data(), text.size());
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0)
        {
            return false;
        }
        text.remove_prefix(static_cast<std::size_t>(count));
    }
    return true;
}

// Creates each missing directory in `directory`, readable only by the user (0700). Existing
// ones are left as they are.
std::expected<void, config_error::Io> create_private_directories(const std::filesystem::path& directory)
{
    std::filesystem::path partial;
    for (const std::filesystem::path& part : directory)
    {
        partial /= part;
        struct stat existing{};
        if (::stat(partial.c_str(), &existing) == 0)
        {
            continue;
        }
        if (::mkdir(partial.c_str(), 0700) != 0 && errno != EEXIST)
        {
            return std::unexpected(config_error::Io{.path = partial, .error = last_error()});
        }
    }
    return {};
}

// The byte where each line starts. toml++ counts lines from 1, and does not count a byte
// order mark as part of the first line.
std::vector<std::size_t> line_starts(std::string_view text)
{
    std::vector<std::size_t> starts{text.starts_with(kByteOrderMark) ? kByteOrderMark.size() : 0};
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == '\n')
        {
            starts.push_back(index + 1);
        }
    }
    return starts;
}

// The byte at a toml++ position. Columns count characters from 1, so the bytes of each
// character before it are skipped. toml++ has already checked that the text is UTF-8.
std::size_t byte_offset(std::string_view text, const std::vector<std::size_t>& starts, toml::source_position position)
{
    std::size_t offset = starts.at(position.line - 1);
    for (std::size_t column = 1; column < position.column && offset < text.size(); ++column)
    {
        ++offset;
        while (offset < text.size() && (static_cast<unsigned char>(text[offset]) & 0xC0) == 0x80)
        {
            ++offset;
        }
    }
    return offset;
}

// The name of the table of display settings, and of its one setting.
constexpr std::string_view kAppearanceTable = "appearance";
constexpr std::string_view kHintColorKey = "hint_color";
constexpr std::string_view kShelfFocusColorKey = "shelf_focus_color";

// The AI shelf's settings, which `ben set` does not write.
constexpr std::string_view kFocusShortcutKey = "focus-shortcut";
constexpr std::string_view kShelfDismissKey = "shelf-dismiss-key";
constexpr std::string_view kShelfHeightKey = "shelf-height";
constexpr std::string_view kConversationLimitKey = "conversation-limit";
// The other setting `ben set` does not write.
constexpr std::string_view kCommandInsertDelayKey = "command-insert-delay-ms";

// The value of a hexadecimal digit, if it is one.
std::optional<std::uint8_t> hex_digit(char digit)
{
    if (digit >= '0' && digit <= '9')
    {
        return static_cast<std::uint8_t>(digit - '0');
    }
    if (digit >= 'a' && digit <= 'f')
    {
        return static_cast<std::uint8_t>(digit - 'a' + 10);
    }
    if (digit >= 'A' && digit <= 'F')
    {
        return static_cast<std::uint8_t>(digit - 'A' + 10);
    }
    return std::nullopt;
}

// `#RRGGBB`, in either case, as a colour.
std::optional<ben::shell::Rgb> parse_hex_color(std::string_view text)
{
    constexpr std::size_t kLength = 7;
    if (text.size() != kLength || text.front() != '#')
    {
        return std::nullopt;
    }
    std::array<std::uint8_t, 3> channels{};
    for (std::size_t index = 0; index < channels.size(); ++index)
    {
        const std::optional<std::uint8_t> high = hex_digit(text[1 + (2 * index)]);
        const std::optional<std::uint8_t> low = hex_digit(text[2 + (2 * index)]);
        if (!high || !low)
        {
            return std::nullopt;
        }
        channels.at(index) = static_cast<std::uint8_t>((*high * 16) + *low);
    }
    return ben::shell::Rgb{.red = channels[0], .green = channels[1], .blue = channels[2]};
}

// The colours `[appearance]` may set.
struct Appearance
{
    std::optional<ben::shell::Rgb> hint_color{};
    std::optional<ben::shell::Rgb> shelf_focus_color{};
};

// The `[appearance]` table: `hint_color` and `shelf_focus_color`, each a quoted `#RRGGBB`.
std::expected<Appearance, std::string> parse_appearance(const toml::node& node)
{
    const toml::table* table = node.as_table();
    if (table == nullptr)
    {
        return std::unexpected(std::format("`{}` must be a table", kAppearanceTable));
    }
    Appearance appearance;
    for (auto&& [key, value] : *table)
    {
        if (key.str() != kHintColorKey && key.str() != kShelfFocusColorKey)
        {
            return std::unexpected(
                std::format(
                    "unknown setting `{}.{}`. Settings in [{}]: {}, {}", kAppearanceTable, key.str(), kAppearanceTable,
                    kHintColorKey, kShelfFocusColorKey));
        }
        const toml::value<std::string>* text = value.as_string();
        const std::optional<ben::shell::Rgb> color = text == nullptr ? std::nullopt : parse_hex_color(text->get());
        if (!color)
        {
            return std::unexpected(
                std::format("`{}.{}` must be a quoted colour such as \"#788A9B\"", kAppearanceTable, key.str()));
        }
        (key.str() == kHintColorKey ? appearance.hint_color : appearance.shelf_focus_color) = color;
    }
    return appearance;
}

// The command without the blanks around it.
std::string_view trimmed(std::string_view text)
{
    constexpr std::string_view kBlanks = " \t";
    const std::size_t begin = text.find_first_not_of(kBlanks);
    if (begin == std::string_view::npos)
    {
        return {};
    }
    return text.substr(begin, text.find_last_not_of(kBlanks) + 1 - begin);
}

// What an editor command must be to be saved: some text, one line of printable UTF-8, not very
// long, and one that splits into a program and arguments (Ben starts the program itself and gives no
// shell the text): `vim`, `code --wait`, `emacsclient -t`, `"/opt/my editor/bin/ed" -w`. The editor is
// looked for only when Review runs it, so one that is installed later is not refused here.
std::expected<void, std::string> check_review_editor(std::string_view value)
{
    const std::string_view command = trimmed(value);
    if (command.empty())
    {
        return std::unexpected("`review-editor` needs an editor command, such as `vim` or `code --wait`");
    }
    if (command.size() > kMaxReviewEditorBytes)
    {
        return std::unexpected(std::format("`review-editor` may be at most {} bytes", kMaxReviewEditorBytes));
    }
    if (!ben::ai::is_valid_utf8(command))
    {
        return std::unexpected("`review-editor` must be valid UTF-8");
    }
    const bool control = std::ranges::any_of(
        command,
        [](char character)
        {
            const auto byte = static_cast<unsigned char>(character);
            return byte < 0x20 || byte == 0x7f;
        });
    if (control)
    {
        return std::unexpected("`review-editor` must be one line, with no control characters");
    }
    // Ben starts the editor itself, so a command that cannot be split into words could never be run.
    if (const auto words = ben::shell::split_editor_command(command); !words)
    {
        return std::unexpected(std::format("`review-editor` is not a valid command: {}", words.error()));
    }
    return {};
}

// `text` as the inside of a TOML basic string. Only the backslash and the quote need escaping: no
// saved value holds a control character.
std::string toml_escaped(std::string_view text)
{
    std::string escaped;
    for (const char character : text)
    {
        if (character == '\\' || character == '"')
        {
            escaped += '\\';
        }
        escaped += character;
    }
    return escaped;
}

} // namespace

std::string_view name(Property property)
{
    switch (property)
    {
        case Property::Provider:
            return "provider";
        case Property::DefaultModel:
            return "default-model";
        case Property::AiShortcut:
            return "ai-shortcut";
        case Property::ReviewEditor:
            return "review-editor";
    }
    std::unreachable();
}

bool is_optional(Property property)
{
    return property == Property::ReviewEditor;
}

std::optional<Property> property_from_name(std::string_view text)
{
    for (Property property : kAllProperties)
    {
        if (name(property) == text)
        {
            return property;
        }
    }
    return std::nullopt;
}

std::expected<void, std::string> check(Property property, std::string_view value)
{
    switch (property)
    {
        case Property::Provider:
            if (value == "anthropic" || value == "local")
            {
                return {};
            }
            return std::unexpected("`provider` must be `anthropic` or `local`");
        case Property::DefaultModel:
            if (ben::ai::is_valid_model_id(value))
            {
                return {};
            }
            return std::unexpected("`default-model` may hold only letters, digits, `-`, `.` and `_`");
        case Property::AiShortcut:
            if (ben::shell::ai_shortcut_from_name(value))
            {
                return {};
            }
            return std::unexpected(std::format("`ai-shortcut` must be one of: {}", ben::shell::ai_shortcut_names()));
        case Property::ReviewEditor:
            return check_review_editor(value);
    }
    std::unreachable();
}

std::optional<std::string> normalized(Property property, std::string_view value)
{
    if (!check(property, value))
    {
        return std::nullopt;
    }
    if (property == Property::ReviewEditor)
    {
        return std::string(trimmed(value));
    }
    if (property != Property::AiShortcut)
    {
        return std::string(value);
    }
    std::ostringstream text;
    text << *ben::shell::ai_shortcut_from_name(value);
    return text.str();
}

std::optional<ben::shell::AiShortcut> ai_shortcut_from(std::string_view value)
{
    return ben::shell::ai_shortcut_from_name(value);
}

std::string property_names()
{
    std::string names;
    for (Property property : kAllProperties)
    {
        if (!names.empty())
        {
            names += ", ";
        }
        names += name(property);
    }
    return names;
}

std::string to_string(const ConfigError& error)
{
    if (std::holds_alternative<config_error::NoHome>(error))
    {
        return std::format("cannot find the home directory for {}/{}", kConfigDirectoryName, kConfigFileName);
    }
    if (const auto* io = std::get_if<config_error::Io>(&error))
    {
        // The system's message and the error number: `Permission denied (os error 13)`.
        return std::format("{}: {} (os error {})", io->path.string(), io->error.message(), io->error.value());
    }
    if (const auto* encoding = std::get_if<config_error::Encoding>(&error))
    {
        return std::format("{}: stream did not contain valid UTF-8", encoding->path.string());
    }
    if (const auto* syntax = std::get_if<config_error::Syntax>(&error))
    {
        return std::format("{} is not valid TOML: {}", syntax->path.string(), syntax->message);
    }
    if (const auto* invalid = std::get_if<config_error::Invalid>(&error))
    {
        return std::format("{}: {}", invalid->path.string(), invalid->message);
    }
    if (const auto* link = std::get_if<config_error::SymbolicLink>(&error))
    {
        return std::format(
            "{} is a symbolic link, and Ben does not save settings through links, so nothing was "
            "saved. Replace the link with the file it points to.",
            link->path.string());
    }
    return std::get<config_error::Value>(error).message;
}

std::expected<std::filesystem::path, ConfigError> default_config_path()
{
    if (const char* variable = std::getenv("XDG_CONFIG_HOME"))
    {
        const std::filesystem::path config_home(variable);
        if (config_home.is_absolute())
        {
            return config_home / kConfigDirectoryName / kConfigFileName;
        }
    }

    // `HOME` when it is set. An empty `HOME` is no home, never the password database: see
    // `default_config_path` in config.hpp.
    std::string home;
    if (const char* variable = std::getenv("HOME"))
    {
        home = variable;
    }
    else
    {
        passwd entry{};
        passwd* found = nullptr;
        std::vector<char> buffer(16 * 1024);
        if (::getpwuid_r(::getuid(), &entry, buffer.data(), buffer.size(), &found) == 0 && found != nullptr &&
            found->pw_dir != nullptr)
        {
            home = found->pw_dir;
        }
    }
    if (home.empty())
    {
        return std::unexpected(config_error::NoHome{});
    }
    return std::filesystem::path(home) / ".config" / kConfigDirectoryName / kConfigFileName;
}

std::expected<ConfigFile, ConfigError> ConfigFile::load(const std::filesystem::path& path)
{
    return read(path, std::nullopt);
}

std::expected<ConfigFile, ConfigError> ConfigFile::load_to_replace(const std::filesystem::path& path, Property property)
{
    return read(path, property);
}

std::expected<ConfigFile, ConfigError> ConfigFile::read(
    const std::filesystem::path& path,
    std::optional<Property> replacing)
{
    std::expected<std::optional<std::string>, std::error_code> text = read_file(path);
    if (!text)
    {
        return std::unexpected(config_error::Io{.path = path, .error = text.error()});
    }
    if (!*text)
    {
        return parse(path, std::string());
    }
    // Checked before TOML: a file that is not UTF-8 is a read error, not a syntax error.
    if (!ben::ai::is_valid_utf8(**text))
    {
        return std::unexpected(config_error::Encoding{.path = path});
    }
    std::expected<ConfigFile, ConfigError> file = parse(path, std::move(**text), replacing);
    if (file)
    {
        file->exists_ = true;
    }
    return file;
}

std::expected<ConfigFile, ConfigError> ConfigFile::parse(
    const std::filesystem::path& path,
    std::string text,
    std::optional<Property> replacing)
{
    toml::parse_result result = toml::parse(text, path.string());
    if (!result)
    {
        const toml::parse_error& error = result.error();
        return std::unexpected(
            config_error::Syntax{
                .path = path,
                .message = std::format(
                    "TOML parse error at line {}, column {}: {}", error.source().begin.line,
                    error.source().begin.column, error.description()),
            });
    }

    // In the order they are written, so the first problem in the file is reported; a
    // `toml::table` is sorted by key.
    struct Entry
    {
        std::string_view key;
        const toml::node* node;
        toml::source_position position;
    };
    std::vector<Entry> entries;
    for (auto&& [key, node] : result.table())
    {
        entries.push_back({.key = key.str(), .node = &node, .position = key.source().begin});
    }
    std::ranges::sort(
        entries, {},
        [](const Entry& entry)
        {
            return std::pair(entry.position.line, entry.position.column);
        });

    const auto invalid = [&path](std::string message)
    {
        return std::unexpected(config_error::Invalid{.path = path, .message = std::move(message)});
    };
    ConfigFile file;
    const std::vector<std::size_t> starts = line_starts(text);
    const auto end_of = [&text, &starts](const toml::node& node)
    {
        return byte_offset(text, starts, node.source().end);
    };
    for (const Entry& entry : entries)
    {
        if (entry.key == "api-key")
        {
            return invalid("API keys are never stored in this file; remove `api-key`");
        }
        // A table, not a top-level setting: it has no place in `settings_`, so a new
        // top-level setting is never put after it.
        if (entry.key == kAppearanceTable)
        {
            std::expected<Appearance, std::string> appearance = parse_appearance(*entry.node);
            if (!appearance)
            {
                return invalid(std::move(appearance.error()));
            }
            file.hint_color_ = appearance->hint_color;
            file.shelf_focus_color_ = appearance->shelf_focus_color;
            continue;
        }
        if (entry.key == kFocusShortcutKey)
        {
            const toml::value<std::string>* value = entry.node->as_string();
            const std::optional<ben::shell::AiShortcut> shortcut =
                value == nullptr ? std::nullopt : ben::shell::ai_shortcut_from_name(value->get());
            if (!shortcut || !ben::shell::is_focus_shortcut(*shortcut))
            {
                return invalid(std::format("`{}` must be one of: F2, F3, F4, F7, F8, F9, Ctrl+^", entry.key));
            }
            file.focus_shortcut_ = shortcut;
            file.unsettable_end_ = std::max(file.unsettable_end_, end_of(*entry.node));
            continue;
        }
        if (entry.key == kShelfDismissKey)
        {
            const toml::value<std::string>* value = entry.node->as_string();
            if (value == nullptr || value->get().size() != 1 || value->get().front() < 'a' ||
                value->get().front() > 'z')
            {
                return invalid(std::format("`{}` must be one lowercase letter, \"a\" to \"z\"", entry.key));
            }
            file.shelf_dismiss_key_ = value->get().front();
            file.unsettable_end_ = std::max(file.unsettable_end_, end_of(*entry.node));
            continue;
        }
        if (entry.key == kShelfHeightKey)
        {
            const toml::value<std::int64_t>* value = entry.node->as_integer();
            if (value == nullptr || value->get() < ben::shell::kMinShelfRows ||
                value->get() > std::numeric_limits<std::uint16_t>::max())
            {
                return invalid(
                    std::format(
                        "`{}` must be a whole number of rows, at least {}", entry.key, ben::shell::kMinShelfRows));
            }
            file.shelf_height_ = static_cast<std::uint16_t>(value->get());
            file.unsettable_end_ = std::max(file.unsettable_end_, end_of(*entry.node));
            continue;
        }
        if (entry.key == kConversationLimitKey)
        {
            const toml::value<std::int64_t>* value = entry.node->as_integer();
            if (value == nullptr || value->get() < 1 ||
                value->get() > static_cast<std::int64_t>(ben::shell::kMaxConversationLimit))
            {
                return invalid(
                    std::format(
                        "`{}` must be a whole number from 1 to {}", entry.key, ben::shell::kMaxConversationLimit));
            }
            file.conversation_limit_ = static_cast<std::size_t>(value->get());
            file.unsettable_end_ = std::max(file.unsettable_end_, end_of(*entry.node));
            continue;
        }
        if (entry.key == kCommandInsertDelayKey)
        {
            const toml::value<std::int64_t>* value = entry.node->as_integer();
            if (value == nullptr || value->get() < 0 || value->get() > ben::shell::kMaxCommandInsertDelay.count())
            {
                return invalid(
                    std::format(
                        "`{}` must be a whole number of milliseconds from 0 to {}", entry.key,
                        ben::shell::kMaxCommandInsertDelay.count()));
            }
            file.command_insert_delay_ = std::chrono::milliseconds(value->get());
            file.unsettable_end_ = std::max(file.unsettable_end_, end_of(*entry.node));
            continue;
        }
        const std::optional<Property> property = property_from_name(entry.key);
        if (!property)
        {
            return invalid(std::format("unknown setting `{}`. Settings: {}", entry.key, property_names()));
        }
        const std::size_t begin = byte_offset(text, starts, entry.node->source().begin);
        const std::size_t end = byte_offset(text, starts, entry.node->source().end);
        const toml::value<std::string>* value = entry.node->as_string();
        std::expected<void, std::string> valid =
            value == nullptr ? std::unexpected(std::format("`{}` must be a quoted string", entry.key))
                             : check(*property, value->get());
        if (!valid && property == replacing && entry.node->is_value())
        {
            // About to be replaced: kept, as written, so `set` can put the new value there.
            // Only a single value, such as a string or a number: a table or an array spans
            // more than the text a new value would replace.
            file.settings_.at(std::to_underlying(*property)) =
                Setting{.value = text.substr(begin, end - begin), .begin = begin, .end = end, .valid = false};
            continue;
        }
        if (!valid)
        {
            // The launch refuses the file; `set` is how the value is repaired.
            return invalid(std::format("{}. Run `ben set {}` to replace it", valid.error(), entry.key));
        }
        file.settings_.at(std::to_underlying(*property)) = Setting{
            .value = *normalized(*property, value->get()),
            .begin = begin,
            .end = end,
        };
    }
    // A focus shortcut the file names must not be the AI shortcut. The default may meet it:
    // the shelf is then unavailable, and Bash's setup says so.
    const std::optional<Setting>& ai = file.settings_.at(std::to_underlying(Property::AiShortcut));
    if (file.focus_shortcut_ && replacing != Property::AiShortcut && ai && ai->valid &&
        ben::shell::ai_shortcut_from_name(ai->value) == file.focus_shortcut_)
    {
        return invalid(
            std::format(
                "`{}` and `ai-shortcut` are both {}, and must differ. Change `{}` in the file, or run `ben set "
                "ai-shortcut`",
                kFocusShortcutKey, ai->value, kFocusShortcutKey));
    }
    file.path_ = path;
    file.text_ = std::move(text);
    return file;
}

std::optional<std::string_view> ConfigFile::get(Property property) const
{
    const std::optional<Setting>& setting = settings_.at(std::to_underlying(property));
    if (!setting || !setting->valid)
    {
        return std::nullopt;
    }
    return setting->value;
}

std::optional<std::string_view> ConfigFile::invalid_value(Property property) const
{
    const std::optional<Setting>& setting = settings_.at(std::to_underlying(property));
    if (!setting || setting->valid)
    {
        return std::nullopt;
    }
    return setting->value;
}

std::expected<void, ConfigError> ConfigFile::set(Property property, std::string_view value)
{
    if (auto valid = check(property, value); !valid)
    {
        return std::unexpected(config_error::Value{.message = valid.error()});
    }
    // Checked again as a whole file, so a save can never write one that will not load.
    std::expected<ConfigFile, ConfigError> updated = parse(path_, edited(property, *normalized(property, value)));
    if (!updated)
    {
        return std::unexpected(updated.error());
    }
    // A new file always names the AI shortcut (D-39).
    if (!exists_ && !updated->get(Property::AiShortcut))
    {
        updated = parse(path_, updated->edited(Property::AiShortcut, kDefaultAiShortcut));
        if (!updated)
        {
            return std::unexpected(updated.error());
        }
    }
    if (auto saved = save(updated->text_); !saved)
    {
        return saved;
    }
    *this = std::move(*updated);
    exists_ = true;
    return {};
}

std::expected<void, ConfigError> ConfigFile::clear(Property property)
{
    if (!is_optional(property))
    {
        return std::unexpected(
            config_error::Value{
                .message = std::format(
                    "`{}` is required, so it cannot be cleared. Run `ben set {}`", name(property), name(property))});
    }
    const std::optional<Setting>& setting = settings_.at(std::to_underlying(property));
    if (!setting)
    {
        return {};
    }
    // The whole line, key and any comment after the value included.
    std::string text = text_;
    const std::size_t previous_newline = text.rfind('\n', setting->begin);
    std::size_t begin = previous_newline == std::string::npos ? 0 : previous_newline + 1;
    if (begin == 0 && text.starts_with(kByteOrderMark))
    {
        begin = kByteOrderMark.size();
    }
    const std::size_t next_newline = text.find('\n', setting->end);
    text.erase(begin, next_newline == std::string::npos ? std::string::npos : next_newline + 1 - begin);
    // Checked again as a whole file, so a save can never write one that will not load.
    std::expected<ConfigFile, ConfigError> updated = parse(path_, std::move(text));
    if (!updated)
    {
        return std::unexpected(updated.error());
    }
    if (auto saved = save(updated->text_); !saved)
    {
        return saved;
    }
    *this = std::move(*updated);
    exists_ = true;
    return {};
}

std::string ConfigFile::edited(Property property, std::string_view value) const
{
    // Lines end as the file's first line does.
    const std::size_t first_newline = text_.find('\n');
    const std::string_view line_ending =
        first_newline != std::string::npos && first_newline > 0 && text_[first_newline - 1] == '\r' ? "\r\n" : "\n";

    // Where the line of the last setting ends, or the start of the file if there is none.
    // A save ends that line with a newline if the file did not.
    std::string text = text_;
    std::size_t after_last = text.starts_with(kByteOrderMark) ? kByteOrderMark.size() : 0;
    const auto after_line_of = [&text, &after_last](std::size_t end)
    {
        if (end > after_last)
        {
            const std::size_t newline = text.find('\n', end);
            after_last = newline == std::string::npos ? text.size() : newline + 1;
        }
    };
    for (const std::optional<Setting>& setting : settings_)
    {
        if (setting)
        {
            after_line_of(setting->end);
        }
    }
    after_line_of(unsettable_end_);
    if (after_last == text.size() && after_last > 0 && !text.ends_with('\n') && !text.ends_with(kByteOrderMark))
    {
        text += line_ending;
        after_last = text.size();
    }

    // Every setting but `review-editor` holds only letters, digits and `-._+`, which need no escaping.
    const std::string quoted = std::format("\"{}\"", toml_escaped(value));
    if (const std::optional<Setting>& setting = settings_.at(std::to_underlying(property)))
    {
        text.replace(setting->begin, setting->end - setting->begin, quoted);
        return text;
    }
    // A new setting: on the line after the last setting.
    text.insert(after_last, std::format("{} = {}{}", name(property), quoted, line_ending));
    return text;
}

std::expected<void, ConfigError> ConfigFile::save(const std::string& text) const
{
    const auto io_error = [this]
    {
        return std::unexpected(config_error::Io{.path = path_, .error = last_error()});
    };

    if (path_.has_parent_path())
    {
        if (auto created = create_private_directories(path_.parent_path()); !created)
        {
            return std::unexpected(created.error());
        }
    }

    // `lstat`, so a link is seen as a link. If one appears after this check, `rename`
    // replaces the link itself, and still writes nowhere else.
    struct stat existing{};
    if (::lstat(path_.c_str(), &existing) == 0)
    {
        if (S_ISLNK(existing.st_mode))
        {
            return std::unexpected(config_error::SymbolicLink{.path = path_});
        }
    }
    else if (errno != ENOENT)
    {
        return io_error();
    }

    // Created exclusively, with a name no other file has. Readable and writable only by the
    // user (0600), whatever the umask, and whatever the old file allowed.
    std::string temporary = path_.string() + ".XXXXXX.tmp";
    Descriptor file(::mkostemps(temporary.data(), 4, O_CLOEXEC));
    if (file.get() < 0)
    {
        return io_error();
    }
    // Removes the temporary file unless it was renamed into place.
    struct Remover
    {
        const std::string& path;
        bool renamed = false;
        ~Remover()
        {
            if (!renamed)
            {
                ::unlink(path.c_str());
            }
        }
    } remover{.path = temporary};

    if (!write_all(file.get(), text) || ::fchmod(file.get(), 0600) != 0 || ::fsync(file.get()) != 0 || !file.close())
    {
        return io_error();
    }
    if (::rename(temporary.c_str(), path_.c_str()) != 0)
    {
        return io_error();
    }
    remover.renamed = true;

    // Syncs the directory, so the rename itself survives a crash. The new file is already
    // in place, so a failure here is reported but nothing is undone.
    const std::filesystem::path directory = path_.has_parent_path() ? path_.parent_path() : ".";
    Descriptor folder(::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (folder.get() < 0 || ::fsync(folder.get()) != 0)
    {
        return io_error();
    }
    return {};
}

} // namespace ben::app
