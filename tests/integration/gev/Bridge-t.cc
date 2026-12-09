#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <gtest/gtest.h>

#include <array>
#include <deque>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "kickcam/Device.h"
#include "kickcam/Error.h"
#include "kickcam/FrameBuffer.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/Stream.h"
#include "kickcam/Readiness.h"
#include "kickcam/VirtualRegisters.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "kickcam/gev/Bridge.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "gev/Register32.h"
#include "StoppableThread.h"
#include "common/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::gev;

static_assert(Waitable<Bridge>);

namespace
{
    Ipv4 const ADDRESS{{127, 0, 0, 2}};

    uint8_t pattern_of(uint64_t block_id, std::size_t index)
    {
        return static_cast<uint8_t>(block_id * 7 + index * 3 + index / 256);
    }

    std::vector<uint8_t> jpeg_of(uint64_t block_id)
    {
        return jpeg_stream(64, 48, 3, 1000 + block_id);
    }

    // Only the bridge thread accesses the source. The test signals frames through the pipe.
    class FakeSource final : public kickcam::Device
    {
    public:
        FakeSource(bool jpeg)
            : jpeg{jpeg}
        {
            if (jpeg)
            {
                format_ = pfnc::JPEG;
            }
            std::array<int, 2> ends{};
            EXPECT_EQ(::pipe(ends.data()), 0);
            trigger_ = ends[0];
            fire_ = ends[1];
            ::fcntl(trigger_, F_SETFL, O_NONBLOCK);

            auto value = [](int64_t& at) { return [&at]() -> result<int64_t> { return at; }; };
            auto store = [](int64_t& at) { return [&at](int64_t set) -> result<void> { at = set; return {}; }; };
            registers_.add_params_lock([this] { return acquiring; });
            registers_.add({.name = "PixelFormat", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .stream_locked = true,
                            .entries = {{"Mono8", pfnc::Mono8}, {"JPEG", pfnc::JPEG}}, .get = value(format_), .set = store(format_)});
            registers_.add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
                            .min = "16", .max = "256", .get = value(width), .set = store(width)});
            registers_.add({.name = "Height", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
                            .min = "16", .max = "256", .get = value(height), .set = store(height)});
            registers_.add({.name = "ExposureTime", .kind = FeatureKind::floating, .category = "AcquisitionControl", .min = "10",
                            .max = "100000", .unit = "us", .get_float = [this]() -> result<double> { return exposure_; },
                            .set_float = [this](double set) -> result<void> { exposure_ = set; return {}; }});
            registers_.add({.name = "AcquisitionStart", .kind = FeatureKind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
                            .set = [this](int64_t) -> result<void>
                            {
                                if (start_busy > 0)
                                {
                                    --start_busy;
                                    return make_unexpected(Errc::busy);
                                }
                                acquiring = true;
                                return {};
                            }});
            registers_.add({.name = "AcquisitionStop", .kind = FeatureKind::command, .category = "AcquisitionControl", .access = genapi::Access::WO,
                            .set = [this](int64_t) -> result<void>
                            {
                                if (stop_failure)
                                {
                                    return std::unexpected(stop_failure);
                                }
                                acquiring = false;
                                return {};
                            }});
            registers_.add({.name = "PayloadSize", .kind = FeatureKind::integer, .category = "TransportLayerControl", .access = genapi::Access::RO,
                            .get = [this]() -> result<int64_t> { return width * height; }});
            xml_ = registers_.xml("FakeSource", "KickCam", {"DeviceControl", "ImageFormatControl", "AcquisitionControl", "TransportLayerControl"});
        }

        ~FakeSource() override
        {
            ::close(trigger_);
            ::close(fire_);
        }

        result<std::string> xml() override
        {
            return xml_;
        }

        result<void> read(uint64_t address, std::span<uint8_t> data) override
        {
            return registers_.read(address, data);
        }

        result<void> write(uint64_t address, std::span<uint8_t const> data) override
        {
            return registers_.write(address, data);
        }

        void fire()
        {
            uint8_t const byte = 1;
            EXPECT_EQ(::write(fire_, &byte, 1), 1);
        }

        void wait_taken()
        {
            int pending = 1;
            auto const deadline = steady_clock::now() + 2s;
            while (pending > 0 and steady_clock::now() < deadline)
            {
                ASSERT_EQ(::ioctl(trigger_, FIONREAD, &pending), 0);
                std::this_thread::sleep_for(1ms);
            }
            EXPECT_EQ(pending, 0);
        }

        int trigger() const
        {
            return trigger_;
        }

        bool const jpeg;
        bool acquiring{false};
        int64_t width{64};
        int64_t height{48};
        int start_busy{0};             // AcquisitionStart answers busy this many times
        std::error_code stop_failure;  // of AcquisitionStop
        std::error_code close_failure; // of the stream's close

    private:
        VirtualRegisters registers_{"Fake"};
        std::string xml_;
        int64_t format_{pfnc::Mono8};
        double exposure_{1000.0};
        int trigger_{-1};
        int fire_{-1};
    };

    class FakeStream final : public kickcam::Stream
    {
    public:
        FakeStream(FakeSource& source)
            : source_{source}
        {
        }

        void queue(std::span<uint8_t> buffer) override
        {
            buffers_.push_back(buffer);
        }

        result<Frame> next_frame(nanoseconds) override
        {
            uint8_t byte = 0;
            if (not source_.acquiring or ::read(source_.trigger(), &byte, 1) != 1)
            {
                return make_unexpected(Errc::timeout);
            }
            ++block_id_;
            if (buffers_.empty())
            {
                return make_unexpected(Errc::timeout);
            }
            Frame frame{};
            frame.buffer = buffers_.front();
            buffers_.pop_front();
            frame.block_id = block_id_;
            frame.pixel_format = pfnc::Mono8;
            frame.width = static_cast<uint32_t>(source_.width);
            frame.height = static_cast<uint32_t>(source_.height);
            frame.size = frame.width * frame.height;
            frame.status = FrameStatus::complete;
            if (source_.jpeg)
            {
                std::vector<uint8_t> const data = jpeg_of(block_id_);
                std::ranges::copy(data, frame.buffer.begin());
                frame.pixel_format = pfnc::JPEG;
                frame.size = data.size();
                return frame;
            }
            if (frame.size > frame.buffer.size())
            {
                frame.size = 0;
                frame.status = FrameStatus::too_large;
                return frame;
            }
            for (std::size_t i = 0; i < frame.size; ++i)
            {
                frame.buffer[i] = pattern_of(block_id_, i);
            }
            return frame;
        }

        result<void> close() override
        {
            if (source_.close_failure)
            {
                return std::unexpected(source_.close_failure);
            }
            source_.acquiring = false;
            buffers_.clear();
            return {};
        }

        Readiness current_readiness() const override
        {
            descriptor_.fd = -1;
            if (source_.acquiring)
            {
                descriptor_.fd = source_.trigger();
            }
            return {std::span{&descriptor_, 1}};
        }

    private:
        FakeSource& source_;
        std::deque<std::span<uint8_t>> buffers_;
        uint64_t block_id_{0};
        mutable pollfd descriptor_{-1, POLLIN, 0};
    };
}

