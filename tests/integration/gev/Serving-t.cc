#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <format>
#include <memory>
#include <optional>
#include <print>
#include <string>
#include <thread>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/Readiness.h"
#include "kickcam/Requests.h"
#include "kickcam/VirtualDevice.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Serving.h"
#include "kickcam/gev/Stream.h"
#include "StoppableThread.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    constexpr int64_t WIDTH = 64;
    constexpr int64_t HEIGHT = 48;
    constexpr nanoseconds FRAME_PERIOD = 10ms;
    constexpr nanoseconds OPEN_BUSY = 300ms;
    constexpr nanoseconds SLOW_WRITE = 50ms; // one USB control transfer of a slow UVC camera
    constexpr nanoseconds SETTING_BUSY = 100ms;
    constexpr int SLOW_SETTINGS = 6;
    Ipv4 const LOOPBACK{{127, 0, 0, 1}};

    void add_image(VirtualDevice& device)
    {
        device.add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = genapi::Access::RO,
                    .get = []() -> result<int64_t> { return WIDTH; }});
        device.add({.name = "Height", .kind = FeatureKind::integer, .category = "ImageFormatControl", .access = genapi::Access::RO,
                    .get = []() -> result<int64_t> { return HEIGHT; }});
        device.add({.name = "PayloadSize", .kind = FeatureKind::integer, .category = "TransportLayerControl", .access = genapi::Access::RO,
                    .get = []() -> result<int64_t> { return WIDTH * HEIGHT; }});
    }

    struct Sensor
    {
        Sensor(bool slow)
        {
            add_image(device);
            if (not slow)
            {
                return;
            }
            device.add({.name = "Slow", .kind = FeatureKind::integer, .category = "AcquisitionControl", .custom = true, .min = "0", .max = "100",
                        .get = [this]() -> result<int64_t> { return slow_value; },
                        .set = [this](int64_t value) -> result<void>
                        {
                            std::this_thread::sleep_for(SLOW_WRITE);
                            slow_value = value;
                            return {};
                        }});
            device.add({.name = "Busy", .kind = FeatureKind::integer, .category = "AcquisitionControl", .custom = true, .min = "0", .max = "100",
                        .get = []() -> result<int64_t> { return 0; },
                        .set = [this](int64_t) -> result<void>
                        {
                            if (not refused)
                            {
                                refused = true;
                                device.busy_until(steady_clock::now() + SETTING_BUSY);
                                return make_unexpected(Errc::busy);
                            }
                            return {};
                        }});
        }

        Sensor(Sensor const&) = delete;
        Sensor& operator=(Sensor const&) = delete;

        void push(uint64_t block_id)
        {
            std::vector<uint8_t> const payload(static_cast<std::size_t>(WIDTH * HEIGHT), static_cast<uint8_t>(block_id));
            Frame header{};
            header.status = FrameStatus::complete;
            header.block_id = block_id;
            header.pixel_format = pfnc::Mono8;
            header.width = WIDTH;
            header.height = HEIGHT;
            std::ignore = device.push(payload, header);
        }

        int64_t slow_value{0};
        bool refused{false};
        VirtualDevice device{"Sensor"};
    };

    // Each XML read takes two calls: the first answers Errc::again.
    class SteppedXml final : public VirtualDevice
    {
    public:
        SteppedXml()
            : VirtualDevice{"Stepped"}
        {
            add_image(*this);
        }

        result<std::string> xml() override
        {
            ++calls_;
            if (calls_ % 2 == 1)
            {
                return make_unexpected(Errc::again);
            }
            return VirtualDevice::xml();
        }

    private:
        int calls_{0};
    };

    ServingOptions options()
    {
        ServingOptions chosen;
        chosen.pace_rate = 0;
        chosen.period = 100ms;
        return chosen;
    }

    // Steps until the source is served or the duration ends; returns the events.
    std::vector<ServingEvent> serve(Serving& serving, nanoseconds duration)
    {
        std::vector<ServingEvent> events;
        std::array<bool, 1> ready{};
        auto const end = steady_clock::now() + duration;
        while (serving.bridge(0) == nullptr and steady_clock::now() < end)
        {
            std::array const set{readiness(serving)};
            EXPECT_TRUE(wait_any(set, ready, std::min(end, steady_clock::now() + 10ms)));
            EXPECT_TRUE(serving.step());
            events.insert(events.end(), serving.events().begin(), serving.events().end());
        }
        return events;
    }

}

