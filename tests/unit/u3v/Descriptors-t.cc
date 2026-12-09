#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <vector>

#include "common/FakeU3v.h"
#include "kickcam/Error.h"
#include "u3v/Descriptors.h"

using namespace kickcam;
using namespace kickcam::u3v;

namespace
{
    using Bytes = std::vector<uint8_t>;

    Bytes const DEVICE{0x12, 0x01, 0x10, 0x03, 0xEF, 0x02, 0x01, 0x09, 0x76, 0x26, 0x34, 0x12, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02};
    Bytes const IAD{0x08, 0x0B, 0x00, 0x03, 0xEF, 0x05, 0x00, 0x00};
    Bytes const DCI{0x09, 0x04, 0x00, 0x00, 0x02, 0xEF, 0x05, 0x00, 0x00};
    Bytes const INFO{0x14, 0x24, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x02, 0x03, 0x00, 0x04, 0x00, 0x05, 0x06, 0x08};
    Bytes const COMMAND{0x07, 0x05, 0x01, 0x02, 0x00, 0x04, 0x00};
    Bytes const ACK{0x07, 0x05, 0x81, 0x02, 0x00, 0x04, 0x00};
    Bytes const COMPANION{0x06, 0x30, 0x00, 0x00, 0x00, 0x00};
    Bytes const DEI{0x09, 0x04, 0x01, 0x00, 0x01, 0xEF, 0x05, 0x01, 0x00};
    Bytes const EVENT{0x07, 0x05, 0x82, 0x02, 0x00, 0x02, 0x00};
    Bytes const DSI{0x09, 0x04, 0x02, 0x00, 0x01, 0xEF, 0x05, 0x02, 0x00};
    Bytes const STREAM{0x07, 0x05, 0x83, 0x02, 0x00, 0x04, 0x00};

    Bytes configuration(uint8_t value, std::initializer_list<Bytes> parts)
    {
        Bytes bytes{0x09, 0x02, 0x00, 0x00, 0x03, value, 0x00, 0x80, 0x32};
        for (Bytes const& part : parts)
        {
            bytes.insert(bytes.end(), part.begin(), part.end());
        }
        bytes[2] = static_cast<uint8_t>(bytes.size());
        bytes[3] = static_cast<uint8_t>(bytes.size() >> 8);
        return bytes;
    }

    Bytes descriptors(std::initializer_list<Bytes> configurations)
    {
        Bytes bytes = DEVICE;
        for (Bytes const& part : configurations)
        {
            bytes.insert(bytes.end(), part.begin(), part.end());
        }
        return bytes;
    }

    Bytes camera()
    {
        return descriptors({configuration(1, {IAD, DCI, INFO, COMMAND, COMPANION, ACK, COMPANION, DEI, EVENT, DSI, STREAM})});
    }
}

TEST(Descriptors, FindTheFunction)
{
    auto function = parse_descriptors(camera(), 1);
    ASSERT_TRUE(function) << function.error().message();
    EXPECT_EQ(function->control, 0);
    EXPECT_EQ(function->command, 0x01);
    EXPECT_EQ(function->ack, 0x81);
    EXPECT_EQ(function->ack_packet_size, 1024);
    EXPECT_EQ(function->strings.guid, 1);
    EXPECT_EQ(function->strings.vendor, 2);
    EXPECT_EQ(function->strings.model, 3);
    EXPECT_EQ(function->strings.version, 4);
    EXPECT_EQ(function->strings.serial, 5);
    EXPECT_EQ(function->strings.user_name, 6);
    ASSERT_TRUE(function->event);
    EXPECT_EQ(function->event->interface, 1);
    EXPECT_EQ(function->event->address, 0x82);
    EXPECT_EQ(function->event->packet_size, 512);
    ASSERT_TRUE(function->stream);
    EXPECT_EQ(function->stream->interface, 2);
    EXPECT_EQ(function->stream->address, 0x83);
}

TEST(Descriptors, KeepAControlOnlyFunction)
{
    Bytes iad = IAD;
    iad[3] = 1;
    auto function = parse_descriptors(descriptors({configuration(1, {iad, DCI, COMMAND, ACK, INFO})}), 1);
    ASSERT_TRUE(function);
    EXPECT_EQ(function->ack, 0x81);
    EXPECT_FALSE(function->event);
    EXPECT_FALSE(function->stream);
}

TEST(Descriptors, ReadTheChosenConfiguration)
{
    // A UVC function: video IAD, video control interface.
    Bytes const uvc{0x08, 0x0B, 0x00, 0x02, 0x0E, 0x03, 0x00, 0x00, 0x09, 0x04, 0x00, 0x00, 0x01, 0x0E, 0x01, 0x00, 0x00,
                    0x07, 0x05, 0x83, 0x03, 0x10, 0x00, 0x04};
    Bytes const both = descriptors({configuration(1, {uvc}), configuration(2, {IAD, DCI, INFO, COMMAND, ACK})});
    EXPECT_EQ(parse_descriptors(both, 1).error(), Errc::not_available);
    EXPECT_TRUE(parse_descriptors(both, 2));
    EXPECT_EQ(parse_descriptors(both, 3).error(), Errc::not_available);
}