class BridgeTest : public testing::Test
{
protected:
    BridgeTest(bool jpeg = false)
        : source{jpeg}
    {
        options.server.identity.info = {"KickCam", "FakeSource", "wrist-left", "1.0", "wrist"};
        options.server.identity.control = {ADDRESS, 0, 0};
        options.server.identity.netmask = {{255, 0, 0, 0}};
        options.server.pace_rate = 50'000'000;
    }

    void SetUp() override
    {
        auto parsed = genapi::NodeMap::parse(*source.xml(), source);
        ASSERT_TRUE(parsed) << parsed.error().message();
        features = std::make_unique<genapi::NodeMap>(std::move(*parsed));

        auto opened = Bridge::open(bridge_source(), options);
        ASSERT_TRUE(opened) << opened.error().code.message() << " " << opened.error().detail;
        bridge = std::move(*opened);
        endpoint = bridge->server().endpoint();

        peer.emplace([this](StoppableThread::Token stop)
        {
            std::array<bool, 1> ready{};
            while (not stop.stop_requested() and not failure)
            {
                std::array const set{readiness(*bridge)};
                EXPECT_TRUE(wait_any(set, ready, steady_clock::now() + 10ms));
                if (ready[0])
                {
                    auto stepped = bridge->step();
                    if (not stepped)
                    {
                        failure = stepped.error().code;
                    }
                }
            }
        });
    }

