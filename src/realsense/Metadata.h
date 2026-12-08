#ifndef KICKCAM_REALSENSE_METADATA_H
#define KICKCAM_REALSENSE_METADATA_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/Frame.h"
#include "kickcam/realsense/Stream.h"

namespace kickcam::realsense
{
    // Parses one D4XX uvc_meta_buf. Leaves block_id at 0 and skips unknown blocks. Returns Errc::protocol_error for a
    // short buffer, missing PTS or a header too short for the PTS and SCR flags.
    result<Metadata> parse_metadata(std::span<uint8_t const> buffer);

    // Extends the 32-bit microsecond PTS across its 71.6-minute wrap. Pass the last extended value or 0 on the first
    // call.
    uint64_t widened_pts(uint64_t previous, uint32_t pts);

    // Holds up to eight pending metadata buffers and the last eight matched frames without allocating.
    class Pairing
    {
    public:
        // Keeps the newest eight pending buffers in arrival order.
        void receive(uint32_t sequence, Metadata metadata);

        // Matches the newest metadata for this V4L2 sequence and drops older pending buffers. The frame gets the
        // extended PTS as device_timestamp, or 0 without a match, and its metadata gets the frame's block ID.
        void deliver(Frame& frame);

        // Among the last 8 frames delivered with metadata. Fails with Errc::not_available for another.
        result<Metadata> metadata(uint64_t block_id) const;

        // A new acquisition restarts the V4L2 sequence numbers.
        void clear();

    private:
        static constexpr std::size_t SIZE = 8;

        struct Waiting
        {
            uint64_t order; // 0: empty
            uint32_t sequence;
            uint64_t pts_us; // widened
            Metadata metadata;
        };

        std::array<Waiting, SIZE> waiting_{};
        std::array<Metadata, SIZE> delivered_{}; // block_id 0: empty
        std::size_t next_delivered_{0};
        uint64_t received_{0};
        uint64_t pts_{0};
    };

    class Source;

    result<std::unique_ptr<Stream>> stream_of(Source& source);
}

#endif
