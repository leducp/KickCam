#ifndef KICKCAM_GEV_SENDER_H
#define KICKCAM_GEV_SENDER_H

#include <cstdint>
#include <optional>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Readiness.h"

namespace kickcam::gev
{
    // Sends on channel 0 using the destination, packet size and block ID width at block start. Packets are GevSCPD
    // nanoseconds apart. With zero GevSCPD, spacing follows wire size and ServerOptions::pace_rate. send starts the
    // block. Call step when readiness(sender) is due. Keep buffers untouched for PACKETRESEND until send, step or
    // reclaim returns them. A PACKETRESEND sends at most 64 packets. A packet the system refuses to send ends its
    // block: the call fails, and a block in progress leaves at the next step.
    class Sender
    {
    public:
        virtual ~Sender() = default;

        // Sends frame.buffer[0, frame.size) with its format, dimensions, offsets and padding. The leader timestamp is
        // capture_timestamp in steady_clock ns, the server's timestamp clock, or host_timestamp when it is the epoch.
        // Finishes any previous block at once. Returns the evicted history buffer, or the input buffer if the channel
        // is closed. JPEG always uses extended IDs. Its header must specify one or three components for the colour
        // space (otherwise not_implemented). A missing frame header or final EOI before optional zero padding gives
        // protocol_error. JPEG validation precedes transmission. On failure the sender releases the input.
        virtual result<std::optional<std::span<uint8_t>>> send(Frame const& frame) = 0;

        // Sends due packets without waiting. After the last packet, adds the block to history and returns any evicted
        // buffer.
        virtual result<std::optional<std::span<uint8_t>>> step() = 0;

        // Drops history and the current block. Resend requests for these blocks return PACKET_UNAVAILABLE, as on
        // channel close.
        virtual void forget() = 0;

        // Returns each released buffer once if send or step did not already return it.
        virtual std::optional<std::span<uint8_t>> reclaim() = 0;

        // No descriptors. Due at the next packet, immediately after the last packet, or at time_point::max() when idle.
        friend Readiness readiness(Sender const& sender);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
