#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <climits>
#include <cstring>
#include <utility>

#include "System.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        int share(int fd)
        {
            int const enable = 1;
#if defined(__APPLE__)
            // BSD gives a broadcast to every socket of the port only with SO_REUSEPORT.
            if (::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &enable, sizeof(enable)) < 0)
            {
                return -1;
            }
#endif
            return ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
        }
    }

    int poll_timeout(steady_clock::time_point deadline)
    {
        auto const now = steady_clock::now();
        if (deadline <= now)
        {
            return 0;
        }
        return static_cast<int>(std::min<int64_t>(ceil<milliseconds>(deadline - now).count(), INT_MAX));
    }

    result<Socket> Socket::open(uint16_t port, Ipv4 address, Sharing sharing)
    {
        int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0)
        {
            return last_error();
        }
        Socket socket{fd, 0};

        int const enable = 1;
        if (::fcntl(fd, F_SETFD, FD_CLOEXEC) < 0
            or ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable)) < 0
            or ::setsockopt(fd, IPPROTO_IP, IP_PKTINFO, &enable, sizeof(enable)) < 0)
        {
            return last_error();
        }

        // For port 0, enable sharing after bind so the kernel picks an unused port.
        bool const shared = sharing == Sharing::shared;
        if (shared and port != 0 and share(fd) < 0)
        {
            return last_error();
        }
        sockaddr_in bound{};
        bound.sin_family = AF_INET;
        bound.sin_port = htons(port);
        std::memcpy(&bound.sin_addr, address.bytes.data(), address.bytes.size());
        if (::bind(fd, reinterpret_cast<sockaddr const*>(&bound), sizeof(bound)) < 0)
        {
            return last_error();
        }
        if (shared and share(fd) < 0)
        {
            return last_error();
        }

        socklen_t size = sizeof(bound);
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &size) < 0)
        {
            return last_error();
        }
        socket.port_ = ntohs(bound.sin_port);
        socket.address_ = address;
        return socket;
    }

    Socket::Socket(int fd, uint16_t port)
        : fd_{fd}
        , port_{port}
    {
    }

    Socket::Socket(Socket&& other) noexcept
        : fd_{std::exchange(other.fd_, -1)}
        , port_{other.port_}
        , address_{other.address_}
    {
    }

    Socket& Socket::operator=(Socket&& other) noexcept
    {
        std::swap(fd_, other.fd_);
        std::swap(port_, other.port_);
        std::swap(address_, other.address_);
        return *this;
    }

    Socket::~Socket()
    {
        if (fd_ >= 0)
        {
            ::close(fd_);
        }
    }

    uint16_t Socket::port() const
    {
        return port_;
    }

    int Socket::descriptor() const
    {
        return fd_;
    }

    result<int> Socket::set_receive_buffer(int bytes)
    {
        if (::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes)) < 0)
        {
            return last_error();
        }
        int obtained = 0;
        socklen_t size = sizeof(obtained);
        if (::getsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &obtained, &size) < 0)
        {
            return last_error();
        }
        return obtained;
    }

    result<void> Socket::set_dont_fragment(bool enable)
    {
#if defined(IP_MTU_DISCOVER)
        int discovery = IP_PMTUDISC_DONT;
        if (enable)
        {
            discovery = IP_PMTUDISC_DO;
        }
        if (::setsockopt(fd_, IPPROTO_IP, IP_MTU_DISCOVER, &discovery, sizeof(discovery)) < 0)
        {
            return last_error();
        }
#else
        int const dont_fragment = enable;
        if (::setsockopt(fd_, IPPROTO_IP, IP_DONTFRAG, &dont_fragment, sizeof(dont_fragment)) < 0)
        {
            return last_error();
        }
#endif
        return {};
    }

    result<void> Socket::set_priority(int priority, uint8_t dscp)
    {
        assert(dscp < 64);
        // Linux sets SO_PRIORITY when IP_TOS changes. Set IP_TOS first.
        if (dscp != 0)
        {
            int const tos = dscp << 2;
            if (::setsockopt(fd_, IPPROTO_IP, IP_TOS, &tos, sizeof(tos)) < 0)
            {
                return last_error();
            }
        }
        if (priority < 0)
        {
            return {};
        }
#if defined(SO_PRIORITY)
        if (::setsockopt(fd_, SOL_SOCKET, SO_PRIORITY, &priority, sizeof(priority)) < 0)
        {
            return last_error();
        }
        return {};
#else
        return make_unexpected(Errc::not_implemented);
#endif
    }

    result<void> Socket::send(Endpoint const& to, std::span<uint8_t const> datagram)
    {
        return send(to, datagram, {});
    }

    result<void> Socket::send(Endpoint const& to, std::span<uint8_t const> header, std::span<uint8_t const> payload)
    {
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(to.port);
        std::memcpy(&address.sin_addr, to.address.bytes.data(), to.address.bytes.size());
        std::array<iovec, 2> io{{
            {const_cast<uint8_t*>(header.data()), header.size()},
            {const_cast<uint8_t*>(payload.data()), payload.size()},
        }};

        msghdr message{};
        message.msg_name = &address;
        message.msg_namelen = sizeof(address);
        message.msg_iov = io.data();
        message.msg_iovlen = io.size();

        alignas(cmsghdr) uint8_t control[CMSG_SPACE(sizeof(in_pktinfo))]{};
        if (to.interface_index != 0)
        {
            message.msg_control = control;
            message.msg_controllen = sizeof(control);
            cmsghdr* header = CMSG_FIRSTHDR(&message);
            header->cmsg_level = IPPROTO_IP;
            header->cmsg_type = IP_PKTINFO;
            header->cmsg_len = CMSG_LEN(sizeof(in_pktinfo));
            in_pktinfo info{};
            info.ipi_ifindex = static_cast<decltype(info.ipi_ifindex)>(to.interface_index);
            // Otherwise the route picks the source address, not the one bound.
            std::memcpy(&info.ipi_spec_dst, address_.bytes.data(), address_.bytes.size());
            std::memcpy(CMSG_DATA(header), &info, sizeof(info));
        }

        if (::sendmsg(fd_, &message, 0) < 0)
        {
            return last_error();
        }
        return {};
    }

    result<Socket::Received> Socket::receive(std::span<uint8_t> buffer, steady_clock::time_point deadline)
    {
        while (true)
        {
            pollfd waiting{fd_, POLLIN, 0};
            int ready = ::poll(&waiting, 1, poll_timeout(deadline));
            if (ready < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                return last_error();
            }
            if (ready == 0)
            {
                if (steady_clock::now() >= deadline)
                {
                    return make_unexpected(Errc::timeout);
                }
                continue;
            }

            sockaddr_in address{};
            iovec io{buffer.data(), buffer.size()};
            alignas(cmsghdr) uint8_t control[CMSG_SPACE(sizeof(in_pktinfo))]{};

            msghdr message{};
            message.msg_name = &address;
            message.msg_namelen = sizeof(address);
            message.msg_iov = &io;
            message.msg_iovlen = 1;
            message.msg_control = control;
            message.msg_controllen = sizeof(control);

            // recvmsg can discard a bad checksum after poll reports readiness.
            ssize_t size = ::recvmsg(fd_, &message, MSG_DONTWAIT);
            if (size < 0)
            {
                if (errno == EINTR or errno == EAGAIN or errno == EWOULDBLOCK)
                {
                    continue;
                }
                return last_error();
            }

            Received received{static_cast<std::size_t>(size), {}, {}};
            std::memcpy(received.from.address.bytes.data(), &address.sin_addr, received.from.address.bytes.size());
            received.from.port = ntohs(address.sin_port);
            for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr; header = CMSG_NXTHDR(&message, header))
            {
                if (header->cmsg_level == IPPROTO_IP and header->cmsg_type == IP_PKTINFO)
                {
                    in_pktinfo info;
                    std::memcpy(&info, CMSG_DATA(header), sizeof(info));
                    received.from.interface_index = static_cast<uint32_t>(info.ipi_ifindex);
                    std::memcpy(received.to.bytes.data(), &info.ipi_addr, received.to.bytes.size());
                }
            }
            return received;
        }
    }
}
