#include "terminal.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <pty.h>
#include <termios.h>

#include <optional>
#include <utility>

#include "file_descriptor.hpp"

namespace
{

using ben::shell::FileDescriptor;
using ben::shell::RawModeGuard;

struct Pty
{
    FileDescriptor master;
    FileDescriptor slave;
};

Pty open_pty()
{
    int master = -1;
    int slave = -1;
    EXPECT_EQ(::openpty(&master, &slave, nullptr, nullptr, nullptr), 0);
    return Pty{.master = FileDescriptor(master), .slave = FileDescriptor(slave)};
}

termios settings(int descriptor)
{
    termios result{};
    EXPECT_EQ(::tcgetattr(descriptor, &result), 0);
    return result;
}

TEST(RawModeGuard, RawModeLastsAsLongAsTheGuard)
{
    const Pty pty = open_pty();
    const termios before = settings(pty.slave.get());
    ASSERT_NE(before.c_lflag & (ICANON | ECHO), 0u) << "a new terminal starts in cooked mode";
    {
        const auto guard = RawModeGuard::enable_on(pty.slave.get());
        ASSERT_TRUE(guard.has_value());
        const termios raw = settings(pty.slave.get());
        EXPECT_EQ(raw.c_lflag & (ICANON | ECHO | ISIG), 0u);
        EXPECT_EQ(raw.c_oflag & OPOST, 0u);
    }
    const termios after = settings(pty.slave.get());
    EXPECT_EQ(after.c_lflag, before.c_lflag);
    EXPECT_EQ(after.c_iflag, before.c_iflag);
    EXPECT_EQ(after.c_oflag, before.c_oflag);
}

TEST(RawModeGuard, OnlyTheLastOwnerRestores)
{
    const Pty pty = open_pty();
    const termios before = settings(pty.slave.get());
    std::optional<RawModeGuard> moved;
    {
        RawModeGuard guard = RawModeGuard::enable_on(pty.slave.get()).value();
        moved.emplace(std::move(guard));
    }
    EXPECT_EQ(settings(pty.slave.get()).c_lflag & ICANON, 0u) << "the moved-from guard restored nothing";
    moved.reset();
    EXPECT_EQ(settings(pty.slave.get()).c_lflag, before.c_lflag);
}

TEST(RawModeGuard, ANonTerminalIsAnError)
{
    const FileDescriptor null(::open("/dev/null", O_RDWR | O_CLOEXEC));
    const auto guard = RawModeGuard::enable_on(null.get());
    ASSERT_FALSE(guard.has_value());
    EXPECT_EQ(guard.error().message, "Inappropriate ioctl for device (os error 25)");
}

TEST(TerminalSize, TputDigitsAreReadLikeACount)
{
    using ben::shell::tput_digits;
    EXPECT_EQ(tput_digits("80\n"), 80);
    EXPECT_EQ(tput_digits("1x2"), 12);
    EXPECT_EQ(tput_digits(""), 0);
    EXPECT_EQ(tput_digits("65536"), 0) << "a 16-bit count wraps around";
}

} // namespace
