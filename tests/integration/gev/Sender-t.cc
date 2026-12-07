#include <gtest/gtest.h>

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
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
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    constexpr std::size_t LEGACY_DATA = gvsp::data_per_packet(1500, false); // at the default packet size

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
        frame.device_timestamp = nanoseconds{123'456'789};
        return frame;
    }

    Frame jpeg_frame(std::vector<uint8_t>& data)
    {
        Frame frame{};
        frame.buffer = data;
        frame.size = data.size();
        frame.pixel_format = pfnc::JPEG;
        frame.device_timestamp = nanoseconds{123'456'789};
        return frame;
    }

    // The server's loop, in a thread of its own; work runs between two polls.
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

        auto device_opened = gev::Device::open(server->endpoint(), {.timeout = 50ms, .retries = 2});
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

    // Opens the channel towards a test socket.
    void open_channel(Socket const& to)
    {
        ASSERT_TRUE(write32(*device, bootstrap::SCDA, 0x7F000001));
        ASSERT_TRUE(write32(*device, bootstrap::SCP, to.port()));
    }

    result<std::optional<std::span<uint8_t>>> send(Frame const& frame)
    {
        result<std::optional<std::span<uint8_t>>> sent;
        peer->run([&](Server& served) { sent = served.sender().send(frame); });
        return sent;
    }

    // nullptr when there is none.
    uint8_t* reclaim()
    {
        uint8_t* buffer = nullptr;
        peer->run([&](Server& served)
        {
            auto reclaimed = served.sender().reclaim();
            if (reclaimed)
            {
                buffer = reclaimed->data();
            }
        });
        return buffer;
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

    // Exactly count datagrams arrive, within a second.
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
    }

    genapi::MemoryPort port;
    std::unique_ptr<Server> server;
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

    // Releasing control closes the channel.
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

    // A last payload packet shorter than the others.
    auto payload = pattern(LEGACY_DATA * 6 + 100);
    EXPECT_EQ(send(image(payload, payload.size())), std::nullopt);
    auto frame = stream->wait(1s);
    ASSERT_TRUE(frame) << frame.error().message();
    expect_frame(*frame, 1, payload);

    stream->queue(buffer);
    EXPECT_EQ(send(image(payload, payload.size())), std::nullopt);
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
    // Small, so that one wait drains the blocks without a buffer: a stale leader would take the buffer queued next.
    ASSERT_NO_FATAL_FAILURE(open_stream({.receive_buffer = 64 << 10}));

    // Blocks 1 to 65534, which find no buffer, in batches short enough for the control lease.
    for (int sent = 0; sent < 65534; sent += 1000)
    {
        int const count = std::min(1000, 65534 - sent);
        peer->run([count](Server& served)
        {
            for (int i = 0; i < count; ++i)
            {
                EXPECT_TRUE(served.sender().send(image({}, 0)));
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
    auto negotiated = stream->negotiate_packet_size(9000);
    ASSERT_TRUE(negotiated) << negotiated.error().message();
    EXPECT_EQ(*negotiated, 1200);
    EXPECT_EQ(read32(*device, bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1200u);

    negotiated = stream->negotiate_packet_size(1000);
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

    // Closed channel: nowhere to send.
    ASSERT_TRUE(write32(*device, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | 1000));
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));

    ASSERT_TRUE(write32(*device, bootstrap::SCPS, bootstrap::SCPS_FIRE_TEST_PACKET | bootstrap::SCPS_DO_NOT_FRAGMENT | 1000));
    EXPECT_EQ(read32(*device, bootstrap::SCPS), bootstrap::SCPS_DO_NOT_FRAGMENT | 1000u);
    auto datagrams = receive(1);
    ASSERT_EQ(datagrams.size(), 1u);
    EXPECT_EQ(datagrams[0].size(), 1000u - 28);
    EXPECT_EQ((load<std::endian::big, uint16_t>(&datagrams[0][2])), 0); // block id 0

    // Out of range: clamped, and no test packet.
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

    // A legacy resent packet differs only by its status.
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

    // Up to the trailer.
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

    // An extended resent packet differs only by its flag.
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
    EXPECT_EQ(send(image(buffers[0], 500)), std::nullopt);
    EXPECT_EQ(send(image(buffers[1], 500)), std::nullopt);
    auto evicted = send(image(buffers[2], 500));
    ASSERT_TRUE(evicted) << evicted.error().message();
    ASSERT_TRUE(*evicted);
    EXPECT_EQ((*evicted)->data(), buffers[0].data());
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

    // A forged range is answered no further than a block's packets.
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
    auto returned = send(image(payload, payload.size()));
    ASSERT_TRUE(returned) << returned.error().message();
    ASSERT_TRUE(*returned);
    EXPECT_EQ((*returned)->data(), payload.data());
    EXPECT_EQ(reclaim(), payload.data());
    EXPECT_EQ(reclaim(), nullptr);

    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    ask_resend(1, 1, 1, false);
    auto answers = receive(1);
    ASSERT_EQ(answers.size(), 1u);
    EXPECT_EQ(decode(answers[0]).status, gvsp::PACKET_UNAVAILABLE);
}

TEST_F(SenderTest, SpacesPacketsByTheDelay)
{
    ASSERT_NO_FATAL_FAILURE(start());
    ASSERT_NO_FATAL_FAILURE(open_channel(receiver));
    nanoseconds const delay = 200us;
    ASSERT_TRUE(write32(*device, bootstrap::SCPD, static_cast<uint32_t>(delay.count())));

    auto payload = pattern(LEGACY_DATA * 20);
    nanoseconds took{};
    peer->run([&](Server& served)
    {
        auto const start = steady_clock::now();
        EXPECT_TRUE(served.sender().send(image(payload, payload.size())));
        took = steady_clock::now() - start;
    });
    // The pacing sleeps only once 100 us are owed: the last packet may leave that much early.
    EXPECT_GE(took, 21 * delay - 100us);
    receive(22);
}

TEST_F(SenderTest, TheReceiverRecoversALostPacket)
{
    ASSERT_NO_FATAL_FAILURE(start());
    // A resend_timeout well past the answer time keeps the resend count exact under load.
    ASSERT_NO_FATAL_FAILURE(open_stream({.resend_timeout = 100ms}));

    // Between the sender and the stream: loses the first copy of packet 3.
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
    auto data = jpeg_stream(64, 48, 3, 3000); // 3055 bytes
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
    // Packets of SCPS bytes with IP and UDP, a short last one.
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

    // A send that reuses a forgotten slot returns its buffer instead.
    auto evicted = send(image(buffers[2], 500));
    ASSERT_TRUE(evicted);
    ASSERT_TRUE(*evicted);
    EXPECT_EQ((*evicted)->data(), buffers[0].data());
    EXPECT_EQ(reclaim(), buffers[1].data());
    EXPECT_EQ(reclaim(), nullptr);
    ASSERT_TRUE(send(image(buffers[3], 500)));
    EXPECT_EQ(reclaim(), nullptr);
}
