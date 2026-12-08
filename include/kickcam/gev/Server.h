#ifndef KICKCAM_GEV_SERVER_H
#define KICKCAM_GEV_SERVER_H

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/Port.h"
#include "kickcam/gev/Address.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Sender.h"

namespace kickcam::gev
{
    struct ServerOptions
    {
        // Discovery reports control.address as the device IP. control.port selects the GVCP port (0 picks a free port).
        // A nonzero interface_index accepts commands only on that interface. A zero MAC becomes 02:00 followed by the
        // IP bytes. A specific address binds both channels there so servers can share a port on different addresses. A
        // second socket accepts only DISCOVERY broadcasts to 255.255.255.255 or that subnet (netmask). On Linux the
        // caller must prevent duplicate address/port pairs.
        Discovered identity;

        // Where applications find the GenICam XML, as in a camera's URL registers.
        std::string first_url;
        std::string second_url;

        // Channel packet sizes start at 576 bytes. The usual maximum is the interface MTU.
        uint16_t max_packet_size{1500};

        // Frames held for PACKETRESEND.
        std::size_t resend_history{2};

        // Stream channel 0 uses 64-bit block ids only, as a channel carrying JPEG must.
        bool extended_ids_only{false};

        // Maximum command time advertised to clients. The server never sends PENDING_ACK.
        milliseconds pending_timeout{200};

        // Wire bytes per second including Ethernet framing when GevSCPD is 0. A zero rate sends the whole block at
        // once.
        uint64_t pace_rate{0};

        // Stream socket SO_PRIORITY (Linux only) and DSCP (IP_TOS = dscp << 2, maximum dscp 63). Values -1 and 0 keep
        // the defaults respectively. Unsupported settings fail open.
        int priority{-1};
        uint8_t dscp{0};
    };

    // Serves GigE Vision 2.2 control and stream channel 0 from the caller's loop. Addresses below 0xA000 use bootstrap
    // registers. Other addresses pass unchanged to device_space and its errors become GVCP statuses. Only the primary
    // application can write. Exclusive control also blocks other readers. Losing control closes the channel.
    class Server
    {
    public:
        virtual ~Server() = default;

        // device_space must outlive the server.
        static result<std::unique_ptr<Server>> open(ServerOptions options, genapi::Port& device_space);

        // Handles commands and PACKETRESEND until the deadline. A past deadline, time_point::min() included, handles
        // pending work. Checks heartbeat expiry only after queued commands, including primary heartbeats. Call when
        // readiness(server) shows work or at least every 100 ms. Only receive errors fail the call; a reply the system
        // refuses to send is lost.
        virtual result<void> poll(steady_clock::time_point deadline) = 0;

        struct Request
        {
            std::span<uint8_t const> datagram; // valid until the next receive
            Endpoint from;
            Ipv4 to; // the datagram's destination: the server's address, or a broadcast address for DISCOVERY
        };
        struct Answer
        {
            std::span<uint8_t const> datagram; // valid until the next answer; empty when no answer is due or possible
            Endpoint to;
        };

        // Waits for a GVCP command until the deadline (Errc::timeout), even while non-GVCP datagrams keep arriving.
        // Drops expired control when the queue is empty.
        virtual result<Request> receive(steady_clock::time_point deadline) = 0;

        // Executes each received command once and reuses the first reply for retries. Sends test and resend packets on
        // the stream channel.
        virtual Answer answer(Request const& request) = 0;

        // Sends from the GVCP port.
        virtual result<void> reply(Endpoint const& to, std::span<uint8_t const> datagram) = 0;

        // True while an application holds control and channel 0 has a host port.
        virtual bool channel_open() const = 0;

        // The owner must step the sender separately from poll and readiness(server).
        virtual Sender& sender() = 0;

        // How many times an application lost control: it cleared CCP or its heartbeat expired.
        virtual uint64_t control_closures() const = 0;

        // Raw big-endian bootstrap registers for setting read-only values without side effects. Clearing CCP drops
        // control on the next receive or answer.
        virtual std::span<uint8_t> bootstrap() = 0;

        virtual Endpoint endpoint() const = 0;

        friend Readiness readiness(Server const& server);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
