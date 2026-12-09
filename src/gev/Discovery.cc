#include <algorithm>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Network.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr uint16_t DISCOVERY_ID = 1;
        constexpr std::size_t MAX_DEVICES = 1024;

        struct Answer
        {
            gvcp::Ack ack; // a view of the receive buffer
            Endpoint from;
        };

        result<Answer> receive_answer(Socket& socket, gvcp::Packet& buffer, steady_clock::time_point deadline)
        {
            // A socket returns queued datagrams past the deadline: check it, or a steady flow never ends the wait.
            while (steady_clock::now() < deadline)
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
            return make_unexpected(Errc::timeout);
        }

        result<void> request(Socket& socket, Endpoint const& to, uint8_t flags)
        {
            gvcp::Packet packet;
            return socket.send(to, gvcp::encode(packet, flags, gvcp::Command::discovery, DISCOVERY_ID, {}));
        }
    }

    result<std::vector<Discovered>> discover(milliseconds timeout)
    {
        auto socket = Socket::open(0);
        if (not socket)
        {
            return std::unexpected(socket.error());
        }
        auto found = interfaces();
        if (not found)
        {
            return std::unexpected(found.error());
        }

        Error failure;
        std::size_t sent = 0;
        for (Interface const& interface : *found)
        {
            if (not interface.broadcast)
            {
                continue;
            }
            auto done = request(*socket, {BROADCAST, GVCP_PORT, interface.index}, gvcp::ACK_REQUIRED | gvcp::BROADCAST_ACK);
            if (done)
            {
                ++sent;
            }
            else
            {
                failure = done.error();
            }
        }
        if (sent == 0 and failure.code)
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
            auto device = gvcp::decode_discovery(answer->ack, answer->from);
            if (device and devices.size() < MAX_DEVICES and std::ranges::find(devices, device->mac, &Discovered::mac) == devices.end())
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
