#include <algorithm>
#include <functional>

#include "FakeMonitor.h"

namespace kickcam::realsense
{
    void put(std::vector<uint8_t>& table, std::size_t offset, float value)
    {
        store<std::endian::little>(&table[offset], std::bit_cast<uint32_t>(value));
    }

    namespace
    {
        void rectified(std::vector<uint8_t>& bytes, std::size_t slot, float fx, float ppx, float ppy)
        {
            put(bytes, 256 + 16 * slot, fx);
            put(bytes, 256 + 16 * slot + 4, fx);
            put(bytes, 256 + 16 * slot + 8, ppx);
            put(bytes, 256 + 16 * slot + 12, ppy);
        }
    }

    std::vector<uint8_t> depth_table(float baseline)
    {
        return table(COEFFICIENTS_TABLE, 512, [&](std::vector<uint8_t>& bytes)
        {
            put(bytes, 160, baseline);
            rectified(bytes, 0, 1000.0f, 960.0f, 540.0f); // 1920x1080
            rectified(bytes, 3, 430.0f, 424.0f, 240.0f);  // 848x480
            rectified(bytes, 10, 500.0f, 1.0f, 1.0f);     // reserved
            rectified(bytes, 13, 4.7e-37f, 0.0f, 0.0f);   // 576x576, other bytes on the D455
        });
    }

    std::vector<uint8_t> color_table()
    {
        return table(COLOR_TABLE, 256, [](std::vector<uint8_t>& bytes)
        {
            float const intrinsic[]{1.0f, 0.0f, 0.01f, 0.0f, 1.6f, -0.02f, 0.0f, 0.0f, 1.0f};
            for (std::size_t i = 0; i < 9; ++i)
            {
                put(bytes, 16 + 4 * i, intrinsic[i]);
            }
            for (std::size_t i = 0; i < 5; ++i)
            {
                put(bytes, 52 + 4 * i, 0.1f * static_cast<float>(i + 1));
            }
            store<std::endian::little>(&bytes[144], uint16_t{1280});
            store<std::endian::little>(&bytes[146], uint16_t{800});
            float const rotation[]{1.0f, 0.1f, 0.0f, -0.1f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
            for (std::size_t i = 0; i < 9; ++i)
            {
                put(bytes, 184 + 4 * i, rotation[i]);
            }
            put(bytes, 220, -59.0f);
            put(bytes, 224, 0.5f);
            put(bytes, 228, 0.25f);
        });
    }

    Query FakeMonitor::query()
    {
        return std::bind_front(&FakeMonitor::transfer, this);
    }

    result<void> FakeMonitor::transfer(uint8_t, uint8_t, uint8_t request, std::span<uint8_t> data)
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        if (request == request::SET_CUR)
        {
            last_ = {load<std::endian::little, uint32_t>(&data[4]), load<std::endian::little, uint32_t>(&data[8]), 0, 0, 0};
            opcodes.push_back(last_.opcode);
            busy_ = busy_after_set;
            return {};
        }
        if (busy_ > 0)
        {
            --busy_;
            return std::unexpected(std::make_error_code(std::errc::device_or_resource_busy));
        }
        std::vector<uint8_t> reply(4);
        switch (last_.opcode)
        {
            case opcode::GVD:       { reply = std::vector<uint8_t>(272); reply[12] = 10; reply[14] = 17; reply[15] = 5; break; }
            case opcode::GETINTCAL:
            {
                reply = color;
                if (last_.p1 == COEFFICIENTS_TABLE)
                {
                    reply = coefficients;
                }
                break;
            }
            case opcode::UAMG:      { reply = {0}; break; }
            default:                { break; }
        }
        std::ranges::fill(data, uint8_t{0});
        store<std::endian::little>(&data[0], last_.opcode);
        std::ranges::copy(reply, data.begin() + 4);
        store<std::endian::little>(&data[1020], static_cast<uint32_t>(reply.size()));
        return {};
    }
}
