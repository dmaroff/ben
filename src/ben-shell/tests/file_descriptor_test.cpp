#include "file_descriptor.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <utility>

namespace
{

using ben::shell::FileDescriptor;

// Whether `descriptor` is open in this process.
bool is_open_in_process(int descriptor)
{
    return ::fcntl(descriptor, F_GETFD) != -1 || errno != EBADF;
}

// Opens /dev/null, which the test then owns.
int open_null()
{
    const int descriptor = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    EXPECT_GE(descriptor, 0);
    return descriptor;
}

TEST(FileDescriptor, DefaultOwnsNothing)
{
    const FileDescriptor descriptor;
    EXPECT_FALSE(descriptor.is_open());
    EXPECT_EQ(descriptor.get(), -1);
}

TEST(FileDescriptor, ClosesWhenDestroyed)
{
    const int raw = open_null();
    {
        const FileDescriptor descriptor(raw);
        EXPECT_TRUE(descriptor.is_open());
        EXPECT_TRUE(is_open_in_process(raw));
    }
    EXPECT_FALSE(is_open_in_process(raw));
}

TEST(FileDescriptor, ResetClosesOnce)
{
    const int raw = open_null();
    FileDescriptor descriptor(raw);
    descriptor.reset();
    EXPECT_FALSE(descriptor.is_open());
    EXPECT_FALSE(is_open_in_process(raw));

    // The number may be reused by a new file; a second reset must not close it.
    const int reused = open_null();
    descriptor.reset();
    EXPECT_TRUE(is_open_in_process(reused));
    ::close(reused);
}

TEST(FileDescriptor, MoveConstructionTransfersOwnership)
{
    const int raw = open_null();
    FileDescriptor first(raw);
    {
        const FileDescriptor second(std::move(first));
        EXPECT_FALSE(first.is_open()); // NOLINT(bugprone-use-after-move): checking the moved-from state.
        EXPECT_EQ(second.get(), raw);
    }
    EXPECT_FALSE(is_open_in_process(raw));
}

TEST(FileDescriptor, MoveAssignmentClosesTheOldDescriptorAndTakesTheNew)
{
    const int old_raw = open_null();
    const int new_raw = open_null();
    FileDescriptor target(old_raw);
    FileDescriptor source(new_raw);

    target = std::move(source);

    EXPECT_FALSE(is_open_in_process(old_raw));
    EXPECT_EQ(target.get(), new_raw);
    EXPECT_FALSE(source.is_open()); // NOLINT(bugprone-use-after-move): checking the moved-from state.
    EXPECT_TRUE(is_open_in_process(new_raw));
}

TEST(FileDescriptor, SelfMoveAssignmentKeepsTheDescriptor)
{
    const int raw = open_null();
    FileDescriptor descriptor(raw);
    FileDescriptor& alias = descriptor;
    descriptor = std::move(alias);
    EXPECT_EQ(descriptor.get(), raw); // NOLINT(bugprone-use-after-move)
    EXPECT_TRUE(is_open_in_process(raw));
}

} // namespace
