#ifndef KICKCAM_GEV_SENDER_H
#define KICKCAM_GEV_SENDER_H

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"

namespace kickcam::gev
{
    // The GVSP transmitter of a Server's stream channel 0. Destination, packet size, delay between packets and block
    // id width come from the channel registers each time a frame is sent.
    class Sender
    {
    public:
        virtual ~Sender() = default;

        // Sends frame.buffer[0, frame.size) as the next block, an image with the frame's pixel format, size, offsets,
        // padding and device timestamp (in ns), and blocks until its last packet left. The frame is then held for
        // PACKETRESEND, and its buffer must stay untouched until send or reclaim returns it. Returns the buffer of
        // the frame that left the history, or the frame's own buffer while the channel is closed.
        // A pfnc::JPEG frame goes as a JPEG block with extended ids whatever the channel's id width, its colour space
        // from the component count of its frame header. It fails, before any packet leaves, with protocol_error
        // without a frame header, and with not_implemented for neither one nor three components.
        virtual result<std::optional<std::span<uint8_t>>> send(Frame const& frame) = 0;

        // Empties the history, as closing the channel does: PACKETRESEND for those frames gets PACKET_UNAVAILABLE.
        virtual void forget() = 0;

        // One buffer the history let go of without send returning it, once each.
        virtual std::optional<std::span<uint8_t>> reclaim() = 0;
    };
}

#endif
