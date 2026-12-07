#include <algorithm>
#include <functional>
#include <system_error>

#include "FakeXu.h"

namespace kickcam::realsense
{
    Query FakeXu::query()
    {
        return std::bind_front(&FakeXu::answer, this);
    }

    result<void> FakeXu::answer(uint8_t unit, uint8_t selector, uint8_t request, std::span<uint8_t> data)
    {
        if (failure)
        {
            return std::unexpected(failure);
        }
        auto const found = controls.find(selector);
        if (unit != DEPTH_UNIT or found == controls.end())
        {
            return std::unexpected(std::make_error_code(std::errc::no_such_file_or_directory));
        }
        Control& control = found->second;
        if (request == request::GET_CUR and busy > 0)
        {
            --busy;
            return std::unexpected(std::make_error_code(std::errc::device_or_resource_busy));
        }
        Request sent{selector, request, {}};
        std::vector<uint8_t> const* value = nullptr;
        switch (request)
        {
            case request::GET_INFO: { data[0] = control.info; break; }
            case request::GET_LEN:  { data[0] = static_cast<uint8_t>(control.current.size()); data[1] = 0; break; }
            case request::GET_CUR:  { value = &control.current; break; }
            case request::GET_MIN:  { value = &control.minimum; break; }
            case request::GET_MAX:  { value = &control.maximum; break; }
            case request::GET_RES:  { value = &control.resolution; break; }
            case request::SET_CUR:
            {
                if (data.size() != control.current.size())
                {
                    return std::unexpected(std::make_error_code(std::errc::no_buffer_space));
                }
                sent.data.assign(data.begin(), data.end());
                if (not control.frozen)
                {
                    control.current = sent.data;
                }
                busy = busy_after_set;
                break;
            }
            default: { return std::unexpected(std::make_error_code(std::errc::invalid_argument)); }
        }
        if (value != nullptr)
        {
            if (data.size() != value->size())
            {
                return std::unexpected(std::make_error_code(std::errc::no_buffer_space));
            }
            std::ranges::copy(*value, data.begin());
        }
        requests.push_back(std::move(sent));
        return {};
    }

    FakeXu d455()
    {
        constexpr uint8_t GET = 0x01;
        constexpr uint8_t GET_SET = 0x03;
        FakeXu xu;
        xu.controls[selector::EMITTER] = {GET_SET, {1}, {0}, {2}, {1}};
        xu.controls[selector::EXPOSURE] = {GET_SET, {0xE8, 0x80, 0, 0}, {1, 0, 0, 0}, {0x40, 0x0D, 0x03, 0}, {1, 0, 0, 0}};
        xu.controls[selector::LASER_POWER] = {GET_SET, {150, 0}, {0, 0}, {0x68, 0x01}, {30, 0}};
        xu.controls[5] = {GET_SET, {0}, {0}, {1}, {1}};
        xu.controls[selector::TEMPERATURES] = {GET, {1, 1, 21, 23}, {0, 0, 0, 0}, {0xFF, 0xFF, 0xFF, 0xFF}, {1, 0, 0, 0}};
        xu.controls[selector::AUTO_EXPOSURE] = {GET_SET, {1}, {0}, {1}, {1}};
        xu.controls[selector::THERMAL_COMPENSATION] = {GET_SET, {1}, {0}, {1}, {1}};
        xu.controls[selector::EMITTER_FREQUENCY] = {GET_SET, {0, 0}, {0, 0}, {1, 0}, {1, 0}};
        xu.controls[selector::AUTO_EXPOSURE_MODE] = {GET_SET, {0}, {0}, {1}, {1}};
        return xu;
    }
}