TEST(Descriptors, IgnoreAlternatesForeignInterfacesAndFurtherStreams)
{
    Bytes iad = IAD;
    iad[3] = 5;
    Bytes const alternate{0x09, 0x04, 0x02, 0x01, 0x01, 0xEF, 0x05, 0x02, 0x00, 0x07, 0x05, 0x84, 0x02, 0x00, 0x04, 0x00};
    Bytes const vendor{0x09, 0x04, 0x01, 0x00, 0x01, 0xFF, 0x00, 0x00, 0x00, 0x07, 0x05, 0x85, 0x02, 0x00, 0x02, 0x00};
    Bytes const second{0x09, 0x04, 0x03, 0x00, 0x01, 0xEF, 0x05, 0x02, 0x00, 0x07, 0x05, 0x86, 0x02, 0x00, 0x04, 0x00};
    Bytes const outside{0x09, 0x04, 0x05, 0x00, 0x01, 0xEF, 0x05, 0x01, 0x00, 0x07, 0x05, 0x87, 0x02, 0x00, 0x04, 0x00};
    auto function = parse_descriptors(descriptors({configuration(1, {iad, DCI, INFO, COMMAND, ACK, vendor, DSI, STREAM, alternate,
                                                                     second, outside})}), 1);
    ASSERT_TRUE(function);
    EXPECT_FALSE(function->event);
    ASSERT_TRUE(function->stream);
    EXPECT_EQ(function->stream->address, 0x83);
}

TEST(Descriptors, SkipAppendedDeviceInfoFields)
{
    Bytes info = INFO;
    info[0] = 24;
    info.insert(info.end(), {0xAA, 0xBB, 0xCC, 0xDD});
    auto function = parse_descriptors(descriptors({configuration(1, {IAD, DCI, info, COMMAND, ACK})}), 1);
    ASSERT_TRUE(function);
    EXPECT_EQ(function->strings.user_name, 6);
    EXPECT_EQ(function->command, 0x01);
}

TEST(Descriptors, RejectMalformedDescriptors)
{
    for (uint8_t length : {0x00, 0x01, 0xFF})
    {
        Bytes bytes = camera();
        bytes[DEVICE.size() + 9 + IAD.size()] = length; // the control interface's
        EXPECT_EQ(parse_descriptors(bytes, 1).error(), Errc::protocol_error) << int{length};
    }

    Bytes bytes = camera();
    bytes[DEVICE.size() + 2] = static_cast<uint8_t>(bytes[DEVICE.size() + 2] + 1); // wTotalLength past the end
    EXPECT_EQ(parse_descriptors(bytes, 1).error(), Errc::protocol_error);

    Bytes info = INFO;
    info[0] = 19;
    info.pop_back();
    EXPECT_EQ(parse_descriptors(descriptors({configuration(1, {IAD, DCI, info, COMMAND, ACK})}), 1).error(), Errc::protocol_error);
    EXPECT_EQ(parse_descriptors(descriptors({configuration(1, {IAD, DCI, COMMAND, ACK})}), 1).error(), Errc::protocol_error);
    EXPECT_EQ(parse_descriptors(descriptors({configuration(1, {IAD, DCI, INFO, COMMAND})}), 1).error(), Errc::protocol_error);
}

TEST(Descriptors, DecodeStrings)
{
    EXPECT_EQ(decode_string(Bytes{0x0A, 0x03, 'K', 0, 'i', 0, 0xE9, 0x00, '!', 0}), "Ki?!");
    EXPECT_EQ(decode_string(Bytes{0x08, 0x03, 'O', 0, 0, 0, 'X', 0}), "O");
    EXPECT_EQ(decode_string(Bytes{0x02, 0x03}), "");
    EXPECT_EQ(decode_string(Bytes{0x06, 0x03, 'K', 0}).error(), Errc::protocol_error);
    EXPECT_EQ(decode_string(Bytes{0x04, 0x02, 'K', 0}).error(), Errc::protocol_error);
    EXPECT_EQ(decode_string(Bytes{0x04}).error(), Errc::protocol_error);
}

TEST(Descriptors, IdentifyInTheFirstLanguage)
{
    FakeU3v fake;
    auto found = identify(fake, Strings{5, 6, 7, 8, 9, 0});
    ASSERT_TRUE(found) << found.error().message();
    EXPECT_EQ(found->aliases, std::vector<std::string>{"2676FA4E0001"});
    EXPECT_EQ(found->info.vendor, "KickCam");
    EXPECT_EQ(found->info.model, "FakeU3v");
    EXPECT_EQ(found->info.version, "1.0.0");
    EXPECT_EQ(found->info.serial, "FA4E0001");
    EXPECT_EQ(found->info.user_name, "");
    EXPECT_TRUE(fake.commands.empty());
    EXPECT_TRUE(fake.halts.empty());

    fake.strings.erase(7);
    EXPECT_EQ(identify(fake, Strings{5, 6, 7, 8, 9, 0}).error(), std::errc::broken_pipe);
}
