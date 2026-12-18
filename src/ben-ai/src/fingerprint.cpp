#include "ben/fingerprint.hpp"

#include <algorithm>
#include <format>

namespace ben::ai
{

namespace
{

bool is_blank(char character)
{
    return character == ' ' || character == '\t';
}

std::string_view trim_blanks(std::string_view text)
{
    while (!text.empty() && is_blank(text.front()))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_blank(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

bool is_printable_ascii(char character)
{
    return character >= ' ' && character <= '~';
}

} // namespace

std::string fact_value(std::optional<std::string_view> raw)
{
    if (!raw)
    {
        return std::string(kUnknownFact);
    }
    std::string_view value = trim_blanks(*raw);
    if (value.empty() || !std::ranges::all_of(value, is_printable_ascii))
    {
        return std::string(kUnknownFact);
    }
    // Printable ASCII, so one byte is one character.
    if (value.size() > kMaxFactLength)
    {
        value = trim_blanks(value.substr(0, kMaxFactLength));
    }
    return std::string(value);
}

MachineFingerprint::MachineFingerprint() : MachineFingerprint(MachineFacts{})
{
}

MachineFingerprint::MachineFingerprint(const MachineFacts& facts)
    : operating_system_(fact_value(facts.operating_system)), distribution_(fact_value(facts.distribution)),
      kernel_(fact_value(facts.kernel)), architecture_(fact_value(facts.architecture)),
      bash_version_(fact_value(facts.bash_version))
{
}

void MachineFingerprint::set_bash_version(std::string_view raw)
{
    bash_version_ = fact_value(raw);
}

std::string format_fingerprint(const MachineFingerprint& fingerprint)
{
    return std::format(
        "System:\n"
        "OS: {}\n"
        "Distribution: {}\n"
        "Kernel: {}\n"
        "Architecture: {}\n"
        "Bash: {}\n",
        fingerprint.operating_system(), fingerprint.distribution(), fingerprint.kernel(), fingerprint.architecture(),
        fingerprint.bash_version());
}

} // namespace ben::ai
