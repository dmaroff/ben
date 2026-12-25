#include "random_hex.hpp"

#include <sys/random.h>

#if defined(__APPLE__)
#include <unistd.h>

#include <algorithm>
#endif

#include <cerrno>
#include <vector>

namespace ben::shell
{

std::expected<std::string, IoError> random_hex(std::size_t byte_count)
{
    std::vector<unsigned char> bytes(byte_count);
    std::size_t filled = 0;
    while (filled < byte_count)
    {
#if defined(__APPLE__)
        // The kernel's generator, as `getrandom` on Linux. It fills at most 256 bytes a call,
        // and either fills them all or fails.
        const std::size_t wanted = std::min<std::size_t>(byte_count - filled, 256);
        if (::getentropy(bytes.data() + filled, wanted) != 0)
        {
            return std::unexpected(last_os_error());
        }
        const auto count = static_cast<ssize_t>(wanted);
#else
        // Blocks only until the system's generator is first seeded, early in boot.
        const ssize_t count = ::getrandom(bytes.data() + filled, byte_count - filled, 0);
#endif
        if (count < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return std::unexpected(last_os_error());
        }
        filled += static_cast<std::size_t>(count);
    }

    static constexpr char kDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(byte_count * 2);
    for (const unsigned char byte : bytes)
    {
        hex.push_back(kDigits[byte >> 4]);
        hex.push_back(kDigits[byte & 0x0f]);
    }
    return hex;
}

} // namespace ben::shell
