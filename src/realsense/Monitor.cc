#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <system_error>
#include <tuple>
#include <thread>

#include "System.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "realsense/Monitor.h"

namespace kickcam::realsense
{
    namespace
    {
        constexpr std::size_t BUFFER_SIZE = 1024;
        constexpr std::size_t HEADER_SIZE = 4;  // the opcode echo
        constexpr std::size_t SIZE_OFFSET = 1020;
        constexpr uint16_t COMMAND_LENGTH = 20; // the bytes after the length and the magic
        constexpr uint16_t MAGIC = 0xCDAB;
        constexpr nanoseconds LOCK_TIMEOUT = 5s;
        constexpr nanoseconds LOCK_POLL = 10ms;
    }

    Monitor::Monitor(Query query, int fd)
        : query_{std::move(query)}
        , fd_{fd}
    {
    }

    result<std::vector<uint8_t>> Monitor::send(Command const& command)
    {
        if (not std::ranges::contains(MONITOR_COMMANDS, command))
        {
            std::abort();
        }
        std::array<uint8_t, BUFFER_SIZE> buffer{};
        store<std::endian::little>(&buffer[0], COMMAND_LENGTH);
        store<std::endian::little>(&buffer[2], MAGIC);
        uint32_t const fields[]{command.opcode, command.p1, command.p2, command.p3, command.p4};
        for (std::size_t i = 0; i < std::size(fields); ++i)
        {
            store<std::endian::little>(&buffer[4 + 4 * i], fields[i]);
        }

        struct flock whole{};
        whole.l_type = F_WRLCK;
        whole.l_whence = SEEK_SET;
        auto const deadline = steady_clock::now() + LOCK_TIMEOUT;
        while (::fcntl(fd_, F_OFD_SETLK, &whole) < 0)
        {
            std::error_code error = last_error().error();
            if (error == std::errc::resource_unavailable_try_again or error == std::errc::permission_denied)
            {
                error = Errc::busy;
                if (steady_clock::now() < deadline)
                {
                    std::this_thread::sleep_for(LOCK_POLL);
                    continue;
                }
            }
            return std::unexpected(error);
        }
        auto done = query_(DEPTH_UNIT, selector::HARDWARE_MONITOR, request::SET_CUR, buffer);
        if (done)
        {
            done = when_ready([&]
            {
                auto read = query_(DEPTH_UNIT, selector::HARDWARE_MONITOR, request::GET_CUR, buffer);
                if (not read)
                {
                    return result<void>{std::unexpected(mapped(read.error()))};
                }
                return read;
            });
        }
        whole.l_type = F_UNLCK;
        std::ignore = ::fcntl(fd_, F_OFD_SETLK, &whole);
        if (not done)
        {
            return std::unexpected(mapped(done.error()));
        }

        if (load<std::endian::little, uint32_t>(&buffer[0]) != command.opcode)
        {
            return make_unexpected(Errc::device_error);
        }
        uint32_t const size = load<std::endian::little, uint32_t>(&buffer[SIZE_OFFSET]);
        if (size > SIZE_OFFSET - HEADER_SIZE)
        {
            return make_unexpected(Errc::protocol_error);
        }
        return std::vector<uint8_t>(buffer.begin() + HEADER_SIZE, buffer.begin() + HEADER_SIZE + size);
    }
}
