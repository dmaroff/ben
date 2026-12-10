// Owns one open POSIX file descriptor and closes it when destroyed. Private to ben-shell.
//
// Move-only: copying would mean two owners closing the same descriptor, and the second
// close could close an unrelated file that reused the number. A moved-from or default
// `FileDescriptor` owns nothing (-1).

#pragma once

namespace ben::shell
{

class FileDescriptor
{
public:
    FileDescriptor() = default;
    explicit FileDescriptor(int descriptor) : descriptor_(descriptor)
    {
    }

    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    FileDescriptor(FileDescriptor&& other) noexcept;
    FileDescriptor& operator=(FileDescriptor&& other) noexcept;
    ~FileDescriptor();

    // The descriptor, still owned by this object; -1 if none.
    [[nodiscard]] int get() const
    {
        return descriptor_;
    }

    [[nodiscard]] bool is_open() const
    {
        return descriptor_ >= 0;
    }

    // Closes the descriptor now, if one is open.
    void reset();

private:
    int descriptor_ = -1;
};

} // namespace ben::shell