    void TearDown() override
    {
        peer.reset();
        EXPECT_FALSE(failure) << failure.message();
    }

    BridgeSource bridge_source()
    {
        return {source, *features, [this]() -> result<std::unique_ptr<kickcam::Stream>> { return std::make_unique<FakeStream>(source); },
                [this](std::vector<FrameBuffer> buffers) { kept = std::move(buffers); }};
    }

    std::optional<Camera> open_camera()
    {
        auto camera = tools::open_camera<gev::Device>(endpoint, ControlOptions{.timeout = 200ms, .retries = 2});
        EXPECT_TRUE(camera) << camera.error().code.message() << " " << camera.error().detail;
        if (not camera)
        {
            return std::nullopt;
        }
        return std::move(*camera);
    }

    template<typename T>
    T& node(Camera& camera, std::string_view name)
    {
        T* found = camera.features().get<T>(name);
        EXPECT_NE(found, nullptr) << name;
        return *found;
    }

    void stream_from(Camera& camera, std::vector<std::vector<uint8_t>>& buffers, gev::Stream& stream, int64_t width, int64_t height)
    {
        ASSERT_TRUE(node<genapi::Integer>(camera, "Width").set(width));
        ASSERT_TRUE(node<genapi::Integer>(camera, "Height").set(height));
        buffers.assign(4, std::vector<uint8_t>(static_cast<std::size_t>(width * height)));
        for (auto& buffer : buffers)
        {
            stream.queue(buffer);
        }
        ASSERT_TRUE(node<genapi::Integer>(camera, "TLParamsLocked").set(1));
        ASSERT_TRUE(node<genapi::Command>(camera, "AcquisitionStart").execute());
    }

    BridgeOptions options;
    FakeSource source;
    std::unique_ptr<genapi::NodeMap> features;
    std::vector<FrameBuffer> kept; // the bridge's buffers, handed over at its destruction
    std::unique_ptr<Bridge> bridge;
    Endpoint endpoint;
    std::error_code failure; // of a step
    std::optional<StoppableThread> peer; // last: stopped before the bridge goes
};

// A 10 ms packet gap stays below the receiver's 20 ms resend timeout.
class PacedBridgeTest : public BridgeTest
{
protected:
    PacedBridgeTest()
    {
        options.server.pace_rate = 155'000;
        options.server.resend_history = 0;
    }
};

class OneBufferBridgeTest : public PacedBridgeTest
{
protected:
    OneBufferBridgeTest()
    {
        options.queued = 1;
    }
};

class StuckSourceBridgeTest : public BridgeTest
{
protected:
    StuckSourceBridgeTest()
    {
        source.stop_failure = make_error_code(Errc::busy);
    }
};

class BusyStartBridgeTest : public BridgeTest
{
protected:
    BusyStartBridgeTest()
    {
        source.start_busy = 10;
    }
};

class JpegBridgeTest : public BridgeTest
{
protected:
    JpegBridgeTest()
        : BridgeTest{true}
    {
    }
};

