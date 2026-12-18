// Tests for the integration script's startup. The session token is read from its one-time
// file first, into an unexported, read-only variable, and the file is deleted, so no child
// process inherits the token, including those started by `~/.bashrc`. The user's `~/.bashrc`
// is read next, then Ben's bindings are installed, so they take precedence over conflicting
// bindings in `~/.bashrc`. If the token cannot be read, the integration is disabled.

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "ben/shell/chat_settings.hpp"
#include "readline/line_access.hpp"
#include "shell_test_support.hpp"

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
using ben::shell::testing::IntegratedBash;
using readline::BashLineMessage;
namespace fs = std::filesystem;

// The reply for `ls -l` with the cursor at byte 5, as the first request receives it.
std::optional<BashLineMessage> ls_l_reply()
{
    return BashLineMessage{.request = 1, .line = "ls -l", .cursor = 5};
}

// Types `ls -l`, presses the read key through `LineAccess`, and returns bash's reply.
std::optional<BashLineMessage> read_key_reply(const std::optional<std::string>& bashrc)
{
    IntegratedBash bash(bashrc);
    bash.type("ls -l");
    EXPECT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";
    const auto reply = bash.read_line(5s);
    EXPECT_TRUE(reply.has_value()) << "read should not fail";
    return reply.value_or(std::nullopt);
}

TEST(InitScript, BashrcAliasesAreAvailable)
{
    IntegratedBash bash(std::string("alias greet='echo hello-from-bashrc'\n"));
    bash.type("greet\n");
    EXPECT_TRUE(bash.wait_for("hello-from-bashrc")) << "alias from ~/.bashrc should run";
}

TEST(InitScript, BindingsWorkAfterBashrcIsLoaded)
{
    EXPECT_EQ(read_key_reply(std::string("alias greet='echo hi'\n")), ls_l_reply());
}

TEST(InitScript, BindingsWorkWithoutABashrc)
{
    EXPECT_EQ(read_key_reply(std::nullopt), ls_l_reply());
}

TEST(InitScript, BenBindingsTakePrecedenceOverBashrcBindings)
{
    EXPECT_EQ(read_key_reply(std::string("bind -x '\"\\C-x\\C-a\": echo user-binding'\n")), ls_l_reply());
}

TEST(InitScript, BindingsWorkInEveryKeymap)
{
    // A short keyseq-timeout, so Esc is not held back waiting for a longer key sequence.
    IntegratedBash bash(std::string("set -o vi\nbind 'set keyseq-timeout 50'\n"));
    const auto read = [&bash]() -> std::optional<std::pair<std::string, std::size_t>>
    {
        const auto reply = bash.read_line(5s);
        EXPECT_TRUE(reply.has_value()) << "read should not fail";
        if (!reply || !reply->has_value())
        {
            return std::nullopt;
        }
        return std::pair{(*reply)->line, (*reply)->cursor};
    };

    // vi-insert, the mode at the prompt.
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";
    EXPECT_EQ(read(), (std::pair<std::string, std::size_t>{"ls -l", 5})) << "vi-insert";

    // vi-command: Esc also moves the cursor back onto the last character.
    bash.type("\x1b");
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(read(), (std::pair<std::string, std::size_t>{"ls -l", 4})) << "vi-command";

    // emacs, after switching modes at the prompt.
    bash.type("\nset -o emacs; echo emacs-$((40+2))\n");
    ASSERT_TRUE(bash.wait_for("emacs-42")) << "the mode switch should run";
    bash.type("ls -a");
    ASSERT_TRUE(bash.wait_for("ls -a")) << "typed text should be echoed";
    EXPECT_EQ(read(), (std::pair<std::string, std::size_t>{"ls -a", 5})) << "emacs";
}

