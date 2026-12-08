#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "kickcam/gev/Server.h"
#include "kickcam/gev/Stream.h"
#include "gev/Bootstrap.h"
#include "gev/Gvcp.h"
#include "gev/Gvsp.h"
#include "gev/Register32.h"
#include "gev/Socket.h"
#include "MemoryPort.h"
#include "StoppableThread.h"
#include "common/allocations.h"
#include "common/helpers.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    constexpr std::size_t LEGACY_DATA = gvsp::data_per_packet(1500, false);

    Frame image(std::span<uint8_t> buffer, std::size_t size)
    {
        Frame frame{};
        frame.buffer = buffer;
        frame.size = size;
        frame.pixel_format = pfnc::Mono8;
        frame.width = 100;
        frame.height = static_cast<uint32_t>(size / 100);
        frame.offset_x = 8;
        frame.offset_y = 4;
        frame.padding_x = 2;
        frame.padding_y = 6;
        frame.host_timestamp = steady_clock::time_point{1s};
        frame.capture_timestamp = steady_clock::time_point{123'456'789ns};
        return frame;
    }

    std::vector<uint8_t*> reclaimed(Sender& sender)
    {
        std::vector<uint8_t*> buffers;
        while (auto buffer = sender.reclaim())
        {
            buffers.push_back(buffer->data());
        }
        return buffers;
    }

    Frame jpeg_frame(std::vector<uint8_t>& data)
    {
        Frame frame{};
        frame.buffer = data;
        frame.size = data.size();
        frame.pixel_format = pfnc::JPEG;
        frame.capture_timestamp = steady_clock::time_point{123'456'789ns};
        return frame;
    }

    class Peer
    {
    public:
        Peer(Server& server)
            : thread_{[this, &server](StoppableThread::Token stop) { serve(server, stop); }}
        {
        }

        void run(std::function<void(Server&)> work)
        {
            std::unique_lock lock{mutex_};
            work_ = std::move(work);
            done_.wait(lock, [this] { return not work_; });
        }

    private:
        void serve(Server& server, StoppableThread::Token const& stop)
        {
            while (not stop.stop_requested())
            {
                EXPECT_TRUE(server.poll(steady_clock::now() + 1ms));
                std::scoped_lock lock{mutex_};
                if (work_)
                {
                    work_(server);
                    work_ = nullptr;
                    done_.notify_all();
                }
            }
        }

        std::mutex mutex_;
        std::condition_variable done_;
        std::function<void(Server&)> work_;
        StoppableThread thread_;
    };
}

class SenderTest : public testing::Test
{
protected:
    void start(uint16_t max_packet_size = 1500)
    {
        port.memory.resize(bootstrap::MANUFACTURER_SPACE + 0x100);
        ServerOptions options;
        options.identity.info = {"KickCam", "Sender", "0123456789abcdef", "2.2", ""};
        options.identity.control = {{{127, 0, 0, 1}}, 0, 0};
        options.identity.netmask = {{255, 0, 0, 0}};
        options.max_packet_size = max_packet_size;
        auto opened = Server::open(options, port);
        ASSERT_TRUE(opened) << opened.error().message();
        server = std::move(*opened);
        peer.emplace(*server);

        auto device_opened = gev::Device::open(server->endpoint(), LOOPBACK_CONTROL);
        ASSERT_TRUE(device_opened) << device_opened.error().message();
        device = std::move(*device_opened);
        ASSERT_TRUE(device->take_control(false));
    }

    void open_stream(StreamOptions options = {})
    {
        auto opened = gev::Stream::open(*device, options);
        ASSERT_TRUE(opened) << opened.error().message();
        stream = std::move(*opened);
    }

    void open_channel(Socket const& to)
    {
        ASSERT_TRUE(write32(*device, bootstrap::SCDA, 0x7F000001));
        ASSERT_TRUE(write32(*device, bootstrap::SCP, to.port()));
    }

    // Reclaims before each send, as the sender requires.
    result<void> send(Frame const& frame)
    {
        result<void> sent;
        peer->run([&](Server& served)
        {
            std::ranges::copy(reclaimed(served.sender()), std::back_inserter(released));
            sent = served.sender().send(frame);
        });
        return sent;
    }

    std::vector<uint8_t*> reclaim()
    {
        peer->run([&](Server& served) { std::ranges::copy(reclaimed(served.sender()), std::back_inserter(released)); });
        return std::exchange(released, {});
    }

    bool channel_open()
    {
        bool open = false;
        peer->run([&](Server& served) { open = served.channel_open(); });
        return open;
    }

    void ask_resend(uint64_t block_id, uint32_t first, uint32_t last, bool extended)
    {
        gvcp::Packet packet;
        ASSERT_TRUE(receiver.send(server->endpoint(), gvcp::encode_resend(packet, 1, {block_id, first, last, extended})));
    }

