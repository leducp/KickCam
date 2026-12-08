#ifndef KICKCAM_GEV_SOCKET_H
#define KICKCAM_GEV_SOCKET_H

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Address.h"

namespace kickcam::gev
{
    constexpr Ipv4 BROADCAST{{255, 255, 255, 255}};

    // poll(2) timeout until deadline, rounded up: 0 once past, at most INT_MAX ms.
    int poll_timeout(steady_clock::time_point deadline);

    class Socket
    {
    public:
        enum class Sharing
        {
            exclusive,
            shared, // other shared sockets may bind the same port, and each one gets every broadcast
        };

        // Port 0 picks a free port. The address 0.0.0.0 binds every local address.
        static result<Socket> open(uint16_t port, Ipv4 address = {}, Sharing sharing = Sharing::exclusive);

        Socket(Socket&& other) noexcept;
        Socket& operator=(Socket&& other) noexcept;
        ~Socket();

        uint16_t port() const;
        int descriptor() const;

        // Returns the size obtained, which the kernel caps at net.core.rmem_max on Linux.
        result<int> set_receive_buffer(int bytes);

        // With don't-fragment set, datagrams larger than the path MTU fail with EMSGSIZE.
        result<void> set_dont_fragment(bool enable);

        // SO_PRIORITY requires Linux (not_implemented elsewhere). Priority -1 and DSCP 0 keep the current settings.
        result<void> set_priority(int priority, uint8_t dscp);

        // A non-zero interface index sends through that interface, even when no route leads there.
        result<void> send(Endpoint const& to, std::span<uint8_t const> datagram);

        // Sends header and payload as one datagram, without copying them.
        result<void> send(Endpoint const& to, std::span<uint8_t const> header, std::span<uint8_t const> payload);

        struct Received
        {
            std::size_t size;
            Endpoint from; // interface_index is the interface the datagram arrived on
            Ipv4 to;       // the local address the datagram was sent to
        };

        // Fails with Errc::timeout at the deadline. A datagram longer than buffer is truncated.
        result<Received> receive(std::span<uint8_t> buffer, steady_clock::time_point deadline);

    private:
        Socket(int fd, uint16_t port);

        int fd_;
        uint16_t port_;
        Ipv4 address_; // bound to, 0.0.0.0 for every local address
    };
}

#endif
