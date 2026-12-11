#include <array>
#include <print>
#include <string_view>
#include <vector>

#include "kickcam/Acquisition.h"
#include "kickcam/Readiness.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"

using namespace kickcam;

int main(int argc, char* argv[])
{
    if (argc < 2)
    {
        std::println(stderr, "usage: camera <spec> [Feature=value...]");
        return 2;
    }
    std::vector<Setting> settings;
    for (int i = 2; i < argc; ++i)
    {
        auto setting = setting_of(argv[i]);
        if (not setting)
        {
            std::println(stderr, "{}", setting.error().detail);
            return 2;
        }
        settings.push_back(std::move(*setting));
    }

    auto acquisition = Acquisition::open(argv[1], settings);
    if (not acquisition)
    {
        std::println(stderr, "open: {}", acquisition.error().message());
        return 1;
    }

    // The OBSBOT Meet SE sends its first frame more than a second after STREAMON.
    constexpr nanoseconds PATIENCE = 5s;
    auto deadline = steady_clock::now() + 2 * PATIENCE;
    std::array<bool, 1> ready{};
    int frames = 0;
    while (frames < 10)
    {
        std::array const set{readiness(*acquisition)};
        if (auto waited = wait_any(set, ready, deadline); not waited)
        {
            std::println(stderr, "wait: {}", waited.error().message());
            return 1;
        }
        if (steady_clock::now() >= deadline)
        {
            std::println(stderr, "timeout");
            return 1;
        }
        bool const was_streaming = acquisition->state() == Acquisition::State::streaming;
        auto stepped = acquisition->step();
        if (not stepped and stepped.error() != Errc::again)
        {
            std::println(stderr, "step: {}", stepped.error().message());
            return 1;
        }
        Stream* stream = acquisition->stream();
        if (stream == nullptr)
        {
            continue;
        }
        if (not was_streaming)
        {
            genapi::NodeMap& features = acquisition->camera()->features();
            for (char const* name : {"PixelFormat", "Width", "Height", "PayloadSize"})
            {
                genapi::Node const* feature = features.get(name);
                if (feature == nullptr)
                {
                    continue;
                }
                if (auto value = genapi::to_text(*feature))
                {
                    std::println("{} = {}", name, *value);
                }
                else
                {
                    std::println("{}: {}", name, value.error().message());
                }
            }
            char const* mode = "zero-copy";
            if (stream->status().capture_mode == CaptureMode::copy)
            {
                mode = "copy from driver buffers";
            }
            std::println("capture: {}", mode);
            deadline = steady_clock::now() + PATIENCE;
        }
        for (auto frame = stream->wait(0ns); frame or frame.error() != Errc::timeout; frame = stream->wait(0ns))
        {
            if (not frame)
            {
                std::println(stderr, "wait: {}", frame.error().message());
                return 1;
            }
            std::println("frame {}: {}x{}, {} bytes, {}", frame->block_id, frame->width, frame->height, frame->size,
                         to_string(frame->status));
            stream->queue(frame->buffer);
            ++frames;
            deadline = steady_clock::now() + PATIENCE;
        }
    }

    acquisition->camera()->stop();
    while (true)
    {
        std::array const set{readiness(*acquisition)};
        if (auto waited = wait_any(set, ready, steady_clock::now() + PATIENCE); not waited)
        {
            std::println(stderr, "wait: {}", waited.error().message());
            return 1;
        }
        auto stepped = acquisition->step();
        if (stepped)
        {
            return 0;
        }
        if (stepped.error() != Errc::again)
        {
            std::println(stderr, "stop: {}", stepped.error().message());
            return 1;
        }
    }
}