    std::vector<std::vector<uint8_t>> receive(std::size_t count)
    {
        std::vector<std::vector<uint8_t>> datagrams;
        std::vector<uint8_t> buffer(UINT16_MAX);
        auto deadline = steady_clock::now() + 1s;
        if (count == 0)
        {
            deadline = steady_clock::now() + 100ms;
        }
        while (true)
        {
            auto received = receiver.receive(buffer, deadline);
            if (not received)
            {
                break;
            }
            datagrams.emplace_back(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(received->size));
            if (datagrams.size() == count)
            {
                deadline = steady_clock::now() + 50ms;
            }
        }
        EXPECT_EQ(datagrams.size(), count);
        return datagrams;
    }

    gvsp::Packet decode(std::vector<uint8_t> const& datagram)
    {
        auto packet = gvsp::decode(datagram);
        EXPECT_TRUE(packet);
        if (not packet)
        {
            return {};
        }
        return *packet;
    }

    void expect_frame(Frame const& frame, uint64_t block_id, std::vector<uint8_t> const& payload)
    {
        EXPECT_EQ(frame.status, FrameStatus::complete);
        EXPECT_EQ(frame.block_id, block_id);
        ASSERT_EQ(frame.size, payload.size());
        EXPECT_TRUE(std::equal(payload.begin(), payload.end(), frame.buffer.begin()));
        EXPECT_EQ(frame.pixel_format, pfnc::Mono8);
        EXPECT_EQ(frame.width, 100u);
        EXPECT_EQ(frame.height, payload.size() / 100);
        EXPECT_EQ(frame.offset_x, 8u);
        EXPECT_EQ(frame.offset_y, 4u);
        EXPECT_EQ(frame.padding_x, 2u);
        EXPECT_EQ(frame.padding_y, 6u);
        EXPECT_EQ(frame.device_timestamp, nanoseconds{123'456'789});
        EXPECT_EQ(frame.capture_timestamp, steady_clock::time_point{});
        EXPECT_EQ(frame.capture_event, CaptureEvent::unknown);
    }

    genapi::MemoryPort port;
    std::unique_ptr<Server> server;
    std::vector<uint8_t*> released; // reclaimed by send, not yet by reclaim
    std::optional<Peer> peer;
    std::unique_ptr<gev::Device> device;
    std::unique_ptr<gev::Stream> stream;
    Socket receiver = open_socket();
};

TEST_F(SenderTest, DescribesTheStreamChannel)
{
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(read32(*device, bootstrap::NUMBER_OF_STREAM_CHANNELS), 1u);
    EXPECT_EQ(read32(*device, bootstrap::STREAMING_CAPABILITY), bootstrap::STREAMING_SCSP | bootstrap::STREAMING_LEGACY_IDS);
    EXPECT_NE(read32(*device, bootstrap::GVCP_CAPABILITY).value_or(0) & bootstrap::CAPABILITY_PACKETRESEND, 0u);
    auto const source_port = read32(*device, bootstrap::SCSP);
    ASSERT_TRUE(source_port) << source_port.error().message();
    EXPECT_NE(*source_port, 0u);
    EXPECT_EQ(read32(*device, bootstrap::SCPS), 1500u);
    EXPECT_FALSE(channel_open());

    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    EXPECT_TRUE(channel_open());
    EXPECT_EQ(error_of(write32(*device, bootstrap::SCP, receiver.port())), Errc::busy);
    EXPECT_EQ(error_of(write32(*device, bootstrap::STREAMING_CONFIGURATION, bootstrap::STREAMING_EXTENDED_IDS)), Errc::busy);
    EXPECT_EQ(error_of(write32(*device, bootstrap::SCDA, 0x7F000002)), Errc::busy);
    EXPECT_EQ(error_of(write32(*device, bootstrap::SCCFG, 0)), Errc::busy);
    EXPECT_TRUE(write32(*device, bootstrap::SCPD, 1000));
    EXPECT_EQ(read32(*device, bootstrap::SCDA), 0x7F000001u);

    ASSERT_TRUE(device->release_control());
    EXPECT_FALSE(channel_open());
    EXPECT_EQ(read32(*device, bootstrap::SCP), 0u);
}

TEST_F(SenderTest, SendsALegacyFrame)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_stream());
    std::vector<uint8_t> buffer(20000);
    stream->queue(buffer);

    auto payload = pattern(LEGACY_DATA * 6 + 100);
    ASSERT_TRUE(send(image(payload, payload.size())));
    EXPECT_TRUE(reclaim().empty());
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    expect_frame(*frame, 1, payload);

    stream->queue(buffer);
    ASSERT_TRUE(send(image(payload, payload.size())));
    EXPECT_TRUE(reclaim().empty());
    frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    expect_frame(*frame, 2, payload);
}

