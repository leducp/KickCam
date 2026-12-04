#ifndef KICKCAM_GEV_SERVER_H
#define KICKCAM_GEV_SERVER_H

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <system_error>

#include "kickcam/duration.h"
#include "kickcam/genapi/Port.h"
#include "kickcam/gev/Address.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Sender.h"

namespace kickcam::gev
{
    struct ServerOptions
    {
        // What discovery reports. control.address is the device's IP, control.port the GVCP port to bind (0 picks a
        // free one), and a non-zero control.interface_index ignores commands that arrive on other interfaces.
        Discovered identity;

        // Where applications find the GenICam XML, as in a camera's URL registers.
        std::string first_url;
        std::string second_url;

        // Packet sizes the stream channel accepts, from 576: typically the interface MTU.
        uint16_t max_packet_size{1500};

        // Frames held for PACKETRESEND.
        std::size_t resend_history{2};
    };

    // The control channel and stream channel 0 of a GigE Vision 2.2 device, driven from the caller's loop. Bootstrap
    // registers (below 0xA000) live in the server; every other address goes to device_space unchanged, and its errors
    // become GVCP statuses. Only the primary application writes; exclusive access also stops other applications from
    // reading. The stream channel closes with control.
    class Server
    {
    public:
        virtual ~Server() = default;

        // device_space must outlive the server.
        static std::expected<std::unique_ptr<Server>, std::error_code> open(ServerOptions options, genapi::Port& device_space);

        // Answers the commands that arrive until the deadline, serves PACKETRESEND from the sender's history, and
        // drops control once the heartbeat timeout passed without a command from the primary application. A past
        // deadline handles what is pending and returns. Call it at least every 100 ms. Fails only on a socket error.
        virtual std::expected<void, std::error_code> poll(steady_clock::time_point deadline) = 0;

        // The steps of poll, for a caller that owns the exchange.
        struct Request
        {
            std::span<uint8_t const> datagram; // valid until the next receive
            Endpoint from;
        };
        struct Answer
        {
            std::span<uint8_t const> datagram; // valid until the next answer; empty when no answer is due
            Endpoint to;
        };

        // Drops an expired control, then waits for a GVCP command. Fails with Errc::timeout at the deadline.
        virtual std::expected<Request, std::error_code> receive(steady_clock::time_point deadline) = 0;

        // Executes a command from receive once: a retransmission gets its first answer again. Test packets and the
        // packets PACKETRESEND asks for leave from here, on the stream channel.
        virtual Answer answer(Request const& request) = 0;

        // Sends from the GVCP port.
        virtual std::expected<void, std::error_code> reply(Endpoint const& to, std::span<uint8_t const> datagram) = 0;

        // True while an application holds control and channel 0 has a host port.
        virtual bool channel_open() const = 0;

        virtual Sender& sender() = 0;

        // The bootstrap registers as stored, big-endian, without side effects: for the owner to set read-only ones.
        virtual std::span<uint8_t> bootstrap() = 0;

        virtual Endpoint endpoint() const = 0;
    };
}

#endif
