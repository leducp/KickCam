#ifndef KICKCAM_GEV_STREAM_H
#define KICKCAM_GEV_STREAM_H

#include <cstdint>
#include <expected>
#include <memory>
#include <system_error>

#include "kickcam/gev/Device.h"

namespace kickcam::gev
{
    struct StreamOptions
    {
        // Packet size with IP and UDP headers; 0 keeps the device's.
        uint16_t packet_size{0};

        // Socket receive buffer, which absorbs bursts while the caller is busy.
        int receive_buffer{8 << 20};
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

        virtual std::expected<void, std::error_code> close() = 0;
    };
}

#endif
