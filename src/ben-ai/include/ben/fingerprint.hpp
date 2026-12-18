// The machine fingerprint: the few platform facts sent with a command-generation request, so
// the AI can suggest commands that work on the user's system (ARCHITECTURE.md, "Machine
// fingerprint", FP-1 to FP-6).
//
// The fingerprint holds exactly five facts: the operating system, the distribution and its
// version, the kernel version, the CPU architecture and the Bash version. Three steps are
// kept apart:
// - Collection gathers the raw facts into a `MachineFacts`. That happens in ben-shell, which
//   reads the system and receives the Bash version from the shell session.
// - Validation, in `MachineFingerprint`'s constructor, turns each raw fact into a value that
//   is safe to send and show, or `unknown`.
// - Formatting, in `format_fingerprint`, writes the fixed `System:` block.
//
// Nothing here sends anything. The fingerprint has no field for the host name, the user
// name, network details, the environment, history, output or directories (FP-2), so none of
// them can be added by mistake.

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace ben::ai
{

// What a fact that could not be read, or was not safe to keep, is sent as.
inline constexpr std::string_view kUnknownFact = "unknown";

// The longest value a fact may have, in characters. A longer one is cut to this length.
inline constexpr std::size_t kMaxFactLength = 64;

// The raw facts, as collected. A fact that could not be read is empty (`std::nullopt`).
// Nothing here is checked yet: `MachineFingerprint` does that.
struct MachineFacts
{
    // For example `Linux`.
    std::optional<std::string> operating_system = std::nullopt;
    // For example `Ubuntu 24.04`. Empty where there is none.
    std::optional<std::string> distribution = std::nullopt;
    // For example `6.8.0-48-generic`.
    std::optional<std::string> kernel = std::nullopt;
    // For example `x86_64`.
    std::optional<std::string> architecture = std::nullopt;
    // For example `5.3.9(1)-release`.
    std::optional<std::string> bash_version = std::nullopt;
};

// One fact as the fingerprint keeps it. Surrounding spaces and tabs are removed. A value
// that is then empty, or holds anything other than printable ASCII (from space to `~`),
// becomes `unknown`, so no fact can carry a control character, an escape sequence, a line
// break or text that displays differently from what it is. A longer value is cut to
// `kMaxFactLength` characters, and any spaces the cut leaves at its end are removed.
[[nodiscard]] std::string fact_value(std::optional<std::string_view> raw);

// The five facts, each checked by `fact_value`. Every value is always safe to send and to
// display, and never empty.
class MachineFingerprint
{
public:
    // Every fact `unknown`.
    MachineFingerprint();

    explicit MachineFingerprint(const MachineFacts& facts);

    [[nodiscard]] const std::string& operating_system() const
    {
        return operating_system_;
    }
    [[nodiscard]] const std::string& distribution() const
    {
        return distribution_;
    }
    [[nodiscard]] const std::string& kernel() const
    {
        return kernel_;
    }
    [[nodiscard]] const std::string& architecture() const
    {
        return architecture_;
    }
    [[nodiscard]] const std::string& bash_version() const
    {
        return bash_version_;
    }

    // Replaces the Bash version, checked like every other fact. The session sets it once,
    // when the Bash inside Ben reports it; until then it is `unknown`.
    void set_bash_version(std::string_view raw);

    bool operator==(const MachineFingerprint&) const = default;

private:
    std::string operating_system_;
    std::string distribution_;
    std::string kernel_;
    std::string architecture_;
    std::string bash_version_;
};

// The fingerprint as it is sent and as `ben fingerprint` shows it: a fixed block of six
// lines, each ending with a line feed.
//
//     System:
//     OS: Linux
//     Distribution: Ubuntu 24.04
//     Kernel: 6.8.0-48-generic
//     Architecture: x86_64
//     Bash: 5.3.9(1)-release
[[nodiscard]] std::string format_fingerprint(const MachineFingerprint& fingerprint);

} // namespace ben::ai