// Bash given `shortcut` in `BEN_AI_SHORTCUT` and `name` in `BEN_AI_SHORTCUT_NAME`, as Ben
// gives them, with `bashrc`.
std::unique_ptr<IntegratedBash> bash_with_shortcut(
    std::string shortcut,
    const std::optional<std::string>& bashrc,
    std::string name = "Ctrl+]")
{
    return std::make_unique<IntegratedBash>(
        bashrc,
        [shortcut = std::move(shortcut),
         name = std::move(name)](const SessionToken& token, const SessionDir& dir, ChildCommand& command)
        {
            command.environment.insert_or_assign("BEN_AI_SHORTCUT", shortcut);
            command.environment.insert_or_assign("BEN_AI_SHORTCUT_NAME", name);
            ben::shell::testing::deliver_token(token, dir, command);
        });
}

TEST(InitScript, OnlyTheFormsOfTheSupportedShortcutsAreBound)
{
    // Old names, Enter and Alt+Enter, keys Ben does not offer, and text that would change the
    // `bind` command: none is bound. Nor is a supported key with a name that is not a name.
    const std::pair<std::string, std::string> refused[] = {
        {"", "Ctrl+]"},
        {"ctrl-space", "Ctrl+Space"},
        {"Ctrl+]", "Ctrl+]"},
        {"\\C-m", "Enter"},
        {"\\C-j", "Ctrl+J"},
        {"\\e\\C-m", "Alt+Enter"},
        {"\\eOP", "F1"},
        {"\\e[21~", "F10"},
        {"\\C-]\": \"x", "Ctrl+]"},
        {"\\C-]", "Ctrl+] $(touch x)"},
        {"\\C-]", ""},
    };
    for (const auto& [shortcut, name] : refused)
    {
        const auto bash = bash_with_shortcut(shortcut, std::nullopt, name);
        bash->type("bind -m emacs -X; bind -m vi-insert -X; bind -m vi-command -X; echo listed-$((40+2))\n");
        ASSERT_TRUE(bash->wait_for("listed-42")) << shortcut;
        EXPECT_EQ(bash->shown().find("__ben_ask"), std::string::npos) << shortcut << ": " << bash->shown();
        EXPECT_EQ(bash->shown().find("unavailable"), std::string::npos) << shortcut;
    }
}

TEST(InitScript, EverySupportedShortcutIsBoundInEveryKeymap)
{
    for (const ben::shell::AiShortcutKey& key : ben::shell::kAiShortcuts)
    {
        const auto bash = bash_with_shortcut(std::string(key.readline), std::nullopt, std::string(key.name));
        bash->type("bind -m emacs -X; bind -m vi-insert -X; bind -m vi-command -X; echo listed-$((40+2))\n");
        ASSERT_TRUE(bash->wait_for("listed-42")) << key.name;
        const std::string binding = std::format("\"{}\" \"__ben_ask \\\"$_\\\"\"", key.readline);
        std::size_t count = 0;
        for (std::size_t at = bash->shown().find(binding); at != std::string::npos;
             at = bash->shown().find(binding, at + 1))
        {
            ++count;
        }
        EXPECT_EQ(count, 3U) << key.name << ": " << bash->shown();
        EXPECT_EQ(bash->shown().find("unavailable"), std::string::npos) << key.name;
    }
}

TEST(InitScript, NothingOfTheAiShortcutIsExportedUnderAutomaticExport)
{
    for (const ben::shell::AiShortcutKey& key : ben::shell::kAiShortcuts)
    {
        const auto bash = bash_with_shortcut(std::string(key.readline), "set -a\n", std::string(key.name));
        bash->type(
            "[[ $- == *a* ]] && env | grep -c -e '^BASH_FUNC___ben' -e '^__ben' -e '^BEN_AI_SHORTCUT'; echo "
            "counted-$((40+2))\n");
        ASSERT_TRUE(bash->wait_for("counted-42")) << key.name;
        EXPECT_NE(bash->shown().find("\r0\r\ncounted-42"), std::string::npos) << key.name << ": " << bash->shown();
    }
}

