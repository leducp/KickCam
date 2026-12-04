#ifndef KICKCAM_GEV_SERVER_H
#define KICKCAM_GEV_SERVER_H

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
    };

    // The control channel of a GigE Vision 2.2 device, driven from the caller's loop. Bootstrap registers (below
    // 0xA000) live in the server; every other address goes to device_space unchanged, and its errors become GVCP
    // statuses. Only the primary application writes; exclusive access also stops other applications from reading.
    class Server
    {
    public:
        virtual ~Server() = default;

        // device_space must outlive the server.
        static std::expected<std::unique_ptr<Server>, std::error_code> open(ServerOptions options, genapi::Port& device_space);

        // Answers the commands that arrive until the deadline, and drops control once the heartbeat timeout passed
        // without a command from the primary application. A past deadline handles what is pending and returns. Call
        // it at least every 100 ms. Fails only on a socket error.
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

        // Executes a command from receive once: a retransmission gets its first answer again.
        virtual Answer answer(Request const& request) = 0;

        // Sends from the GVCP port.
        virtual std::expected<void, std::error_code> reply(Endpoint const& to, std::span<uint8_t const> datagram) = 0;

        // The bootstrap registers as stored, big-endian, without side effects: for the owner to set read-only ones.
        virtual std::span<uint8_t> bootstrap() = 0;

        virtual Endpoint endpoint() const = 0;
    };
}

#endif
