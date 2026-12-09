#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <print>
#include <span>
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

    struct Size
    {
        uint32_t width;
        uint32_t height;
    };
    constexpr Size SIZES[] = {{3008, 3008}, {1632, 1264}, {816, 632}};

    // A camera's colour matrix: rows sum to one.
    constexpr std::array<float, 9> MATRIX{1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};

    Frame synthetic(Size const& size, std::vector<uint8_t>& payload)
    {
        Format const format = *format_of(pfnc::BayerRG16);
        payload.resize(line_bytes(format, size.width) * size.height);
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
        return frame;
    }

    constexpr std::array<Interpolation, 3> INTERPOLATIONS{Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri};
    constexpr std::array<char const*, 3> NAMES{"malvar", "gbtf", "mlri"};
    constexpr std::array<Detail, 5> FILTERS{
        Detail{}, Detail{.false_colour = FalseColour::median}, Detail{.false_colour = FalseColour::median, .median_passes = 2},
        Detail{.false_colour = FalseColour::median, .median_passes = 3}, Detail{.false_colour = FalseColour::guided}};
    constexpr std::array<char const*, 5> FILTER_NAMES{"none", "median 1", "median 2", "median 3", "guided"};
    constexpr std::size_t CONFIGS = INTERPOLATIONS.size() * FILTERS.size();

    // Interpolation and filter c / FILTERS.size() and c % FILTERS.size().
    Settings settings_of(std::size_t c)
    {
        Settings settings;
        settings.curve = Curve::srgb;
        settings.white = 4095.0f / 65535.0f;
        settings.gains = {1.8f, 1.0f, 1.5f};
        settings.matrix = MATRIX;
        settings.detail = FILTERS[c % FILTERS.size()];
        settings.detail.interpolation = INTERPOLATIONS[c / FILTERS.size()];
        return settings;
    }

    // GPU time of each interpolation and false colour filter, interleaved so that clocks and load weigh on them alike.
    int dispatches(int runs)
    {
        auto demosaic = VulkanDemosaic::create(SIZES[0].width, SIZES[0].height);
        if (not demosaic)
        {
            std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
            return 1;
        }
        std::println("Vulkan device: {}; GPU ms per frame over {} runs, sRGB and matrix", demosaic->device(), runs);
        std::println("{:<9} {:<8} {:<8} {:>8} {:>8}", "size", "interp.", "filter", "min", "median");
        for (Size const& size : SIZES)
        {
            std::vector<uint8_t> payload;
            Frame const frame = synthetic(size, payload);
            std::vector<uint8_t> out(std::size_t{size.width} * size.height * 3);
            std::array<std::vector<double>, CONFIGS> times;
            for (int run = 0; run < runs; ++run)
            {
                for (std::size_t c = 0; c < CONFIGS; ++c)
                {
                    check(demosaic->submit(frame, settings_of(c), out), "submit");
                    auto const completion = demosaic->wait(nanoseconds::max());
                    if (not completion)
                    {
                        std::println(stderr, "wait: {}", completion.error().message());
                        return 1;
                    }
                    times[c].push_back(milliseconds(completion->dispatch));
                }
            }
            for (std::size_t c = 0; c < CONFIGS; ++c)
            {
                std::ranges::sort(times[c]);
                std::println("{:>4}x{:<4} {:<8} {:<8} {:8.3f} {:8.3f}", size.width, size.height, NAMES[c / FILTERS.size()],
                             FILTER_NAMES[c % FILTERS.size()], times[c].front(), times[c][times[c].size() / 2]);
            }
        }
        return 0;
    }

    double median_of(std::vector<double>& values)
    {
        std::ranges::nth_element(values, values.begin() + values.size() / 2);
        return values[values.size() / 2];
    }

    // Each stage's subgroup clock ticks per workgroup, median over workgroups then over runs, at the middle size.
    int stages(int runs)
    {
        Size const& size = SIZES[1];
        auto demosaic = VulkanDemosaic::create(size.width, size.height);
        if (not demosaic)
        {
            std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
            return 1;
        }
        if (auto enabled = demosaic->enable_probes(); not enabled)
        {
            std::println(stderr, "no probes: {}", enabled.error().message());
            return 1;
        }
        std::println("Vulkan device: {}; {}x{}, kiloticks of the subgroup clock per workgroup, median over workgroups then {} runs",
                     demosaic->device(), size.width, size.height, runs);
        std::println("{:<7} {:<8} {:>6} {:>6} {:>6} {:>6} {:>6} {:>6} {:>6} {:>6} {:>7} {:>8}", "interp.", "filter", "load", "grad.",
                     "greens", "colour", "c.fits", "f.fits", "filter", "write", "total", "ms min");
        std::vector<uint8_t> payload;
        Frame const frame = synthetic(size, payload);
        std::vector<uint8_t> out(std::size_t{size.width} * size.height * 3);
        std::array<std::array<std::vector<double>, STAGES + 1>, CONFIGS> ticks;
        std::array<std::vector<double>, CONFIGS> times;
        std::vector<double> workgroups;
        for (int run = 0; run < runs; ++run)
        {
            for (std::size_t c = 0; c < CONFIGS; ++c)
            {
                check(demosaic->submit(frame, settings_of(c), out), "submit");
                auto const completion = demosaic->wait(nanoseconds::max());
                if (not completion)
                {
                    std::println(stderr, "wait: {}", completion.error().message());
                    return 1;
                }
                times[c].push_back(milliseconds(completion->dispatch));
                std::span<uint32_t const> const probes = demosaic->probes();
                for (std::size_t stage = 0; stage <= STAGES; ++stage)
                {
                    workgroups.clear();
                    for (std::size_t at = 0; at < probes.size(); at += STAGES)
                    {
                        double value = 0.0;
                        for (std::size_t j = 0; j < STAGES; ++j)
                        {
                            if (stage == STAGES or stage == j)
                            {
                                value += probes[at + j];
                            }
                        }
                        workgroups.push_back(value);
                    }
                    ticks[c][stage].push_back(median_of(workgroups));
                }
            }
        }
        for (std::size_t c = 0; c < CONFIGS; ++c)
        {
            std::print("{:<7} {:<8}", NAMES[c / FILTERS.size()], FILTER_NAMES[c % FILTERS.size()]);
            for (std::size_t stage = 0; stage < STAGES; ++stage)
            {
                std::print(" {:6.1f}", median_of(ticks[c][stage]) / 1e3);
            }
            std::println(" {:7.1f} {:8.3f}", median_of(ticks[c][STAGES]) / 1e3, std::ranges::min(times[c]));
        }
        return 0;
    }
}