// Defines `dump_environment <name>`, which records what a child process inherits: the output
// of `env`, the child's own `/proc/self/environ`, and the token variable as a child bash sees
// it.
constexpr std::string_view kDumpEnvironment = R"(
dump_environment() {
    env > "$HOME/$1-env"
    if [ -r /proc/self/environ ]; then
        cat /proc/self/environ | tr '\0' '\n' > "$HOME/$1-proc-environ"
    fi
    bash -c 'printf "%s" "${__ben_session_token-unset}"' > "$HOME/$1-child-variable"
}
)";

// Checks the files written by `dump_environment` for `stage`.
void expect_not_inherited(const IntegratedBash& bash, const std::string& stage)
{
    const std::string env = bash.read_home_file(stage + "-env");
    EXPECT_NE(env.find("HOME="), std::string::npos) << stage << ": env should list the environment";
    EXPECT_EQ(env.find(bash.token_hex()), std::string::npos) << stage << ": env holds the token";
    // Variables, and functions, which bash exports as BASH_FUNC_<name>%%.
    for (const std::string_view prefix : {"__ben_", "BASH_FUNC___ben_", "BEN_SESSION_TOKEN", "BEN_COMMAND_FIFO"})
    {
        EXPECT_EQ(env.find("\n" + std::string(prefix)), std::string::npos)
            << stage << ": " << prefix << "* is exported";
        EXPECT_FALSE(env.starts_with(prefix)) << stage << ": " << prefix << "* is exported";
    }
    EXPECT_EQ(bash.read_home_file(stage + "-child-variable"), "unset");

    const std::string environ = bash.read_home_file(stage + "-proc-environ");
    EXPECT_NE(environ.find("HOME="), std::string::npos) << stage << ": environ should be readable";
    EXPECT_EQ(environ.find(bash.token_hex()), std::string::npos) << stage << ": environ holds the token";
}

// Reads the line `ls -l` through `LineAccess`, proving that bash still holds the token.
void expect_bash_holds_the_token(IntegratedBash& bash)
{
    bash.type("ls -l");
    ASSERT_TRUE(bash.wait_for("ls -l")) << "typed text should be echoed";
    const auto reply = bash.read_line(5s);
    ASSERT_TRUE(reply.has_value()) << "read should not fail";
    EXPECT_EQ(*reply, ls_l_reply());
}

TEST(InitScript, ChildProcessesDoNotInheritTheToken)
{
    // Programs started by ~/.bashrc, and programs started from the prompt.
    IntegratedBash bash(std::string(kDumpEnvironment) + "dump_environment bashrc\n");
    bash.type("dump_environment prompt; echo dumped-$((40+2))\n");
    ASSERT_TRUE(bash.wait_for("dumped-42")) << "the prompt dump should finish";
    for (const char* stage : {"bashrc", "prompt"})
    {
        expect_not_inherited(bash, stage);
    }
    expect_bash_holds_the_token(bash);
}

TEST(InitScript, TheTokenIsNotExportedUnderAutomaticExport)
{
    // SHELLOPTS in the environment turns on `set -a` before the integration script runs,
    // and ~/.bashrc turns it on again.
    IntegratedBash bash(
        std::string("set -a\n") + std::string(kDumpEnvironment) + "dump_environment bashrc\n",
        [](const SessionToken& token, const SessionDir& dir, ChildCommand& command)
        {
            command.environment.insert_or_assign("SHELLOPTS", "allexport");
            ben::shell::testing::deliver_token(token, dir, command);
        });
    bash.type("[[ $- == *a* ]] && dump_environment prompt; echo dumped-$((40+2))\n");
    ASSERT_TRUE(bash.wait_for("dumped-42")) << "the prompt dump should finish";
    for (const char* stage : {"bashrc", "prompt"})
    {
        expect_not_inherited(bash, stage);
    }
    expect_bash_holds_the_token(bash);
}

