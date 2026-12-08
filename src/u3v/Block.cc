#include "kickcam/bytes.h"
#include "u3v/Block.h"

namespace kickcam::u3v
{
    namespace
    {
        constexpr std::size_t GENERIC_LEADER = 20;
        constexpr std::size_t GENERIC_TRAILER = 28;
        constexpr std::size_t IMAGE_LEADER = 52;
        constexpr std::size_t IMAGE_TRAILER = 32;
        constexpr std::size_t IMAGE_CHUNK_TRAILER = 36;

        constexpr uint64_t IMAGE = 0x0001;
        constexpr uint64_t IMAGE_CHUNK = 0x4001;

        constexpr uint64_t STATUS_ERROR = 0x8000;
        constexpr uint64_t DATA_DISCARDED = 0xA100;
        constexpr uint64_t DATA_OVERRUN = 0xA101;

        uint64_t field(std::span<uint8_t const> bytes, std::size_t at, std::size_t size)
        {
            return load<std::endian::little>(bytes.subspan(at, size));
        }

        // The size the leader or trailer declares lies between the type's minimum and what arrived.
        bool sized(std::span<uint8_t const> bytes, std::size_t minimum)
        {
            uint64_t const declared = field(bytes, 6, 2);
            return bytes.size() >= minimum and declared >= minimum and declared <= bytes.size();
        }
    }

    result<Frame> check_block(std::span<uint8_t const> leader, std::span<uint8_t const> trailer, std::size_t valid)
    {
        if (leader.size() < GENERIC_LEADER or field(leader, 0, 4) != LEADER_MAGIC or trailer.size() < GENERIC_TRAILER
            or field(trailer, 0, 4) != TRAILER_MAGIC or field(leader, 8, 8) != field(trailer, 8, 8))
        {
            return make_unexpected(Errc::protocol_error);
        }

        Frame frame{};
        frame.status = FrameStatus::aborted;
        frame.block_id = field(leader, 8, 8);
        uint64_t const type = field(leader, 18, 2);
        std::size_t trailer_size = IMAGE_TRAILER;
        if (type == IMAGE_CHUNK)
        {
            trailer_size = IMAGE_CHUNK_TRAILER;
        }
        else if (type != IMAGE)
        {
            return frame;
        }
        if (not sized(leader, IMAGE_LEADER) or not sized(trailer, trailer_size))
        {
            return frame;
        }

        frame.device_timestamp = nanoseconds{static_cast<int64_t>(field(leader, 20, 8))};
        frame.pixel_format = static_cast<uint32_t>(field(leader, 28, 4));
        frame.width = static_cast<uint32_t>(field(leader, 32, 4));
        frame.offset_x = static_cast<uint32_t>(field(leader, 40, 4));
        frame.offset_y = static_cast<uint32_t>(field(leader, 44, 4));
        frame.padding_x = static_cast<uint16_t>(field(leader, 48, 2));
        frame.height = static_cast<uint32_t>(field(trailer, 28, 4));
        uint64_t const size = field(trailer, 20, 8);
        if (frame.height > field(leader, 36, 4) or size > valid)
        {
            return frame;
        }

        frame.size = static_cast<std::size_t>(size);
        uint64_t const status = field(trailer, 16, 2);
        if ((status & STATUS_ERROR) == 0)
        {
            frame.status = FrameStatus::complete;
        }
        else if (status == DATA_DISCARDED)
        {
            frame.status = FrameStatus::missing_packets;
        }
        else if (status == DATA_OVERRUN)
        {
            frame.status = FrameStatus::too_large;
        }
        return frame;
    }
}
