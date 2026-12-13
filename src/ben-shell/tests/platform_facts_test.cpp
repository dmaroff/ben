#include "platform_facts.hpp"

#include "ben/fingerprint.hpp"
#include "ben/shell/fingerprint.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <string>

namespace
{

using ben::ai::MachineFacts;
using ben::ai::MachineFingerprint;
using ben::shell::collect_platform_facts;
using ben::shell::distribution_of;
using ben::shell::kMaxOsReleaseBytes;
using ben::shell::operating_system_of;
using ben::shell::OsRelease;
using ben::shell::parse_os_release;
using ben::shell::platform_facts;
using ben::shell::read_os_release;
using ben::shell::UnameFacts;

std::optional<std::string> text(const char* value)
{
    return std::string(value);
}

// A folder of its own for one test, removed with everything in it at the end.
class Folder
{
public:
    explicit Folder(std::string_view name)
        : path_(std::filesystem::temp_directory_path() / std::format("ben-test-{}-{}", name, ::getpid()))
    {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    ~Folder()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;

    [[nodiscard]] std::filesystem::path write(std::string_view name, std::string_view contents) const
    {
        const std::filesystem::path file = path_ / name;
        std::ofstream(file, std::ios::binary) << contents;
        return file;
    }
    [[nodiscard]] const std::filesystem::path& path() const
    {
        return path_;
    }

private:
    std::filesystem::path path_;
};

// parse_os_release

TEST(OsRelease, ReadsTheNameAndVersionInEveryQuotingStyle)
{
    EXPECT_EQ(
        parse_os_release("NAME=Fedora\nVERSION_ID=40\n"),
        (OsRelease{.name = text("Fedora"), .version_id = text("40")}));
    EXPECT_EQ(
        parse_os_release("NAME=\"Ubuntu\"\nVERSION_ID=\"24.04\"\n"),
        (OsRelease{.name = text("Ubuntu"), .version_id = text("24.04")}));
    EXPECT_EQ(
        parse_os_release("NAME='Arch Linux'\nVERSION_ID='rolling'\n"),
        (OsRelease{.name = text("Arch Linux"), .version_id = text("rolling")}));
}

TEST(OsRelease, KeepsOnlyTheNameAndVersion)
{
    // Every other key is ignored, whatever it holds.
    const OsRelease release = parse_os_release(
        "PRETTY_NAME=\"Debian GNU/Linux 12\"\nID=debian\nHOME_URL=\"https://"
        "example.org/\"\nVERSION=\"12 (bookworm)\"\nNAME=\"Debian GNU/Linux\""
        "\nVERSION_ID=\"12\"\nVERSION_CODENAME=bookworm\n");
    EXPECT_EQ(release, (OsRelease{.name = text("Debian GNU/Linux"), .version_id = text("12")}));
}

TEST(OsRelease, RemovesTheShellEscapesInDoubleQuotes)
{
    EXPECT_EQ(parse_os_release(R"(NAME="A \"quoted\" \$name \\ \`x\`")").name, text(R"(A "quoted" $name \ `x`)"));
    // Before any other character a backslash stays, as the shell keeps it.
    EXPECT_EQ(parse_os_release(R"(NAME="a\b")").name, text(R"(a\b)"));
    // Single quotes escape nothing.
    EXPECT_EQ(parse_os_release(R"(NAME='a\"b')").name, text(R"(a\"b)"));
}

TEST(OsRelease, NothingInTheFileIsExpanded)
{
    EXPECT_EQ(parse_os_release("NAME='$(touch /tmp/x) ${HOME}'").name, text("$(touch /tmp/x) ${HOME}"));
    EXPECT_EQ(parse_os_release("NAME=\"`id`\"").name, text("`id`"));
}

TEST(OsRelease, AMalformedValueLeavesItsKeyEmpty)
{
    for (const char* line :
         {"NAME=\"unterminated", "NAME='unterminated", "NAME=\"a\"b", "NAME='a'b", "NAME=two words", "NAME=a\"b",
          "NAME=a'b", "NAME=a\\b", "NAME=$HOME", "NAME=`id`", "NAME=\"a\\\""})
    {
        EXPECT_EQ(parse_os_release(line).name, std::nullopt) << line;
    }
}

TEST(OsRelease, AMalformedValueReplacesAnEarlierOne)
{
    // The last assignment counts, even when it cannot be read.
    EXPECT_EQ(parse_os_release("NAME=First\nNAME=Second\n").name, text("Second"));
    EXPECT_EQ(parse_os_release("NAME=First\nNAME=\"broken\n").name, std::nullopt);
}

TEST(OsRelease, SkipsCommentsBlankLinesAndLinesThatAreNotAssignments)
{
    const OsRelease release = parse_os_release(
        "# NAME=Comment\n\n   \nnot an assignment\n=x\nNA-ME=x\n"
        "  NAME=Indented\n\t# VERSION_ID=9\n");
    EXPECT_EQ(release, (OsRelease{.name = text("Indented"), .version_id = std::nullopt}));
}

TEST(OsRelease, ToleratesWindowsLineEndingsAndTrailingBlanks)
{
    EXPECT_EQ(
        parse_os_release("NAME=\"Alpine\"\r\nVERSION_ID=3.20 \t\r\n"),
        (OsRelease{.name = text("Alpine"), .version_id = text("3.20")}));
    EXPECT_EQ(parse_os_release("NAME='Alpine'  \n").name, text("Alpine"));
}

TEST(OsRelease, AnEmptyFileHasNeither)
{
    EXPECT_EQ(parse_os_release(""), OsRelease{});
    // A key's value may be empty; the fingerprint shows that as unknown.
    EXPECT_EQ(parse_os_release("NAME=\n").name, text(""));
}

// distribution_of and operating_system_of

TEST(Distribution, IsTheNameAndTheVersion)
{
    EXPECT_EQ(distribution_of(OsRelease{.name = text("Ubuntu"), .version_id = text("24.04")}), text("Ubuntu 24.04"));
    EXPECT_EQ(distribution_of(OsRelease{.name = text("Arch Linux"), .version_id = std::nullopt}), text("Arch Linux"));
    EXPECT_EQ(distribution_of(OsRelease{.name = text("Arch Linux"), .version_id = text("")}), text("Arch Linux"));
    // Without a name the version alone says nothing.
    EXPECT_EQ(distribution_of(OsRelease{.name = std::nullopt, .version_id = text("12")}), std::nullopt);
}

TEST(OperatingSystem, NamesDarwinMacOs)
{
    EXPECT_EQ(operating_system_of("Linux"), "Linux");
    EXPECT_EQ(operating_system_of("Darwin"), "macOS");
    EXPECT_EQ(operating_system_of("FreeBSD"), "FreeBSD");
}

// platform_facts

TEST(PlatformFacts, TakesEachFactFromItsSource)
{
    const MachineFacts facts = platform_facts(
        UnameFacts{.sysname = "Linux", .release = "6.8.0-45-generic", .machine = "x86_64"},
        text("NAME=\"Ubuntu\"\nVERSION_ID=\"24.04\"\n"));
    EXPECT_EQ(facts.operating_system, text("Linux"));
    EXPECT_EQ(facts.distribution, text("Ubuntu 24.04"));
    EXPECT_EQ(facts.kernel, text("6.8.0-45-generic"));
    EXPECT_EQ(facts.architecture, text("x86_64"));
    // Only bash knows its version; it is reported later.
    EXPECT_EQ(facts.bash_version, std::nullopt);
}

TEST(PlatformFacts, AMissingSourceLeavesItsFactsUnknown)
{
    const MachineFacts no_uname = platform_facts(std::nullopt, text("NAME=Fedora\nVERSION_ID=40\n"));
    EXPECT_EQ(no_uname.operating_system, std::nullopt);
    EXPECT_EQ(no_uname.kernel, std::nullopt);
    EXPECT_EQ(no_uname.architecture, std::nullopt);
    EXPECT_EQ(no_uname.distribution, text("Fedora 40"));

    const MachineFingerprint fingerprint(
        platform_facts(UnameFacts{.sysname = "Darwin", .release = "23.6.0", .machine = "arm64"}, std::nullopt));
    EXPECT_EQ(fingerprint.operating_system(), "macOS");
    EXPECT_EQ(fingerprint.distribution(), "unknown");
    EXPECT_EQ(fingerprint.bash_version(), "unknown");
}

TEST(PlatformFacts, TheFingerprintChecksWhatTheSourcesGive)
{
    // An os-release file is data from the system, and is checked like any other fact.
    const std::string long_name(200, 'n');
    const MachineFingerprint fingerprint(platform_facts(
        UnameFacts{.sysname = "Linux", .release = "6.8\x1b[2J", .machine = ""},
        "NAME=\"" + long_name + "\"\nVERSION_ID=1\n"));
    EXPECT_EQ(fingerprint.kernel(), "unknown");
    EXPECT_EQ(fingerprint.architecture(), "unknown");
    EXPECT_EQ(fingerprint.distribution(), std::string(ben::ai::kMaxFactLength, 'n'));
}

// read_os_release

TEST(ReadOsRelease, ReadsThePrimaryFile)
{
    const Folder folder("os-release-primary");
    const auto primary = folder.write("os-release", "NAME=Primary\n");
    const auto fallback = folder.write("fallback", "NAME=Fallback\n");
    EXPECT_EQ(read_os_release(primary, fallback), text("NAME=Primary\n"));
}

TEST(ReadOsRelease, ReadsTheFallbackOnlyWhenThePrimaryDoesNotExist)
{
    const Folder folder("os-release-fallback");
    const auto fallback = folder.write("fallback", "NAME=Fallback\n");
    EXPECT_EQ(read_os_release(folder.path() / "missing", fallback), text("NAME=Fallback\n"));
    EXPECT_EQ(read_os_release(folder.path() / "missing", folder.path() / "also-missing"), std::nullopt);

    // A primary that exists but cannot be read is not replaced by the fallback.
    std::filesystem::create_directory(folder.path() / "directory");
    EXPECT_EQ(read_os_release(folder.path() / "directory", fallback), std::nullopt);
}

TEST(ReadOsRelease, ReadsOnlyRegularFiles)
{
    const Folder folder("os-release-special");
    const auto missing = folder.path() / "missing";
    std::filesystem::create_directory(folder.path() / "directory");
    EXPECT_EQ(read_os_release(folder.path() / "directory", missing), std::nullopt);

    // A pipe with no writer would block an ordinary open; this one returns at once.
    const auto fifo = folder.path() / "fifo";
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    EXPECT_EQ(read_os_release(fifo, missing), std::nullopt);

    EXPECT_EQ(read_os_release("/dev/null", missing), std::nullopt);

    // A link to a regular file is followed, as /etc/os-release usually is one.
    const auto target = folder.write("target", "NAME=Linked\n");
    std::filesystem::create_symlink(target, folder.path() / "link");
    EXPECT_EQ(read_os_release(folder.path() / "link", missing), text("NAME=Linked\n"));
}

TEST(ReadOsRelease, AFileOverTheLimitIsNotRead)
{
    const Folder folder("os-release-size");
    const auto missing = folder.path() / "missing";
    const auto at_limit = folder.write("at-limit", std::string(kMaxOsReleaseBytes, '#'));
    EXPECT_EQ(read_os_release(at_limit, missing), std::string(kMaxOsReleaseBytes, '#'));
    const auto over_limit = folder.write("over-limit", std::string(kMaxOsReleaseBytes + 1, '#'));
    EXPECT_EQ(read_os_release(over_limit, missing), std::nullopt);
    const auto empty = folder.write("empty", "");
    EXPECT_EQ(read_os_release(empty, missing), text(""));
}

TEST(ReadOsRelease, AnUnreadableFileIsNotRead)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "root can read any file";
    }
    const Folder folder("os-release-unreadable");
    const auto file = folder.write("os-release", "NAME=Secret\n");
    std::filesystem::permissions(file, std::filesystem::perms::none);
    EXPECT_EQ(read_os_release(file, folder.write("fallback", "NAME=Fallback\n")), std::nullopt);
}

// collect_platform_facts

TEST(CollectPlatformFacts, ReportsThisMachineWithoutItsHostName)
{
    struct utsname names{};
    ASSERT_EQ(::uname(&names), 0);
    const MachineFacts facts = collect_platform_facts();
    EXPECT_EQ(facts.operating_system, operating_system_of(names.sysname));
    EXPECT_EQ(facts.kernel, text(names.release));
    EXPECT_EQ(facts.architecture, text(names.machine));
    EXPECT_EQ(facts.bash_version, std::nullopt);

    // The host name could happen to match another fact, such as a machine named "linux".
    const std::string host = names.nodename;
    const std::string block = ben::ai::format_fingerprint(MachineFingerprint(facts));
    if (block.find(host) != std::string::npos)
    {
        const std::string others = std::string(names.sysname) + names.release + names.machine +
                                   "unknown System:OS"
                                   "DistributionKernelArchitectureBash" +
                                   facts.distribution.value_or("");
        EXPECT_NE(others.find(host), std::string::npos) << "the host name must never be included";
    }
}

} // namespace
