#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <algorithm>

#include "System.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr uint16_t DISCOVERY_ID = 1;

        struct Answer
        {
            gvcp::Ack ack; // a view of the receive buffer
            Endpoint from;
        };

        // Skips datagrams that do not answer our discovery request. Fails with Errc::timeout at the deadline.
        result<Answer> receive_answer(Socket& socket, gvcp::Packet& buffer, steady_clock::time_point deadline)
        {
            while (true)
            {
                auto received = socket.receive(buffer, deadline);
                if (not received)
                {
                    return std::unexpected(received.error());
                }
                auto ack = gvcp::decode(std::span{buffer}.first(received->size));
                if (ack and ack->answer == gvcp::Command::discovery_ack and ack->id == DISCOVERY_ID)
                {
                    return Answer{*ack, received->from};
                }
            }
        }

        result<void> request(Socket& socket, Endpoint const& to, uint8_t flags)
        {
            gvcp::Packet packet;
            return socket.send(to, gvcp::encode(packet, flags, gvcp::Command::discovery, DISCOVERY_ID, {}));
        }

        // Interfaces that are up, have a carrier and can broadcast.
        result<std::vector<uint32_t>> broadcast_interfaces()
        {
            ifaddrs* list = nullptr;
            if (::getifaddrs(&list) < 0)
            {
                return last_error();
            }

            unsigned int const wanted = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
            std::vector<uint32_t> indexes;
            for (ifaddrs* entry = list; entry != nullptr; entry = entry->ifa_next)
            {
                if (entry->ifa_addr == nullptr
                    or entry->ifa_addr->sa_family != AF_INET
                    or (entry->ifa_flags & wanted) != wanted
                    or (entry->ifa_flags & IFF_LOOPBACK) != 0)
                {
                    continue;
                }
                uint32_t index = ::if_nametoindex(entry->ifa_name);
                if (index != 0 and std::ranges::find(indexes, index) == indexes.end())
                {
                    indexes.push_back(index);
                }
            }
            ::freeifaddrs(list);
            return indexes;
        }
    }

    result<std::vector<Discovered>> discover(milliseconds timeout)
    {
        auto socket = Socket::open(0);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        auto interfaces = broadcast_interfaces();
        if (not interfaces)
        {
            return std::unexpected(interfaces.error());
        }

        // One interface that refuses to send does not hide the devices behind the others.
        std::error_code failure;
        std::size_t sent = 0;
        for (uint32_t index : *interfaces)
        {
            auto done = request(*socket, {BROADCAST, GVCP_PORT, index}, gvcp::ACK_REQUIRED | gvcp::BROADCAST_ACK);
            if (done)
            {
                ++sent;
            }
            else
            {
                failure = done.error();
            }
        }
        if (sent == 0 and failure)
        {
            return std::unexpected(failure);
        }

        std::vector<Discovered> devices;
        gvcp::Packet buffer;
        auto const deadline = steady_clock::now() + timeout;
        while (true)
        {
            auto answer = receive_answer(*socket, buffer, deadline);
            if (not answer)
            {
                if (answer.error() == Errc::timeout)
                {
                    return devices;
                }
                return std::unexpected(answer.error());
            }
            // A device that answers with an error does not hide the others.
            auto device = gvcp::decode_discovery(answer->ack, answer->from);
            if (device and std::ranges::find(devices, device->mac, &Discovered::mac) == devices.end())
            {
                devices.push_back(std::move(*device));
            }
        }
    }

    result<Discovered> discover(Endpoint device, milliseconds timeout)
    {
        auto socket = Socket::open(0);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        // A broadcast answer would not cross the routers between us and a remote device.
        auto sent = request(*socket, device, gvcp::ACK_REQUIRED);
        if (not sent)
        {
            return std::unexpected(sent.error());
        }

        gvcp::Packet buffer;
        auto const deadline = steady_clock::now() + timeout;
        while (true)
        {
            auto answer = receive_answer(*socket, buffer, deadline);
            if (not answer)
            {
                return std::unexpected(answer.error());
            }
            if (answer->from.address == device.address and answer->from.port == device.port)
            {
                return gvcp::decode_discovery(answer->ack, answer->from);
            }
        }
    }
}
