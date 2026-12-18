// Tests for Bash's version report with a real bash on a PTY (FP-1, FP-4). The integration
// script reports `$BASH_VERSION` once, with the session token, before `~/.bashrc` runs. The
// core's handling of the report is tested in event_loop_test.cpp.

#include <gtest/gtest.h>

#include <chrono>
#include <optional>
#include <string>

#include "shell_test_support.hpp"

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
using ben::shell::testing::IntegratedBash;

// Long enough for bash to finish a short command and send its messages.
constexpr std::chrono::milliseconds kSettle = 800ms;

// The version bash itself shows, read from the same bash with a command.
std::string version_shown_by(IntegratedBash& bash)
{
    bash.type("printf '[v:%s]\\n' \"$BASH_VERSION\"\r");
    EXPECT_TRUE(bash.wait_for("]\r\n")) << bash.shown();
    const std::string& shown = bash.shown();
    const std::size_t start = shown.rfind("[v:");
    const std::size_t end = shown.find(']', start);
    if (start == std::string::npos || end == std::string::npos)
    {
        return {};
    }
    return shown.substr(start + 3, end - start - 3);
}

TEST(VersionReport, BashReportsItsOwnVersionFirstAndOnce)
{
    IntegratedBash bash(std::nullopt);
    const std::optional<std::string> first = bash.next_fields(5s);
    ASSERT_TRUE(first.has_value());

    const std::string version = version_shown_by(bash);
    ASSERT_FALSE(version.empty());
    EXPECT_EQ(*first, "version=" + version);

    // No further report, whatever runs next.
    bash.type("true; echo done-1\r");
    EXPECT_TRUE(bash.wait_for("done-1"));
    for (const std::string& fields : bash.collect(kSettle).other)
    {
        EXPECT_FALSE(fields.starts_with("version=")) << fields;
    }
}

TEST(VersionReport, IsSentBeforeTheUsersStartupFileRuns)
{
    // A ~/.bashrc cannot change what is reported: it runs after the report is sent.
    IntegratedBash bash(std::string("BASH_VERSION=changed-by-bashrc\necho bashrc-ran\n"));
    const std::optional<std::string> first = bash.next_fields(5s);
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->starts_with("version=")) << *first;
    EXPECT_EQ(first->find("changed-by-bashrc"), std::string::npos);

    const std::size_t report = bash.raw().find(";version=");
    const std::size_t bashrc = bash.raw().find("bashrc-ran");
    ASSERT_NE(report, std::string::npos);
    ASSERT_NE(bashrc, std::string::npos);
    EXPECT_LT(report, bashrc);
}

TEST(VersionReport, TheReportingFunctionIsGoneAfterStartup)
{
    IntegratedBash bash(std::nullopt);
    bash.type("declare -F __ben_send_version || echo no-such-function\r");
    EXPECT_TRUE(bash.wait_for("no-such-function")) << bash.shown();
}

TEST(VersionReport, NothingIsReportedWithoutAToken)
{
    IntegratedBash bash(
        std::nullopt,
        [](const SessionToken&, const SessionDir&, ChildCommand&)
        {
        });
    EXPECT_TRUE(bash.wait_for("ben: shell integration disabled")) << bash.shown();
    bash.collect_for(kSettle);
    EXPECT_EQ(bash.raw().find("version="), std::string::npos) << bash.raw();
}

TEST(VersionReport, TracingDoesNotShowTheToken)
{
    // `SHELLOPTS` in the environment turns tracing on before any startup file is read.
    IntegratedBash bash(
        std::nullopt,
        [](const SessionToken& token, const SessionDir& dir, ChildCommand& command)
        {
            ben::shell::testing::deliver_token(token, dir, command);
            command.environment.insert_or_assign("SHELLOPTS", "xtrace");
        });
    const std::optional<std::string> first = bash.next_fields(5s);
    ASSERT_TRUE(first.has_value());
    EXPECT_TRUE(first->starts_with("version=")) << *first;
    bash.collect_for(kSettle);
    EXPECT_EQ(bash.shown().find(bash.token_hex()), std::string::npos) << "the token must never be shown";
}

} // namespace