// With "dispatch [runs]", GPU times only; with "stages [runs]", the shader's time per stage; else CPU and Vulkan
// conversion times, with [threads] CPU threads.
int main(int argc, char** argv)
{
    if (argc > 1 and (std::strcmp(argv[1], "dispatch") == 0 or std::strcmp(argv[1], "stages") == 0))
    {
        int runs = 50;
        if (argc > 2)
        {
            std::from_chars(argv[2], argv[2] + std::strlen(argv[2]), runs);
        }
        if (std::strcmp(argv[1], "stages") == 0)
        {
            return stages(std::max(runs, 1));
        }
        return dispatches(std::max(runs, 1));
    }
    unsigned most = std::max(1u, std::thread::hardware_concurrency());
    if (argc > 1)
    {
        std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), most);
    }
    Mode modes[] = {{"proper, sRGB"}, {"proper, sRGB, matrix"}, {"fast, sRGB"}, {"fast, sRGB, matrix"}, {"high, sRGB, matrix"},
        {"1 pass, sRGB, matrix"}, {"high 1 pass, sRGB, matrix"}, {"best, sRGB, matrix"}, {"guided, sRGB, matrix"},
        {"gbtf, sRGB, matrix"}};
    for (Mode& mode : modes)
    {
        mode.settings.curve = Curve::srgb;
        mode.settings.white = 4095.0f / 65535.0f;
        mode.settings.gains = {1.8f, 1.0f, 1.5f};
    }
    modes[1].settings.matrix = MATRIX;
    modes[2].settings.detail = detail_of(Quality::fast);
    modes[3].settings.detail = detail_of(Quality::fast);
    modes[3].settings.matrix = MATRIX;
    modes[4].settings.matrix = MATRIX;
    modes[4].settings.detail = detail_of(Quality::high);
    modes[5].settings.matrix = MATRIX;
    modes[5].settings.detail.false_colour = FalseColour::median;
    modes[6].settings = modes[4].settings;
    modes[6].settings.detail.false_colour = FalseColour::median;
    modes[7].settings = modes[4].settings;
    modes[7].settings.detail = detail_of(Quality::best);
    modes[8].settings = modes[1].settings;
    modes[8].settings.detail.false_colour = FalseColour::guided;
    modes[9].settings = modes[4].settings;
    modes[9].settings.detail.false_colour = FalseColour::none;

    auto demosaic = VulkanDemosaic::create(SIZES[0].width, SIZES[0].height);
    if (not demosaic)
    {
        std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
        return 1;
    }
    std::println("Vulkan device: {}; CPU: 1 and {} threads; ms per frame (MPix/s)", demosaic->device(), most);
    std::println("{:<9} {:<25} {:>14} {:>14} | {:<38} | {}", "size", "mode", "cpu 1", "cpu N", "vulkan staged: total = up + gpu + back",
                 "vulkan pinned: total = gpu, zero copy");

    for (Size const& size : SIZES)
    {
        std::vector<uint8_t> payload;
        Frame const frame = synthetic(size, payload);
        std::vector<uint8_t> staged(std::size_t{size.width} * size.height * 3);
        std::vector<uint8_t> pinned(staged.size());

        for (Mode const& mode : modes)
        {
            double const one = cpu(frame, mode.settings, 1);
            double const all = cpu(frame, mode.settings, most);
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
            std::println("{:>4}x{:<4} {:<25} {:6.2f} ({:5.0f}) {:6.2f} ({:5.0f}) | {:6.2f} ({:5.0f}) = {:5.2f} + {:5.2f} + {:5.2f} | "
                         "{:6.2f} ({:5.0f}) = {:5.2f}, {}",
                         size.width, size.height, mode.name, one, mpix(frame, one), all, mpix(frame, all), copied.total,
                         mpix(frame, copied.total), copied.upload, copied.dispatch, copied.readback, in_place.total,
                         mpix(frame, in_place.total), in_place.dispatch, zero_copy);
        }
    }
    return 0;
}
