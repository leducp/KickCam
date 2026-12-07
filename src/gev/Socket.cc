#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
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
    result<Socket> Socket::open(uint16_t port)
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

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd, reinterpret_cast<sockaddr const*>(&address), sizeof(address)) < 0)
        {
            return last_error();
        }

        socklen_t size = sizeof(address);
        if (::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size) < 0)
        {
            return last_error();
        }
        socket.port_ = ntohs(address.sin_port);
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
    {
    }

    Socket& Socket::operator=(Socket&& other) noexcept
    {
        std::swap(fd_, other.fd_);
        std::swap(port_, other.port_);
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
            auto const remaining = ceil<milliseconds>(deadline - steady_clock::now());
            pollfd waiting{fd_, POLLIN, 0};
            int ready = ::poll(&waiting, 1, static_cast<int>(std::clamp<int64_t>(remaining.count(), 0, INT_MAX)));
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

            // poll may report a datagram that recvmsg then drops for a bad checksum: never block here.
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
