#include <argparse/argparse.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <csignal>
#include <format>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "kickcam/Acquisition.h"
#include "kickcam/Discovery.h"
#include "kickcam/Readiness.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/processing/Selector.h"
#include "kickcam/version.h"
#include "finish.h"

using namespace kickcam;

namespace
{
    constexpr std::size_t MAX_CAMERAS = 8;
    constexpr std::size_t BUFFERS = 8;
    constexpr int64_t MAX_DIMENSION = 1 << 16;

    std::sig_atomic_t volatile stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }

    struct Options
    {
        CameraOptions camera;
        milliseconds timeout;
        bool decode;
        int exposure_writes;
    };

    struct Counters
    {
        uint64_t complete{0};
        uint64_t incomplete{0};
        uint64_t lost{0}; // block ids never delivered
        uint64_t bytes{0};
        uint64_t decoded{0};
        uint64_t decode_failed{0};
        nanoseconds decode_total{0};
        nanoseconds decode_max{0};
    };

    struct Remote
    {
        std::string name;
        std::optional<Acquisition> acquisition;
        std::optional<processing::Selector> decoder{};
        bool extended_ids{false};
        bool lost{false};
        uint64_t last_block{0};
        Counters second{};
        Counters total{};
        genapi::Float* exposure{nullptr};
        std::array<double, 2> exposures{};
        std::string exposure_auto{}; // to restore, empty without the feature
        std::vector<nanoseconds> writes{}; // reserved: the measurement allocates nothing
        std::size_t wanted_writes{0};
        uint64_t frames_since_write{0};
    };

    result<uint32_t, std::string> in_range(std::string_view feature, result<int64_t> value, int64_t max)
    {
        if (not value)
        {
            return std::unexpected(std::format("{}: {}", feature, value.error().message()));
        }
        if (*value < 1 or *value > max)
        {
            return std::unexpected(std::format("{}: {} is not in 1..{}", feature, *value, max));
        }
        return static_cast<uint32_t>(*value);
    }

    result<void, std::string> prepare_exposure(Remote& remote, std::size_t writes)
    {
        genapi::NodeMap& features = remote.acquisition->camera()->features();
        remote.exposure = features.get<genapi::Float>("ExposureTime");
        if (remote.exposure == nullptr)
        {
            return std::unexpected(std::string{"--exposure-writes needs a Float ExposureTime"});
        }
        if (auto* automatic = features.get<genapi::Enumeration>("ExposureAuto"))
        {
            auto current = automatic->get();
            if (current and *current != "Off")
            {
                if (auto off = automatic->set("Off"); not off)
                {
                    return std::unexpected(std::format("ExposureAuto Off: {}", off.error().message()));
                }
                remote.exposure_auto = *current;
            }
        }
        auto value = remote.exposure->get();
        auto low = remote.exposure->min();
        auto high = remote.exposure->max();
        auto inc = remote.exposure->inc();
        if (not value or not low or not high or not inc)
        {
            return std::unexpected(std::string{"ExposureTime: value, range or increment unreadable"});
        }
        double other = *value * 0.8;
        if (other < *low)
        {
            other = std::min(*high, *value * 1.25);
        }
        std::optional<double> const step = *inc;
        if (step and *step > 0.0)
        {
            other = std::min(*high, *low + std::round((other - *low) / *step) * *step);
        }
        if (other == *value)
        {
            return std::unexpected(std::format("ExposureTime: no second value near {}", *value));
        }
        remote.exposures = {other, *value};
        remote.wanted_writes = writes;
        remote.writes.reserve(writes);
        return {};
    }

    constexpr uint64_t FRAMES_PER_WRITE = 3;

    void write_exposure(Remote& remote)
    {
        ++remote.frames_since_write;
        if (remote.writes.size() == remote.wanted_writes or remote.frames_since_write < FRAMES_PER_WRITE)
        {
            return;
        }
        remote.frames_since_write = 0;
        double const value = remote.exposures[remote.writes.size() % 2];
        auto const begin = steady_clock::now();
        auto written = remote.exposure->set(value);
        nanoseconds const elapsed = steady_clock::now() - begin;
        if (not written)
        {
            std::println(stderr, "{}: ExposureTime {}: {}; no more writes", remote.name, value, written.error().message());
            remote.wanted_writes = remote.writes.size();
            return;
        }
        remote.writes.push_back(elapsed);
    }

    void report_writes(Remote& remote)
    {
        if (remote.writes.empty())
        {
            return;
        }
        std::ranges::sort(remote.writes);
        auto const ms = [](nanoseconds value) { return std::chrono::duration<double, std::milli>(value).count(); };
        std::size_t const count = remote.writes.size();
        std::println("{} ExposureTime writes: {} min {:.2f} median {:.2f} p99 {:.2f} max {:.2f} ms", remote.name, count,
                     ms(remote.writes.front()), ms(remote.writes[count / 2]), ms(remote.writes[count * 99 / 100]),
                     ms(remote.writes.back()));
    }

    result<void, std::string> start(std::string const& id, Options const& options, std::vector<Remote>& remotes)
    {
        auto found = find(id, options.timeout);
        if (not found)
        {
            return std::unexpected(found.error().message());
        }
        auto acquisition = Acquisition::open(found->spec, {}, {.buffers = BUFFERS, .camera = options.camera});
        if (not acquisition)
        {
            return std::unexpected(std::format("open: {}", acquisition.error().message()));
        }
        Remote& remote = remotes.emplace_back(Remote{.name = id, .acquisition = std::move(*acquisition)});
        auto configured = tools::until_done([&]() -> result<void>
        {
            if (remote.acquisition->state() == Acquisition::State::configured)
            {
                return {};
            }
            return remote.acquisition->step();
        }, *remote.acquisition);
        if (not configured)
        {
            return std::unexpected(std::format("open: {}", configured.error().message()));
        }
        genapi::NodeMap& features = remote.acquisition->camera()->features();
        if (auto* mode = features.get<genapi::Enumeration>("GevGVSPExtendedIDMode"))
        {
            auto current = mode->get();
            if (not current)
            {
                return std::unexpected(std::format("GevGVSPExtendedIDMode: {}", current.error().message()));
            }
            remote.extended_ids = *current == "On";
        }
        if (options.decode)
        {
            char const* width_name = "WidthMax";
            char const* height_name = "HeightMax";
            if (features.get<genapi::Integer>(width_name) == nullptr or features.get<genapi::Integer>(height_name) == nullptr)
            {
                width_name = "Width";
                height_name = "Height";
            }
            auto* width = features.get<genapi::Integer>(width_name);
            auto* height = features.get<genapi::Integer>(height_name);
            if (width == nullptr or height == nullptr)
            {
                return std::unexpected(std::string{"--decode needs Width and Height features"});
            }
            auto w = in_range(width_name, width->get(), MAX_DIMENSION);
            if (not w)
            {
                return std::unexpected(w.error());
            }
            auto h = in_range(height_name, height->get(), MAX_DIMENSION);
            if (not h)
            {
                return std::unexpected(h.error());
            }
            auto decoder = processing::Selector::create(processing::Backend::cpu, *w, *h);
            if (not decoder)
            {
                return std::unexpected(std::format("decoder: {}", decoder.error().message()));
            }
            remote.decoder.emplace(std::move(*decoder));
        }
        if (options.exposure_writes != 0)
        {
            auto prepared = prepare_exposure(remote, static_cast<std::size_t>(options.exposure_writes));
            if (not prepared)
            {
                return prepared;
            }
        }

        if (auto started = tools::until_done([&] { return remote.acquisition->step(); }, *remote.acquisition); not started)
        {
            return std::unexpected(std::format("start: {}", started.error().message()));
        }
        return {};
    }

    void stop_camera(Remote& remote)
    {
        if (remote.lost)
        {
            return;
        }
        AnyCamera& camera = *remote.acquisition->camera();
        camera.stop();
        if (auto stopped = tools::until_done([&] { return camera.step(); }, camera); not stopped)
        {
            std::println(stderr, "{}: stop: {}", remote.name, stopped.error().message());
        }
        if (not remote.writes.empty() and not remote.exposure->set(remote.exposures[1]))
        {
            std::println(stderr, "{}: ExposureTime {} not restored", remote.name, remote.exposures[1]);
        }
        if (not remote.exposure_auto.empty())
        {
            auto* automatic = camera.features().get<genapi::Enumeration>("ExposureAuto");
            if (not automatic->set(remote.exposure_auto))
            {
                std::println(stderr, "{}: ExposureAuto {} not restored", remote.name, remote.exposure_auto);
            }
        }
    }

    void consume(Remote& remote, Frame const& frame)
    {
        Counters& counters = remote.second;
        if (frame.block_id > remote.last_block and remote.last_block != 0)
        {
            counters.lost += frame.block_id - remote.last_block - 1;
        }
        else if (frame.block_id < remote.last_block and not remote.extended_ids)
        {
            // Legacy block IDs wrap from 65535 to 1 (GigE Vision 2.2, figure 24-3); extended IDs going back restart.
            counters.lost += 0xFFFF - remote.last_block + frame.block_id - 1;
        }
        remote.last_block = frame.block_id;

        if (frame.status != FrameStatus::complete)
        {
            ++counters.incomplete;
            return;
        }
        ++counters.complete;
        counters.bytes += frame.size;
        if (not remote.decoder)
        {
            return;
        }
        auto const begin = steady_clock::now();
        auto image = remote.decoder->convert(frame, processing::Settings{.pixel_format = pfnc::YCbCr422_8});
        nanoseconds const elapsed = steady_clock::now() - begin;
        if (not image)
        {
            if (image.error() == Errc::not_implemented)
            {
                std::println(stderr, "{}: decode unavailable for pixel format {:#x} (JPEG needs KickCam built with "
                                     "libjpeg-turbo)", remote.name, frame.pixel_format);
                remote.decoder.reset();
            }
            ++counters.decode_failed;
            return;
        }
        ++counters.decoded;
        counters.decode_total += elapsed;
        counters.decode_max = std::max(counters.decode_max, elapsed);
    }

    void report(Remote& remote, double seconds)
    {
        Counters const& c = remote.second;
        StreamStatus status{};
        if (Stream const* stream = remote.acquisition->stream())
        {
            status = stream->status();
        }
        double mean = 0.0;
        if (c.decoded != 0)
        {
            mean = std::chrono::duration<double, std::milli>(c.decode_total).count() / static_cast<double>(c.decoded);
        }
        std::println("{}: {:.1f} fps {:.1f} MB/s complete {} incomplete {} lost {} decode {} "
                     "mean {:.2f} max {:.2f} ms failed {} rcvbuf {} packet {}",
                     remote.name, static_cast<double>(c.complete) / seconds, static_cast<double>(c.bytes) / seconds / 1e6,
                     c.complete, c.incomplete, c.lost, c.decoded, mean,
                     std::chrono::duration<double, std::milli>(c.decode_max).count(), c.decode_failed,
                     status.receive_buffer, status.packet_size);
        remote.total.complete += c.complete;
        remote.total.incomplete += c.incomplete;
        remote.total.lost += c.lost;
        remote.second = Counters{};
    }
}

