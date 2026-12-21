// The user's settings file, `$XDG_CONFIG_HOME/ben/settings.toml`, by default
// `~/.config/ben/settings.toml` (ARCHITECTURE.md, "Configuration"). Private to the `ben`
// program.
//
// It is TOML, read only as data (CFG-4). Each setting is a top-level string named after
// its property: `provider = "anthropic"`, `default-model = "claude-haiku-5-5"`,
// `ai-shortcut = "Ctrl+]"`. Whether a setting is required is the launch's concern
// (cli.hpp, D-39); here every one may be missing. The optional `review-editor = "code --wait"` is
// the command that Review opens the prepared context in (D-75): printable text of at most
// `kMaxReviewEditorBytes`, set with `ben set` and removed with `ben unset`. Whether the command
// exists is found out only when Review runs it. The optional `[appearance]` table holds
// `hint_color = "#788A9B"`, the colour of Ben's prompt mark, as `#` and six hexadecimal
// digits (CFG-9). The optional top-level `focus-shortcut`, `shelf-dismiss-key` and
// `shelf-height`, the AI shelf's (CFG-11 to CFG-13), and `command-insert-delay-ms` (CFG-15) are
// read but not set by `ben set`. A file
// that is not valid TOML, or holds an unknown key, a value of the wrong type or an invalid
// value, is reported as an error, and `set` then leaves it untouched (CFG-8). The one
// exception is the value `set` is asked to replace: it may be invalid, such as a shortcut
// that is no longer supported, so the setting can be repaired with `ben set` without
// editing the file by hand (`load_to_replace`). API keys never belong in it (CFG-5).
//
// A file that does not exist yet is created by the first `set`, with
// `ai-shortcut = "Ctrl+]"` written into it besides the value saved (D-39). An existing
// file never gains a setting it was not asked to save.
//
// `set` changes only the text of one value and keeps the rest of the file as written:
// comments, spacing and line endings. A new setting goes on the line after the last
// top-level one, or at the start of the file, so never inside a table such as
// `[appearance]`.
// The edited text is checked like a loaded file before it is saved. The save writes a new
// file next to the old one, readable and writable only by the user (`0600`), renames it
// over the old one, so an interrupted save never leaves half a file, and syncs the
// directory, so the rename survives a crash. Missing directories on the way to the file are
// created first, readable only by the user (`0700`).
//
// A symbolic link is read through, but never saved through: `set` refuses it, so a save
// never replaces a link or writes to a file somewhere else.

#pragma once

