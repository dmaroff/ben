#include "session_dir.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace
{

using ben::shell::SessionDir;
namespace fs = std::filesystem;

SessionDir make_dir()
{
    std::expected<SessionDir, ben::shell::IoError> dir = SessionDir::create();
    EXPECT_TRUE(dir.has_value()) << (dir ? "" : dir.error().message);
    return std::move(dir.value());
}

// The permission bits of `path`, without following a link.
unsigned mode_of(const fs::path& path)
{
    struct stat status{};
    EXPECT_EQ(::lstat(path.c_str(), &status), 0);
    return status.st_mode & 0777;
}

std::string read_file(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

TEST(SessionDir, DirectoryIsPrivateToTheOwner)
{
    const SessionDir dir = make_dir();
    EXPECT_EQ(mode_of(dir.path()), 0700u);
}

TEST(SessionDir, NameHasTheProcessIdAndARandomPart)
{
    const SessionDir dir = make_dir();
    const std::string prefix = "ben-" + std::to_string(::getpid()) + "-";
    const std::string name = dir.path().filename().string();
    ASSERT_TRUE(name.starts_with(prefix)) << name;
    const std::string random = name.substr(prefix.size());
    EXPECT_EQ(random.size(), 32u);
    EXPECT_EQ(random.find_first_not_of("0123456789abcdef"), std::string::npos);
}

TEST(SessionDir, PipeIsAFifoReadableOnlyByTheOwner)
{
    const SessionDir dir = make_dir();
    const auto pipe = dir.create_pipe();
    ASSERT_TRUE(pipe.has_value());
    EXPECT_EQ(pipe->filename(), "commands.fifo");
    EXPECT_TRUE(fs::is_fifo(fs::symlink_status(*pipe)));
    EXPECT_EQ(mode_of(*pipe), 0600u);
}

TEST(SessionDir, PrivateFileIsReadableOnlyByTheOwner)
{
    const SessionDir dir = make_dir();
    const auto file = dir.create_private_file("secret", "contents\n");
    ASSERT_TRUE(file.has_value());
    EXPECT_TRUE(fs::is_regular_file(fs::symlink_status(*file)));
    EXPECT_EQ(mode_of(*file), 0600u);
    EXPECT_EQ(read_file(*file), "contents\n");
}

TEST(SessionDir, PrivateFileIsNeverWrittenThroughAnExistingFileOrLink)
{
    const SessionDir dir = make_dir();
    const auto target = dir.create_private_file("target", "original");
    ASSERT_TRUE(target.has_value());

    const auto existing = dir.create_private_file("target", "replaced");
    ASSERT_FALSE(existing.has_value());
    EXPECT_EQ(existing.error().code, std::errc::file_exists);

    fs::create_symlink(*target, dir.path() / "link");
    const auto link = dir.create_private_file("link", "replaced");
    ASSERT_FALSE(link.has_value());
    EXPECT_EQ(link.error().code, std::errc::file_exists);

    EXPECT_EQ(read_file(*target), "original");
}

TEST(SessionDir, AnExistingDirectoryOrLinkIsNeverReused)
{
    const SessionDir parent = make_dir();
    const fs::path elsewhere = parent.path() / "elsewhere";
    fs::create_directory(elsewhere);
    fs::create_directory(parent.path() / "existing");
    fs::create_directory_symlink(elsewhere, parent.path() / "link");

    for (const char* name : {"existing", "link"})
    {
        const auto dir = SessionDir::create_in(parent.path(), name);
        ASSERT_FALSE(dir.has_value()) << name << " should not be reused";
        EXPECT_EQ(dir.error().code, std::errc::file_exists) << name;
        EXPECT_TRUE(dir.error().message.starts_with("could not create the private session directory " +
                                                    (parent.path() / name).string() + ": File exists (os error 17)"))
            << dir.error().message;
    }
    EXPECT_TRUE(fs::is_symlink(parent.path() / "link")) << "the link is untouched";
    EXPECT_TRUE(fs::is_empty(elsewhere));
}

TEST(SessionDir, SessionsGetDifferentDirectories)
{
    const SessionDir first = make_dir();
    const SessionDir second = make_dir();
    EXPECT_NE(first.path(), second.path());
}

TEST(SessionDir, DestroyingRemovesTheDirectoryAndPipe)
{
    fs::path path;
    fs::path pipe;
    {
        const SessionDir dir = make_dir();
        pipe = dir.create_pipe().value();
        path = dir.path();
    }
    EXPECT_FALSE(fs::exists(fs::symlink_status(pipe)));
    EXPECT_FALSE(fs::exists(fs::symlink_status(path)));
}

TEST(SessionDir, OnlyTheLastOwnerRemovesTheDirectory)
{
    std::optional<SessionDir> moved;
    fs::path path;
    {
        SessionDir dir = make_dir();
        path = dir.path();
        moved.emplace(std::move(dir));
    }
    EXPECT_TRUE(fs::is_directory(path)) << "the moved-from object removed nothing";
    moved.reset();
    EXPECT_FALSE(fs::exists(fs::symlink_status(path)));
}

TEST(SessionDir, CreatingTheSamePipeTwiceFails)
{
    const SessionDir dir = make_dir();
    ASSERT_TRUE(dir.create_pipe().has_value());
    const auto second = dir.create_pipe();
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code, std::errc::file_exists);
}

} // namespace