TEST(Serving, RefusesInvalidSourcesAndOptions)
{
    auto source = [](char const* name, uint16_t port)
    {
        return ServedSource{.spec = "/dev/video0", .address = LOOPBACK, .port = port, .name = name};
    };
    auto error = [](std::vector<ServedSource> sources, ServingOptions chosen = {})
    {
        auto opened = Serving::open(std::move(sources), chosen);
        EXPECT_FALSE(opened);
        if (opened)
        {
            return Error{};
        }
        return opened.error();
    };
    EXPECT_TRUE(Serving::open({source("a", GVCP_PORT)}, {}));
    EXPECT_TRUE(Serving::open({source("a", 0), source("b", 0)}, {}));

    EXPECT_EQ(error({source("a", GVCP_PORT), source("b", GVCP_PORT)}).detail, "/dev/video0 and /dev/video0 share the address 127.0.0.1");
    EXPECT_EQ(error({source("a", 0), source("a", 0)}).code, Errc::invalid_parameter);
    EXPECT_EQ(error({source("", 0)}).code, Errc::invalid_parameter);
    EXPECT_EQ(error({source("seventeen-bytes-x", 0)}).code, Errc::invalid_parameter);
    EXPECT_EQ(error({ServedSource{.spec = "/dev/video0", .name = "a"}}).code, Errc::invalid_parameter);
    EXPECT_EQ(error({source("a", 0)}, ServingOptions{.bridge{.server{.resend_history = 0}, .queued = 0}}).code, Errc::out_of_range);
    EXPECT_EQ(error({source("a", 0)}, ServingOptions{.bridge{.server{.resend_history = 2}, .queued = 30}}).code, Errc::out_of_range);
    EXPECT_TRUE(Serving::open({source("a", 0)}, ServingOptions{.bridge{.server{.resend_history = 2}, .queued = 29}}));
    EXPECT_EQ(error({source("a", 0)}, ServingOptions{.bridge{.server{.max_packet_size = 500}}}).code, Errc::out_of_range);
    EXPECT_EQ(error({source("a", 0)}, ServingOptions{.period = 0ns}).code, Errc::out_of_range);
    EXPECT_EQ(error({source("a", 0)}, ServingOptions{.period = -1s}).code, Errc::out_of_range);
    std::vector<ServedSource> many;
    for (std::size_t i = 0; i <= SERVING_MAX; ++i)
    {
        many.push_back(source("x", 0));
        many.back().name += std::to_string(i);
    }
    EXPECT_EQ(error(many).code, Errc::out_of_range);
}

