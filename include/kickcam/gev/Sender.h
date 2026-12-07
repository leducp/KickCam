#ifndef KICKCAM_GEV_SENDER_H
#define KICKCAM_GEV_SENDER_H

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/Readiness.h"

namespace kickcam::gev
{
    // The GVSP transmitter of a Server's stream channel 0, driven from the caller's loop. Destination, packet size and
    // block id width come from the channel registers when a block starts. Packets leave GevSCPD ticks (ns) apart or,
    // while GevSCPD is 0, each one its bytes on the wire at ServerOptions::pace_rate after the previous one: send starts
    // a block with the packets due now, and step sends the others once readiness(sender) shows them due. A block in the history or in progress is held
    // for PACKETRESEND; its buffer must stay untouched until send, step or reclaim returns it.
    class Sender
    {
    public:
        virtual ~Sender() = default;

        // Starts frame.buffer[0, frame.size) as the next block, an image with the frame's pixel format, size, offsets,
        // padding and device timestamp (in ns), after sending at once what is left of the block in progress. Returns
        // the buffer of the frame that left the history, or the frame's own buffer while the channel is closed.
        // A pfnc::JPEG frame goes as a JPEG block with extended ids whatever the channel's id width, its colour space
        // from the component count of its frame header. It fails, before any packet leaves, with protocol_error
        // without a frame header or without EOI ending its data (zero padding aside), and with not_implemented for
        // neither one nor three components. On any failure the frame is not held.
        virtual result<std::optional<std::span<uint8_t>>> send(Frame const& frame) = 0;

        // Sends the packets of the block in progress that are due, without waiting; once its last packet left, the
        // block joins the history and the buffer of the frame that left it is returned, as by send.
        virtual result<std::optional<std::span<uint8_t>>> step() = 0;

        // Empties the history and drops the block in progress, as closing the channel does: PACKETRESEND for those
        // frames gets PACKET_UNAVAILABLE.
        virtual void forget() = 0;

        // One buffer the history let go of without send or step returning it, once each.
        virtual std::optional<std::span<uint8_t>> reclaim() = 0;

        // No descriptor; due at the next packet of the block in progress, now once its last packet left, max without.
        friend Readiness readiness(Sender const& sender);

    private:
        virtual Readiness current_readiness() const = 0;
    };
}

#endif
