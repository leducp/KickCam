#ifndef KICKCAM_GEV_STREAM_H
#define KICKCAM_GEV_STREAM_H

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <system_error>

#include "kickcam/Frame.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"

namespace kickcam::gev
{
    struct StreamOptions
    {
        // Packet size with IP and UDP headers; 0 keeps the device's.
        uint16_t packet_size{0};

        // Socket receive buffer, which absorbs bursts while the caller is busy.
        int receive_buffer{8 << 20};

        // A frame that receives no packet for that long is finished with what arrived.
        milliseconds frame_timeout{100};

        // Missing packets are asked for again (PACKETRESEND) when the device can resend them: after resend_delay,
        // which lets reordered packets arrive, then every resend_timeout, up to resend_budget of a frame's packets.
        bool resend{true};
        microseconds resend_delay{1000};
        microseconds resend_timeout{20000};
        double resend_budget{0.25};
    };

    // Stream channel 0 of a device, towards the host address the device answers to.
    class Stream
    {
    public:
        virtual ~Stream() = default;

        // The device must be under control, and outlive the stream. Closes the channel on destruction.
        static std::expected<std::unique_ptr<Stream>, std::error_code> open(Device& device, StreamOptions options = {});

        // Finds the largest packet size up to max that reaches the host, with test packets the network may not
        // fragment, and keeps it. max is typically the interface MTU. Call it before the acquisition starts. Fails
        // with Errc::timeout when no test packet arrives, even at 576 bytes.
        virtual std::expected<uint16_t, std::error_code> negotiate_packet_size(uint16_t max) = 0;

        // The buffer stays the caller's and comes back in a Frame. A frame that finds no queued buffer is dropped.
        virtual void queue(std::span<uint8_t> buffer) = 0;

        // Receives until a frame is finished, and returns frames in the order the device sent them. Fails with
        // Errc::timeout when none finished in time.
        virtual std::expected<Frame, std::error_code> wait(nanoseconds timeout) = 0;

        virtual std::expected<void, std::error_code> close() = 0;
    };
}

#endif
