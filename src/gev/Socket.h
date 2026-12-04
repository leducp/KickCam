#ifndef KICKCAM_GEV_SOCKET_H
#define KICKCAM_GEV_SOCKET_H

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <system_error>

#include "kickcam/duration.h"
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

        // The kernel caps the size at net.core.rmem_max on Linux.
        std::expected<void, std::error_code> set_receive_buffer(int bytes);

        // Sets or clears the IP don't fragment bit of the datagrams sent: a datagram larger than the path MTU then
        // fails with EMSGSIZE instead of being fragmented.
        std::expected<void, std::error_code> set_dont_fragment(bool enable);

        // A non-zero interface index sends through that interface, even when no route leads there.
        std::expected<void, std::error_code> send(Endpoint const& to, std::span<uint8_t const> datagram);

        // Sends header and payload as one datagram, without copying them.
        std::expected<void, std::error_code> send(Endpoint const& to, std::span<uint8_t const> header, std::span<uint8_t const> payload);

        struct Received
        {
            std::size_t size;
            Endpoint from; // interface_index is the interface the datagram arrived on
            Ipv4 to;       // the local address the datagram was sent to
        };

        // Fails with Errc::timeout at the deadline. A datagram longer than buffer is truncated.
        std::expected<Received, std::error_code> receive(std::span<uint8_t> buffer, steady_clock::time_point deadline);

    private:
        Socket(int fd, uint16_t port);

        int fd_;
        uint16_t port_;
    };
}

#endif
