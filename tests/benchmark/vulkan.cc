#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <print>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <sys/mman.h>
#include <unistd.h>

#include "kickcam/FrameBuffer.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Demosaic.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/VulkanDemosaic.h"
#include "common/Surface.h"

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

    Frame synthetic(Size const& size, std::vector<uint8_t>& payload, uint32_t pixel_format = pfnc::BayerRG16)
    {
        Format const format = *format_of(pixel_format);
        payload.resize(line_bytes(format, size.width) * size.height);
        for (std::size_t i = 0; i < payload.size(); ++i)
        {
            payload[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.pixel_format = pixel_format;
        frame.width = size.width;
        frame.height = size.height;
        return frame;
    }

    constexpr std::array<Interpolation, 3> INTERPOLATIONS{Interpolation::malvar, Interpolation::gbtf, Interpolation::mlri};
    constexpr std::array<char const*, 3> NAMES{"malvar", "gbtf", "mlri"};
    constexpr std::array<Detail, 4> FILTERS{
        Detail{}, Detail{.false_colour = FalseColour::median}, Detail{.false_colour = FalseColour::guided},
        Detail{.false_colour = FalseColour::guided, .guided_window = GuidedWindow::three}};
    constexpr std::array<char const*, 4> FILTER_NAMES{"none", "median", "guided", "guided 3"};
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

    double median_of(std::vector<double>& values)
    {
        std::ranges::nth_element(values, values.begin() + values.size() / 2);
        return values[values.size() / 2];
    }

    // GPU time of each interpolation and false colour filter, interleaved so that clocks and load weigh on them alike,
    // the filter's own dispatch where it runs apart, and the copy-only floor last.
    int dispatches(int runs, uint32_t input, uint32_t output)
    {
        auto demosaic = VulkanDemosaic::create(SIZES[0].width, SIZES[0].height);
        if (not demosaic)
        {
            std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
            return 1;
        }
        std::println("Vulkan device: {}; GPU ms per frame over {} runs, sRGB and matrix, {:#x} to {:#x}", demosaic->device(), runs, input,
                     output);
        std::println("{:<9} {:<8} {:<8} {:>8} {:>8} {:>8}", "size", "interp.", "filter", "min", "median", "f.median");
        for (Size const& size : SIZES)
        {
            std::vector<uint8_t> payload;
            Frame const frame = synthetic(size, payload, input);
            std::vector<uint8_t> out(std::size_t{size.width} * size.height * 3);
            std::array<std::vector<double>, CONFIGS + 1> times;
            std::array<std::vector<double>, CONFIGS + 1> filters;
            for (int run = 0; run < runs; ++run)
            {
                for (std::size_t c = 0; c <= CONFIGS; ++c)
                {
                    demosaic->copy_only(c == CONFIGS);
                    Settings settings = settings_of(c % CONFIGS);
                    settings.pixel_format = output;
                    // settings_of() puts white at 12 bits of BayerRG16.
                    if (input != pfnc::BayerRG16)
                    {
                        settings.white = 1.0f;
                    }
                    check(demosaic->submit(frame, settings, out), "submit");
                    auto const completion = demosaic->wait(nanoseconds::max());
                    if (not completion)
                    {
                        std::println(stderr, "wait: {}", completion.error().message());
                        return 1;
                    }
                    times[c].push_back(milliseconds(completion->dispatch));
                    filters[c].push_back(milliseconds(completion->filter));
                }
            }
            demosaic->copy_only(false);
            for (std::size_t c = 0; c <= CONFIGS; ++c)
            {
                std::ranges::sort(times[c]);
                char const* name = "copy";
                char const* filter = "only";
                if (c < CONFIGS)
                {
                    name = NAMES[c / FILTERS.size()];
                    filter = FILTER_NAMES[c % FILTERS.size()];
                }
                std::println("{:>4}x{:<4} {:<8} {:<8} {:8.3f} {:8.3f} {:8.3f}", size.width, size.height, name, filter, times[c].front(),
                             times[c][times[c].size() / 2], median_of(filters[c]));
            }
        }
        return 0;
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

    constexpr std::array<uint32_t, 2> INPUTS{pfnc::BayerBG12p, pfnc::BayerBG16};
    constexpr std::array<char const*, 2> INPUT_NAMES{"BG12p", "BG16"};
    constexpr std::array<uint32_t, 2> OUTPUTS{pfnc::RGB8, pfnc::YCbCr420_8_YY_CbCr_Semiplanar};
    constexpr std::array<char const*, 2> OUTPUT_NAMES{"RGB8", "NV12"};
    // Copy in, submit without it, wait without copy out, copy out, total, GPU, total - GPU.
    constexpr std::size_t HOST_STEPS = 7;
    constexpr uint32_t TINY = 64;

    void print_load()
    {
        std::array<double, 3> load{};
        if (::getloadavg(load.data(), 3) == 3)
        {
            std::println("load average: {:.2f} {:.2f} {:.2f}", load[0], load[1], load[2]);
        }
    }

    // Malvar, GBTF, GBTF with the guided filter.
    constexpr std::array<std::size_t, 3> DETAILS{0, FILTERS.size(), FILTERS.size() + 2};
    constexpr std::array<char const*, 3> DETAIL_NAMES{"malvar", "gbtf", "gbtf+guided"};

    enum class Placement
    {
        staged,
        pinned,
        memfd, // a MAP_SHARED memfd mapping, the image 32 bytes into it, as a shared memory slot
    };

    char const* buffer_name(Placement buffer)
    {
        switch (buffer)
        {
            case Placement::staged: { return "copy"; }
            case Placement::pinned: { return "pin"; }
            default:             { return "memfd"; }
        }
    }

    struct Config
    {
        std::size_t detail;
        std::size_t input;
        std::size_t output;
        Placement source;
        Placement target;
        bool tiny; // 64 x 64
    };

    // A MAP_SHARED memfd mapping, unmapped and closed on destruction.
    struct Shared
    {
        Shared(std::size_t size)
            : size_{size}
        {
            int const fd = ::memfd_create("kickcam_benchmark", 0);
            if (fd < 0 or ::ftruncate(fd, static_cast<off_t>(size)) != 0)
            {
                return;
            }
            void* const mapped = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            ::close(fd);
            if (mapped != MAP_FAILED)
            {
                data_ = static_cast<uint8_t*>(mapped);
            }
        }

        ~Shared()
        {
            if (data_ != nullptr)
            {
                ::munmap(data_, size_);
            }
        }

        std::span<uint8_t> span() const
        {
            if (data_ == nullptr)
            {
                return {};
            }
            return {data_, size_};
        }

    private:
        std::size_t size_;
        uint8_t* data_{};
    };

    constexpr std::size_t SLOT_HEADER = 32;

    // Per frame at the middle size, the host's time in each step of submit and wait, and the GPU's: the frame in a
    // page-aligned buffer as Acquisition delivers it, input and output each staged or pinned, then into a pinned memfd
    // mapping. A last 64 x 64 frame shows the cost that does not scale with pixels. Configurations interleave. With poll,
    // wait(0) spins instead of blocking.
    int end_to_end(int runs, bool poll)
    {
        Size const& size = SIZES[1];
        auto demosaic = VulkanDemosaic::create(size.width, size.height);
        if (not demosaic)
        {
            std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
            return 1;
        }
        std::size_t const out_bytes = std::size_t{size.width} * size.height * 3;
        std::array<FrameBuffer, 2> outs{FrameBuffer(out_bytes), FrameBuffer(out_bytes)};
        std::array<std::array<FrameBuffer, 2>, INPUTS.size()> sources;
        std::array<std::array<Frame, 2>, INPUTS.size()> frames{};
        for (std::size_t i = 0; i < INPUTS.size(); ++i)
        {
            std::size_t const bytes = line_bytes(*format_of(INPUTS[i]), size.width) * size.height;
            for (std::size_t pinned = 0; pinned < 2; ++pinned)
            {
                FrameBuffer& buffer = sources[i][pinned];
                buffer.resize(bytes);
                for (std::size_t b = 0; b < bytes; ++b)
                {
                    buffer[b] = static_cast<uint8_t>(b * 7 + b / 251);
                }
                Frame& frame = frames[i][pinned];
                frame.buffer = buffer;
                frame.size = bytes;
                frame.pixel_format = INPUTS[i];
                frame.width = size.width;
                frame.height = size.height;
            }
        }
        bool pinned = true;
        for (std::size_t i = 0; i < INPUTS.size(); ++i)
        {
            pinned = pinned and demosaic->pin(sources[i][1]).has_value();
        }
        pinned = pinned and demosaic->pin(outs[1]).has_value();
        Shared const shared{SLOT_HEADER + out_bytes};
        std::span<uint8_t> slot;
        std::string refused = "no mapping";
        if (not shared.span().empty())
        {
            if (auto done = demosaic->pin(shared.span()); done)
            {
                slot = shared.span().subspan(SLOT_HEADER, out_bytes);
            }
            else
            {
                refused = "pin refused: " + done.error().message();
            }
        }

        std::vector<Config> configs;
        for (std::size_t detail = 0; detail < DETAILS.size(); ++detail)
        {
            for (std::size_t input = 0; input < INPUTS.size(); ++input)
            {
                for (std::size_t output = 0; output < OUTPUTS.size(); ++output)
                {
                    for (Placement source : {Placement::staged, Placement::pinned})
                    {
                        for (Placement target : {Placement::staged, Placement::pinned})
                        {
                            if (pinned or (source == Placement::staged and target == Placement::staged))
                            {
                                configs.push_back({detail, input, output, source, target, false});
                            }
                        }
                    }
                    if (pinned and not slot.empty() and output == 0)
                    {
                        configs.push_back({detail, input, output, Placement::pinned, Placement::memfd, false});
                    }
                }
            }
        }
        Placement tiny_buffer = Placement::staged;
        if (pinned)
        {
            tiny_buffer = Placement::pinned;
        }
        configs.push_back({0, INPUTS.size() - 1, 0, tiny_buffer, tiny_buffer, true});

        std::vector<std::array<std::vector<double>, HOST_STEPS>> times(configs.size());
        std::vector<Completion> completions(configs.size());
        auto const run_one = [&](std::size_t c, bool record)
        {
            Config const& config = configs[c];
            Settings settings = settings_of(DETAILS[config.detail]);
            settings.pixel_format = OUTPUTS[config.output];
            Frame frame = frames[config.input][config.source == Placement::pinned];
            if (config.tiny)
            {
                frame.width = TINY;
                frame.height = TINY;
            }
            std::span<uint8_t> out = outs[config.target == Placement::pinned];
            if (config.target == Placement::memfd)
            {
                out = slot;
            }
            nanoseconds timeout = nanoseconds::max();
            if (poll)
            {
                timeout = 0ns;
            }
            auto const start = steady_clock::now();
            check(demosaic->submit(frame, settings, out), "submit");
            auto const submitted = steady_clock::now();
            auto completion = demosaic->wait(timeout);
            while (not completion and completion.error() == Errc::timeout)
            {
                completion = demosaic->wait(timeout);
            }
            auto const end = steady_clock::now();
            if (not completion)
            {
                std::println(stderr, "wait: {}", completion.error().message());
                std::exit(1);
            }
            if (not record)
            {
                return;
            }
            std::array<double, HOST_STEPS> const steps{
                milliseconds(completion->upload), milliseconds(submitted - start - completion->upload),
                milliseconds(end - submitted - completion->readback), milliseconds(completion->readback),
                milliseconds(end - start), milliseconds(completion->dispatch), milliseconds(end - start - completion->dispatch)};
            for (std::size_t step = 0; step < HOST_STEPS; ++step)
            {
                times[c][step].push_back(steps[step]);
            }
            completions[c] = *completion;
        };
        for (std::size_t c = 0; c < configs.size(); ++c)
        {
            run_one(c, false);
        }

        char const* waiting = "blocking wait";
        if (poll)
        {
            waiting = "polling wait";
        }
        std::println("Vulkan device: {}; {}x{}, sRGB and matrix, {}; ms per frame, median over {} runs", demosaic->device(),
                     size.width, size.height, waiting, runs);
        if (slot.empty())
        {
            std::println("memfd MAP_SHARED output: {}", refused);
        }
        print_load();
        for (int run = 0; run < runs; ++run)
        {
            for (std::size_t c = 0; c < configs.size(); ++c)
            {
                run_one(c, true);
            }
        }
        std::println("{:<11} {:<9} {:<5} {:<4} {:<5} {:>8} {:>8} {:>8} {:>8} {:>8} {:>8} {:>9}", "detail", "input", "out", "in",
                     "out", "copy in", "submit", "wait", "copy out", "total", "gpu", "total-gpu");
        for (std::size_t c = 0; c < configs.size(); ++c)
        {
            Config const& config = configs[c];
            char const* input = INPUT_NAMES[config.input];
            if (config.tiny)
            {
                input = "BG16 64px";
            }
            Placement source = Placement::staged;
            if (completions[c].source_pinned)
            {
                source = Placement::pinned;
            }
            Placement target = Placement::staged;
            if (completions[c].target_pinned)
            {
                target = config.target;
            }
            std::print("{:<11} {:<9} {:<5} {:<4} {:<5}", DETAIL_NAMES[config.detail], input, OUTPUT_NAMES[config.output],
                       buffer_name(source), buffer_name(target));
            for (std::size_t step = 0; step < HOST_STEPS; ++step)
            {
                std::print(" {:8.3f}", median_of(times[c][step]));
            }
            std::println("");
        }
        print_load();
        return 0;
    }

    // Presets, Malvar-He-Cutler with the guided filter, and the copy-only floor at the middle size, 12p to BT.601 4:2:2:
    // a camera's frame for an encoder. directional and malvar_quad without then with the matrix (m), from 12p then from
    // BayerRG16 (16), and directional with its chroma median (dmed).
    struct Preset
    {
        char const* name;
        Detail detail;
        bool copy_only;
        std::array<float, 9> matrix{MATRIX};
        uint32_t pixel_format{pfnc::BayerRG12p};
    };
    std::array<Preset, 16> const PRESETS{{
        {"balanced", detail_of(Quality::balanced), false},
        {"guided", {.false_colour = FalseColour::guided}, false},
        {"high", detail_of(Quality::high), false},
        {"gbtf+guid", {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided}, false},
        {"mlri+guid", {.interpolation = Interpolation::mlri, .false_colour = FalseColour::guided}, false},
        {"direct", {.interpolation = Interpolation::directional}, false, IDENTITY},
        {"mquad", {.interpolation = Interpolation::malvar_quad}, false, IDENTITY},
        {"direct+m", {.interpolation = Interpolation::directional}, false},
        {"mquad+m", {.interpolation = Interpolation::malvar_quad}, false},
        {"direct16", {.interpolation = Interpolation::directional}, false, IDENTITY, pfnc::BayerRG16},
        {"mquad16", {.interpolation = Interpolation::malvar_quad}, false, IDENTITY, pfnc::BayerRG16},
        {"direct16+m", {.interpolation = Interpolation::directional}, false, MATRIX, pfnc::BayerRG16},
        {"mquad16+m", {.interpolation = Interpolation::malvar_quad}, false, MATRIX, pfnc::BayerRG16},
        {"dmed", {.interpolation = Interpolation::directional, .false_colour = FalseColour::median}, false, IDENTITY},
        {"dmed+m", {.interpolation = Interpolation::directional, .false_colour = FalseColour::median}, false},
        {"copy only", {}, true},
    }};

    // Per frame, from submit until wait returns, and the GPU's dispatch, with a pinned frame into a pinned buffer or
    // into a pinned dma-buf: a YUYV NvBufSurface, whose GPU writes bypass the L2 cache on Jetson. Configurations
    // interleave. With poll, wait(0) spins instead of blocking.
    int dma_buf(int runs, bool poll)
    {
        Size const& size = SIZES[1];
        auto demosaic = VulkanDemosaic::create(size.width, size.height);
        if (not demosaic)
        {
            std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
            return 1;
        }
        std::size_t const out_bytes = std::size_t{size.width} * size.height * 2;
        FrameBuffer out(out_bytes);
        std::size_t const bytes = line_bytes(*format_of(pfnc::BayerRG12p), size.width) * size.height;
        FrameBuffer source(bytes);
        for (std::size_t b = 0; b < bytes; ++b)
        {
            source[b] = static_cast<uint8_t>(b * 7 + b / 251);
        }
        Frame frame{};
        frame.buffer = source;
        frame.size = bytes;
        frame.pixel_format = pfnc::BayerRG12p;
        frame.width = size.width;
        frame.height = size.height;
        check(demosaic->pin(source), "pin");
        check(demosaic->pin(out), "pin");
        std::size_t const words = line_bytes(*format_of(pfnc::BayerRG16), size.width) * size.height;
        FrameBuffer wide(words);
        for (std::size_t b = 0; b < words; ++b)
        {
            wide[b] = static_cast<uint8_t>(b * 7 + b / 251);
        }
        Frame wide_frame = frame;
        wide_frame.buffer = wide;
        wide_frame.size = words;
        wide_frame.pixel_format = pfnc::BayerRG16;
        check(demosaic->pin(wide), "pin");
        Surface surface{size.width, size.height};
        std::string missing;
        if (not surface.valid())
        {
            missing = "no dma-buf";
        }
        else if (auto pinned = demosaic->pin(surface.image().fd); not pinned)
        {
            missing = "dma-buf pin refused: " + pinned.error().message();
        }
        std::size_t const targets = 1 + static_cast<std::size_t>(missing.empty());

        Settings settings;
        settings.curve = Curve::srgb;
        settings.gains = {1.8f, 1.0f, 1.5f};
        settings.pixel_format = pfnc::YCbCr601_422_8;
        nanoseconds timeout = nanoseconds::max();
        if (poll)
        {
            timeout = 0ns;
        }
        std::vector<std::array<std::vector<double>, 2>> times(PRESETS.size() * targets);
        auto const run_one = [&](std::size_t c, bool record)
        {
            Preset const& preset = PRESETS[c / targets];
            settings.detail = preset.detail;
            settings.matrix = preset.matrix;
            demosaic->copy_only(preset.copy_only);
            Frame const* input = &frame;
            if (preset.pixel_format == pfnc::BayerRG16)
            {
                input = &wide_frame;
            }
            auto const start = steady_clock::now();
            if (c % targets == 0)
            {
                check(demosaic->submit(*input, settings, out), "submit");
            }
            else
            {
                check(demosaic->submit(*input, settings, surface.image()), "submit");
            }
            auto completion = demosaic->wait(timeout);
            while (not completion and completion.error() == Errc::timeout)
            {
                completion = demosaic->wait(timeout);
            }
            auto const end = steady_clock::now();
            if (not completion)
            {
                std::println(stderr, "wait: {}", completion.error().message());
                std::exit(1);
            }
            if (not completion->source_pinned or not completion->target_pinned)
            {
                std::println(stderr, "not in place");
                std::exit(1);
            }
            if (record)
            {
                times[c][0].push_back(milliseconds(end - start));
                times[c][1].push_back(milliseconds(completion->dispatch));
            }
        };
        for (std::size_t c = 0; c < times.size(); ++c)
        {
            run_one(c, false);
        }
        for (int run = 0; run < runs; ++run)
        {
            for (std::size_t c = 0; c < times.size(); ++c)
            {
                run_one(c, true);
            }
        }
        demosaic->copy_only(false);

        char const* waiting = "blocking wait";
        if (poll)
        {
            waiting = "polling wait";
        }
        std::println("Vulkan device: {}; {}x{} BayerRG12p (16: BayerRG16) to YCbCr601_422_8, sRGB and matrix, {}; us per frame, median over {} runs",
                     demosaic->device(), size.width, size.height, waiting, runs);
        if (not missing.empty())
        {
            std::println("dma-buf: {}", missing);
        }
        print_load();
        std::println("{:<10} {:>10} {:>10} {:>10} {:>10}", "preset", "pin total", "pin gpu", "dmabuf tot", "dmabuf gpu");
        for (std::size_t p = 0; p < PRESETS.size(); ++p)
        {
            std::print("{:<10}", PRESETS[p].name);
            for (std::size_t t = 0; t < targets; ++t)
            {
                std::array<std::vector<double>, 2>& one = times[p * targets + t];
                std::print(" {:10.1f} {:10.1f}", 1e3 * median_of(one[0]), 1e3 * median_of(one[1]));
            }
            std::println("");
        }
        print_load();
        if (missing.empty())
        {
            demosaic->unpin(surface.image().fd);
        }
        return 0;
    }

    // Each pipeline's statistics as the driver reports them, directional's (without then with its chroma median) and
    // malvar_quad's built by a frame of the middle size, BayerRG12p or BayerRG16, without then with the matrix.
    int registers(uint32_t pixel_format)
    {
        Size const& size = SIZES[1];
        auto demosaic = VulkanDemosaic::create(size.width, size.height);
        if (not demosaic)
        {
            std::println(stderr, "no Vulkan device: {}", demosaic.error().message());
            return 1;
        }
        std::vector<uint8_t> payload(line_bytes(*format_of(pixel_format), size.width) * size.height);
        std::vector<uint8_t> out(std::size_t{size.width} * size.height * 2);
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.pixel_format = pixel_format;
        frame.width = size.width;
        frame.height = size.height;
        for (Detail const detail : {Detail{.interpolation = Interpolation::directional},
                                    Detail{.interpolation = Interpolation::directional, .false_colour = FalseColour::median},
                                    Detail{.interpolation = Interpolation::malvar_quad}})
        {
            for (std::array<float, 9> const& matrix : {IDENTITY, MATRIX})
            {
                Settings const walked{.matrix = matrix, .curve = Curve::srgb, .detail = detail, .pixel_format = pfnc::YCbCr601_422_8};
                if (auto converted = demosaic->convert(frame, walked, out); not converted)
                {
                    std::println("4:2:2 walker: {}", converted.error().message());
                }
            }
        }
        auto const statistics = demosaic->statistics();
        if (not statistics)
        {
            std::println(stderr, "no statistics: {}", statistics.error().message());
            return 1;
        }
        std::println("Vulkan device: {}", demosaic->device());
        for (PipelineStatistics const& pipeline : *statistics)
        {
            std::print("{}:", pipeline.pipeline);
            for (auto const& [name, value] : pipeline.values)
            {
                std::print(" {} {};", name, value);
            }
            std::println("");
        }
        return 0;
    }
}

// With "dispatch [runs] [12p] [422]", GPU times only, from BayerRG12p rather than BayerRG16, to YCbCr601_422_8 rather
// than RGB8; with "stages [runs]", the shader's time per stage; with "end-to-end [runs] [poll]", the host's steps
// around them; with "dma-buf [runs] [poll]", the presets into a pinned buffer and a dma-buf; with "registers [16]", each
// pipeline's statistics, the 4:2:2 ones from BayerRG12p or with 16 BayerRG16; else CPU and Vulkan conversion times, with
// [threads] CPU threads.
int main(int argc, char** argv)
{
    if (argc > 1 and std::strcmp(argv[1], "registers") == 0)
    {
        uint32_t pixel_format = pfnc::BayerRG12p;
        if (argc > 2 and std::strcmp(argv[2], "16") == 0)
        {
            pixel_format = pfnc::BayerRG16;
        }
        return registers(pixel_format);
    }
    if (argc > 1
        and (std::strcmp(argv[1], "dispatch") == 0 or std::strcmp(argv[1], "stages") == 0 or std::strcmp(argv[1], "end-to-end") == 0
             or std::strcmp(argv[1], "dma-buf") == 0))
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
        bool const poll = argc > 3 and std::strcmp(argv[3], "poll") == 0;
        if (std::strcmp(argv[1], "end-to-end") == 0)
        {
            return end_to_end(std::max(runs, 1), poll);
        }
        if (std::strcmp(argv[1], "dma-buf") == 0)
        {
            return dma_buf(std::max(runs, 1), poll);
        }
        uint32_t input = pfnc::BayerRG16;
        uint32_t output = pfnc::RGB8;
        for (int i = 3; i < argc; ++i)
        {
            if (std::strcmp(argv[i], "12p") == 0)
            {
                input = pfnc::BayerRG12p;
            }
            if (std::strcmp(argv[i], "422") == 0)
            {
                output = pfnc::YCbCr601_422_8;
            }
        }
        return dispatches(std::max(runs, 1), input, output);
    }
    unsigned most = std::max(1u, std::thread::hardware_concurrency());
    if (argc > 1)
    {
        std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), most);
    }
    Mode modes[] = {{"balanced, sRGB"}, {"balanced, sRGB, matrix"}, {"gbtf guided, sRGB, matrix"},
        {"median, sRGB, matrix"}, {"gbtf median, sRGB, matrix"}, {"mlri guided, sRGB, matrix"},
        {"guided, sRGB, matrix"}, {"gbtf, sRGB, matrix"}};
    for (Mode& mode : modes)
    {
        mode.settings.curve = Curve::srgb;
        mode.settings.white = 4095.0f / 65535.0f;
        mode.settings.gains = {1.8f, 1.0f, 1.5f};
    }
    modes[1].settings.matrix = MATRIX;
    modes[2].settings.matrix = MATRIX;
    modes[2].settings.detail = Detail{.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided};
    modes[3].settings.matrix = MATRIX;
    modes[3].settings.detail.false_colour = FalseColour::median;
    modes[4].settings = modes[2].settings;
    modes[4].settings.detail.false_colour = FalseColour::median;
    modes[5].settings = modes[2].settings;
    modes[5].settings.detail = Detail{.interpolation = Interpolation::mlri, .false_colour = FalseColour::guided};
    modes[6].settings = modes[1].settings;
    modes[6].settings.detail.false_colour = FalseColour::guided;
    modes[7].settings = modes[2].settings;
    modes[7].settings.detail.false_colour = FalseColour::none;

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
