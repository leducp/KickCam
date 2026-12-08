#include <gtest/gtest.h>

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common/FakeU3v.h"
#include "common/ZipWriter.h"
#include "common/helpers.h"
#include "kickcam/Error.h"
#include "kickcam/u3v/Camera.h"
#include "u3v/Descriptors.h"
#include "u3v/UsbDevice.h"
#include "finish.h"

using namespace kickcam;
using namespace kickcam::u3v;

namespace
{
    using Command = FakeU3v::Command;
    using Halt = FakeU3v::Halt;

    constexpr uint64_t SBRM = FakeU3v::SBRM;

    class U3vDevice : public testing::Test
    {
    protected:
        std::error_code open()
        {
            auto opened = open_device(std::move(owned), function);
            if (not opened)
            {
                return opened.error();
            }
            device = std::move(*opened);
            return {};
        }

        std::unique_ptr<FakeU3v> owned = std::make_unique<FakeU3v>();
        FakeU3v& fake = *owned;
        Function function = *parse_descriptors(fake.descriptors, 1);
        std::unique_ptr<u3v::Device> device;
    };
}

TEST_F(U3vDevice, OpensWithTheBootstrapSequence)
{
    ASSERT_EQ(open(), std::error_code{});
    EXPECT_EQ(fake.commands, (std::vector<Command>{
        {0x0800, 0, 0x0000, 4}, {0x0800, 1, 0x01C4, 8}, {0x0800, 2, 0x01CC, 4}, {0x0800, 3, 0x01D0, 8},
        {0x0800, 4, 0x01D8, 8}, {0x0800, 5, SBRM, 4}, {0x0800, 6, SBRM + 0x04, 8}, {0x0800, 7, SBRM + 0x14, 4},
        {0x0800, 8, SBRM + 0x18, 4}, {0x0800, 9, SBRM + 0x1C, 4}, {0x0800, 10, SBRM + 0x20, 8},
        {0x0802, 11, FakeU3v::SIRM + 4, 4}, {0x0800, 12, SBRM + 0x2C, 8}, {0x0802, 13, FakeU3v::EIRM, 4},
    }));
    std::vector<Halt> const halts{{0x01, true}, {0x81, true}, {0x01, false}, {0x81, false}, {0x83, true}, {0x83, false}, {0x82, true}, {0x82, false}};
    EXPECT_EQ(fake.halts, halts);
    EXPECT_EQ(fake.waits.front(), 500ms);
    EXPECT_EQ(fake.waits.back(), 300ms); // the device's 100 ms response time and a margin
    EXPECT_EQ(fake.id_errors, 0);
}

TEST_F(U3vDevice, DisarmsAStreamAndEventsLeftEnabled)
{
    fake.store(FakeU3v::SIRM + 4, 1, 4);
    fake.store(FakeU3v::EIRM, 1, 4);
    ASSERT_EQ(open(), std::error_code{});
    EXPECT_EQ(fake.value(FakeU3v::SIRM + 4, 4), 0u);
    EXPECT_EQ(fake.value(FakeU3v::EIRM, 4), 0u);
}

TEST_F(U3vDevice, KeepsAControlOnlyDevice)
{
    fake.store(SBRM + 0x04, 0, 8);
    fake.remove(FakeU3v::SIRM);
    fake.remove(FakeU3v::EIRM);
    ASSERT_EQ(open(), std::error_code{});
    EXPECT_EQ(fake.commands.size(), 10u);
    EXPECT_EQ(fake.halts.size(), 4u);
    ASSERT_TRUE(tools::until_done([&] { return device->xml(); }));
}

TEST_F(U3vDevice, LeavesInterfacesTheDescriptorsLack)
{
    fake.store(SBRM + 0x1C, 0, 4);
    function.event.reset();
    ASSERT_EQ(open(), std::error_code{});
    EXPECT_EQ(fake.commands.size(), 10u);
    EXPECT_EQ(fake.halts.size(), 4u);
}