TEST(Serving, ASlowSourceNeverStarvesTheOther)
{
    Sensor fast{false};
    std::array<std::unique_ptr<Sensor>, 2> slow{std::make_unique<Sensor>(true), std::make_unique<Sensor>(true)};
    std::size_t opens = 0;

    ServedSource quick{.spec = "virtual:fast", .open = [&] { return AnyCamera::open(fast.device); }, .address = LOOPBACK, .port = 0,
                       .name = "fast"};
    ServedSource late{.spec = "virtual:slow",
                      .open = [&]
                      {
                          VirtualDevice& device = slow[std::min(opens, slow.size() - 1)]->device;
                          ++opens;
                          device.busy_until(steady_clock::now() + OPEN_BUSY);
                          return AnyCamera::open(device);
                      },
                      .address = LOOPBACK, .port = 0, .name = "slow"};
    for (int i = 0; i < SLOW_SETTINGS; ++i)
    {
        late.settings.push_back({"Slow", std::to_string(i + 1)});
        if (i == 1)
        {
            late.settings.push_back({"Busy", "1"});
        }
    }
    auto opened = Serving::open({quick, late}, options());
    ASSERT_TRUE(opened) << opened.error().detail;
    Serving& serving = *opened;

    std::vector<ServingEvent> events;
    std::array<bool, 1> ready{};
    auto const begin = steady_clock::now();
    while (serving.bridge(0) == nullptr and steady_clock::now() < begin + 1s)
    {
        std::array const set{readiness(serving)};
        ASSERT_TRUE(wait_any(set, ready, steady_clock::now() + 10ms));
        ASSERT_TRUE(serving.step());
        events.insert(events.end(), serving.events().begin(), serving.events().end());
    }
    ASSERT_NE(serving.bridge(0), nullptr);
    ASSERT_EQ(serving.bridge(1), nullptr);
    Endpoint const endpoint = serving.bridge(0)->server().endpoint();

    // Only the serving thread may touch the sensors from here on.
    auto const lose_at = begin + 1100ms;
    std::optional<StoppableThread> loop;
    loop.emplace([&](StoppableThread::Token stop)
    {
        auto next_frame = steady_clock::now();
        uint64_t block = 0;
        bool lost = false;
        std::array<bool, 1> woken{};
        while (not stop.stop_requested())
        {
            std::array const set{readiness(serving)};
            EXPECT_TRUE(wait_any(set, woken, std::min(next_frame, steady_clock::now() + 5ms)));
            EXPECT_TRUE(serving.step());
            events.insert(events.end(), serving.events().begin(), serving.events().end());
            auto const now = steady_clock::now();
            if (now >= next_frame)
            {
                fast.push(++block);
                next_frame += FRAME_PERIOD;
            }
            if (not lost and now >= lose_at and serving.bridge(1) != nullptr)
            {
                slow[0]->device.lose();
                lost = true;
            }
        }
    });

    auto client = tools::open_camera<gev::Device>(endpoint, ControlOptions{.timeout = 200ms, .retries = 2});
    ASSERT_TRUE(client) << client.error().code.message() << " " << client.error().detail;
    auto camera = std::make_unique<gev::Camera>(std::move(*client));
    ASSERT_TRUE(camera->device().take_control(false));
    auto stream = gev::Stream::open(camera->device());
    ASSERT_TRUE(stream) << stream.error().message();
    std::vector<std::vector<uint8_t>> buffers(8, std::vector<uint8_t>(WIDTH * HEIGHT));
    for (auto& buffer : buffers)
    {
        (*stream)->queue(buffer);
    }
    ASSERT_TRUE(camera->features().get<genapi::Integer>("TLParamsLocked")->set(1));
    ASSERT_TRUE(camera->features().get<genapi::Command>("AcquisitionStart")->execute());

    auto* width = camera->features().get<genapi::Integer>("Width");
    auto const window_start = steady_clock::now();
    auto const window_end = window_start + 2600ms;
    auto last_frame = window_start;
    auto next_read = window_start;
    nanoseconds frame_gap{0};
    nanoseconds answer{0};
    int frames = 0;
    while (steady_clock::now() < window_end)
    {
        auto frame = (*stream)->wait(20ms);
        auto const now = steady_clock::now();
        if (frame)
        {
            frame_gap = std::max<nanoseconds>(frame_gap, now - last_frame);
            last_frame = now;
            ++frames;
            (*stream)->queue(frame->buffer);
        }
        if (now >= next_read)
        {
            auto const sent = steady_clock::now();
            EXPECT_EQ(width->get(), WIDTH);
            answer = std::max<nanoseconds>(answer, steady_clock::now() - sent);
            ASSERT_TRUE(camera->device().heartbeat());
            next_read = now + 20ms;
        }
    }

    // The client goes first: its teardown needs the bridge's answers.
    stream->reset();
    camera.reset();
    loop.reset();

    std::vector<steady_clock::time_point> slow_served;
    for (ServingEvent const& event : events)
    {
        if (event.source == 1 and event.kind == ServingEvent::Kind::serving)
        {
            slow_served.push_back(event.at);
        }
        EXPECT_NE(event.kind, ServingEvent::Kind::refused) << event.detail;
    }
    auto const ms = [](nanoseconds value) { return std::chrono::duration<double, std::milli>(value).count(); };
    std::string served;
    for (auto const at : slow_served)
    {
        served += std::format(" {:.0f}", ms(at - window_start));
    }
    std::println("fast source: {} frames, largest gap {:.1f} ms, slowest GVCP answer {:.1f} ms; slow source served at{} ms",
                 frames, ms(frame_gap), ms(answer), served);
    ASSERT_EQ(slow_served.size(), 2u);
    EXPECT_GT(slow_served.front(), window_start);
    EXPECT_LT(slow_served.back(), window_end);
    EXPECT_EQ(slow[1]->slow_value, SLOW_SETTINGS);
    // Applying all settings in one step would delay the fast source by their combined write time.
    EXPECT_LT(frame_gap, SLOW_WRITE * SLOW_SETTINGS / 2);
    EXPECT_LT(answer, SLOW_WRITE * SLOW_SETTINGS / 2);
    EXPECT_GT(frames, 150);
}