TEST_F(SenderTest, SendsAnExtendedFrame)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_TRUE(write32(*device, bootstrap::STREAMING_CONFIGURATION, bootstrap::STREAMING_EXTENDED_IDS));
    ASSERT_NO_FATAL_FAILURE(open_stream());
    std::vector<uint8_t> buffer(20000);
    stream->queue(buffer);

    auto payload = pattern(10000);
    ASSERT_TRUE(send(image(payload, payload.size())));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    expect_frame(*frame, 1, payload);
}

TEST_F(SenderTest, TheLeaderTakesTheHostTimeWithoutACaptureTime)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_stream());
    std::vector<uint8_t> buffer(20000);
    stream->queue(buffer);

    auto payload = pattern(1000);
    Frame sent = image(payload, payload.size());
    sent.capture_timestamp = {};
    ASSERT_TRUE(send(sent));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    EXPECT_EQ(frame->device_timestamp, 1s);
}

TEST_F(SenderTest, PacketsHaveTheChannelLayout)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    auto payload = pattern(LEGACY_DATA * 2 + 10);
    ASSERT_TRUE(send(image(payload, payload.size())));

    auto datagrams = receive(5);
    ASSERT_EQ(datagrams.size(), 5u);
    std::vector<std::size_t> const sizes{8 + gvsp::IMAGE_LEADER_SIZE, 1500 - 28, 1500 - 28, 8 + 10, 8 + gvsp::IMAGE_TRAILER_SIZE};
    std::vector<gvsp::Format> const formats{gvsp::Format::leader, gvsp::Format::payload, gvsp::Format::payload, gvsp::Format::payload, gvsp::Format::trailer};
    for (std::size_t i = 0; i < datagrams.size(); ++i)
    {
        auto const packet = decode(datagrams[i]);
        EXPECT_EQ(datagrams[i].size(), sizes[i]);
        EXPECT_EQ(packet.format, formats[i]);
        EXPECT_EQ(packet.packet_id, i);
        EXPECT_EQ(packet.block_id, 1u);
        EXPECT_EQ(packet.status, 0);
    }
    auto const trailer = decode(datagrams[4]).data;
    EXPECT_EQ((load<std::endian::big, uint16_t>(&trailer[2])), gvsp::IMAGE);
    EXPECT_EQ((load<std::endian::big, uint32_t>(&trailer[4])), payload.size() / 100);
}

TEST_F(SenderTest, LegacyBlockIdsWrapPastZero)
{
    ASSERT_NO_FATAL_FAILURE(start());
    // Drain bufferless blocks in one wait so a stale leader cannot take the next buffer.
    ASSERT_NO_FATAL_FAILURE(open_stream({.receive_buffer = 64 << 10}));

    // Keep each batch below the control lease while skipping blocks 1 through 65534.
    for (int sent = 0; sent < 65534; sent += 1000)
    {
        int const count = std::min(1000, 65534 - sent);
        peer->run([count](Server& served)
        {
            for (int i = 0; i < count; ++i)
            {
                EXPECT_TRUE(served.sender().send(image({}, 0)));
                reclaimed(served.sender());
            }
        });
        ASSERT_TRUE(device->heartbeat());
    }
    auto drained = stream->wait(100ms);
    ASSERT_FALSE(drained);
    EXPECT_EQ(drained.error(), Errc::timeout);

    std::vector<uint8_t> buffer(1000);
    auto payload = pattern(500);
    for (uint64_t block_id : {65535, 1, 2})
    {
        stream->queue(buffer);
        ASSERT_TRUE(send(image(payload, payload.size())));
        auto frame = stream->wait(1s);
        ASSERT_TRUE(frame) << frame.error().message();
        expect_frame(*frame, block_id, payload);
    }
}

TEST_F(SenderTest, NegotiatesUpToTheLargestPacketSize)
{
    ASSERT_NO_FATAL_FAILURE(start(1200));
    ASSERT_NO_FATAL_FAILURE(open_stream());
    auto negotiated = tools::until_done([&] { return stream->negotiate_packet_size(9000); }, *stream);
    ASSERT_TRUE(negotiated) << negotiated.error().message();
    EXPECT_EQ(*negotiated, 1200);
    EXPECT_EQ(read32(*device, bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1200u);

    negotiated = tools::until_done([&] { return stream->negotiate_packet_size(1000); }, *stream);
    ASSERT_TRUE(negotiated) << negotiated.error().message();
    EXPECT_EQ(*negotiated, 1000);

    std::vector<uint8_t> buffer(10000);
    stream->queue(buffer);
    auto payload = pattern(5000);
    ASSERT_TRUE(send(image(payload, payload.size())));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    expect_frame(*frame, 1, payload);
}

TEST_F(SenderTest, FiresTestPacketsOfSupportedSizes)
{
    ASSERT_NO_FATAL_FAILURE(start());

    ASSERT_TRUE(write32(*device, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | 1000));
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));

    ASSERT_TRUE(write32(*device, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | bootstrap::SCPS_DO_NOT_FRAGMENT | 1000));
    EXPECT_EQ(read32(*device, bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1000u);
    auto datagrams = receive(1);
    ASSERT_EQ(datagrams.size(), 1u);
    EXPECT_EQ(datagrams[0].size(), 1000u - 28);
    EXPECT_EQ((load<std::endian::big, uint16_t>(&datagrams[0][2])), 0); // block id 0

    ASSERT_TRUE(write32(*device, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | 9000));
    EXPECT_EQ(read32(*device, bootstrap::SCPS), 1500u);
    ASSERT_TRUE(write32(*device, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | 100));
    EXPECT_EQ(read32(*device, bootstrap::SCPS), 576u);
    receive(0);
}