TEST(U3vDeviceOpen, RefusesWhatItDoesNotSupport)
{
    struct Case
    {
        char const* name;
        std::function<void(FakeU3v&)> change;
        std::error_code error;
    };
    std::vector<Case> const cases{
        {"GenCP 2.0", [](FakeU3v& fake) { fake.store(0x0000, 0x00020000, 4); }, Errc::not_implemented},
        {"no SBRM", [](FakeU3v& fake) { fake.store(0x01C4, 0x80C, 8); }, Errc::not_implemented},
        {"no timestamp", [](FakeU3v& fake) { fake.store(0x01C4, 0xA04, 8); }, Errc::not_implemented},
        {"access privilege", [](FakeU3v& fake) { fake.store(0x01C4, 0xA0E, 8); }, Errc::not_implemented},
        {"GenCP 1.2 without timestamp", [](FakeU3v& fake) { fake.store(0x0000, 0x00010002, 4); fake.store(0x01C4, 0xA04, 8); }, {}},
        {"USB3 Vision 2.0", [](FakeU3v& fake) { fake.store(SBRM, 0x00020000, 4); }, Errc::not_implemented},
        {"MaxCmd 23", [](FakeU3v& fake) { fake.store(SBRM + 0x14, 23, 4); }, Errc::protocol_error},
        {"MaxAck 12", [](FakeU3v& fake) { fake.store(SBRM + 0x18, 12, 4); }, Errc::protocol_error},
        {"MaxCmd 24, MaxAck 13", [](FakeU3v& fake) { fake.store(SBRM + 0x14, 24, 4); fake.store(SBRM + 0x18, 13, 4); }, {}},
        {"no SIRM", [](FakeU3v& fake) { fake.remove(FakeU3v::SIRM); }, Errc::invalid_address},
        {"no SBRM pointer", [](FakeU3v& fake) { fake.store(0x01D8, 0x90000, 8); }, Errc::invalid_address},
        {"SBRM wraps", [](FakeU3v& fake) { fake.store(0x01D8, UINT64_MAX - 0x10, 8); }, Errc::protocol_error},
        {"SIRM wraps", [](FakeU3v& fake) { fake.store(SBRM + 0x20, UINT64_MAX - 0x10, 8); }, Errc::protocol_error},
        {"EIRM wraps", [](FakeU3v& fake) { fake.store(SBRM + 0x2C, UINT64_MAX - 0x2, 8); }, Errc::protocol_error},
    };
    for (Case const& test : cases)
    {
        SCOPED_TRACE(test.name);
        auto fake = std::make_unique<FakeU3v>();
        test.change(*fake);
        Function const function = *parse_descriptors(fake->descriptors, 1);
        EXPECT_EQ(error_of(open_device(std::move(fake), function)), test.error);
    }
}

TEST_F(U3vDevice, ReadsAndWritesRegisters)
{
    ASSERT_EQ(open(), std::error_code{});
    std::array<uint8_t, 6> bytes{1, 2, 3, 4, 5, 6};
    ASSERT_TRUE(device->write(FakeU3v::FEATURES + 1, bytes));
    bytes = {};
    ASSERT_TRUE(device->read(FakeU3v::FEATURES, bytes));
    EXPECT_EQ(bytes, (std::array<uint8_t, 6>{0x80, 1, 2, 3, 4, 5}));
    EXPECT_EQ(error_of(device->read(0x90000, bytes)), Errc::invalid_address);
}

TEST_F(U3vDevice, ReadsTheXmlPlainOrZipped)
{
    std::string const xml = FakeU3v::features();
    fake.serve_xml(zip("camera.xml", xml), 1);
    ASSERT_EQ(open(), std::error_code{});
    EXPECT_EQ(tools::until_done([&] { return device->xml(); }), xml);
    fake.serve_xml({xml.begin(), xml.end()}, 0);
    EXPECT_EQ(tools::until_done([&] { return device->xml(); }), xml);
}

TEST_F(U3vDevice, CameraReadsEveryFeature)
{
    ASSERT_EQ(open(), std::error_code{});
    auto camera = Camera::parse(std::move(device), FakeU3v::features());
    ASSERT_TRUE(camera) << camera.error().detail;
    genapi::NodeMap& features = camera->features();

    Reads const reads = read_all(features);
    EXPECT_EQ(reads.count, 7);
    EXPECT_TRUE(reads.failed.empty()) << reads.failed.front();
    EXPECT_EQ(features.get<genapi::Integer>("Width")->get(), 640);
    EXPECT_EQ(features.get<genapi::Enumeration>("PixelFormat")->get(), "Mono8");
    ASSERT_TRUE(features.get<genapi::Enumeration>("PixelFormat")->set("BayerRG8"));
    EXPECT_EQ(fake.value(FakeU3v::FEATURES + 8, 4), 0x01080009u);

    genapi::Command* start = features.get<genapi::Command>("AcquisitionStart");
    EXPECT_FALSE(start->execute());
    ASSERT_TRUE(features.get<genapi::Integer>("TLParamsLocked")->set(1));
    ASSERT_TRUE(start->execute());
    EXPECT_EQ(fake.value(FakeU3v::FEATURES + 0x14, 4), 1u);
}
