#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <print>
#include <thread>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/VulkanDemosaic.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    struct Mode
    {
        char const* name;
        Settings settings{};
    };

    // Milliseconds per frame, averaged over a run.
    struct Timing
    {
        double total;
        double upload;
        double dispatch;
        double readback;
        bool zero_copy;
    };

    constexpr int FRAMES = 30;

    double milliseconds(nanoseconds duration)
    {
        return duration_cast<std::chrono::duration<double, std::milli>>(duration).count();
    }

    void check(result<void> const& done, char const* what)
    {
        if (not done)
        {
            std::println(stderr, "{}: {}", what, done.error().message());
            std::exit(1);
        }
    }

    // Best of three runs in which each thread converts its rows of FRAMES frames.
    double cpu(Frame const& frame, Settings const& settings, unsigned threads)
    {
        std::vector<uint8_t> out(std::size_t{frame.width} * frame.height * 3);
        std::vector<Demosaic> demosaics;
        for (unsigned i = 0; i < threads; ++i)
        {
            demosaics.emplace_back(frame.width);
        }
        Plan const plan{settings, format_of(frame.pixel_format)->depth};
        double best = 1e9;
        for (int run = 0; run < 3; ++run)
        {
            auto const start = steady_clock::now();
            std::vector<std::thread> workers;
            for (unsigned i = 0; i < threads; ++i)
            {
                uint32_t const first = static_cast<uint32_t>(uint64_t{frame.height} * i / threads);
                uint32_t const last = static_cast<uint32_t>(uint64_t{frame.height} * (i + 1) / threads);
                workers.emplace_back([&, i, first, last]
                {
                    for (int f = 0; f < FRAMES; ++f)
                    {
                        check(demosaics[i].convert(frame, plan, out, first, last), "cpu");
                    }
                });
            }
            for (std::thread& worker : workers)
            {
                worker.join();
            }
            best = std::min(best, milliseconds(steady_clock::now() - start) / FRAMES);
        }
        return best;
    }

    // The best of three runs, each frame submitted then waited for.
    Timing gpu(VulkanDemosaic& demosaic, Frame const& frame, Settings const& settings, std::span<uint8_t> out)
    {
        check(demosaic.convert(frame, settings, out), "vulkan");
        Timing best{1e9, 0, 0, 0, false};
        for (int run = 0; run < 3; ++run)
        {
            Timing sum{0, 0, 0, 0, true};
            for (int f = 0; f < FRAMES; ++f)
            {
                auto const start = steady_clock::now();
                check(demosaic.submit(frame, settings, out), "submit");
                auto const completion = demosaic.wait(nanoseconds::max());
                sum.total += milliseconds(steady_clock::now() - start);
                if (not completion)
                {
                    std::println(stderr, "wait: {}", completion.error().message());
                    std::exit(1);
                }
                sum.upload += milliseconds(completion->upload);
                sum.dispatch += milliseconds(completion->dispatch);
                sum.readback += milliseconds(completion->readback);
                sum.zero_copy = sum.zero_copy and completion->source_pinned and completion->target_pinned;
            }
            if (sum.total < best.total * FRAMES)
            {
                best = {sum.total / FRAMES, sum.upload / FRAMES, sum.dispatch / FRAMES, sum.readback / FRAMES, sum.zero_copy};
            }
        }
        return best;
    }

    double mpix(Frame const& frame, double ms)
    {
        return static_cast<double>(frame.width) * frame.height / ms / 1e3;
    }
}

// Times Bayer to RGB8 on the preferred Vulkan device against the CPU at one thread and N: kickcam_benchmark_vulkan [N],
// N the hardware threads by default. Samples are 12-bit, in BayerRG16.
int main(int argc, char** argv)
{
    unsigned most = std::max(1u, std::thread::hardware_concurrency());
    if (argc > 1)
    {
        std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), most);
    }

    struct Size
    {
        uint32_t width;
        uint32_t height;
    };
    Size const sizes[] = {{3008, 3008}, {1632, 1264}, {816, 632}};

    // A camera's colour matrix: rows sum to one.
    constexpr std::array<float, 9> MATRIX{1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
    Mode modes[] = {{"proper, sRGB"}, {"proper, sRGB, matrix"}, {"fast, sRGB"}, {"fast, sRGB, matrix"}};
    for (Mode& mode : modes)
    {
        mode.settings.curve = Curve::srgb;
        mode.settings.white = 4095.0f / 65535.0f;
        mode.settings.gains = {1.8f, 1.0f, 1.5f};
    }
    modes[1].settings.matrix = MATRIX;
    modes[2].settings.quality = Quality::fast;
    modes[3].settings.quality = Quality::fast;
    modes[3].settings.matrix = MATRIX;

    auto demosaic = VulkanDemosaic::create(sizes[0].width, sizes[0].height);
    if (not demosaic)
    {
        std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
        return 1;
    }
    std::println("Vulkan device: {}; CPU: 1 and {} threads; ms per frame (MPix/s)", demosaic->device(), most);
    std::println("{:<9} {:<21} {:>14} {:>14} | {:<38} | {}", "size", "mode", "cpu 1", "cpu N", "vulkan staged: total = up + gpu + back",
                 "vulkan pinned: total = gpu, zero copy");

    for (Size const& size : sizes)
    {
        Format const format = *format_of(pfnc::BayerRG16);
        std::vector<uint8_t> payload(line_bytes(format, size.width) * size.height);
        for (std::size_t i = 0; i < payload.size(); ++i)
        {
            payload[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.pixel_format = pfnc::BayerRG16;
        frame.width = size.width;
        frame.height = size.height;
        std::vector<uint8_t> staged(std::size_t{size.width} * size.height * 3);
        std::vector<uint8_t> pinned(staged.size());

        for (Mode const& mode : modes)
        {
            double const one = cpu(frame, mode.settings, 1);
            double const all = cpu(frame, mode.settings, most);
            if (mode.settings.quality == Quality::fast)
            {
                std::println("{:>4}x{:<4} {:<21} {:6.2f} ({:5.0f}) {:6.2f} ({:5.0f}) | vulkan runs proper",
                             size.width, size.height, mode.name, one, mpix(frame, one), all, mpix(frame, all));
                continue;
            }
            Timing const copied = gpu(*demosaic, frame, mode.settings, staged);
            check(demosaic->pin(payload), "pin");
            check(demosaic->pin(pinned), "pin");
            Timing const in_place = gpu(*demosaic, frame, mode.settings, pinned);
            demosaic->unpin(payload);
            demosaic->unpin(pinned);
            char const* zero_copy = "no";
            if (in_place.zero_copy)
            {
                zero_copy = "yes";
            }
            std::println("{:>4}x{:<4} {:<21} {:6.2f} ({:5.0f}) {:6.2f} ({:5.0f}) | {:6.2f} ({:5.0f}) = {:5.2f} + {:5.2f} + {:5.2f} | "
                         "{:6.2f} ({:5.0f}) = {:5.2f}, {}",
                         size.width, size.height, mode.name, one, mpix(frame, one), all, mpix(frame, all), copied.total,
                         mpix(frame, copied.total), copied.upload, copied.dispatch, copied.readback, in_place.total,
                         mpix(frame, in_place.total), in_place.dispatch, zero_copy);
        }
    }
    return 0;
}