TEST(InitScript, TheTokenFileIsDeletedBeforeBashrcRuns)
{
    const IntegratedBash bash(std::string(R"(ls -A "$BEN_TEST_SESSION_DIR" > "$HOME/session-files")"));
    const std::string files = bash.read_home_file("session-files");
    EXPECT_NE(files.find("commands.fifo"), std::string::npos) << "the listing should work: " << files;
    EXPECT_EQ(files.find("session-token"), std::string::npos) << "the token file still exists: " << files;
    EXPECT_FALSE(fs::exists(bash.token_file()));
}

TEST(InitScript, TheTokenVariableIsReadOnlyAndNotExported)
{
    // ~/.bashrc tries to replace the token, then to remove it.
    IntegratedBash bash(
        std::string(
            "__ben_session_token=forged 2>/dev/null\n"
            "unset __ben_session_token 2>/dev/null\n"
            "declare -p __ben_session_token > \"$HOME/attributes\"\n"));
    std::string attributes = bash.read_home_file("attributes");
    while (!attributes.empty() && (attributes.back() == '\n' || attributes.back() == ' '))
    {
        attributes.pop_back();
    }
    EXPECT_EQ(attributes, "declare -r __ben_session_token=\"" + bash.token_hex() + "\"");
    expect_bash_holds_the_token(bash);
}

TEST(InitScript, TheTokenIsNotInArgumentsOrTheEnvironmentOfBash)
{
    IntegratedBash bash(std::nullopt);
    bash.type("echo $$ > ~/pid; ps -ww -o args= -p $$ > ~/ps; echo done-$((40+2))\n");
    ASSERT_TRUE(bash.wait_for("done-42")) << "the commands should finish";
    std::string pid = bash.read_home_file("pid");
    pid.erase(pid.find_last_not_of("\n") + 1);

    for (const char* source : {"cmdline", "environ"})
    {
        const std::string contents = ben::shell::testing::read_file("/proc/" + pid + "/" + source);
        EXPECT_FALSE(contents.empty()) << "the user can read bash's process information";
        EXPECT_EQ(contents.find(bash.token_hex()), std::string::npos) << "bash's " << source << " holds the token";
    }
    const std::string arguments = bash.read_home_file("ps");
    EXPECT_NE(arguments.find("--init-file"), std::string::npos) << "ps should list bash";
    EXPECT_EQ(arguments.find(bash.token_hex()), std::string::npos);
}

// Starts bash with `delivery` deciding what it is given in place of a correctly delivered
// token. Checks that bash reports `reason`, discloses no token, and that the integration is
// disabled, so Ben cannot communicate with it. Returns bash, so the test can check more.
std::unique_ptr<IntegratedBash> expect_setup_fails(
    const std::string& reason,
    const ben::shell::testing::Delivery& delivery)
{
    auto bash = std::make_unique<IntegratedBash>(std::nullopt, delivery);
    EXPECT_TRUE(bash->wait_for("ben: shell integration disabled: " + reason)) << bash->shown();

    // The pipe was never opened, so the command cannot even be written.
    bash->type("ls -l");
    EXPECT_TRUE(bash->wait_for("ls -l")) << "typed text should be echoed";
    const auto result = bash->read_line(1s);
    EXPECT_FALSE(result.has_value()) << "Ben should not be able to reach bash";
    if (!result)
    {
        EXPECT_TRUE(std::holds_alternative<readline::line_error::CommandNotSent>(result.error()));
        EXPECT_EQ(readline::to_string(result.error()).find(bash->token_hex()), std::string::npos);
    }

    // No bindings were installed: the key does nothing, and the line is unchanged.
    bash->type(" x\n");
    EXPECT_TRUE(bash->wait_for("ls -l x")) << "the line should be unchanged: " << bash->shown();
    EXPECT_EQ(bash->shown().find(bash->token_hex()), std::string::npos);
    return bash;
}

TEST(InitScript, SetupFailsWithoutATokenFile)
{
    expect_setup_fails(
        "no session token file was given",
        [](const SessionToken&, const SessionDir&, ChildCommand&)
        {
        });
}

