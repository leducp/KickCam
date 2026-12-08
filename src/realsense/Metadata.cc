#include "kickcam/bytes.h"
#include "realsense/Metadata.h"

namespace kickcam::realsense
{
    namespace
    {
        // Linux uvc_meta_buf starts with a u64 timestamp in ns and a u16 SOF before the UVC payload header.
        constexpr std::size_t HEADER_LENGTH = 10;
        constexpr std::size_t HEADER_FLAGS = 11;
        constexpr std::size_t PTS = 12;
        constexpr uint8_t HAS_PTS = 0x04;
        constexpr uint8_t HAS_SCR = 0x08;
        constexpr std::size_t SCR_SIZE = 6;

        constexpr uint32_t DEPTH_CONTROL = 0x80000000;
        constexpr uint32_t CAPTURE_TIMING = 0x80000001;
        constexpr uint32_t CONFIGURATION = 0x80000002;

        // Each block: u32 id, u32 size counting the whole block, u32 version, u32 flags, then its fields.
        constexpr std::size_t BLOCK_HEADER = 8;
        constexpr std::size_t TIMING_SIZE = 40;
        constexpr std::size_t DEPTH_SIZE = 56;
        constexpr std::size_t DEPTH_V3_SIZE = 60;
        constexpr std::size_t CONFIGURATION_SIZE = 32;
        constexpr std::size_t CONFIGURATION_V3_SIZE = 34;

        uint32_t u32(std::span<uint8_t const> block, std::size_t offset)
        {
            return load<std::endian::little, uint32_t>(&block[offset]);
        }

        uint16_t u16(std::span<uint8_t const> block, std::size_t offset)
        {
            return load<std::endian::little, uint16_t>(&block[offset]);
        }

        void timing_of(std::span<uint8_t const> block, Metadata::Timing& timing)
        {
            if (block.size() < TIMING_SIZE)
            {
                return;
            }
            timing = {u32(block, 12), u32(block, 16), u32(block, 20), u32(block, 24), u32(block, 28), u32(block, 32), u32(block, 36)};
        }

        void depth_of(std::span<uint8_t const> block, Metadata::Depth& depth)
        {
            if (block.size() < DEPTH_SIZE)
            {
                return;
            }
            depth = {u32(block, 12), u32(block, 16), u32(block, 20), u32(block, 24), u32(block, 28), u32(block, 32),
                     {u32(block, 36), u32(block, 40), u32(block, 44), u32(block, 48)}, u32(block, 52), 0, 0};
            // D455 depth control v1 stores laser mode where v3 stores emitter mode and LED power.
            if (u32(block, 8) >= 3 and block.size() >= DEPTH_V3_SIZE)
            {
                depth.emitter_mode = block[56];
                depth.led_power = u16(block, 58);
            }
            else
            {
                depth.flags &= ~0x180u;
            }
        }

        void configuration_of(std::span<uint8_t const> block, Metadata::Configuration& configuration)
        {
            if (block.size() < CONFIGURATION_SIZE)
            {
                return;
            }
            configuration = {u32(block, 12), block[16], block[17], u16(block, 22), u16(block, 24), u16(block, 26), u16(block, 28),
                             u16(block, 30), 0};
            if (u32(block, 8) >= 3 and block.size() >= CONFIGURATION_V3_SIZE)
            {
                configuration.calibration_count = u16(block, 32);
            }
            else
            {
                configuration.flags &= ~0x100u;
            }
        }
    }

    result<Metadata> parse_metadata(std::span<uint8_t const> buffer)
    {
        if (buffer.size() < PTS or HEADER_LENGTH + buffer[HEADER_LENGTH] > buffer.size() or (buffer[HEADER_FLAGS] & HAS_PTS) == 0
            or HEADER_LENGTH + buffer[HEADER_LENGTH] < PTS + 4)
        {
            return make_unexpected(Errc::protocol_error);
        }
        std::span<uint8_t const> const header = buffer.first(HEADER_LENGTH + buffer[HEADER_LENGTH]);
        Metadata metadata{};
        metadata.system_timestamp = nanoseconds{load<std::endian::little, uint64_t>(header.data())};
        metadata.pts_us = u32(header, PTS);

        std::size_t offset = PTS + 4;
        if (header[HEADER_FLAGS] & HAS_SCR)
        {
            offset += SCR_SIZE;
        }
        if (offset > header.size())
        {
            return make_unexpected(Errc::protocol_error);
        }
        while (offset + BLOCK_HEADER <= header.size())
        {
            uint32_t const id = u32(header, offset);
            uint32_t const size = u32(header, offset + 4);
            // The D455 pads the header with zeros after its last block.
            if (size < BLOCK_HEADER or size > header.size() - offset)
            {
                break;
            }
            std::span<uint8_t const> const block = header.subspan(offset, size);
            switch (id)
            {
                case CAPTURE_TIMING: { timing_of(block, metadata.timing); break; }
                case DEPTH_CONTROL:  { depth_of(block, metadata.depth); break; }
                case CONFIGURATION:  { configuration_of(block, metadata.configuration); break; }
                default:             { break; }
            }
            offset += size;
        }
        return metadata;
    }

    uint64_t widened_pts(uint64_t previous, uint32_t pts)
    {
        if (previous == 0)
        {
            return pts;
        }
        return previous + static_cast<uint32_t>(pts - static_cast<uint32_t>(previous));
    }

    void Pairing::receive(uint32_t sequence, Metadata metadata)
    {
        pts_ = widened_pts(pts_, metadata.pts_us);
        Waiting* slot = &waiting_.front();
        for (Waiting& waiting : waiting_)
        {
            if (waiting.order < slot->order)
            {
                slot = &waiting;
            }
        }
        *slot = {++received_, sequence, pts_, metadata};
    }

    void Pairing::deliver(Frame& frame)
    {
        uint32_t const sequence = static_cast<uint32_t>(frame.block_id - 1);
        Waiting* match = nullptr;
        for (Waiting& waiting : waiting_)
        {
            if (waiting.order != 0 and waiting.sequence == sequence and (match == nullptr or waiting.order > match->order))
            {
                match = &waiting;
            }
        }
        frame.device_timestamp = 0ns;
        if (match == nullptr)
        {
            return;
        }
        uint64_t const matched = match->order;
        Metadata& kept = delivered_[next_delivered_];
        kept = match->metadata;
        kept.block_id = frame.block_id;
        next_delivered_ = (next_delivered_ + 1) % SIZE;
        frame.device_timestamp = microseconds{match->pts_us};
        for (Waiting& waiting : waiting_)
        {
            if (waiting.order <= matched)
            {
                waiting.order = 0;
            }
        }
    }

    result<Metadata> Pairing::metadata(uint64_t block_id) const
    {
        for (Metadata const& kept : delivered_)
        {
            if (block_id != 0 and kept.block_id == block_id)
            {
                return kept;
            }
        }
        return make_unexpected(Errc::not_available);
    }

    void Pairing::clear()
    {
        waiting_ = {};
        delivered_ = {};
        next_delivered_ = 0;
    }
}