TEST(Serving, ARefusedSettingIsRetriedUntilTheCallerCloses)
{
    Sensor sensor{false};
    ServedSource source{.spec = "virtual:sensor", .open = [&] { return AnyCamera::open(sensor.device); }, .address = LOOPBACK,
                        .port = 0, .name = "sensor", .settings = {{"Exposure", "1"}}};
    ServingOptions chosen = options();
    chosen.period = 20ms;
    auto opened = Serving::open({source}, chosen);
    ASSERT_TRUE(opened) << opened.error().detail;
    Serving& serving = *opened;

    auto run = [&](nanoseconds duration)
    {
        int refused = 0;
        std::array<bool, 1> ready{};
        auto const end = steady_clock::now() + duration;
        while (steady_clock::now() < end)
        {
            std::array const set{readiness(serving)};
            EXPECT_TRUE(wait_any(set, ready, end));
            EXPECT_TRUE(serving.step());
            for (ServingEvent const& event : serving.events())
            {
                EXPECT_NE(event.kind, ServingEvent::Kind::serving);
                if (event.kind == ServingEvent::Kind::refused)
                {
                    EXPECT_NE(event.detail.find("Exposure"), std::string::npos) << event.detail;
                    ++refused;
                }
            }
        }
        return refused;
    };
    EXPECT_GE(run(100ms), 2);
    serving.close(0);
    EXPECT_EQ(serving.camera(0), nullptr);
    EXPECT_EQ(readiness(serving).fds.size(), 0u);
    EXPECT_EQ(run(60ms), 0);
}

TEST(Serving, ASteppedXmlReadKeepsTheConfiguredCamera)
{
    SteppedXml device;
    int opens = 0;
    ServedSource source{.spec = "virtual:stepped",
                        .open = [&]
                        {
                            ++opens;
                            return AnyCamera::open(device);
                        },
                        .address = LOOPBACK, .port = 0, .name = "stepped"};
    auto opened = Serving::open({source}, options());
    ASSERT_TRUE(opened) << opened.error().detail;
    Serving& serving = *opened;

    for (ServingEvent const& event : serve(serving, 1s))
    {
        EXPECT_NE(event.kind, ServingEvent::Kind::retrying) << event.detail;
    }
    EXPECT_NE(serving.bridge(0), nullptr);
    EXPECT_EQ(opens, 1);
}

TEST(Serving, ADroppedCameraLivesUntilTheNextStep)
{
    Sensor sensor{false};
    ServedSource source{.spec = "virtual:sensor", .open = [&] { return AnyCamera::open(sensor.device); }, .address = LOOPBACK,
                        .port = 0, .name = "sensor"};
    auto opened = Serving::open({source}, options());
    ASSERT_TRUE(opened) << opened.error().detail;
    Serving& serving = *opened;
    serve(serving, 1s);
    ASSERT_NE(serving.bridge(0), nullptr);

    AnyCamera& camera = *serving.camera(0);
    auto request = std::make_unique<Request>(camera.requests(), *camera.features().get<genapi::Integer>("Width"));
    request->get(steady_clock::time_point::max());
    sensor.device.lose();

    bool stopped = false;
    auto const end = steady_clock::now() + 1s;
    while (not stopped and steady_clock::now() < end)
    {
        ASSERT_TRUE(serving.step());
        for (ServingEvent const& event : serving.events())
        {
            stopped = stopped or event.kind == ServingEvent::Kind::stopped;
        }
    }
    ASSERT_TRUE(stopped);
    EXPECT_EQ(serving.camera(0), nullptr);
    request.reset();
    EXPECT_TRUE(serving.step());
}
