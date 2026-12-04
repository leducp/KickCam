#ifndef KICKCAM_GEV_SOCKET_H
#define KICKCAM_GEV_SOCKET_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <system_error>

#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    // UDP socket bound to every local address, allowed to broadcast.
    class Socket
    {
    public:
        // Port 0 picks a free port.
        static std::expected<Socket, std::error_code> open(uint16_t port);

        Socket(Socket&& other) noexcept;
        Socket& operator=(Socket&& other) noexcept;
        ~Socket();

        uint16_t port() const;

        // A non-zero interface index sends through that interface, even when no route leads there.
        std::expected<void, std::error_code> send(Endpoint const& to, std::span<uint8_t const> datagram);

        struct Received
        {
            std::size_t size;
            Endpoint from; // interface_index is the interface the datagram arrived on
        };

        // Fails with Errc::timeout at the deadline. A datagram longer than buffer is truncated.
        std::expected<Received, std::error_code> receive(std::span<uint8_t> buffer, std::chrono::steady_clock::time_point deadline);

    private:
        Socket(int fd, uint16_t port);

        int fd_;
        uint16_t port_;
    };
}

#endif
