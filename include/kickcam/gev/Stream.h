#ifndef KICKCAM_GEV_STREAM_H
#define KICKCAM_GEV_STREAM_H

#include <cstdint>
#include <expected>
#include <memory>
#include <system_error>

#include "kickcam/Error.h"
#include "kickcam/Stream.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"

namespace kickcam::gev
{
    struct StreamOptions
    {
        // Packet size with IP and UDP headers; 0 keeps the device's.
        uint16_t packet_size{0};

        // Requested socket receive buffer size. StreamStatistics reports the size the kernel granted.
        int receive_buffer{8 << 20};

        // After this idle time, returns the partial frame. A newest frame with only a leader waits for the exposure.
        milliseconds frame_timeout{100};

        // If the device supports PACKETRESEND, requests missing packets after resend_delay and retries every
        // resend_timeout up to resend_budget per frame. A newer frame or resend_timeout of silence marks the rest,
        // including the trailer, missing.
        bool resend{true};
        microseconds resend_delay{1000};
        microseconds resend_timeout{20000};
        double resend_budget{0.25};
    };

    // Payload packet 1 sets the stride independently of SCPS. Only the last packet may be shorter. A mismatch aborts
    // the frame.
    struct StreamStatistics
    {
        uint64_t stride_mismatches{0}; // frames aborted for a payload packet of another size
        uint32_t expected_stride{0};   // what SCPS gives
        uint32_t observed_stride{0};   // what the last complete frame used, 0 until one
        int receive_buffer{0};         // the socket receive buffer obtained: Linux caps it at net.core.rmem_max
    };

    // Receives channel 0 at the host address seen by the device. Queue any number of buffers. Queuing more than 64 or a
    // new largest buffer allocates. Receiving does not allocate. wait() returns frames in order and drains a bounded
    // number of queued packets after its deadline. Only wait() writes to buffers. close() returns ownership and writes
    // SCP 0 on each call. Use AcquisitionStop to stop acquisition. Without control, close() and destruction skip device
    // access. Call abandon() first for a lost device to avoid waiting for its Pending Timeout.
    class Stream : public kickcam::Stream
    {
    public:
        // Requires control. Returns errors reading capabilities or timestamp frequency, or Errc::protocol_error if SCPS
        // leaves no payload space.
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});

        // Before acquisition, probes with unfragmented test packets and keeps the largest working size up to max
        // (usually the interface MTU). Returns Errc::timeout and restores the previous size if even 576 bytes fails.
        virtual result<uint16_t> negotiate_packet_size(uint16_t max) = 0;

        virtual StreamStatistics statistics() const = 0;
    };
}

#endif
