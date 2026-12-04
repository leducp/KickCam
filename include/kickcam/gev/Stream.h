#ifndef KICKCAM_GEV_STREAM_H
#define KICKCAM_GEV_STREAM_H

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <system_error>

#include "kickcam/Error.h"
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

        // A frame that receives no packet for that long is finished with what arrived, unless it is the newest and
        // holds only its leader: some devices send the leader before the exposure.
        milliseconds frame_timeout{100};

        // Missing packets are asked for again (PACKETRESEND) when the device can resend them: after resend_delay,
        // which lets reordered packets arrive, then every resend_timeout, up to resend_budget of a frame's packets.
        // The end of a frame, trailer included, is missing once a newer frame starts or after resend_timeout
        // without a packet.
        bool resend{true};
        microseconds resend_delay{1000};
        microseconds resend_timeout{20000};
        double resend_budget{0.25};
    };

    // The stride is the data size of every payload packet of a frame but the last. The stream takes it from payload
    // packet 1, not from the packet size register (SCPS); a frame whose payload packets disagree with it is
    // aborted.
    struct StreamStatistics
    {
        uint64_t stride_mismatches{0}; // frames aborted for a payload packet of another size
        uint32_t expected_stride{0};   // what SCPS gives
        uint32_t observed_stride{0};   // what the last complete frame used, 0 until one
    };

    // Stream channel 0 of a device, towards the host address the device answers to.
    class Stream
    {
    public:
        virtual ~Stream() = default;

        // The device must be under control, and outlive the stream. Closes the channel on destruction. Reads the
        // device's capabilities and timestamp tick frequency once, here, and fails when it cannot. Fails with
        // Errc::protocol_error when SCPS leaves no room for data.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});

        // Finds the largest packet size up to max that reaches the host, with test packets the network may not
        // fragment, and keeps it. max is typically the interface MTU. Call it before the acquisition starts. Fails
        // with Errc::timeout when no test packet arrives, even at 576 bytes; the device then keeps its previous size.
        virtual result<uint16_t> negotiate_packet_size(uint16_t max) = 0;

        // The buffer stays the caller's and comes back in a Frame. A frame that finds no queued buffer is dropped,
        // whole. Queuing a buffer larger than any before allocates; receiving does not.
        virtual void queue(std::span<uint8_t> buffer) = 0;

        // Receives until a frame is finished, and returns frames in the order the device sent them: a finished frame
        // waits while an older one may still be recovered by a resend. Fails with Errc::timeout when none finished
        // by the deadline. Past the deadline it still takes the packets already queued, up to a bound, so a zero
        // timeout polls without blocking and a steady flow of packets cannot hold the caller.
        virtual result<Frame> wait(nanoseconds timeout) = 0;

        virtual StreamStatistics statistics() const = 0;

        virtual result<void> close() = 0;
    };
}

#endif
