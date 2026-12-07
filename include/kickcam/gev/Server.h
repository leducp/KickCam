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
        // What discovery reports. control.address is the device's IP, control.port the GVCP port to bind (0 picks a
        // free one), and a non-zero control.interface_index ignores commands that arrive on other interfaces. A zero
        // mac reports 02:00 followed by the IP's four bytes.
        //
        // An address other than 0.0.0.0 binds the control and stream channels to it, so several servers on one host
        // each answer from their own address, on the same port. A second socket then takes the DISCOVERY commands
        // broadcast to 255.255.255.255 or to the subnet of the address (netmask); it ignores anything else. Two
        // servers on one address and port do not fail on Linux: the owner must refuse them.
        Discovered identity;

        // Where applications find the GenICam XML, as in a camera's URL registers.
        std::string first_url;
        std::string second_url;

        // Packet sizes the stream channel accepts, from 576: typically the interface MTU.
        uint16_t max_packet_size{1500};

        // Frames held for PACKETRESEND.
        std::size_t resend_history{2};

        // Stream channel 0 uses 64-bit block ids only, as a channel carrying JPEG must.
        bool extended_ids_only{false};

        // The longest a command takes to execute: the server never sends PENDING_ACK.
        milliseconds pending_timeout{200};

        // Bytes per second, Ethernet framing included, that the stream channel paces its packets to while the
        // application leaves GevSCPD at 0; 0 sends a block at once.
        uint64_t pace_rate{0};

        // SO_PRIORITY (Linux only) and DSCP (IP_TOS = dscp << 2, dscp up to 63) of the stream channel's packets; -1
        // and 0 leave them. A value the system refuses fails open.
        int priority{-1};
        uint8_t dscp{0};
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
        static result<std::unique_ptr<Server>> open(ServerOptions options, genapi::Port& device_space);

        // Answers the commands that arrive until the deadline, serves PACKETRESEND from the sender's history, and
        // drops control once the heartbeat timeout passed without a command from the primary application. A past
        // deadline handles what is pending and returns. Call it once readiness(server) shows work, or at least every
        // 100 ms without readiness. Fails only on a socket error. The timeout is judged only once no command waits: a
        // heartbeat queued while the caller was busy still counts.
        virtual result<void> poll(steady_clock::time_point deadline) = 0;

        // The steps of poll, for a caller that owns the exchange.
        struct Request
        {
            std::span<uint8_t const> datagram; // valid until the next receive
            Endpoint from;
            Ipv4 to; // the datagram's destination: the server's address, or a broadcast address for DISCOVERY
        };
        struct Answer
        {
            std::span<uint8_t const> datagram; // valid until the next answer; empty when no answer is due
            Endpoint to;
        };

        // Waits for a GVCP command, and drops an expired control whenever none waits. Fails with Errc::timeout at
        // the deadline.
        virtual result<Request> receive(steady_clock::time_point deadline) = 0;

        // Executes a command from receive once: a retransmission gets its first answer again. Test packets and the
        // packets PACKETRESEND asks for leave from here, on the stream channel.
        virtual Answer answer(Request const& request) = 0;

        // Sends from the GVCP port.
        virtual result<void> reply(Endpoint const& to, std::span<uint8_t const> datagram) = 0;

        // True while an application holds control and channel 0 has a host port.
        virtual bool channel_open() const = 0;

        // Stepped by the owner: neither poll nor readiness(server) covers it.
        virtual Sender& sender() = 0;

        // How many times an application lost control: it cleared CCP or its heartbeat expired.
        virtual uint64_t control_closures() const = 0;

        // The bootstrap registers as stored, big-endian, without side effects: for the owner to set read-only ones.
        // Clearing CCP drops control at the next receive or answer.
        virtual std::span<uint8_t> bootstrap() = 0;

        virtual Endpoint endpoint() const = 0;

        friend Readiness readiness(Server const& server);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