TEST_F(SenderTest, ResendsFlaggedPackets)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    auto payload = pattern(LEGACY_DATA * 3 + 10);
    ASSERT_TRUE(send(image(payload, payload.size())));
    auto const sent = receive(6);
    ASSERT_EQ(sent.size(), 6u);

    ask_resend(1, 2, 3, false);
    auto resent = receive(2);
    ASSERT_EQ(resent.size(), 2u);
    for (std::size_t i = 0; i < resent.size(); ++i)
    {
        EXPECT_EQ(decode(resent[i]).status, gvsp::RESENT_STATUS);
        auto expected = sent[2 + i];
        expected[0] = gvsp::RESENT_STATUS >> 8;
        EXPECT_EQ(resent[i], expected);
    }

    ask_resend(1, 4, 0xFFFFFFFF, false);
    resent = receive(2);
    ASSERT_EQ(resent.size(), 2u);
    EXPECT_EQ(decode(resent[0]).packet_id, 4u);
    EXPECT_EQ(decode(resent[1]).format, gvsp::Format::trailer);

    ASSERT_TRUE(write32(*device, bootstrap::SCP, 0));
    ASSERT_TRUE(write32(*device, bootstrap::STREAMING_CONFIGURATION, bootstrap::STREAMING_EXTENDED_IDS));
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    ASSERT_TRUE(send(image(payload, payload.size())));
    auto const extended = receive(6);
    ASSERT_EQ(extended.size(), 6u);

    ask_resend(1, 0, 0, true);
    resent = receive(1);
    ASSERT_EQ(resent.size(), 1u);
    auto const leader = decode(resent[0]);
    EXPECT_TRUE(leader.extended);
    EXPECT_EQ(leader.status, 0);
    EXPECT_EQ(leader.flag, gvsp::RESENT_FLAG);
    auto expected = extended[0];
    expected[3] = gvsp::RESENT_FLAG;
    EXPECT_EQ(resent[0], expected);
}

TEST_F(SenderTest, ReportsBlocksThatLeftTheHistory)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    std::vector<std::vector<uint8_t>> buffers(3, pattern(500));
    ASSERT_TRUE(send(image(buffers[0], 500)));
    ASSERT_TRUE(send(image(buffers[1], 500)));
    EXPECT_TRUE(reclaim().empty());
    ASSERT_TRUE(send(image(buffers[2], 500)));
    EXPECT_THAT(reclaim(), testing::ElementsAre(buffers[0].data()));
    receive(9);

    ask_resend(1, 0, 1, false);
    auto answers = receive(2);
    ASSERT_EQ(answers.size(), 2u);
    for (uint32_t id = 0; id < 2; ++id)
    {
        auto const packet = decode(answers[id]);
        EXPECT_EQ(packet.status, gvsp::PACKET_UNAVAILABLE);
        EXPECT_EQ(packet.block_id, 1u);
        EXPECT_EQ(packet.packet_id, id);
        EXPECT_TRUE(packet.data.empty());
    }

    ask_resend(1, 0, 0xFFFFFFFE, false);
    receive(3);

    ask_resend(3, 1, 1, false);
    answers = receive(1);
    ASSERT_EQ(answers.size(), 1u);
    EXPECT_EQ(decode(answers[0]).status, gvsp::RESENT_STATUS);
}

TEST_F(SenderTest, ClosingTheChannelEmptiesTheHistory)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    auto payload = pattern(500);
    ASSERT_TRUE(send(image(payload, payload.size())));
    receive(3);

    ASSERT_TRUE(write32(*device, bootstrap::SCP, 0));
    EXPECT_THAT(reclaim(), testing::ElementsAre(payload.data()));
    ASSERT_TRUE(send(image(payload, payload.size())));
    EXPECT_THAT(reclaim(), testing::ElementsAre(payload.data()));

    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    ask_resend(1, 1, 1, false);
    auto answers = receive(1);
    ASSERT_EQ(answers.size(), 1u);
    EXPECT_EQ(decode(answers[0]).status, gvsp::PACKET_UNAVAILABLE);
}

