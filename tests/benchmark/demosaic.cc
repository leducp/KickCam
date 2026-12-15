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

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    struct Case
    {
        char const* name;
        uint32_t pixel_format;
        uint32_t width;
        uint32_t height;
        float white;
    };

    struct Mode
    {
        char const* name;
        Settings settings{};
    };

    constexpr int FRAMES = 30;

    double seconds_per_frame(Frame const& frame, Settings const& settings, unsigned threads)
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
            auto const start = std::chrono::steady_clock::now();
            std::vector<std::thread> workers;
            for (unsigned i = 0; i < threads; ++i)
            {
                uint32_t const first = static_cast<uint32_t>(uint64_t{frame.height} * i / threads);
                uint32_t const last = static_cast<uint32_t>(uint64_t{frame.height} * (i + 1) / threads);
                workers.emplace_back([&, i, first, last]
                {
                    for (int f = 0; f < FRAMES; ++f)
                    {
                        if (not demosaics[i].convert(frame, plan, out, first, last))
                        {
                            std::println(stderr, "conversion failed");
                            std::exit(1);
                        }
                    }
                });
            }
            for (std::thread& worker : workers)
            {
                worker.join();
            }
            std::chrono::duration<double> const elapsed = std::chrono::steady_clock::now() - start;
            best = std::min(best, elapsed.count() / FRAMES);
        }
        return best;
    }
}

int main(int argc, char** argv)
{
    unsigned most = std::max(1u, std::thread::hardware_concurrency());
    if (argc > 1)
    {
        std::from_chars(argv[1], argv[1] + std::strlen(argv[1]), most);
    }

    // The sensor stores 14-bit samples in 16-bit words.
    Case const cases[] = {
        {"BayerGB8", pfnc::BayerGB8, 1280, 1024, 1.0f},
        {"BayerRG16, 14-bit", pfnc::BayerRG16, 3008, 3008, 16383.0f / 65535.0f},
        {"BayerRG12Packed", pfnc::BayerRG12Packed, 1632, 1264, 1.0f},
    };
    // A camera's colour matrix: rows sum to one.
    constexpr std::array<float, 9> MATRIX{1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f};
    Mode modes[] = {{"linear"}, {"sRGB, matrix"}, {"fast, linear"}, {"fast, sRGB, matrix"}, {"gbtf guided, sRGB, matrix"},
        {"1 pass, sRGB, matrix"}, {"gbtf 1 pass, sRGB, matrix"}, {"mlri guided, sRGB, matrix"}, {"guided, sRGB, matrix"},
        {"gbtf, sRGB, matrix"}, {"guided 3x3, sRGB, matrix"}};
    modes[1].settings.curve = Curve::srgb;
    modes[1].settings.matrix = MATRIX;
    modes[2].settings.detail = detail_of(Quality::fast);
    modes[3].settings = modes[1].settings;
    modes[3].settings.detail = detail_of(Quality::fast);
    modes[4].settings = modes[1].settings;
    modes[4].settings.detail = Detail{.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided};
    modes[5].settings = modes[1].settings;
    modes[5].settings.detail.false_colour = FalseColour::median;
    modes[6].settings = modes[4].settings;
    modes[6].settings.detail.false_colour = FalseColour::median;
    modes[7].settings = modes[4].settings;
    modes[7].settings.detail = Detail{.interpolation = Interpolation::mlri, .false_colour = FalseColour::guided};
    modes[8].settings = modes[1].settings;
    modes[8].settings.detail.false_colour = FalseColour::guided;
    modes[9].settings = modes[4].settings;
    modes[9].settings.detail.false_colour = FalseColour::none;
    modes[10].settings = modes[8].settings;
    modes[10].settings.detail.guided_window = GuidedWindow::three;
    for (Case const& c : cases)
    {
        Format const format = *format_of(c.pixel_format);
        std::vector<uint8_t> payload(line_bytes(format, c.width) * c.height);
        for (std::size_t i = 0; i < payload.size(); ++i)
        {
            payload[i] = static_cast<uint8_t>(i * 7 + i / 251);
        }
        Frame frame{};
        frame.buffer = payload;
        frame.size = payload.size();
        frame.pixel_format = c.pixel_format;
        frame.width = c.width;
        frame.height = c.height;
        for (Mode const& mode : modes)
        {
            Settings settings = mode.settings;
            settings.white = c.white;
            settings.gains = {1.8f, 1.0f, 1.5f};
            for (unsigned threads = 1;; threads = std::min(threads * 2, most))
            {
                double const seconds = seconds_per_frame(frame, settings, threads);
                std::println("{:>4}x{:<4} {:<18} {:<25} {:>2} threads {:7.2f} ms {:7.0f} MPix/s", c.width, c.height, c.name, mode.name,
                             threads, seconds * 1e3, static_cast<double>(c.width) * c.height / seconds / 1e6);
                if (threads == most)
                {
                    break;
                }
            }
        }
    }
    return 0;
}