TEST_F(BridgeTest, ServesTheSourceFeatures)
{
    auto found = gev::discover(endpoint, 1s);
    ASSERT_TRUE(found) << found.error().message();
    EXPECT_EQ(found->info.model, "FakeSource");
    EXPECT_EQ(found->info.serial, "wrist-left");
    EXPECT_EQ(found->control.address, ADDRESS);

    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    EXPECT_EQ(node<genapi::String>(*camera, "DeviceSerialNumber").get(), "wrist-left");
    EXPECT_EQ(node<genapi::Integer>(*camera, "GevSCPSPacketSize").max(), 1500);

    auto& exposure = node<genapi::Float>(*camera, "ExposureTime");
    EXPECT_EQ(exposure.get(), 1000.0);
    ASSERT_TRUE(exposure.set(2500.0));
    EXPECT_EQ(exposure.get(), 2500.0);

    std::array<uint8_t, 4> word{};
    EXPECT_EQ(error_of(camera->device().read(0x2000'0000, word)), Errc::invalid_address);
    EXPECT_EQ(error_of(camera->device().write(0x0001'0000, word)), Errc::write_protect);
}

TEST_F(BridgeTest, StreamsFramesByteForByte)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    auto opened = gev::Stream::open(camera->device());
    ASSERT_TRUE(opened) << opened.error().message();
    auto& stream = **opened;

    ASSERT_TRUE(node<genapi::Integer>(*camera, "Width").set(128));
    std::size_t const size = 128 * 48;
    std::vector<std::vector<uint8_t>> buffers(4, std::vector<uint8_t>(size));
    for (auto& buffer : buffers)
    {
        stream.queue(buffer);
    }
    ASSERT_TRUE(node<genapi::Integer>(*camera, "TLParamsLocked").set(1));
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());

    for (uint64_t block = 1; block <= 10; ++block)
    {
        source.fire();
        auto frame = stream.wait(2s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->width, 128u);
        EXPECT_EQ(frame->height, 48u);
        ASSERT_EQ(frame->size, size);
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < size; ++i)
        {
            if (frame->buffer[i] != pattern_of(block, i))
            {
                ++wrong;
            }
        }
        EXPECT_EQ(wrong, 0u) << "frame " << block;
        stream.queue(frame->buffer);
    }

    // The client goes first: its teardown needs the bridge's answers.
    opened->reset();
    camera.reset();
    peer.reset();
    Bridge::Counters const counters = bridge->counters();
    EXPECT_EQ(counters.frames, 10u);
    EXPECT_EQ(counters.bytes, 10 * size);
    EXPECT_EQ(counters.incomplete, 0u);
    EXPECT_EQ(counters.unsent, 0u);
    EXPECT_EQ(counters.source_gaps, 0u);
}

TEST_F(BridgeTest, HeartbeatExpiryStopsTheSource)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    ASSERT_TRUE(write32(camera->device(), bootstrap::HEARTBEAT_TIMEOUT, 500));
    ASSERT_TRUE(node<genapi::Integer>(*camera, "TLParamsLocked").set(1));
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());
    EXPECT_EQ(node<genapi::Integer>(*camera, "TLParamsLocked").get(), 1);

    auto next = open_camera();
    ASSERT_TRUE(next);
    // The bridge checks expiry on its next step, which can run late under load.
    auto const deadline = steady_clock::now() + 5s;
    while (node<genapi::Integer>(*next, "TLParamsLocked").get() != 0 and steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_EQ(node<genapi::Integer>(*next, "TLParamsLocked").get(), 0);
    EXPECT_TRUE(next->device().take_control(false));
}

TEST_F(JpegBridgeTest, StreamsJpegWithExtendedIds)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    auto capability = read32(camera->device(), bootstrap::STREAMING_CAPABILITY);
    ASSERT_TRUE(capability);
    EXPECT_EQ(*capability & bootstrap::STREAMING_LEGACY_IDS, 0u);

    auto opened = gev::Stream::open(camera->device());
    ASSERT_TRUE(opened) << opened.error().message();
    auto& stream = **opened;
    std::vector<std::vector<uint8_t>> buffers(4, std::vector<uint8_t>(64 * 48));
    for (auto& buffer : buffers)
    {
        stream.queue(buffer);
    }
    ASSERT_TRUE(node<genapi::Integer>(*camera, "TLParamsLocked").set(1));
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());

    for (uint64_t block = 1; block <= 3; ++block)
    {
        source.fire();
        auto frame = stream.wait(2s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->pixel_format, pfnc::JPEG);
        std::vector<uint8_t> const expected = jpeg_of(block);
        ASSERT_EQ(frame->size, expected.size());
        EXPECT_TRUE(std::ranges::equal(frame->buffer.first(frame->size), expected)) << "frame " << block;
        stream.queue(frame->buffer);
    }
    opened->reset();
    camera.reset();
}

TEST_F(PacedBridgeTest, AFrameThatComesEarlyFinishesTheOneInProgress)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    auto opened = gev::Stream::open(camera->device());
    ASSERT_TRUE(opened) << opened.error().message();
    std::vector<std::vector<uint8_t>> buffers;
    ASSERT_NO_FATAL_FAILURE(stream_from(*camera, buffers, **opened, 256, 256));

    source.fire();
    source.fire();
    for (uint64_t block = 1; block <= 2; ++block)
    {
        auto frame = (*opened)->wait(2s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer[1000], pattern_of(block, 1000));
    }
    opened->reset();
    camera.reset();
    peer.reset();
    EXPECT_EQ(bridge->counters().frames, 2u);
    EXPECT_EQ(bridge->counters().overruns, 1u);
}