TEST_F(SenderTest, TheReceiverRecoversALostPacket)
{
    ASSERT_NO_FATAL_FAILURE(start());
    // Allow time for the first reply under load so a second retry cannot change the count.
    ASSERT_NO_FATAL_FAILURE(open_stream({.resend_timeout = 100ms}));

    Endpoint const stream_end{{{127, 0, 0, 1}}, static_cast<uint16_t>(*read32(*device, bootstrap::SCP)), 0};
    Socket relay = open_socket();
    int resent = 0;
    auto forward = [&](StoppableThread::Token stop)
    {
        std::vector<uint8_t> buffer(UINT16_MAX);
        bool lost = false;
        while (not stop.stop_requested())
        {
            auto received = relay.receive(buffer, steady_clock::now() + 10ms);
            if (not received)
            {
                continue;
            }
            auto const datagram = std::span{buffer}.first(received->size);
            auto packet = gvsp::decode(datagram);
            if (packet and packet->packet_id == 3 and not lost)
            {
                lost = true;
                continue;
            }
            if (packet and packet->status == gvsp::RESENT_STATUS)
            {
                ++resent;
            }
            EXPECT_TRUE(relay.send(stream_end, datagram));
        }
    };
    StoppableThread relaying{forward};
    ASSERT_TRUE(write32(*device, bootstrap::SCP, 0));
    ASSERT_TRUE(write32(*device, bootstrap::SCP, relay.port()));

    std::vector<uint8_t> buffer(20000);
    stream->queue(buffer);
    auto payload = pattern(10000);
    ASSERT_TRUE(send(image(payload, payload.size())));
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    expect_frame(*frame, 1, payload);
    relaying.request_stop();
    relaying.join();
    EXPECT_EQ(resent, 1);
}

TEST_F(SenderTest, SendsJpegWithExtendedIdsOnALegacyChannel)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    auto data = jpeg_stream(64, 48, 3, 3000);
    ASSERT_TRUE(send(jpeg_frame(data)));

    auto const datagrams = receive(5);
    ASSERT_EQ(datagrams.size(), 5u);
    EXPECT_EQ(datagrams[0], (std::vector<uint8_t>{
        0x00, 0x00, 0x00, 0x00, 0x81, 0x00, 0x00, 0x00,                         // status, flag, EI and leader
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, // block 1, packet 0
        0x00, 0x01, 0x00, 0x06,                                                 // EnumCS, JPEG
        0x00, 0x00, 0x00, 0x00, 0x07, 0x5B, 0xCD, 0x15,                         // timestamp
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x0B, 0xEF,                         // payload data size
        0x00, 0x00, 0x00, 0x00, 0x3B, 0x9A, 0xCA, 0x00,                         // tick frequency 1 GHz
        0x00, 0x00, 0x00, 0x12}));                                              // sYCC
    EXPECT_EQ(datagrams[4], (std::vector<uint8_t>{
        0x00, 0x00, 0x00, 0x00, 0x82, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x04,
        0x00, 0x00, 0x00, 0x06}));
    std::vector<std::size_t> const sizes{1500 - 28, 1500 - 28, 20 + 3055 - 2 * 1452};
    for (std::size_t i = 0; i < sizes.size(); ++i)
    {
        EXPECT_EQ(datagrams[1 + i].size(), sizes[i]);
        EXPECT_TRUE(std::equal(datagrams[1 + i].begin() + 20, datagrams[1 + i].end(), data.begin() + static_cast<std::ptrdiff_t>(i * 1452)));
    }

    ask_resend(1, 2, 2, true);
    auto const resent = receive(1);
    ASSERT_EQ(resent.size(), 1u);
    auto expected = datagrams[2];
    expected[3] = gvsp::RESENT_FLAG;
    EXPECT_EQ(resent[0], expected);

    auto grey = jpeg_stream(64, 48, 1, 10);
    ASSERT_TRUE(send(jpeg_frame(grey)));
    auto const leader = receive(3)[0];
    EXPECT_EQ(leader[15], 2);
    EXPECT_EQ(leader[51], gvsp::ENUMCS_GREYSCALE);
}

TEST_F(SenderTest, RefusesJpegItCannotDescribe)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    auto garbage = pattern(500);
    EXPECT_EQ(error_of(send(jpeg_frame(garbage))), Errc::protocol_error);
    auto two = jpeg_stream(64, 48, 2, 10);
    EXPECT_EQ(error_of(send(jpeg_frame(two))), Errc::not_implemented);
    receive(0);

    auto data = jpeg_stream(64, 48, 3, 10);
    ASSERT_TRUE(send(jpeg_frame(data)));
    EXPECT_EQ(decode(receive(3)[0]).block_id, 1u);
}

TEST_F(SenderTest, RefusesJpegCutShort)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    auto cut = jpeg_stream(64, 48, 3, 3000);
    cut.resize(cut.size() / 2);
    EXPECT_EQ(error_of(send(jpeg_frame(cut))), Errc::protocol_error);
    auto no_eoi = jpeg_stream(64, 48, 3, 10);
    no_eoi.resize(no_eoi.size() - 2);
    no_eoi.resize(no_eoi.size() + 16, 0);
    EXPECT_EQ(error_of(send(jpeg_frame(no_eoi))), Errc::protocol_error);
    receive(0);

    auto padded = jpeg_stream(64, 48, 3, 10);
    padded.resize(padded.size() + 16, 0);
    ASSERT_TRUE(send(jpeg_frame(padded)));
    EXPECT_EQ(decode(receive(3)[0]).block_id, 1u);
}

