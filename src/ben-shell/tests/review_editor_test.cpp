#include "review_editor.hpp"

#include "ben/shell/chat_settings.hpp"

#include "ben/ai.hpp"
#include "file_descriptor.hpp"
#include "session_dir.hpp"
#include "terminal.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

std::string read_all(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// Editors are shell scripts here, run as `sh <script> <file>`: Ben starts `sh` itself and gives it the file.
struct Editors
{
    SessionDir dir = SessionDir::create().value();
    FileDescriptor input{::open("/dev/null", O_RDONLY | O_CLOEXEC)};
    FileDescriptor output{::open("/dev/null", O_WRONLY | O_CLOEXEC)};
    int scripts = 0;

    // The command that runs `body` with the file as `$1`.
    std::string script(const std::string& body)
    {
        const fs::path path = dir.create_private_file("editor" + std::to_string(++scripts) + ".sh", body).value();
        return "sh " + path.string();
    }

    [[nodiscard]] fs::path where(const std::string& name) const
    {
        return dir.path() / name;
    }

    [[nodiscard]] EditorRun run(std::string command) const
    {
        return EditorRun{
            .command = std::move(command),
            .directory = dir.path(),
            .terminal = EditorTerminal{.input = input.get(), .output = output.get()},
            .should_stop = {}};
    }

    // The editor's own directories that are still there.
    [[nodiscard]] std::vector<std::string> review_directories() const
    {
        std::vector<std::string> found;
        for (const fs::directory_entry& entry : fs::directory_iterator(dir.path()))
        {
            if (entry.path().filename().string().starts_with("review-"))
            {
                found.push_back(entry.path().filename().string());
            }
        }
        return found;
    }
};

TEST(ChooseEditor, ConfiguredComesFirstThenVisualThenEditorThenNanoThenVi)
{
    SessionDir bin = SessionDir::create().value();
    EXPECT_EQ(choose_editor("", "code --wait", "emacs", "").command, "code --wait");
    EXPECT_EQ(choose_editor("", "", "emacs -nw", "").command, "emacs -nw");
    EXPECT_EQ(choose_editor("", "  \t", "\n", "").command, "vi") << "blank values are not editors";
    EXPECT_EQ(choose_editor("", "", "", bin.path().string()).command, "vi") << "no nano on the path";
    const fs::path nano = bin.create_private_file("nano", "#!/bin/sh\n").value();
    ASSERT_EQ(::chmod(nano.c_str(), 0700), 0);
    EXPECT_EQ(choose_editor("", "", "", "/nonexistent:" + bin.path().string()).command, "nano");
    EXPECT_EQ(choose_editor("", "", "", ":" + std::string("/nonexistent")).command, "vi")
        << "an empty entry is not searched";
}

TEST(ChooseEditor, TheReviewEditorSettingTakesPrecedenceOverEveryOtherEditor)
{
    SessionDir bin = SessionDir::create().value();
    const fs::path nano = bin.create_private_file("nano", "#!/bin/sh\n").value();
    ASSERT_EQ(::chmod(nano.c_str(), 0700), 0);

    const EditorChoice chosen = choose_editor("code --wait", "emacs", "pico", bin.path().string());
    EXPECT_EQ(chosen.command, "code --wait");
    EXPECT_TRUE(chosen.configured);

    for (const EditorChoice& other :
         {choose_editor("", "emacs", "pico", bin.path().string()), choose_editor("", "", "pico", ""),
          choose_editor("", "", "", bin.path().string()), choose_editor("", "", "", "")})
    {
        EXPECT_FALSE(other.configured) << other.command;
    }
    EXPECT_EQ(choose_editor("vim", "", "", "").command, "vim");
}

TEST(ChooseEditor, ABlankSettingIsNoSettingAndTheEnvironmentIsUsed)
{
    const EditorChoice chosen = choose_editor("  \t", "emacs", "", "");
    EXPECT_EQ(chosen.command, "emacs");
    EXPECT_FALSE(chosen.configured);
}

TEST(ChooseEditor, ANanoThatCannotBeRunIsNotChosen)
{
    SessionDir bin = SessionDir::create().value();
    ASSERT_TRUE(bin.create_private_file("nano", "#!/bin/sh\n").has_value()); // mode 0600: not executable
    EXPECT_EQ(choose_editor("", "", "", bin.path().string()).command, "vi");
}

TEST(EditText, TheEditorIsRunWithItsArgumentsAndTheFileLast)
{
    Editors editors;
    const fs::path record = editors.where("args");
    // A command with arguments and quoting, as `code --wait` or `emacsclient -c -a ""` have.
    const std::string command =
        editors.script("for argument in \"$@\"; do printf '[%s]' \"$argument\"; done > " + record.string() + "\n");
    const auto saved = edit_text(editors.run(command + " --wait 'two words'"), "text\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    const std::string arguments = read_all(record);
    EXPECT_TRUE(arguments.starts_with("[--wait][two words][")) << arguments;
    EXPECT_TRUE(arguments.find("/context.txt]") != std::string::npos) << arguments;
}

TEST(EditText, TheFileIsPrivateInADirectoryOfItsOwnAndHoldsTheText)
{
    Editors editors;
    const fs::path record = editors.where("seen");
    // The permission bits in octal: GNU `stat` on Linux, BSD `stat` on macOS.
#if defined(__APPLE__)
    const std::string mode = "stat -f '%Lp'";
#else
    const std::string mode = "stat -c '%a'";
#endif
    const std::string command = editors.script(
        mode + " \"$1\" > " + record.string() + "\n" + mode + " \"$(dirname \"$1\")\" >> " + record.string() +
        "\ncat \"$1\" >> " + record.string() + "\ndirname \"$1\" >> " + record.string() + "\n");
    const auto saved = edit_text(editors.run(command), "the context\nsecond line\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(*saved, "the context\nsecond line\n") << "unchanged text comes back as it was";
    const std::string seen = read_all(record);
    EXPECT_TRUE(seen.starts_with("600\n700\nthe context\nsecond line\n")) << seen;
    // Inside the directory it was given, in a directory of its own.
    EXPECT_NE(seen.find(editors.dir.path().string() + "/review-"), std::string::npos) << seen;
}

TEST(EditText, WhatTheEditorSavesIsWhatComesBack)
{
    Editors editors;
    const std::string command = editors.script("printf 'new text\\nline two\\n' > \"$1\"\n");
    const auto saved = edit_text(editors.run(command), "old\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(*saved, "new text\nline two\n");
}

TEST(EditText, AnEditorThatReplacesTheFileInsteadOfWritingIt)
{
    Editors editors;
    // Many editors write a new file and rename it over the old one.
    const std::string command =
        editors.script("printf 'renamed in' > \"$1.new\"\nchmod 600 \"$1.new\"\nmv \"$1.new\" \"$1\"\n");
    const auto saved = edit_text(editors.run(command), "old\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(*saved, "renamed in");
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, EverythingIsRemovedAfterwardsSwapAndBackupFilesToo)
{
    Editors editors;
    const std::string command = editors.script(
        "d=$(dirname \"$1\")\ntouch \"$d/.context.txt.swp\" \"$d/context.txt~\" \"$d/#context.txt#\"\n"
        "printf changed > \"$1\"\n");
    const auto saved = edit_text(editors.run(command), "old\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, ACommandThatFailsLeavesNothingBehindAndIsNotTakenAsSaved)
{
    Editors editors;
    const fs::path where = editors.where("dir");
    const std::string failing =
        editors.script("dirname \"$1\" > " + where.string() + "\nprintf 'changed anyway' > \"$1\"\nexit 3\n");
    const auto failed = edit_text(editors.run(failing), "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_NE(failed.error().find("status 3"), std::string::npos) << failed.error();
    EXPECT_NE(failed.error().find("not used"), std::string::npos);
    EXPECT_TRUE(editors.review_directories().empty());
    std::string directory = read_all(where);
    while (!directory.empty() && directory.back() == '\n')
    {
        directory.pop_back();
    }
    EXPECT_FALSE(directory.empty());
    EXPECT_FALSE(fs::exists(directory));
}

TEST(EditText, AMissingEditorIsSaidSoAndLeavesNothingBehind)
{
    Editors editors;
    const auto failed = edit_text(editors.run("no-such-editor-for-ben-tests"), "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_NE(failed.error().find("not found"), std::string::npos) << failed.error();
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, AConfiguredEditorThatIsMissingIsReportedByNameAndNoTextIsReturned)
{
    // `edit_text` runs the one command it is given, so no other editor is ever tried in its place.
    Editors editors;
    EditorRun run = editors.run("no-such-configured-editor-for-ben-tests --wait");
    run.configured = true;
    const auto failed = edit_text(run, "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), "review-editor not found: not used");
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, AConfiguredEditorThatFailsIsReportedByNameAndItsTextIsNotTaken)
{
    Editors editors;
    const std::string command = editors.script("printf changed > \"$1\"\nexit 4\n");
    EditorRun run = editors.run(command);
    run.configured = true;
    const auto failed = edit_text(run, "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), "review-editor exit 4: not used");
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, AConfiguredEditorThatCannotBeExecutedIsReportedByName)
{
    Editors editors;
    const fs::path file = editors.dir.create_private_file("not-executable", "#!/bin/sh\n").value(); // mode 0600
    EditorRun run = editors.run(file.string());
    run.configured = true;
    const auto failed = edit_text(run, "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), "review-editor not executable: not used");
}

TEST(EditText, AConfiguredEditorWithArgumentsAndQuotingRunsAndItsFileIsHandedOverSecurely)
{
    Editors editors;
    const fs::path args = editors.where("args");
    const std::string command =
        editors.script("printf '%s\\n' \"$#\" \"$1\" \"$2\" > " + args.string() + "\nprintf 'new text\\n' > \"$3\"\n");
    EditorRun run = editors.run(command + " --wait 'two words'");
    run.configured = true;
    const auto saved = edit_text(run, "old\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(*saved, "new text\n");
    EXPECT_EQ(read_all(args), "3\n--wait\ntwo words\n");
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(SplitEditorCommand, SplitsOnBlanksAndHonoursQuotesAndBackslashes)
{
    using Words = std::vector<std::string>;
    EXPECT_EQ(split_editor_command("vim").value(), Words{"vim"});
    EXPECT_EQ(split_editor_command("  code \t --wait  ").value(), (Words{"code", "--wait"}));
    EXPECT_EQ(split_editor_command("\"/opt/my editor/ed\" -w").value(), (Words{"/opt/my editor/ed", "-w"}));
    EXPECT_EQ(split_editor_command("'/opt/my editor/ed' -w").value(), (Words{"/opt/my editor/ed", "-w"}));
    EXPECT_EQ(split_editor_command("/opt/my\\ editor/ed").value(), Words{"/opt/my editor/ed"});
    EXPECT_EQ(split_editor_command("ed 'a \"b\" \\c'").value(), (Words{"ed", "a \"b\" \\c"}));
    EXPECT_EQ(split_editor_command("ed \"a \\\" \\\\ \\n\"").value(), (Words{"ed", "a \" \\ \\n"}));
    EXPECT_EQ(split_editor_command("ed \"\" ''").value(), (Words{"ed", "", ""})) << "empty quotes are empty words";
    EXPECT_EQ(split_editor_command("ed a'b c'\"d e\"f").value(), (Words{"ed", "ab cd ef"}));
}

TEST(SplitEditorCommand, NothingIsExpandedOrInterpreted)
{
    using Words = std::vector<std::string>;
    EXPECT_EQ(
        split_editor_command("ed $HOME ${X} $(id) `id` ~ ~/f * ? [a] ; | & > < # !").value(),
        (Words{
            "ed", "$HOME", "${X}", "$(id)", "`id`", "~", "~/f", "*", "?", "[a]", ";", "|", "&", ">", "<", "#", "!"}));
    EXPECT_EQ(split_editor_command("X=1 vim").value(), (Words{"X=1", "vim"})) << "no environment prefix";
    EXPECT_EQ(split_editor_command("ed 'a;b' \"$(id)\"").value(), (Words{"ed", "a;b", "$(id)"}));
}

TEST(SplitEditorCommand, RefusesWhatCannotBeSplit)
{
    for (const std::string_view bad : {"", "   ", "ed 'open", "ed \"open", "ed \\", "ed \"a\\", "\"\"", "'' x"})
    {
        EXPECT_FALSE(split_editor_command(bad).has_value()) << bad;
    }
}

TEST(EditText, TheEditorIsStartedDirectlyAndNoShellEvaluatesTheCommand)
{
    Editors editors;
    const fs::path spaced = editors.where("my editors");
    ASSERT_TRUE(fs::create_directory(spaced));
    const fs::path record = editors.where("record");
    const fs::path marker = editors.where("marker");
    const fs::path program = spaced / "ed";
    {
        std::ofstream script(program);
        script << "#!/bin/sh\nprintf '[%s]' \"$1\" \"$2\" \"$3\" \"$4\" \"$5\" \"$6\" > " << record.string()
               << "\nprintf 'new text\\n' > \"$7\"\n";
    }
    ASSERT_EQ(::chmod(program.c_str(), 0700), 0);
    const std::string command = "\"" + program.string() + "\" '$(touch " + marker.string() + ")' ';touch " +
                                marker.string() + "' '`touch " + marker.string() + "`' $HOME ~/x *";
    EditorRun run = editors.run(command);
    run.configured = true;
    const auto saved = edit_text(run, "old\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(*saved, "new text\n");
    EXPECT_EQ(
        read_all(record), "[$(touch " + marker.string() + ")][;touch " + marker.string() + "][`touch " +
                              marker.string() + "`][$HOME][~/x][*]");
    EXPECT_FALSE(fs::exists(marker)) << "a shell evaluated the setting";
}

TEST(EditText, ACommandWithAnUnclosedQuoteIsReportedAndNothingRuns)
{
    Editors editors;
    const fs::path marker = editors.where("marker");
    EditorRun run = editors.run("sh -c 'touch " + marker.string());
    run.configured = true;
    const auto failed = edit_text(run, "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), "review-editor is not a valid command: not used");
    EXPECT_LE(failed.error().size(), 48U);
    EXPECT_FALSE(fs::exists(marker));
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, AConfiguredEditorEndedBySignalIsReportedByName)
{
    Editors editors;
    const std::string command = editors.script("printf changed > \"$1\"\nkill -TERM $$\nsleep 5\n");
    EditorRun run = editors.run(command);
    run.configured = true;
    const auto failed = edit_text(run, "old\n");
    ASSERT_FALSE(failed.has_value());
    // Through the shell that runs the command, which may report the signal as 128 plus its number.
    EXPECT_TRUE(
        failed.error() == "review-editor signal 15: not used" || failed.error() == "review-editor exit 143: not used")
        << failed.error();
    EXPECT_LE(failed.error().size(), 39U) << "it must fit the shelf's notice";
}

TEST(EditText, AConfiguredEditorsFailuresAllFitTheShelfsNoticeAndEndWithNotUsed)
{
    Editors editors;
    for (const std::string& command :
         {std::string("no-such-configured-editor-for-ben-tests"), editors.script("exit 123456\n"),
          editors.script("exit 255\n")})
    {
        EditorRun run = editors.run(command);
        run.configured = true;
        const auto failed = edit_text(run, "old\n");
        ASSERT_FALSE(failed.has_value());
        EXPECT_LE(failed.error().size(), 39U) << failed.error();
        EXPECT_TRUE(failed.error().ends_with(": not used")) << failed.error();
    }
}

TEST(EditText, AnEditorThatIsNotConfiguredIsNamedPlainly)
{
    Editors editors;
    const auto failed = edit_text(editors.run("no-such-editor-for-ben-tests"), "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), "Editor not found: not used");
}

TEST(EditText, AnEditorEndedBySignalIsNotTakenAsSaved)
{
    Editors editors;
    const std::string command = editors.script("printf changed > \"$1\"\nkill -TERM $$\nsleep 5\n");
    const auto failed = edit_text(editors.run(command), "old\n");
    ASSERT_FALSE(failed.has_value());
    // Through the shell that runs the command, which reports a signal as 128 plus its number.
    EXPECT_TRUE(
        failed.error().find("signal 15") != std::string::npos || failed.error().find("status 143") != std::string::npos)
        << failed.error();
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, ATextOverTheLimitIsRefusedWhateverTheEditorDid)
{
    Editors editors;
    const std::string command = editors.script("head -c 70000 /dev/zero | tr '\\0' a > \"$1\"\n");
    const auto failed = edit_text(editors.run(command), "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_NE(failed.error().find("over 64 KiB"), std::string::npos) << failed.error();
    EXPECT_TRUE(editors.review_directories().empty());
    // Exactly the limit is accepted.
    const std::string at_limit = editors.script("head -c 65536 /dev/zero | tr '\\0' a > \"$1\"\n");
    const auto accepted = edit_text(editors.run(at_limit), "old\n");
    ASSERT_TRUE(accepted.has_value()) << accepted.error();
    EXPECT_EQ(accepted->size(), kMaxEditedBytes);
}

TEST(EditText, ALinkInThePlaceOfTheFileIsNotFollowed)
{
    Editors editors;
    const std::string command = editors.script("rm \"$1\"\nln -s /etc/hostname \"$1\"\n");
    const auto failed = edit_text(editors.run(command), "old\n");
    ASSERT_FALSE(failed.has_value());
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, TheEditorIsGivenTheTerminalsInputAndOutput)
{
    Editors editors;
    int input[2];
    int output[2];
    ASSERT_EQ(::pipe2(input, O_CLOEXEC), 0);
    ASSERT_EQ(::pipe2(output, O_CLOEXEC), 0);
    FileDescriptor input_read(input[0]);
    FileDescriptor input_write(input[1]);
    FileDescriptor output_read(output[0]);
    FileDescriptor output_write(output[1]);
    const std::string typed = "typed in the editor\n";
    ASSERT_EQ(::write(input_write.get(), typed.data(), typed.size()), static_cast<ssize_t>(typed.size()));
    input_write.reset();
    // It reads its keys from its standard input, and draws on its standard output and error.
    const std::string command = editors.script("cat > \"$1\"\necho drawn\necho also-drawn >&2\n");
    EditorRun run = editors.run(command);
    run.terminal = EditorTerminal{.input = input_read.get(), .output = output_write.get()};
    const auto saved = edit_text(run, "old\n");
    ASSERT_TRUE(saved.has_value()) << saved.error();
    EXPECT_EQ(*saved, typed);
    output_write.reset();
    char buffer[128] = {};
    const ssize_t count = ::read(output_read.get(), buffer, sizeof buffer - 1);
    ASSERT_GT(count, 0);
    EXPECT_EQ(std::string(buffer, static_cast<std::size_t>(count)), "drawn\nalso-drawn\n");
}

TEST(EditText, DescriptorsOfBensOwnAreNotInheritedByTheEditor)
{
    Editors editors;
    // A descriptor that is not close-on-exec, as one that a library forgot to mark would be.
    const fs::path leaked = editors.where("leaked-descriptor");
    const int leak = ::open(leaked.c_str(), O_CREAT | O_RDWR, 0600);
    ASSERT_GE(leak, 0);
    const fs::path record = editors.where("descriptors");
    // The file each of the editor's descriptors names: from /proc on Linux, from `lsof` on
    // macOS, which has no /proc (`-d 0-65535`: descriptors only, not the directory or program).
#if defined(__APPLE__)
    const std::string command = editors.script(
        "/usr/sbin/lsof -a -n -P -p $$ -d 0-65535 -Fn | sed -n 's/^n//p' > " + record.string() + "\nexit 0\n");
#else
    const std::string command =
        editors.script("for f in /proc/$$/fd/*; do readlink \"$f\"; done > " + record.string() + "\nexit 0\n");
#endif
    ASSERT_TRUE(edit_text(editors.run(command), "old\n").has_value());
    ::close(leak);
    const std::string open = read_all(record);
    EXPECT_NE(open.find("/dev/null"), std::string::npos) << open;
    EXPECT_EQ(open.find("leaked-descriptor"), std::string::npos) << open;
}

TEST(EditText, ARunningEditorIsEndedWhenTheShellIsGone)
{
    Editors editors;
    const std::string command = editors.script("sleep 30\n");
    std::atomic<bool> gone = false;
    EditorRun run = editors.run(command);
    run.should_stop = [&gone]
    {
        return gone.load();
    };
    std::jthread flipper(
        [&gone]
        {
            std::this_thread::sleep_for(150ms);
            gone = true;
        });
    const auto started = std::chrono::steady_clock::now();
    const auto failed = edit_text(run, "old\n");
    EXPECT_LT(std::chrono::steady_clock::now() - started, 5s);
    ASSERT_FALSE(failed.has_value());
    EXPECT_NE(failed.error().find("not used"), std::string::npos);
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditText, WithoutAnEditorOrADirectoryNothingRuns)
{
    Editors editors;
    EXPECT_FALSE(edit_text(editors.run(""), "old\n").has_value());
    EditorRun run = editors.run("true");
    run.directory = editors.where("does-not-exist");
    EXPECT_FALSE(edit_text(run, "old\n").has_value());
}

// ---- The terminal: a child with a pseudo-terminal as its controlling terminal, as Ben has one. ----

// Runs `body(slave)` in a child process that is a session leader with the pseudo-terminal's slave as its
// controlling terminal, and returns what `body` returned. The child ends itself if it hangs.
std::string with_controlling_terminal(const std::function<std::string(int slave)>& body)
{
    int master = -1;
    int slave = -1;
    EXPECT_EQ(::openpty(&master, &slave, nullptr, nullptr, nullptr), 0);
    int report[2];
    EXPECT_EQ(::pipe2(report, O_CLOEXEC), 0);
    const pid_t child = ::fork();
    if (child == 0)
    {
        ::alarm(30);
        ::setsid();
        ::ioctl(slave, TIOCSCTTY, 0);
        const std::string result = body(slave);
        const ssize_t ignored = ::write(report[1], result.data(), result.size());
        (void)ignored;
        ::_exit(0);
    }
    ::close(slave);
    ::close(report[1]);
    // The terminal's output is read and dropped meanwhile, as a terminal would show it. Unread, it
    // would hold the child: on macOS a PTY's TCSADRAIN, and the exit of its session leader, wait
    // until the master side has read everything written to the terminal.
    std::string result;
    char buffer[512];
    bool terminal_open = true;
    while (true)
    {
        pollfd entries[2] = {
            {.fd = report[0], .events = POLLIN, .revents = 0},
            {.fd = terminal_open ? master : -1, .events = POLLIN, .revents = 0}};
        if (::poll(entries, 2, -1) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            break;
        }
        if (entries[1].revents != 0 && ::read(master, buffer, sizeof buffer) <= 0)
        {
            // The terminal's side is closed (EIO): only the report is left to read.
            terminal_open = false;
        }
        if (entries[0].revents == 0)
        {
            continue;
        }
        const ssize_t count = ::read(report[0], buffer, sizeof buffer);
        if (count > 0)
        {
            result.append(buffer, static_cast<std::size_t>(count));
        }
        else if (count == 0 || errno != EINTR)
        {
            break;
        }
    }
    ::close(report[0]);
    int status = 0;
    ::waitpid(child, &status, 0);
    ::close(master);
    return result;
}

// The local flags a restore puts back. On macOS the kernel sets `PENDIN`, a state flag ("retype
// pending input"), whenever a terminal goes back to canonical mode, whatever was saved; every
// other flag must be as it was.
tcflag_t local_flags(const termios& settings)
{
#if defined(__APPLE__)
    return settings.c_lflag & ~static_cast<tcflag_t>(PENDIN);
#else
    return settings.c_lflag;
#endif
}

bool same_modes(const termios& left, const termios& right)
{
    return left.c_iflag == right.c_iflag && left.c_oflag == right.c_oflag && left.c_cflag == right.c_cflag &&
           local_flags(left) == local_flags(right) && std::memcmp(left.c_cc, right.c_cc, sizeof left.c_cc) == 0;
}

// Prints `foreground` if the shell's process group is the terminal's foreground group, and
// `background` if not: fields 5 and 8 of /proc/$$/stat on Linux; macOS has no /proc, and `ps`
// shows the same two numbers.
#if defined(__APPLE__)
const std::string kForegroundCheck =
    "ps -o pgid=,tpgid= -p $$ | awk '{ print ($1 == $2) ? \"foreground\" : \"background\" }'";
#else
const std::string kForegroundCheck = "awk '{ print ($5 == $8) ? \"foreground\" : \"background\" }' /proc/$$/stat";
#endif

// What the child reports about a run of an editor on its terminal.
std::string run_on_terminal(const fs::path& directory, const std::string& command)
{
    return with_controlling_terminal(
        [&](int slave) -> std::string
        {
            std::expected<RawModeGuard, IoError> guard = RawModeGuard::enable_on(slave);
            if (!guard)
            {
                return "no raw mode";
            }
            termios raw{};
            ::tcgetattr(slave, &raw);
            const EditorRun run{
                .command = command,
                .directory = directory,
                .terminal = EditorTerminal{.input = slave, .output = slave, .modes = &*guard},
                .should_stop = {}};
            const auto saved = edit_text(run, "old\n");
            termios after{};
            ::tcgetattr(slave, &after);
            std::string report = saved ? "saved=" + *saved : "error=" + saved.error() + "\n";
            report += std::format(
                "|foreground={}|raw={}", ::tcgetpgrp(slave) == ::getpgrp() ? "ben" : "other",
                same_modes(raw, after) ? "restored" : "changed");
            return report;
        });
}

TEST(EditorTerminal, TheEditorIsInFrontOfTheTerminalWithItsOriginalSettingsAndBenGetsBothBack)
{
    Editors editors;
    const fs::path record = editors.where("terminal");
    // The editor's group is the terminal's foreground group, and the terminal is not in Ben's raw mode.
    const std::string command = editors.script(
        kForegroundCheck + " > " + record.string() + "\nstty -a >> " + record.string() + "\nprintf edited > \"$1\"\n");
    const std::string report = run_on_terminal(editors.dir.path(), command);
    EXPECT_NE(report.find("saved=edited"), std::string::npos) << report;
    EXPECT_NE(report.find("foreground=ben"), std::string::npos) << report;
    EXPECT_NE(report.find("raw=restored"), std::string::npos) << report;
    const std::string seen = read_all(record);
    EXPECT_TRUE(seen.starts_with("foreground\n")) << seen;
    EXPECT_EQ(seen.find("-icanon"), std::string::npos) << "the editor's terminal is not raw: " << seen;
    EXPECT_EQ(seen.find("-isig"), std::string::npos) << seen;
}

TEST(EditorTerminal, AnEditorThatLeavesTheTerminalChangedDoesNotLeaveItThatWay)
{
    Editors editors;
    const std::string command = editors.script("stty raw -echo\nprintf edited > \"$1\"\nstty -isig\n");
    const std::string report = run_on_terminal(editors.dir.path(), command);
    EXPECT_NE(report.find("saved=edited"), std::string::npos) << report;
    EXPECT_NE(report.find("raw=restored"), std::string::npos) << report;
    EXPECT_NE(report.find("foreground=ben"), std::string::npos) << report;
}

TEST(EditorTerminal, AFailingOrInterruptedEditorStillGivesTheTerminalBack)
{
    Editors editors;
    for (const char* body : {"exit 1\n", "kill -INT $$\nsleep 5\n", "kill -KILL $$\nsleep 5\n", "exit 127\n"})
    {
        SCOPED_TRACE(body);
        const std::string report = run_on_terminal(editors.dir.path(), editors.script(body));
        EXPECT_NE(report.find("error="), std::string::npos) << report;
        EXPECT_NE(report.find("foreground=ben"), std::string::npos) << report;
        EXPECT_NE(report.find("raw=restored"), std::string::npos) << report;
    }
    EXPECT_TRUE(editors.review_directories().empty());
}

TEST(EditorTerminal, CtrlZStopsTheEditorAndBenContinuesItInFront)
{
    Editors editors;
    const fs::path record = editors.where("continued");
    // A stop as Ctrl+Z causes, which stops the editor's whole group: the group is stopped, then continued, and the
    // editor is still in front.
    const std::string command =
        editors.script("kill -STOP 0\n" + kForegroundCheck + " > " + record.string() + "\nprintf continued > \"$1\"\n");
    const std::string report = run_on_terminal(editors.dir.path(), command);
    EXPECT_NE(report.find("saved=continued"), std::string::npos) << report;
    EXPECT_NE(report.find("foreground=ben"), std::string::npos) << report;
    EXPECT_NE(report.find("raw=restored"), std::string::npos) << report;
    EXPECT_EQ(read_all(record), "foreground\n");
}

TEST(EditorTerminal, AnEditorThatKeepsStoppingItselfIsEnded)
{
    Editors editors;
    const std::string command = editors.script("while :; do kill -STOP 0; done\n");
    const std::string report = run_on_terminal(editors.dir.path(), command);
    EXPECT_NE(report.find("error=Editor was ended"), std::string::npos) << report;
    EXPECT_NE(report.find("foreground=ben"), std::string::npos) << report;
    EXPECT_NE(report.find("raw=restored"), std::string::npos) << report;
    EXPECT_TRUE(editors.review_directories().empty());
}

// ---- The saved text, prepared. ----

TEST(PrepareEditedText, TextThatIsAlreadyPreparedComesBackUnchanged)
{
    const std::string text =
        "$ ls\n    directory: ~\n    exit status: 0\n    output:\n        file [redacted: secret]\n";
    const auto edited = prepare_edited_text(text);
    ASSERT_TRUE(edited.has_value()) << edited.error();
    EXPECT_EQ(edited->text, text);
    EXPECT_EQ(edited->redactions, 0U);
    EXPECT_EQ(edited->removed_characters, 0U);
}

TEST(PrepareEditedText, ASecretTheUserTypedIsReplacedByItsMarkerAndCounted)
{
    const std::string secret = "ghp_" + std::string(36, 'a');
    const auto edited = prepare_edited_text("$ git push\nremote: using " + secret + "\nSTRIPE_SECRET=abc123def456\n");
    ASSERT_TRUE(edited.has_value()) << edited.error();
    EXPECT_EQ(edited->text.find(secret), std::string::npos);
    EXPECT_EQ(edited->text.find("abc123def456"), std::string::npos);
    EXPECT_NE(edited->text.find("[redacted:"), std::string::npos) << edited->text;
    EXPECT_EQ(edited->redactions, 2U);
}

TEST(PrepareEditedText, ControlAndInvisibleCharactersAreRemovedAndCounted)
{
    const auto edited = prepare_edited_text(
        std::string(
            "a\x1b[31mred\x1b[0m\r\nb\x07 c\xE2\x80\x8B"
            "d\te"));
    ASSERT_TRUE(edited.has_value()) << edited.error();
    EXPECT_EQ(edited->text, "a[31mred[0m\nb cd    e");
    // Two escapes, the carriage return, the bell and the zero-width space.
    EXPECT_EQ(edited->removed_characters, 5U);
    for (const char character : edited->text)
    {
        EXPECT_TRUE(character == '\n' || (static_cast<unsigned char>(character) >= 0x20 && character != 0x7f));
    }
}

TEST(PrepareEditedText, TextThatIsNotStrictlyUtf8IsRefusedNotRepaired)
{
    for (const std::string& bad :
         {std::string("ok \xFF\xFE"), std::string("\xC0\xAF"), std::string("\xED\xA0\x80"),
          std::string("\xF4\x90\x80\x80"), std::string("truncated \xE2\x82")})
    {
        const auto edited = prepare_edited_text(bad);
        ASSERT_FALSE(edited.has_value()) << bad;
        EXPECT_NE(edited.error().find("UTF-8"), std::string::npos);
        EXPECT_EQ(edited.error().find("ok"), std::string::npos) << "the text is not quoted";
    }
}

TEST(PrepareEditedText, EmptyOrBlankTextAndTextOverTheLimitAreRefused)
{
    EXPECT_FALSE(prepare_edited_text("").has_value());
    EXPECT_FALSE(prepare_edited_text(" \n\t \n").has_value());
    EXPECT_FALSE(prepare_edited_text("\x1b\x07\x01").has_value()) << "nothing but control characters";
    EXPECT_TRUE(prepare_edited_text(std::string(kMaxEditedBytes, 'a')).has_value());
    const auto big = prepare_edited_text(std::string(kMaxEditedBytes + 1, 'a'));
    ASSERT_FALSE(big.has_value());
    EXPECT_NE(big.error().find("64 KiB"), std::string::npos);
}

TEST(PrepareEditedText, TextThatGrowsPastTheLimitWhenItsSecretsAreReplacedIsRefused)
{
    // Each of these is replaced by a marker longer than the value, so the prepared text is over the limit.
    std::string text;
    while (text.size() < kMaxEditedBytes - 40)
    {
        text += "k=AKIA1234567890ABCDEF\n";
    }
    const auto edited = prepare_edited_text(text);
    if (!edited)
    {
        EXPECT_NE(edited.error().find("Prepared text is over"), std::string::npos) << edited.error();
    }
    else
    {
        EXPECT_LE(edited->text.size(), kMaxEditedBytes);
    }
}

TEST(PrepareEditedText, WhatItReturnsIsAlwaysSomethingTheApprovalAcceptsAsItIs)
{
    // Whatever was typed, the prepared text is what `AuthorizedContext` takes without a change: Send cannot fail
    // on text the preview showed, and the preview cannot differ from the approved bytes.
    std::string everything = "text\n";
    for (int code = 0; code < 0x20; ++code)
    {
        everything += static_cast<char>(code);
    }
    everything += "\x7f\xC2\x80\xC2\x85\xC2\x9F\xE2\x80\xA8\xE2\x80\xA9\xE2\x80\xAE\xE2\x80\x8B\xEF\xBB\xBF end\ttab\n";
    const auto edited = prepare_edited_text(everything);
    ASSERT_TRUE(edited.has_value()) << edited.error();
    const auto approved = ben::ai::AuthorizedContext::from_approved_text(edited->text);
    ASSERT_TRUE(approved.has_value()) << approved.error();
    EXPECT_EQ(approved->text(), edited->text);
    // The line feed and the tab of the C0 range are the two that stay, the tab as four spaces.
    EXPECT_EQ(edited->text, "text\n    \n end    tab\n");
}

TEST(PrepareEditedText, MarkersAndOmissionsAreKeptAndNothingIsRestored)
{
    const std::string text =
        "$ cat ~/.aws/credentials\n    output:\n        [output withheld: a command that reads a secret store]\n"
        "        token [redacted: token]\n        [... 12 lines left out ...]\n";
    const auto edited = prepare_edited_text(text);
    ASSERT_TRUE(edited.has_value()) << edited.error();
    EXPECT_EQ(edited->text, text);
}

} // namespace
