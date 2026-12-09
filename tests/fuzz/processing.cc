#include <fuzzer/FuzzedDataProvider.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "kickcam/Frame.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Selector.h"
#include "kickcam/processing/Statistics.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    constexpr std::array<uint32_t, 47> FORMATS{
        pfnc::Mono8, pfnc::Mono10, pfnc::Mono12, pfnc::Mono16, pfnc::Mono10p, pfnc::Mono12p, pfnc::Mono14p,
        pfnc::BayerGR8, pfnc::BayerRG8, pfnc::BayerGB8, pfnc::BayerBG8, pfnc::BayerGR10, pfnc::BayerRG10, pfnc::BayerGB10,
        pfnc::BayerBG10, pfnc::BayerGR12, pfnc::BayerRG12, pfnc::BayerGB12, pfnc::BayerBG12, pfnc::BayerGR16, pfnc::BayerRG16,
        pfnc::BayerGB16, pfnc::BayerBG16, pfnc::BayerGR10p, pfnc::BayerRG10p, pfnc::BayerGB10p, pfnc::BayerBG10p,
        pfnc::BayerGR12p, pfnc::BayerRG12p, pfnc::BayerGB12p, pfnc::BayerBG12p, pfnc::BayerGR12Packed, pfnc::BayerRG12Packed,
        pfnc::BayerGB12Packed, pfnc::BayerBG12Packed, pfnc::RGB8, pfnc::BGR8, pfnc::YUV422_8, pfnc::YUV422_8_UYVY,
        pfnc::YCbCr422_8, pfnc::YCbCr420_8_YY_CbCr_Semiplanar, pfnc::Coord3D_C16, pfnc::JPEG, 0, 1, 0x01080001, 0xFFFFFFFF};

    constexpr std::array<uint32_t, 9> OUTPUTS{
        pfnc::RGB8, pfnc::BGR8, pfnc::YCbCr422_8, pfnc::YCbCr601_422_8, pfnc::YCbCr709_422_8,
        pfnc::YCbCr420_8_YY_CbCr_Semiplanar, pfnc::YCbCr601_420_8_YY_CbCr_Semiplanar,
        pfnc::YCbCr709_420_8_YY_CbCr_Semiplanar, pfnc::Mono8};

    constexpr uint32_t MAX_WIDTH = 256;
    constexpr std::size_t MAX_OUT = 3 * (MAX_WIDTH + 8) * 64;

    Settings settings_of(FuzzedDataProvider& input)
    {
        Settings settings;
        settings.black = input.ConsumeFloatingPointInRange(0.0f, 0.99f);
        settings.white = input.ConsumeFloatingPointInRange(settings.black + 0.01f, 1.0f);
        for (float& gain : settings.gains)
        {
            gain = input.ConsumeFloatingPointInRange(0.0f, MAX_GAIN);
        }
        if (input.ConsumeBool())
        {
            for (float& coefficient : settings.matrix)
            {
                coefficient = input.ConsumeFloatingPointInRange(-7.99f, 7.99f);
            }
        }
        settings.curve = static_cast<Curve>(input.ConsumeBool());
        settings.detail.interpolation = static_cast<Interpolation>(input.ConsumeIntegralInRange<int>(0, 3));
        settings.detail.false_colour = static_cast<FalseColour>(input.ConsumeIntegralInRange<int>(0, 2));
        settings.detail.median_passes = input.ConsumeIntegralInRange<uint8_t>(0, MAX_MEDIAN_PASSES + 1);
        settings.detail.fast_idct = input.ConsumeBool();
        settings.reverse_x = input.ConsumeBool();
        settings.reverse_y = input.ConsumeBool();
        settings.scale = static_cast<Scale>(input.ConsumeIntegralInRange<int>(0, 8));
        settings.pixel_format = OUTPUTS[input.ConsumeIntegralInRange<std::size_t>(0, OUTPUTS.size() - 1)];
        return settings;
    }
}

extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    FuzzedDataProvider input{data, size};
    Frame frame{};
    frame.pixel_format = FORMATS[input.ConsumeIntegralInRange<std::size_t>(0, FORMATS.size() - 1)];
    frame.width = input.ConsumeIntegralInRange<uint32_t>(0, MAX_WIDTH + 8);
    frame.height = input.ConsumeIntegralInRange<uint32_t>(0, 64);
    if (input.ConsumeBool())
    {
        frame.width = input.ConsumeIntegral<uint32_t>();
        frame.height = input.ConsumeIntegral<uint32_t>();
    }
    frame.padding_x = input.ConsumeIntegral<uint16_t>();
    Settings const settings = settings_of(input);
    std::size_t const out_size = input.ConsumeIntegralInRange<std::size_t>(0, MAX_OUT);
    std::vector<uint8_t> payload = input.ConsumeRemainingBytes<uint8_t>();
    frame.buffer = payload;
    frame.size = payload.size();

    auto format = image_format(frame);
    if (format and format->layout != Layout::jpeg)
    {
        std::size_t samples = frame.width;
        if (format->layout == Layout::rgb or format->layout == Layout::bgr)
        {
            samples *= 3;
        }
        if (format->layout == Layout::yuyv or format->layout == Layout::uyvy)
        {
            samples *= 2;
        }
        std::size_t const stride = line_bytes(*format, frame.width) + frame.padding_x;
        std::vector<uint16_t> unpacked(samples);
        for (uint32_t y = 0; y < frame.height; ++y)
        {
            unpack(format->depth, frame.buffer.data() + y * stride, samples, unpacked.data());
        }
    }

    std::vector<uint8_t> out(out_size);
    Demosaic demosaic{MAX_WIDTH};
    std::ignore = demosaic.convert(frame, settings, out);

    // Persists across inputs so that frames grow its image.
    static Selector selector = *Selector::create(Backend::cpu, MAX_WIDTH + 8, 64);
    std::ignore = selector.convert(frame, settings);

    if (format and format->layout == Layout::bayer)
    {
        Statistics statistics;
        std::ignore = accumulate(frame, settings.black, settings.white, 0, frame.height, statistics);
        std::ignore = grey_world(statistics);
        std::ignore = mean_level(statistics);
    }
    return 0;
}
