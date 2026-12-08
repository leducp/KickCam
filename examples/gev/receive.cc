// --exposure-writes measures control round trips while streaming. It disables ExposureAuto and alternates ExposureTime
// between two values.

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <csignal>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Readiness.h"
#include "kickcam/camera.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Stream.h"
#include "kickcam/processing/Selector.h"

using namespace kickcam;

namespace
{
    constexpr std::size_t MAX_CAMERAS = 8;
    constexpr std::size_t BUFFERS = 8;
    constexpr int64_t MAX_PAYLOAD_SIZE = 1 << 28;
    constexpr int64_t MAX_DIMENSION = 1 << 16;

    std::sig_atomic_t volatile stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }

    struct Options
    {
        int packet_size{65535};
        bool resend{false};
        int frame_timeout{16};
        bool decode{false};
        int seconds{0};
        int exposure_writes{0};
        std::vector<std::string> addresses;
    };

    result<int, std::string> number(std::string_view option, char const* text, int min, int max)
    {
        std::string_view const digits{text};
        int value = 0;
        auto const [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
        if (error != std::errc{} or end != digits.data() + digits.size() or value < min or value > max)
        {
            return std::unexpected(std::format("{}: {} is not a number in {}..{}", option, digits, min, max));
        }
        return value;
    }

    result<Options, std::string> parse(std::span<char* const> arguments)
    {
        Options options;
        for (std::size_t i = 0; i < arguments.size(); ++i)
        {
            std::string_view const argument = arguments[i];
            if (argument == "--resend")
            {
                options.resend = true;
                continue;
            }
            if (argument == "--decode")
            {
                options.decode = true;
                continue;
            }
            if (not argument.starts_with("--"))
            {
                options.addresses.emplace_back(argument);
                continue;
            }
            if (i + 1 >= arguments.size())
            {
                return std::unexpected(std::format("{}: missing value", argument));
            }
            int* target = nullptr;
            int min = 0;
            int max = 0;
            if (argument == "--packet-size")
            {
                target = &options.packet_size;
                min = 576;
                max = 65535;
            }
            else if (argument == "--frame-timeout")
            {
                target = &options.frame_timeout;
                min = 1;
                max = 10000;
            }
            else if (argument == "--seconds")
            {
                target = &options.seconds;
                min = 1;
                max = 86400;
            }
            else if (argument == "--exposure-writes")
            {
                target = &options.exposure_writes;
                min = 1;
                max = 100000;
            }
            else
            {
                return std::unexpected(std::format("unknown option {}", argument));
            }
            ++i;
            auto value = number(argument, arguments[i], min, max);
            if (not value)
            {
                return std::unexpected(value.error());
            }
            *target = *value;
        }
        if (options.addresses.empty() or options.addresses.size() > MAX_CAMERAS)
        {
            return std::unexpected(std::format("give 1 to {} camera addresses", MAX_CAMERAS));
        }
        return options;
    }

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
        std::unique_ptr<AnyCamera> camera;
        std::vector<std::vector<uint8_t>> pool;
        std::optional<processing::Selector> decoder;
        bool extended_ids{false};
        bool lost{false};
        uint64_t last_block{0};
        Counters second;
        Counters total;
        genapi::Float* exposure{nullptr};
        std::array<double, 2> exposures{};
        std::string exposure_auto; // to restore, empty without the feature
        std::vector<nanoseconds> writes; // reserved: the measurement allocates nothing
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
        genapi::NodeMap& features = remote.camera->features();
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

    // Repeats a start or stop, one device transaction per call, waiting for the camera in between.
    template<typename Call>
    result<void> finish(AnyCamera& camera, Call const& call)
    {
        auto done = call();
        std::array<bool, 1> ready{};
        while (not done and done.error() == Errc::again)
        {
            std::array const set{readiness(camera)};
            if (auto waited = wait_any(set, ready, steady_clock::now() + 100ms); not waited)
            {
                return waited;
            }
            done = call();
        }
        return done;
    }

    result<void, std::string> start(std::string const& address, Options const& options, std::vector<Remote>& remotes)
    {
        CameraOptions camera_options;
        camera_options.gev_control = {.timeout = 50ms, .retries = 2};
        camera_options.gev_stream.packet_size = static_cast<uint16_t>(options.packet_size);
        camera_options.gev_stream.frame_timeout = milliseconds{options.frame_timeout};
        camera_options.gev_stream.resend = options.resend;
        camera_options.gev_stream.resend_timeout = 4ms;
        camera_options.gev_stream.resend_budget = 0.1;
        auto opening = AnyCamera::open("gev:" + address, camera_options);
        if (not opening)
        {
            return std::unexpected(std::format("open: {} {}", opening.error().code.message(), opening.error().detail));
        }
        // Each step does one device transaction, such as reading one chunk of the XML.
        auto camera = (*opening)->step();
        while (not camera and camera.error().code == Errc::again)
        {
            camera = (*opening)->step();
        }
        if (not camera)
        {
            return std::unexpected(std::format("open: {} {}", camera.error().code.message(), camera.error().detail));
        }
        Remote& remote = remotes.emplace_back();
        remote.name = address;
        remote.camera = std::move(*camera);
        genapi::NodeMap& features = remote.camera->features();
        auto* payload_size = features.get<genapi::Integer>("PayloadSize");
        if (payload_size == nullptr)
        {
            return std::unexpected(std::string{"no PayloadSize feature"});
        }
        auto payload = in_range("PayloadSize", payload_size->get(), MAX_PAYLOAD_SIZE);
        if (not payload)
        {
            return std::unexpected(payload.error());
        }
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

        remote.pool.assign(BUFFERS, std::vector<uint8_t>(*payload));
        std::array<std::span<uint8_t>, BUFFERS> buffers;
        std::ranges::copy(remote.pool, buffers.begin());
        if (auto started = finish(*remote.camera, [&] { return remote.camera->start(buffers); }); not started)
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
        if (auto stopped = finish(*remote.camera, [&] { return remote.camera->stop(); }); not stopped)
        {
            std::println(stderr, "{}: stop: {}", remote.name, stopped.error().message());
        }
        if (not remote.writes.empty() and not remote.exposure->set(remote.exposures[1]))
        {
            std::println(stderr, "{}: ExposureTime {} not restored", remote.name, remote.exposures[1]);
        }
        if (not remote.exposure_auto.empty())
        {
            auto* automatic = remote.camera->features().get<genapi::Enumeration>("ExposureAuto");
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
        if (Stream const* stream = remote.camera->stream())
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
    auto options = parse(std::span{argv, static_cast<std::size_t>(argc)}.subspan(1));
    if (not options)
    {
        std::println(stderr, "{}\nusage: gev_receive [--packet-size N] [--resend] [--frame-timeout MS] [--decode] "
                             "[--seconds S] [--exposure-writes N] IP [IP...]", options.error());
        return 2;
    }

    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    std::vector<Remote> remotes;
    int status = 0;
    for (std::string const& address : options->addresses)
    {
        auto started = start(address, *options, remotes);
        if (not started)
        {
            std::println(stderr, "{}: {}", address, started.error());
            status = 1;
            break;
        }
    }

    auto const begin = steady_clock::now();
    auto end = steady_clock::time_point::max();
    if (options->seconds != 0)
    {
        end = begin + std::chrono::seconds{options->seconds};
    }
    auto last_report = begin;
    std::array<Readiness, MAX_CAMERAS> set{};
    std::array<bool, MAX_CAMERAS> ready{};
    std::size_t const count = remotes.size();
    while (status == 0 and stopping == 0 and steady_clock::now() < end)
    {
        for (std::size_t i = 0; i < count; ++i)
        {
            set[i] = readiness(*remotes[i].camera);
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
            if (auto alive = remote.camera->step(); not alive)
            {
                // Without control or an answer, teardown must not wait on the device.
                remote.camera->abandon();
                remote.lost = true;
                std::println(stderr, "{}: heartbeat: {}", remote.name, alive.error().message());
                status = 1;
            }
            Stream* stream = remote.camera->stream();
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