int main(int argc, char* argv[])
{
    argparse::ArgumentParser program{"kickcam_receive", KICKCAM_GIT_DESCRIBE};
    program.add_description("Stream up to eight cameras from one thread and report throughput, losses and decode times each second.");
    program.add_argument("cameras").help("specs or bare identifiers, as kickcam_dump takes them").nargs(1, MAX_CAMERAS);
    program.add_argument("--timeout").help("discovery timeout in ms").metavar("MS").default_value(1000).scan<'i', int>();
    program.add_argument("--packet-size").help("largest GigE packet size to negotiate, the interface MTU by default (576..65535)")
    .metavar("BYTES").default_value(0).scan<'i', int>();
    program.add_argument("--resend").help("request missing GigE packets").flag();
    program.add_argument("--frame-timeout").help("GigE partial frame timeout (1..10000)").metavar("MS").default_value(16).scan<'i', int>();
    program.add_argument("--decode").help("time CPU conversion to YCbCr422_8").flag();
    program.add_argument("--seconds").help("run time, until interrupted by default (1..86400)").metavar("S").default_value(0).scan<'i', int>();
    program.add_argument("--exposure-writes").help("disable ExposureAuto and time N writes alternating two exposure times (1..100000)")
    .metavar("N").default_value(0).scan<'i', int>();
    try
    {
        program.parse_args(argc, argv);
    }
    catch (std::exception const& error)
    {
        std::print(stderr, "{}\n{}", error.what(), program.help().str());
        return 2;
    }
    for (auto [name, min, max] : {std::tuple{"--packet-size", 576, 65535}, {"--frame-timeout", 1, 10000}, {"--seconds", 1, 86400},
                                  {"--exposure-writes", 1, 100000}})
    {
        int const value = program.get<int>(name);
        if (program.is_used(name) and (value < min or value > max))
        {
            std::println(stderr, "{}: {} is not in {}..{}", name, value, min, max);
            return 2;
        }
    }

    Options options{};
    options.camera.gev_control = {.timeout = 50ms, .retries = 2};
    options.camera.gev_stream.packet_size = static_cast<uint16_t>(program.get<int>("--packet-size"));
    options.camera.gev_stream.frame_timeout = milliseconds{program.get<int>("--frame-timeout")};
    options.camera.gev_stream.resend = program.get<bool>("--resend");
    options.camera.gev_stream.resend_timeout = 4ms;
    options.camera.gev_stream.resend_budget = 0.1;
    options.timeout = milliseconds{program.get<int>("--timeout")};
    options.decode = program.get<bool>("--decode");
    options.exposure_writes = program.get<int>("--exposure-writes");
    int const run_seconds = program.get<int>("--seconds");

    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    std::vector<Remote> remotes;
    int status = 0;
    for (std::string const& id : program.get<std::vector<std::string>>("cameras"))
    {
        auto started = start(id, options, remotes);
        if (not started)
        {
            std::println(stderr, "{}: {}", id, started.error());
            status = 1;
            break;
        }
    }

    auto const begin = steady_clock::now();
    auto end = steady_clock::time_point::max();
    if (run_seconds != 0)
    {
        end = begin + std::chrono::seconds{run_seconds};
    }
    auto last_report = begin;
    std::array<Readiness, MAX_CAMERAS> set{};
    std::array<bool, MAX_CAMERAS> ready{};
    std::size_t const count = remotes.size();
    while (status == 0 and stopping == 0 and steady_clock::now() < end)
    {
        for (std::size_t i = 0; i < count; ++i)
        {
            set[i] = readiness(*remotes[i].acquisition);
        }
        auto waited = wait_any(std::span{set}.first(count), std::span{ready}.first(count), std::min(end, last_report + 1s));
        if (not waited)
        {
            std::println(stderr, "wait: {}", waited.error().message());
            status = 1;
        }
        for (std::size_t i = 0; i < count and status == 0; ++i)
        {
            Remote& remote = remotes[i];
            if (not ready[i])
            {
                continue;
            }
            if (auto alive = remote.acquisition->step(); not alive)
            {
                // Without control or an answer, teardown must not wait on the device.
                remote.acquisition->camera()->abandon();
                remote.lost = true;
                std::println(stderr, "{}: heartbeat: {}", remote.name, alive.error().message());
                status = 1;
            }
            Stream* stream = remote.acquisition->stream();
            for (std::size_t taken = 0; taken < BUFFERS and status == 0; ++taken)
            {
                auto frame = stream->wait(0ns);
                if (not frame)
                {
                    if (frame.error() != Errc::timeout)
                    {
                        std::println(stderr, "{}: stream: {}", remote.name, frame.error().message());
                        status = 1;
                    }
                    break;
                }
                consume(remote, *frame);
                stream->queue(frame->buffer);
                if (remote.exposure != nullptr and frame->status == FrameStatus::complete)
                {
                    write_exposure(remote);
                }
            }
        }
        auto const now = steady_clock::now();
        if (now - last_report >= 1s)
        {
            double const seconds = std::chrono::duration<double>(now - last_report).count();
            for (Remote& remote : remotes)
            {
                report(remote, seconds);
            }
            last_report = now;
        }
    }

    double const seconds = std::chrono::duration<double>(steady_clock::now() - last_report).count();
    for (Remote& remote : remotes)
    {
        report(remote, seconds);
        std::println("{} total: complete {} incomplete {} lost {}", remote.name, remote.total.complete,
                     remote.total.incomplete, remote.total.lost);
        report_writes(remote);
        stop_camera(remote);
    }
    return status;
}
