#include <fuzzer/FuzzedDataProvider.h>
#include <linux/videodev2.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "common/helpers.h"
#include "kickcam/genapi/NodeMap.h"
#include "uvc/Model.h"
#include "uvc/Registers.h"
#include "uvc/v4l2/Mapping.h"
#include "unit/uvc/FakeBackend.h"

using namespace kickcam;
using namespace kickcam::uvc;

namespace
{
    constexpr std::array<uint32_t, 12> CONTROLS{V4L2_CID_EXPOSURE_ABSOLUTE, V4L2_CID_EXPOSURE_AUTO, V4L2_CID_GAIN, V4L2_CID_AUTOGAIN,
                                                V4L2_CID_AUTO_WHITE_BALANCE, V4L2_CID_GAMMA, V4L2_CID_FOCUS_AUTO, V4L2_CID_IRIS_ABSOLUTE,
                                                0x009A2009, 0x009A200A, V4L2_CID_BRIGHTNESS, V4L2_CID_POWER_LINE_FREQUENCY};

    constexpr std::array<uint32_t, 10> FOURCCS{V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_UYVY, V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_GREY, V4L2_PIX_FMT_Z16,
                                               V4L2_PIX_FMT_SBGGR12, V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_SRGGB8, V4L2_PIX_FMT_Y16, V4L2_PIX_FMT_RGB24};

    template<std::size_t N>
    uint32_t pick(FuzzedDataProvider& input, std::array<uint32_t, N> const& values)
    {
        return values[input.ConsumeIntegralInRange<std::size_t>(0, N - 1)];
    }

    Control control_of(FuzzedDataProvider& input, v4l2::Driver driver)
    {
        Control control{};
        control.name = input.ConsumeRandomLengthString(32);
        control.type = static_cast<ControlType>(input.ConsumeIntegralInRange<int>(0, static_cast<int>(ControlType::bitmask)));
        control.meaning = v4l2::meaning_of(pick(input, CONTROLS), control.type, driver);
        control.minimum = input.ConsumeIntegral<int64_t>();
        control.maximum = input.ConsumeIntegral<int64_t>();
        control.step = input.ConsumeIntegral<int64_t>();
        for (std::size_t n = input.ConsumeIntegralInRange<std::size_t>(0, 4); n > 0; --n)
        {
            control.entries.push_back({input.ConsumeIntegralInRange<int64_t>(0, 7), input.ConsumeRandomLengthString(32),
                                       input.ConsumeIntegral<int64_t>()});
        }
        control.read_only = input.ConsumeBool();
        control.write_only = input.ConsumeBool();
        return control;
    }

    Format format_of(FuzzedDataProvider& input, v4l2::Driver driver)
    {
        Format format{};
        format.native = pick(input, FOURCCS);
        format.pixel_format = v4l2::pixel_format_of(format.native, driver);
        for (std::size_t n = input.ConsumeIntegralInRange<std::size_t>(0, 3); n > 0; --n)
        {
            FrameSize size{input.ConsumeIntegral<uint32_t>(), input.ConsumeIntegral<uint32_t>(), {}};
            for (std::size_t i = input.ConsumeIntegralInRange<std::size_t>(0, 2); i > 0; --i)
            {
                size.intervals.push_back({input.ConsumeIntegral<uint32_t>(), input.ConsumeIntegral<uint32_t>()});
            }
            format.sizes.push_back(size);
        }
        return format;
    }
}

// A model as V4L2 could describe it: the XML its features make must parse.
extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    FuzzedDataProvider input{data, size};
    auto const driver = static_cast<v4l2::Driver>(input.ConsumeIntegralInRange<int>(0, static_cast<int>(v4l2::Driver::tegra)));
    Model model;
    model.info = {input.ConsumeRandomLengthString(64), input.ConsumeRandomLengthString(64), input.ConsumeRandomLengthString(64),
                  input.ConsumeRandomLengthString(16), {}};
    model.gain_locked_by_auto_exposure = input.ConsumeBool();
    for (std::size_t n = input.ConsumeIntegralInRange<std::size_t>(0, 8); n > 0; --n)
    {
        model.controls.push_back(control_of(input, driver));
    }
    for (std::size_t n = input.ConsumeIntegralInRange<std::size_t>(0, 3); n > 0; --n)
    {
        model.formats.push_back(format_of(input, driver));
    }
    if (not fits(model))
    {
        return -1;
    }

    FakeBackend backend;
    backend.current = {input.ConsumeIntegral<uint32_t>(), input.ConsumeIntegral<uint32_t>(), input.ConsumeIntegral<uint32_t>(),
                       {input.ConsumeIntegral<uint32_t>(), input.ConsumeIntegral<uint32_t>()}};
    if (not model.formats.empty() and input.ConsumeBool())
    {
        Format const& format = model.formats.front();
        backend.current.native = format.native;
        if (not format.sizes.empty())
        {
            backend.current.width = format.sizes.front().width;
            backend.current.height = format.sizes.front().height;
        }
    }
    for (int64_t& value : backend.values)
    {
        value = input.ConsumeIntegral<int64_t>();
    }

    Registers registers{model, backend};
    std::string const xml = registers.xml();
    auto map = genapi::NodeMap::parse(xml, registers);
    if (not map)
    {
        std::abort();
    }
    exercise(*map, xml, 256);
    return 0;
}
