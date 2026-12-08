#include <algorithm>
#include <array>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <print>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Serving.h"

using namespace kickcam;

namespace
{
    constexpr uint32_t WIDTH = 640;
    constexpr uint32_t HEIGHT = 480;
    constexpr milliseconds FRAME_PERIOD{33};

    std::sig_atomic_t volatile stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }

    VirtualFeature constant(char const* name, char const* category, int64_t value)
    {
        return {.name = name, .kind = FeatureKind::integer, .category = category, .access = genapi::Access::RO,
                .get = [value]() -> result<int64_t> { return value; }};
    }
}

int main(int argc, char* argv[])
{
    char const* address = "127.0.0.1";
    if (argc > 1)
    {
        address = argv[1];
    }
    auto endpoint = gev::to_endpoint(address);
    if (not endpoint)
    {
        std::println(stderr, "not an IPv4 address: {}", address);
        return 2;
    }
    uint16_t port = gev::GVCP_PORT;
    if (argc > 2)
    {
        port = static_cast<uint16_t>(std::atoi(argv[2]));
    }

    VirtualDevice sensor{"SoftwareCamera"};
    sensor.add(constant("Width", "ImageFormatControl", WIDTH));
    sensor.add(constant("Height", "ImageFormatControl", HEIGHT));
    sensor.add({.name = "PixelFormat", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .access = genapi::Access::RO,
                .entries = {{"Mono8", pfnc::Mono8}}, .get = []() -> result<int64_t> { return pfnc::Mono8; }});
    sensor.add(constant("PayloadSize", "TransportLayerControl", WIDTH * HEIGHT));

    gev::ServedSource source{.spec = "SoftwareCamera", .open = [&sensor] { return AnyCamera::open(sensor); },
                             .address = endpoint->address, .port = port, .name = "SoftwareCamera"};
    auto opened = gev::Serving::open({source}, {.pace_rate = 0});
    if (not opened)
    {
        std::println(stderr, "serving: {}", opened.error().message());
        return 1;
    }
    gev::Serving& serving = *opened;

    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    std::vector<uint8_t> image(WIDTH * HEIGHT);
    std::array<bool, 1> ready{};
    uint64_t frames = 0;
    auto next_frame = steady_clock::now();
    while (not stopping)
    {
        std::array const set{readiness(serving)};
        if (auto waited = wait_any(set, ready, std::min(next_frame, steady_clock::now() + 100ms)); not waited)
        {
            std::println(stderr, "wait: {}", waited.error().message());
            return 1;
        }
        if (auto stepped = serving.step(); not stepped)
        {
            std::println(stderr, "step: {}", stepped.error().message());
            return 1;
        }
        for (gev::ServingEvent const& event : serving.events())
        {
            std::println("{}", event.detail);
        }
        auto const now = steady_clock::now();
        if (not sensor.acquiring())
        {
            next_frame = now + FRAME_PERIOD;
            continue;
        }
        if (now < next_frame)
        {
            continue;
        }
        next_frame += FRAME_PERIOD;
        for (uint32_t y = 0; y < HEIGHT; ++y)
        {
            for (uint32_t x = 0; x < WIDTH; ++x)
            {
                image[y * WIDTH + x] = static_cast<uint8_t>(x + y + frames * 4);
            }
        }
        Frame header{};
        header.block_id = frames + 1;
        header.pixel_format = pfnc::Mono8;
        header.width = WIDTH;
        header.height = HEIGHT;
        if (sensor.push(image, header))
        {
            ++frames;
        }
    }
    std::println("{} frames sent", frames);
    return 0;
}
