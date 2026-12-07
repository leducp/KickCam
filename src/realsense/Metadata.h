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
    // One D4XX metadata buffer: a uvc_meta_buf whose payload header carries the device's blocks. Leaves block_id 0.
    // Skips the blocks it does not know. Fails with Errc::protocol_error when the buffer is shorter than its header
    // says, when its header is shorter than the PTS and SCR its flags announce, or when it has no PTS.
    result<Metadata> parse_metadata(std::span<uint8_t const> buffer);

    // The PTS, a 32-bit microsecond counter, widened across its 71.6-minute wrap. previous: the last widened value,
    // 0 before the first.
    uint64_t widened_pts(uint64_t previous, uint32_t pts);

    // Pairs the metadata of a source's metadata node with the frames its stream returns, without allocation: up to 8
    // metadata wait for their frame, and the last 8 frames returned keep theirs for metadata().
    class Pairing
    {
    public:
        // A metadata buffer of this V4L2 sequence. When 8 already wait, the oldest goes.
        void receive(uint32_t sequence, Metadata metadata);

        // A frame wait() returns. Its metadata, the newest received with its sequence, joins the last 8 frames', with
        // the frame's block id; the ones received before it go. The frame then takes the device clock, widened, as its
        // device_timestamp.
        void deliver(Frame& frame);

        // Among the last 8 frames delivered with metadata. Fails with Errc::not_available for another.
        result<Metadata> metadata(uint64_t block_id) const;

        // A new acquisition: what waits and what was delivered no longer pairs.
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

    // The source's frames, with the metadata of its metadata node when it has one.
    result<std::unique_ptr<Stream>> stream_of(Source& source);
}

#endif
