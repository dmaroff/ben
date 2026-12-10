#include "file_descriptor.hpp"

#include <unistd.h>

#include <utility>

namespace ben::shell
{

FileDescriptor::FileDescriptor(FileDescriptor&& other) noexcept : descriptor_(std::exchange(other.descriptor_, -1))
{
}

FileDescriptor& FileDescriptor::operator=(FileDescriptor&& other) noexcept
{
    if (this != &other)
    {
        reset();
        descriptor_ = std::exchange(other.descriptor_, -1);
    }
    return *this;
}

FileDescriptor::~FileDescriptor()
{
    reset();
}

void FileDescriptor::reset()
{
    if (descriptor_ >= 0)
    {
        // Not retried on EINTR: on Linux the descriptor is closed even then, and a retry
        // could close a descriptor another thread has just opened.
        ::close(descriptor_);
        descriptor_ = -1;
    }
}

} // namespace ben::shell
