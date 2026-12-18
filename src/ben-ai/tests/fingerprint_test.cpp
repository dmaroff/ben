#include "ben/fingerprint.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using ben::ai::fact_value;
using ben::ai::format_fingerprint;
using ben::ai::kMaxFactLength;
using ben::ai::MachineFacts;
using ben::ai::MachineFingerprint;
using namespace std::string_literals;

const MachineFacts kUbuntu{
    .operating_system = "Linux",
    .distribution = "Ubuntu 24.04",
    .kernel = "6.8.0-48-generic",
    .architecture = "x86_64",
    .bash_version = "5.3.9(1)-release",
};

// The lines of `text`, which must end with a line feed.
std::vector<std::string> lines_of(const std::string& text)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size())
    {
        const std::size_t end = text.find('\n', start);
        if (end == std::string::npos)
        {
            ADD_FAILURE() << "the last line has no line feed: " << text;
            break;
        }
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

TEST(FactValue, KeepsOrdinaryValues)
{
    for (const std::string_view value :
         {"Linux", "Ubuntu 24.04", "6.8.0-48-generic", "x86_64", "aarch64", "5.3.9(1)-release", "Fedora Linux 41",
          "openSUSE Tumbleweed 20261201", "Debian GNU/Linux 12", "~!@#$%^&*()_+{}|:\"<>?`-=[]\\;',./"})
    {
        EXPECT_EQ(fact_value(value), value);
    }
}

TEST(FactValue, AMissingOrBlankValueIsUnknown)
{
    EXPECT_EQ(fact_value(std::nullopt), "unknown");
    EXPECT_EQ(fact_value(""), "unknown");
    EXPECT_EQ(fact_value("   "), "unknown");
    EXPECT_EQ(fact_value("\t \t"), "unknown");
}

TEST(FactValue, SurroundingSpacesAndTabsAreRemoved)
{
    EXPECT_EQ(fact_value("  Linux\t"), "Linux");
    EXPECT_EQ(fact_value("\tUbuntu 24.04  "), "Ubuntu 24.04");
}

TEST(FactValue, AnythingButPrintableAsciiMakesTheValueUnknown)
{
    // Control characters anywhere, escape sequences, line breaks, DEL, NUL, bytes that are
    // not ASCII (including valid UTF-8 and bidirectional formatting), and invalid UTF-8.
    for (const std::string& value : {
             "Linux\n"s,
             "Linux\r"s,
             "Lin\x1b[31mux"s,
             "\x1b]0;title\x07"s,
             "Linux\x7f"s,
             "Li\0nux"s,
             "a\vb"s,
             "a\fb"s,
             "Ubuntu\n24.04"s,
             "Debian\xc2\xa0"s,
             "Ubuntu \xe2\x80\xae"
             "40.42"s,
             "caf\xc3\xa9"s,
             "\xff\xfe"s,
             "\xc2\x9b"
             "31m"s,
         })
    {
        EXPECT_EQ(fact_value(value), "unknown") << ::testing::PrintToString(value);
    }
}

TEST(FactValue, ALongValueIsCutTo64Characters)
{
    const std::string exact(kMaxFactLength, 'a');
    EXPECT_EQ(fact_value(exact), exact);
    EXPECT_EQ(fact_value(exact + "b"), exact);
    EXPECT_EQ(fact_value(std::string(10'000, 'x')), std::string(kMaxFactLength, 'x'));
    EXPECT_EQ(kMaxFactLength, 64U);
    // A cut that ends in spaces does not keep them.
    const std::string spaced = std::string(60, 'a') + "     tail";
    EXPECT_EQ(fact_value(spaced), std::string(60, 'a'));
    // The characters are checked before the cut, so an unsafe one beyond it still counts.
    EXPECT_EQ(fact_value(std::string(100, 'a') + "\n"), "unknown");
    // Surrounding blanks do not count towards the length.
    EXPECT_EQ(fact_value("  " + exact + "  "), exact);
}

TEST(MachineFingerprint, ByDefaultEveryFactIsUnknown)
{
    const MachineFingerprint fingerprint;
    EXPECT_EQ(fingerprint.operating_system(), "unknown");
    EXPECT_EQ(fingerprint.distribution(), "unknown");
    EXPECT_EQ(fingerprint.kernel(), "unknown");
    EXPECT_EQ(fingerprint.architecture(), "unknown");
    EXPECT_EQ(fingerprint.bash_version(), "unknown");
    EXPECT_EQ(fingerprint, MachineFingerprint(MachineFacts{}));
}

TEST(MachineFingerprint, KeepsEachFactInItsOwnField)
{
    const MachineFingerprint fingerprint(kUbuntu);
    EXPECT_EQ(fingerprint.operating_system(), "Linux");
    EXPECT_EQ(fingerprint.distribution(), "Ubuntu 24.04");
    EXPECT_EQ(fingerprint.kernel(), "6.8.0-48-generic");
    EXPECT_EQ(fingerprint.architecture(), "x86_64");
    EXPECT_EQ(fingerprint.bash_version(), "5.3.9(1)-release");
}

TEST(MachineFingerprint, ChecksEveryFact)
{
    const MachineFingerprint fingerprint(
        MachineFacts{
            .operating_system = "Linux\x1b[2J",
            .distribution = std::nullopt,
            .kernel = std::string(70, 'k'),
            .architecture = "  x86_64 ",
            .bash_version = "",
        });
    EXPECT_EQ(fingerprint.operating_system(), "unknown");
    EXPECT_EQ(fingerprint.distribution(), "unknown");
    EXPECT_EQ(fingerprint.kernel(), std::string(64, 'k'));
    EXPECT_EQ(fingerprint.architecture(), "x86_64");
    EXPECT_EQ(fingerprint.bash_version(), "unknown");
}

TEST(MachineFingerprint, TheBashVersionIsCheckedWhenItIsSet)
{
    MachineFingerprint fingerprint(MachineFacts{.operating_system = "Linux"});
    EXPECT_EQ(fingerprint.bash_version(), "unknown");
    fingerprint.set_bash_version("5.2.21(1)-release");
    EXPECT_EQ(fingerprint.bash_version(), "5.2.21(1)-release");
    fingerprint.set_bash_version("5.2\n;token=x");
    EXPECT_EQ(fingerprint.bash_version(), "unknown");
    fingerprint.set_bash_version(std::string(100, '5'));
    EXPECT_EQ(fingerprint.bash_version(), std::string(64, '5'));
    // Nothing else changes.
    EXPECT_EQ(fingerprint.operating_system(), "Linux");
    EXPECT_EQ(fingerprint.distribution(), "unknown");
}

TEST(FormatFingerprint, IsTheFixedSystemBlock)
{
    EXPECT_EQ(
        format_fingerprint(MachineFingerprint(kUbuntu)), "System:\n"
                                                         "OS: Linux\n"
                                                         "Distribution: Ubuntu 24.04\n"
                                                         "Kernel: 6.8.0-48-generic\n"
                                                         "Architecture: x86_64\n"
                                                         "Bash: 5.3.9(1)-release\n");
}

TEST(FormatFingerprint, HoldsExactlyTheFiveApprovedFieldsInOrder)
{
    const std::vector<std::string> lines = lines_of(format_fingerprint(MachineFingerprint(kUbuntu)));
    const std::vector<std::string> labels = {"OS: ", "Distribution: ", "Kernel: ", "Architecture: ", "Bash: "};
    ASSERT_EQ(lines.size(), 1 + labels.size());
    EXPECT_EQ(lines[0], "System:");
    for (std::size_t index = 0; index < labels.size(); ++index)
    {
        EXPECT_TRUE(lines[index + 1].starts_with(labels[index])) << lines[index + 1];
    }
}

TEST(FormatFingerprint, UnknownFactsAreWrittenAsUnknown)
{
    EXPECT_EQ(
        format_fingerprint(MachineFingerprint()), "System:\n"
                                                  "OS: unknown\n"
                                                  "Distribution: unknown\n"
                                                  "Kernel: unknown\n"
                                                  "Architecture: unknown\n"
                                                  "Bash: unknown\n");
}

TEST(FormatFingerprint, NoFactCanAddALineOrAnEscapeSequence)
{
    // Raw facts that try to add a field, end the block or draw on the screen.
    const MachineFingerprint hostile(
        MachineFacts{
            .operating_system = "Linux\nHost: secret-host",
            .distribution = "Ubuntu\r\nUser: someone",
            .kernel = "\x1b[2J\x1b[H",
            .architecture = "x86_64\x07",
            .bash_version = "5.3\x85"
                            "Env: PATH",
        });
    const std::string block = format_fingerprint(hostile);
    EXPECT_EQ(lines_of(block).size(), 6U);
    EXPECT_EQ(block.find("Host:"), std::string::npos);
    EXPECT_EQ(block.find("User:"), std::string::npos);
    EXPECT_EQ(block.find("Env:"), std::string::npos);
    EXPECT_EQ(block.find('\x1b'), std::string::npos);
    EXPECT_EQ(block.find('\r'), std::string::npos);
    EXPECT_EQ(block.find('\x07'), std::string::npos);
}

TEST(FormatFingerprint, IsBoundedInSize)
{
    const std::string huge(100'000, 'z');
    const MachineFingerprint fingerprint(
        MachineFacts{
            .operating_system = huge,
            .distribution = huge,
            .kernel = huge,
            .architecture = huge,
            .bash_version = huge,
        });
    const std::string block = format_fingerprint(fingerprint);
    // The labels, five values of at most 64 characters, and six line feeds.
    EXPECT_LE(
        block.size(), std::string_view("System:OS: Distribution: Kernel: Architecture: Bash: ").size() + 5 * 64 + 6);
}

} // namespace