TEST_F(OneBufferBridgeTest, TheSourceKeepsItsBufferWhileAFrameIsPacedOut)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    auto opened = gev::Stream::open(camera->device());
    ASSERT_TRUE(opened) << opened.error().message();
    std::vector<std::vector<uint8_t>> buffers;
    ASSERT_NO_FATAL_FAILURE(stream_from(*camera, buffers, **opened, 256, 256));

    source.fire();
    source.fire();
    for (uint64_t block = 1; block <= 2; ++block)
    {
        auto frame = (*opened)->wait(2s);
        ASSERT_TRUE(frame) << frame.error().message();
        EXPECT_EQ(frame->status, FrameStatus::complete);
        EXPECT_EQ(frame->buffer[1000], pattern_of(block, 1000));
    }

    opened->reset();
    camera.reset();
    peer.reset();
    EXPECT_EQ(bridge->counters().frames, 2u);
    EXPECT_EQ(bridge->counters().source_gaps, 0u);
}

TEST_F(BridgeTest, RefusesBufferCountsAndPacketSizesOutOfRange)
{
    auto refused = [this](BridgeOptions const& wrong)
    {
        auto opened = Bridge::open(bridge_source(), wrong);
        return not opened and opened.error() == Errc::out_of_range;
    };
    BridgeOptions wrong = options;
    wrong.queued = 0;
    EXPECT_TRUE(refused(wrong));
    wrong.queued = 30; // 33 buffers with the resend history and the paced frame
    EXPECT_TRUE(refused(wrong));
    wrong.queued = SIZE_MAX;
    EXPECT_TRUE(refused(wrong));
    wrong = options;
    wrong.server.max_packet_size = 575;
    EXPECT_TRUE(refused(wrong));
}

TEST_F(BridgeTest, DropsAFrameTheSystemRefusesToSend)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    // 192.0.2.1 (TEST-NET-1), which a socket bound to a loopback address cannot reach.
    ASSERT_TRUE(write32(camera->device(), bootstrap::SCDA, 0xC0000201));
    ASSERT_TRUE(write32(camera->device(), bootstrap::SCP, 5000));
    ASSERT_TRUE(node<genapi::Integer>(*camera, "TLParamsLocked").set(1));
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());

    source.fire();
    ASSERT_NO_FATAL_FAILURE(source.wait_taken());
    EXPECT_TRUE(read32(camera->device(), bootstrap::VERSION));
    camera.reset();
    peer.reset();
    EXPECT_EQ(bridge->counters().frames, 0u);
    EXPECT_EQ(bridge->counters().unsent, 1u);
}

TEST_F(StuckSourceBridgeTest, AStopThatFailsOnControlLossFailsTheStep)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    ASSERT_TRUE(node<genapi::Integer>(*camera, "TLParamsLocked").set(1));
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());
    ASSERT_TRUE(camera->device().release_control());
    camera.reset();
    peer.reset();
    EXPECT_EQ(failure, Errc::busy);
    failure = {};
}

TEST_F(BusyStartBridgeTest, ABusySourceStartSucceedsForTheClientAndEndsInTheStepsUnlessStopped)
{
    auto camera = open_camera();
    ASSERT_TRUE(camera);
    ASSERT_TRUE(camera->device().take_control(false));
    // Unlocked by the client, TLParamsLocked reads 1 once the source acquires.
    auto& locked = node<genapi::Integer>(*camera, "TLParamsLocked");
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());
    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStop").execute());
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(locked.get(), 0);

    ASSERT_TRUE(node<genapi::Command>(*camera, "AcquisitionStart").execute());
    auto const deadline = steady_clock::now() + 5s;
    while (locked.get() != 1 and steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_EQ(locked.get(), 1);
}

TEST_F(BridgeTest, HandsItsBuffersOverWhenTheSourceStreamCannotClose)
{
    peer.reset();
    source.close_failure = make_error_code(Errc::busy);
    bridge.reset();
    ASSERT_EQ(kept.size(), options.queued + options.server.resend_history + 1);
    for (auto const& buffer : kept)
    {
        EXPECT_EQ(buffer.size(), 64u * 48);
    }
}