TEST_F(SenderTest, ForgottenFramesAreReturnedOnce)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    std::vector<std::vector<uint8_t>> buffers(4, pattern(500));
    ASSERT_TRUE(send(image(buffers[0], 500)));
    ASSERT_TRUE(send(image(buffers[1], 500)));
    peer->run([](Server& served) { served.sender().forget(); });
    receive(6);
    ask_resend(2, 1, 1, false);
    EXPECT_EQ(decode(receive(1).at(0)).status, gvsp::PACKET_UNAVAILABLE);

    EXPECT_THAT(reclaim(), testing::UnorderedElementsAre(buffers[0].data(), buffers[1].data()));
    EXPECT_TRUE(reclaim().empty());
    ASSERT_TRUE(send(image(buffers[2], 500)));
    ASSERT_TRUE(send(image(buffers[3], 500)));
    EXPECT_TRUE(reclaim().empty());
}

static_assert(Waitable<Sender>);

namespace
{
    struct Arrival
    {
        std::vector<uint8_t> datagram;
        nanoseconds at; // kernel receive time
    };
}

class PacingTest : public testing::Test
{
protected:
    void start(uint64_t pace_rate = 0, std::size_t history = 2)
    {
        port.memory.resize(bootstrap::MANUFACTURER_SPACE + 0x100);
        ServerOptions options;
        options.pace_rate = pace_rate;
        options.resend_history = history;
        options.identity.control = {{{127, 0, 0, 1}}, 0, 0};
        options.identity.netmask = {{255, 0, 0, 0}};
        auto opened = Server::open(options, port);
        ASSERT_TRUE(opened) << opened.error().message();
        server = std::move(*opened);
        int const enable = 1;
        ASSERT_EQ(::setsockopt(receiver.descriptor(), SOL_SOCKET, SO_TIMESTAMP, &enable, sizeof(enable)), 0);
        set(bootstrap::SCDA, 0x7F000001);
        set(bootstrap::SCP, receiver.port());
    }

    void set(uint32_t address, uint32_t value)
    {
        store<std::endian::big, uint32_t>(&server->bootstrap()[address], value);
    }

    steady_clock::time_point due()
    {
        return readiness(server->sender()).due;
    }

    uint8_t* drive()
    {
        uint8_t* returned = nullptr;
        while (due() != steady_clock::time_point::max())
        {
            if (due() > steady_clock::now())
            {
                std::this_thread::sleep_until(due());
            }
            auto stepped = server->sender().step();
            for (uint8_t* buffer : reclaimed(server->sender()))
            {
                returned = buffer;
            }
            if (not stepped)
            {
                ADD_FAILURE() << stepped.error().message();
                return returned;
            }
        }
        return returned;
    }

    void resend(uint64_t block_id, uint32_t first, uint32_t last)
    {
        gvcp::Packet packet;
        ASSERT_TRUE(receiver.send(server->endpoint(), gvcp::encode_resend(packet, 1, {block_id, first, last, false})));
        auto request = server->receive(steady_clock::now() + 1s);
        ASSERT_TRUE(request) << request.error().message();
        EXPECT_TRUE(server->answer(*request).datagram.empty());
    }

    std::vector<Arrival> receive(std::size_t count)
    {
        std::vector<Arrival> arrivals;
        std::vector<uint8_t> buffer(UINT16_MAX);
        auto deadline = steady_clock::now() + 1s;
        if (count == 0)
        {
            deadline = steady_clock::now() + 100ms;
        }
        while (steady_clock::now() < deadline)
        {
            pollfd waiting{receiver.descriptor(), POLLIN, 0};
            if (::poll(&waiting, 1, 10) <= 0)
            {
                continue;
            }
            iovec io{buffer.data(), buffer.size()};
            alignas(cmsghdr) uint8_t control[CMSG_SPACE(sizeof(timeval))]{};
            msghdr message{};
            message.msg_iov = &io;
            message.msg_iovlen = 1;
            message.msg_control = control;
            message.msg_controllen = sizeof(control);
            ssize_t const size = ::recvmsg(receiver.descriptor(), &message, 0);
            if (size < 0)
            {
                continue;
            }
            timeval stamp{};
            for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr; header = CMSG_NXTHDR(&message, header))
            {
                if (header->cmsg_level == SOL_SOCKET and header->cmsg_type == SCM_TIMESTAMP)
                {
                    std::memcpy(&stamp, CMSG_DATA(header), sizeof(stamp));
                }
            }
            arrivals.push_back({{buffer.begin(), buffer.begin() + size}, seconds{stamp.tv_sec} + microseconds{stamp.tv_usec}});
            if (arrivals.size() == count)
            {
                deadline = std::min(deadline, steady_clock::now() + 50ms);
            }
        }
        EXPECT_EQ(arrivals.size(), count);
        return arrivals;
    }

    static gvsp::Packet decode(Arrival const& arrival)
    {
        auto packet = gvsp::decode(arrival.datagram);
        EXPECT_TRUE(packet);
        if (not packet)
        {
            return {};
        }
        return *packet;
    }

    genapi::MemoryPort port;
    std::unique_ptr<Server> server;
    Socket receiver = open_socket();
};