#include "ben/shell/chat_settings.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace ben::app
{

// The file's directory in the configuration directory, and its name there.
inline constexpr std::string_view kConfigDirectoryName = "ben";
inline constexpr std::string_view kConfigFileName = "settings.toml";

// A setting saved in the file.
enum class Property
{
    // Who answers in Chat: `anthropic`, or `local`, the stand-in for testing.
    Provider,
    // The Anthropic model ID.
    DefaultModel,
    // The key that sends the Bash line for command generation: one of `ben::shell::kAiShortcuts`.
    AiShortcut,
    // The editor command Review opens the prepared context in (D-75). Optional: with none, Review
    // uses `$VISUAL`, `$EDITOR`, `nano` or `vi`.
    ReviewEditor,
};

inline constexpr std::array kAllProperties = {
    Property::Provider, Property::DefaultModel, Property::AiShortcut, Property::ReviewEditor};

// The longest `review-editor` command, in bytes.
inline constexpr std::size_t kMaxReviewEditorBytes = 1024;

// Whether a launch needs `property` (D-39). An optional one may be absent, and `clear` may remove it.
[[nodiscard]] bool is_optional(Property property);

// The value written into a new settings file for `ai-shortcut`.
inline constexpr std::string_view kDefaultAiShortcut = ben::shell::ai_shortcut_key(ben::shell::kDefaultAiShortcut).name;

// The property's name, on the command line and in the file.
[[nodiscard]] std::string_view name(Property property);

[[nodiscard]] std::optional<Property> property_from_name(std::string_view name);

// Why `value` cannot be saved, if it cannot.
[[nodiscard]] std::expected<void, std::string> check(Property property, std::string_view value);

// `value` as it is saved and shown. `ai-shortcut` has other spellings: its names are
// compared without regard to case, with optional spaces around `+`, so `ctrl + space` is
// `Ctrl+Space`. `review-editor` loses the blanks around the command. Nothing if the value is not
// valid (`check`).
[[nodiscard]] std::optional<std::string> normalized(Property property, std::string_view value);

// The AI shortcut a valid `ai-shortcut` value names.
[[nodiscard]] std::optional<ben::shell::AiShortcut> ai_shortcut_from(std::string_view value);

// The property names, for messages: `provider, default-model`.
[[nodiscard]] std::string property_names();

// The alternatives of `ConfigError`.
namespace config_error
{

// No home directory, so no path for the file.
struct NoHome
{
    bool operator==(const NoHome&) const = default;
};

// Reading or saving failed.
struct Io
{
    std::filesystem::path path;
    std::error_code error;

    bool operator==(const Io&) const = default;
};

// The file is not valid UTF-8, so it was not read as TOML. `to_string` reports it as a read
// error: `stream did not contain valid UTF-8`.
struct Encoding
{
    std::filesystem::path path;

    bool operator==(const Encoding&) const = default;
};

// Not valid TOML. The message gives the line and column.
struct Syntax
{
    std::filesystem::path path;
    std::string message;

    bool operator==(const Syntax&) const = default;
};

// Valid TOML, but not valid settings.
struct Invalid
{
    std::filesystem::path path;
    std::string message;

    bool operator==(const Invalid&) const = default;
};

// The path is a symbolic link, which `set` never saves through.
struct SymbolicLink
{
    std::filesystem::path path;

    bool operator==(const SymbolicLink&) const = default;
};

// A value given to `set` that cannot be saved. The file is not touched.
struct Value
{
    std::string message;

    bool operator==(const Value&) const = default;
};

} // namespace config_error

// Why the file could not be read or saved.
using ConfigError = std::variant<
    config_error::NoHome,
    config_error::Io,
    config_error::Encoding,
    config_error::Syntax,
    config_error::Invalid,
    config_error::SymbolicLink,
    config_error::Value>;

// The message to show.
[[nodiscard]] std::string to_string(const ConfigError& error);

// `$XDG_CONFIG_HOME/ben/settings.toml` when `XDG_CONFIG_HOME` is an absolute path;
// otherwise `~/.config/ben/settings.toml`, from `HOME`, or the user's entry in the password
// database if `HOME` is not set. An empty or relative `XDG_CONFIG_HOME` is ignored, as the
// XDG Base Directory specification says.
//
// A `HOME` that is set but empty is no home: `NoHome`, never the password database. This
// is a safety rule: clearing `HOME` to keep Ben away from the real settings file must never
// lead it back to the account's home directory.
[[nodiscard]] std::expected<std::filesystem::path, ConfigError> default_config_path();

// The settings file at a path, checked. A missing file has no settings.
class ConfigFile
{
public:
    [[nodiscard]] static std::expected<ConfigFile, ConfigError> load(const std::filesystem::path& path);

    // As `load`, except that the saved value of `property`, the one about to be replaced
    // with `set`, may be invalid: a string `check` refuses, or a single value of another type
    // (not a table or an array). It is
    // then not taken as a setting (`get` has nothing) but kept as `invalid_value`. Every
    // other problem in the file is an error, as for `load`.
    [[nodiscard]] static std::expected<ConfigFile, ConfigError> load_to_replace(
        const std::filesystem::path& path,
        Property property);

    // The saved value, if any, normalized. Valid until the next `set`.
    [[nodiscard]] std::optional<std::string_view> get(Property property) const;

    // The TOML text of the saved value of `property`, as written in the file, if
    // `load_to_replace` found it invalid. Nothing after `set`.
    [[nodiscard]] std::optional<std::string_view> invalid_value(Property property) const;

    // Whether the file existed when it was loaded, or has been saved since.
    [[nodiscard]] bool exists() const
    {
        return exists_;
    }

    // `[appearance] hint_color`, if the file sets it.
    [[nodiscard]] std::optional<ben::shell::Rgb> hint_color() const
    {
        return hint_color_;
    }
    // `[appearance] shelf_focus_color`, if the file sets it.
    [[nodiscard]] std::optional<ben::shell::Rgb> shelf_focus_color() const
    {
        return shelf_focus_color_;
    }

    // `focus-shortcut`, `shelf-dismiss-key` and `shelf-height`, if the file sets them.
    [[nodiscard]] std::optional<ben::shell::AiShortcut> focus_shortcut() const
    {
        return focus_shortcut_;
    }
    [[nodiscard]] std::optional<char> shelf_dismiss_key() const
    {
        return shelf_dismiss_key_;
    }
    [[nodiscard]] std::optional<std::uint16_t> shelf_height() const
    {
        return shelf_height_;
    }
    // `conversation-limit`, if the file sets it (CFG-14).
    [[nodiscard]] std::optional<std::size_t> conversation_limit() const
    {
        return conversation_limit_;
    }

    // `command-insert-delay-ms`, if the file sets it.
    [[nodiscard]] std::optional<std::chrono::milliseconds> command_insert_delay() const
    {
        return command_insert_delay_;
    }

    // Saves `value`, normalized, for `property`, keeping the rest of the file. A file that
    // does not exist yet also gets `ai-shortcut = "Ctrl+]"`.
    [[nodiscard]] std::expected<void, ConfigError> set(Property property, std::string_view value);

    // Removes the saved value of `property`, an invalid one included, and its line, keeping the
    // rest of the file. Only an optional property may be cleared (`is_optional`). Nothing is saved
    // when there is nothing to remove, so a missing file stays missing.
    [[nodiscard]] std::expected<void, ConfigError> clear(Property property);

private:
    // A saved value, and where its TOML text is in the file, in bytes: `[begin, end)`. An
    // invalid value, kept only by `load_to_replace`, holds that text.
    struct Setting
    {
        std::string value;
        std::size_t begin = 0;
        std::size_t end = 0;
        bool valid = true;
    };

    ConfigFile() = default;

    // Reads and checks the file at `path`, allowing an invalid value of `replacing`.
    [[nodiscard]] static std::expected<ConfigFile, ConfigError> read(
        const std::filesystem::path& path,
        std::optional<Property> replacing);
    // Checks `text` as the contents of the file at `path`, allowing an invalid value of
    // `replacing`.
    [[nodiscard]] static std::expected<ConfigFile, ConfigError> parse(
        const std::filesystem::path& path,
        std::string text,
        std::optional<Property> replacing = std::nullopt);
    // The text with `value` saved for `property`.
    [[nodiscard]] std::string edited(Property property, std::string_view value) const;
    [[nodiscard]] std::expected<void, ConfigError> save(const std::string& text) const;

    std::filesystem::path path_;
    std::string text_;
    // Indexed by `Property`.
    std::array<std::optional<Setting>, kAllProperties.size()> settings_;
    std::optional<ben::shell::Rgb> hint_color_;
    std::optional<ben::shell::Rgb> shelf_focus_color_;
    std::optional<ben::shell::AiShortcut> focus_shortcut_;
    std::optional<char> shelf_dismiss_key_;
    std::optional<std::uint16_t> shelf_height_;
    std::optional<std::size_t> conversation_limit_;
    std::optional<std::chrono::milliseconds> command_insert_delay_;
    // Where the last of the settings `set` does not write ends, so a new setting is not put before it.
    std::size_t unsettable_end_ = 0;
    bool exists_ = false;
};

} // namespace ben::app
