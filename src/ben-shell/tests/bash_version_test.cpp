#include "bash_version.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <variant>

namespace
{

using namespace ben::shell;

TEST(BashVersion, TheMinimumIsBash44)
{
    for (const char* too_old : {"3 2 3.2.57(1)-release", "4 3 4.3.48(1)-release"})
    {
        const auto result = evaluate_bash_version(too_old);
        ASSERT_FALSE(result.has_value()) << too_old;
        EXPECT_TRUE(std::holds_alternative<bash_version_error::TooOld>(result.error())) << too_old;
    }
    // 5.0 passes although its minor number is below 4: major is compared first.
    for (const char* supported : {"4 4 4.4.23(1)-release", "5 0 5.0.17(1)-release"})
    {
        EXPECT_TRUE(evaluate_bash_version(supported).has_value()) << supported;
    }
    for (const char* unrecognized : {"", "4", "4 4", "x 4 x", "4 four 4.four"})
    {
        const auto result = evaluate_bash_version(unrecognized);
        ASSERT_FALSE(result.has_value()) << unrecognized;
        EXPECT_TRUE(std::holds_alternative<bash_version_error::Unrecognized>(result.error())) << unrecognized;
    }
}

TEST(BashVersion, StartupErrorsNameTheProblemAndTheMinimum)
{
    const auto missing = check_bash_version("ben-test-no-such-bash");
    ASSERT_FALSE(missing.has_value()) << "the program does not exist";
    EXPECT_EQ(to_string(missing.error()), "bash was not found. Ben needs bash 4.4 or later on PATH.");

    // A stand-in for an old bash, such as the one macOS ships.
    const std::filesystem::path old_bash =
        std::filesystem::temp_directory_path() / std::format("ben-test-old-bash-{}", ::getpid());
    std::ofstream(old_bash) << "#!/bin/sh\nprintf '3 2 3.2.57(1)-release'\n";
    std::filesystem::permissions(old_bash, std::filesystem::perms::owner_all);
    const auto result = check_bash_version(old_bash.string());
    std::filesystem::remove(old_bash);
    ASSERT_FALSE(result.has_value()) << "bash 3.2 is too old";
    EXPECT_EQ(
        to_string(result.error()), "bash 3.2.57(1)-release is too old. Ben needs bash 4.4 or later. "
                                   "Install a newer bash and put it first on PATH.");

    const auto installed = check_bash_version("bash");
    ASSERT_TRUE(installed.has_value()) << "the installed bash should be supported";
    EXPECT_GE(*installed, kMinimumBash);
}

// The remaining errors, and the environment bash is given.

TEST(BashVersion, ReportsProgramsThatCannotRunOrDoNotAnswer)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / std::format("ben-test-bash-{}", ::getpid());
    std::filesystem::create_directories(folder);

    // Not executable: the system's reason, with its error number.
    const std::filesystem::path not_executable = folder / "not-executable";
    std::ofstream(not_executable) << "#!/bin/sh\n";
    std::filesystem::permissions(not_executable, std::filesystem::perms::owner_read);
    const auto denied = check_bash_version(not_executable.string());
    ASSERT_FALSE(denied.has_value());
    EXPECT_EQ(to_string(denied.error()), "bash could not be started: Permission denied (os error 13)");

    // Exits with an error: unrecognized.
    const std::filesystem::path failing = folder / "failing";
    std::ofstream(failing) << "#!/bin/sh\nprintf '5 3 5.3'\nexit 1\n";
    std::filesystem::permissions(failing, std::filesystem::perms::owner_all);
    const auto failed = check_bash_version(failing.string());
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(to_string(failed.error()), "could not determine the version of bash");

    std::filesystem::remove_all(folder);
}

TEST(BashVersion, RunsBashWithoutBashEnvAndWithoutAStartupFile)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / std::format("ben-test-bash-env-{}", ::getpid());
    std::filesystem::create_directories(folder);
    // If bash ran this file, it would print a version that is too old.
    const std::filesystem::path startup = folder / "startup.sh";
    std::ofstream(startup) << "BASH_VERSINFO=(3 2); printf '3 2 hijacked'; exit 0\n";
    ::setenv("BASH_ENV", startup.c_str(), 1);

    const auto installed = check_bash_version("bash");

    ::unsetenv("BASH_ENV");
    std::filesystem::remove_all(folder);
    ASSERT_TRUE(installed.has_value()) << to_string(installed.error());
    EXPECT_GE(*installed, kMinimumBash);
}

} // namespace