TEST_F(PacingTest, PacesPacketsToTheRate)
{
    constexpr uint64_t rate = 2'000'000;
    ASSERT_NO_FATAL_FAILURE(start(rate));
    auto payload = pattern(LEGACY_DATA * 20);
    auto const wire = [](std::size_t datagram) { return nanoseconds{(datagram + 28 + 38) * 1'000'000'000 / rate}; };
    nanoseconds const delay = wire(8 + gvsp::IMAGE_LEADER_SIZE);
    nanoseconds const total = delay + 20 * wire(1500 - 28);

    auto const before = steady_clock::now();
    auto sent = server->sender().send(image(payload, payload.size()));
    ASSERT_TRUE(sent) << sent.error().message();
    EXPECT_EQ(server->sender().reclaim(), std::nullopt);
    EXPECT_GT(due(), before);
    EXPECT_LE(due(), steady_clock::now() + delay);

    std::size_t const allocated = allocations();
    EXPECT_EQ(drive(), nullptr);
    EXPECT_EQ(allocations(), allocated);
    EXPECT_EQ(due(), steady_clock::time_point::max());

    auto const arrivals = receive(22);
    ASSERT_EQ(arrivals.size(), 22u);
    EXPECT_EQ(decode(arrivals.back()).format, gvsp::Format::trailer);
    // Scheduling delays can bunch overdue packets. Only the lower time bound holds.
    EXPECT_GE(arrivals.back().at - arrivals.front().at, total - 1ms);
    EXPECT_LT(arrivals.back().at - arrivals.front().at, 1s);
}

TEST_F(PacingTest, TheApplicationDelayOverridesTheRate)
{
    ASSERT_NO_FATAL_FAILURE(start(2'000'000));
    set(bootstrap::SCPD, 10'000'000); // 10 ms
    auto payload = pattern(LEGACY_DATA * 4);
    ASSERT_TRUE(server->sender().send(image(payload, payload.size())));
    drive();
    auto const arrivals = receive(6);
    ASSERT_EQ(arrivals.size(), 6u);
    EXPECT_GE(arrivals.back().at - arrivals.front().at, 49ms);
}

TEST_F(PacingTest, TheNextFrameFinishesTheBlockInProgress)
{
    ASSERT_NO_FATAL_FAILURE(start());
    set(bootstrap::SCPD, 100'000'000);
    auto first = pattern(LEGACY_DATA * 3 + 10);
    auto second = pattern(LEGACY_DATA * 3 + 10);
    ASSERT_TRUE(server->sender().send(image(first, first.size())));
    EXPECT_EQ(receive(1).size(), 1u);

    auto const before = steady_clock::now();
    ASSERT_TRUE(server->sender().send(image(second, second.size())));
    EXPECT_GT(due(), before + 50ms);
    auto const arrivals = receive(6);
    ASSERT_EQ(arrivals.size(), 6u);
    for (std::size_t i = 0; i < 5; ++i)
    {
        auto const packet = decode(arrivals[i]);
        EXPECT_EQ(packet.block_id, 1u);
        EXPECT_EQ(packet.packet_id, i + 1);
    }
    EXPECT_EQ(decode(arrivals[5]).block_id, 2u);
    EXPECT_EQ(decode(arrivals[5]).format, gvsp::Format::leader);
}

TEST_F(PacingTest, AFrameLeavesTheSenderOnceItsBlockIsOut)
{
    ASSERT_NO_FATAL_FAILURE(start(0, 0));
    set(bootstrap::SCPD, 1'000'000);
    std::vector<std::vector<uint8_t>> buffers(3, pattern(LEGACY_DATA * 3));
    ASSERT_TRUE(server->sender().send(image(buffers[0], buffers[0].size())));
    EXPECT_EQ(server->sender().reclaim(), std::nullopt);
    EXPECT_EQ(drive(), buffers[0].data());

    ASSERT_TRUE(server->sender().send(image(buffers[1], buffers[1].size())));
    set(bootstrap::SCPD, 0);
    ASSERT_TRUE(server->sender().send(image(buffers[2], buffers[2].size())));
    EXPECT_THAT(reclaimed(server->sender()), testing::UnorderedElementsAre(buffers[1].data(), buffers[2].data()));
    EXPECT_EQ(due(), steady_clock::time_point::max());
    receive(15);
}

TEST_F(PacingTest, ResendsOnlyWhatLeftOfTheBlockInProgress)
{
    ASSERT_NO_FATAL_FAILURE(start());
    set(bootstrap::SCPD, 10'000'000);
    auto payload = pattern(LEGACY_DATA * 3 + 10);
    ASSERT_TRUE(server->sender().send(image(payload, payload.size())));
    EXPECT_EQ(receive(1).size(), 1u);

    ASSERT_NO_FATAL_FAILURE(resend(1, 0, 5));
    auto arrivals = receive(1);
    ASSERT_EQ(arrivals.size(), 1u);
    EXPECT_EQ(decode(arrivals[0]).status, gvsp::RESENT_STATUS);
    EXPECT_EQ(decode(arrivals[0]).packet_id, 0u);

    drive();
    EXPECT_EQ(receive(5).size(), 5u);
    ASSERT_NO_FATAL_FAILURE(resend(1, 3, 4));
    arrivals = receive(2);
    ASSERT_EQ(arrivals.size(), 2u);
    EXPECT_EQ(decode(arrivals[1]).packet_id, 4u);
    EXPECT_EQ(decode(arrivals[1]).status, gvsp::RESENT_STATUS);
}

TEST_F(PacingTest, ClosingTheChannelDropsTheBlockInProgress)
{
    ASSERT_NO_FATAL_FAILURE(start());
    set(bootstrap::SCPD, 10'000'000);
    auto payload = pattern(LEGACY_DATA * 3);
    ASSERT_TRUE(server->sender().send(image(payload, payload.size())));
    server->sender().forget();
    EXPECT_EQ(due(), steady_clock::time_point::max());
    auto reclaimed = server->sender().reclaim();
    ASSERT_TRUE(reclaimed);
    EXPECT_EQ(reclaimed->data(), payload.data());
    EXPECT_EQ(server->sender().reclaim(), std::nullopt);
    receive(1);
}

TEST_F(PacingTest, ASendTheSystemRefusesEndsItsBlock)
{
    ASSERT_NO_FATAL_FAILURE(start(0, 0));
    set(bootstrap::SCPD, 10'000'000);
    auto first = pattern(LEGACY_DATA * 3);
    ASSERT_TRUE(server->sender().send(image(first, first.size())));
    EXPECT_EQ(receive(1).size(), 1u);

    // 192.0.2.1 (TEST-NET-1), which a socket bound to a loopback address cannot reach.
    set(bootstrap::SCDA, 0xC0000201);
    std::this_thread::sleep_until(due());
    EXPECT_FALSE(server->sender().step());
    EXPECT_EQ(due(), steady_clock::time_point::max());
    EXPECT_THAT(reclaimed(server->sender()), testing::ElementsAre(first.data()));

    auto second = pattern(LEGACY_DATA * 3);
    EXPECT_FALSE(server->sender().send(image(second, second.size())));
    EXPECT_EQ(due(), steady_clock::time_point::max());
}

TEST_F(PacingTest, AResendSendsAtMost64Packets)
{
    ASSERT_NO_FATAL_FAILURE(start());
    auto payload = pattern(LEGACY_DATA * 70); // 72 packets
    ASSERT_TRUE(server->sender().send(image(payload, payload.size())));
    EXPECT_EQ(receive(72).size(), 72u);

    ASSERT_NO_FATAL_FAILURE(resend(1, 0, 0xFFFFFFFF));
    auto const arrivals = receive(64);
    ASSERT_EQ(arrivals.size(), 64u);
    EXPECT_EQ(decode(arrivals.back()).packet_id, 63u);
    EXPECT_EQ(decode(arrivals.back()).status, gvsp::RESENT_STATUS);

    ASSERT_NO_FATAL_FAILURE(resend(9, 0, 0xFFFFFFFF));
    EXPECT_EQ(receive(64).size(), 64u);
}

TEST_F(PacingTest, ALegacyBlockAfterExtendedOnesTakesALegacyId)
{
    ASSERT_NO_FATAL_FAILURE(start());
    auto data = jpeg_stream(16, 16, 1, 10);
    for (uint32_t block = 1; block <= 0xFFFF; ++block)
    {
        ASSERT_TRUE(server->sender().send(jpeg_frame(data)));
        reclaimed(server->sender());
    }
    std::vector<uint8_t> buffer(UINT16_MAX);
    while (::recv(receiver.descriptor(), buffer.data(), buffer.size(), MSG_DONTWAIT) > 0)
    {
    }

    auto payload = pattern(100);
    ASSERT_TRUE(server->sender().send(image(payload, payload.size())));
    auto const arrivals = receive(3);
    ASSERT_EQ(arrivals.size(), 3u);
    EXPECT_FALSE(decode(arrivals[0]).extended);
    EXPECT_EQ(decode(arrivals[0]).block_id, 1u);
}