TEST(InitScript, SetupFailsIfTheTokenFileIsNotReallyDeleted)
{
    // A valid token file, and an `rm` that reports success without deleting anything: an
    // exported function, which bash imports and prefers to the `rm` program. Bash must check
    // that the file is gone, not trust `rm`.
    const auto bash = expect_setup_fails(
        "the session token file could not be deleted",
        [](const SessionToken& token, const SessionDir& dir, ChildCommand& command)
        {
            ben::shell::testing::deliver_token(token, dir, command);
            command.environment.insert_or_assign("BASH_FUNC_rm%%", "() { return 0; }");
        });
    EXPECT_TRUE(fs::exists(bash->token_file())) << "the fixture should leave the file in place";
}

TEST(InitScript, SetupFailsIfTheTokenFileIsMissing)
{
    expect_setup_fails(
        "the session token file is missing",
        [](const SessionToken&, const SessionDir& dir, ChildCommand& command)
        {
            command.environment.insert_or_assign(std::string(kTokenFileEnvVar), (dir.path() / "absent").string());
        });
}

TEST(InitScript, SetupFailsIfTheTokenFileIsALink)
{
    // The link points to a valid token, but only a regular file is accepted.
    expect_setup_fails(
        "the session token file is missing",
        [](const SessionToken&, const SessionDir& dir, ChildCommand& command)
        {
            const fs::path target = dir.path() / "target";
            std::ofstream(target) << std::string(32, 'a') << "\n";
            const fs::path link = dir.path() / "link";
            fs::create_symlink(target, link);
            command.environment.insert_or_assign(std::string(kTokenFileEnvVar), link.string());
        });
}

TEST(InitScript, SetupFailsIfTheTokenFileIsNotValid)
{
    const std::vector<std::string> invalid = {
        "",
        "\n",
        "not-a-token\n",
        // Too short, too long, uppercase, and with extra text after a space.
        "0123456789abcdef0123456789abcde\n",
        "0123456789abcdef0123456789abcdef0\n",
        "0123456789ABCDEF0123456789ABCDEF\n",
        "0123456789abcdef0123456789abcdef x\n",
    };
    for (const std::string& contents : invalid)
    {
        const auto bash = expect_setup_fails(
            "the session token file is not valid",
            [&contents](const SessionToken&, const SessionDir& dir, ChildCommand& command)
            {
                const fs::path path = dir.path() / "invalid";
                std::ofstream(path, std::ios::binary) << contents;
                command.environment.insert_or_assign(std::string(kTokenFileEnvVar), path.string());
            });
        // Bash deletes only a file that held a valid token. Ben removes the rest with the
        // session directory.
        EXPECT_TRUE(fs::exists(bash->session_dir().path() / "invalid")) << contents;
    }
}

// Records the documented limitations that involve processes running as the user
// (ARCHITECTURE.md, "Session token"). If one of these assertions starts failing, the
// exposure has changed, and the documentation must change with it.
TEST(InitScript, SameUserExposureIsAsDocumented)
{
    IntegratedBash bash(std::nullopt);
    bash.type("echo $$ > ~/pid; ls -l /proc/self/fd > ~/child-fds; echo done-$((40+2))\n");
    ASSERT_TRUE(bash.wait_for("done-42")) << "the commands should finish";

    // No longer a limitation: bash's initial environment block holds only the file's path,
    // and the file is gone.
    std::string pid = bash.read_home_file("pid");
    pid.erase(pid.find_last_not_of("\n") + 1);
    const std::string environ = ben::shell::testing::read_file("/proc/" + pid + "/environ");
    EXPECT_EQ(environ.find(bash.token_hex()), std::string::npos);
    EXPECT_NE(environ.find(kTokenFileEnvVar), std::string::npos);
    EXPECT_FALSE(fs::exists(bash.token_file()));

    // Limitation: programs started from the shell inherit the command pipe descriptor.
    EXPECT_NE(bash.read_home_file("child-fds").find(bash.fifo().string()), std::string::npos);
}

} // namespace
