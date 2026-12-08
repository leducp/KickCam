#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "common/helpers.h"
#include "gev/Bootstrap.h"
#include "gev/ServedXml.h"
#include "kickcam/VirtualRegisters.h"
#include "kickcam/genapi/NodeMap.h"

using namespace kickcam;
using namespace kickcam::genapi;
namespace bootstrap = kickcam::gev::bootstrap;

namespace
{
    constexpr uint64_t SOURCE = 0x1000'0000;

    class SparsePort : public Port
    {
    public:
        SparsePort(Port& source)
            : source_{source}
        {
        }

        result<void> read(uint64_t address, std::span<uint8_t> data) override
        {
            if (address >= SOURCE)
            {
                return source_.read(address, data);
            }
            for (std::size_t i = 0; i < data.size(); ++i)
            {
                data[i] = 0;
                auto found = bytes.find(address + i);
                if (found != bytes.end())
                {
                    data[i] = found->second;
                }
            }
            return {};
        }

        result<void> write(uint64_t address, std::span<uint8_t const> data) override
        {
            if (address >= SOURCE)
            {
                return source_.write(address, data);
            }
            for (std::size_t i = 0; i < data.size(); ++i)
            {
                bytes[address + i] = data[i];
            }
            return {};
        }

        uint64_t load_be(uint64_t address, std::size_t size)
        {
            std::vector<uint8_t> data(size);
            (void)read(address, data);
            uint64_t value = 0;
            for (uint8_t byte : data)
            {
                value = (value << 8) | byte;
            }
            return value;
        }

        void store_be(uint64_t address, uint64_t value, std::size_t size)
        {
            for (std::size_t i = 0; i < size; ++i)
            {
                bytes[address + size - 1 - i] = static_cast<uint8_t>(value >> (8 * i));
            }
        }

        std::map<uint64_t, uint8_t> bytes;

    private:
        Port& source_;
    };

    class ServedXmlTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            device.add_params_lock([] { return false; });
            device.add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl",
                        .get = [this]() -> result<int64_t> { return width; },
                        .set = [this](int64_t set) -> result<void> { width = set; return {}; }});
            device.add({.name = "FrameCount", .kind = FeatureKind::integer, .category = "AcquisitionControl", .access = Access::RO, .length = 8,
                        .get = []() -> result<int64_t> { return 0x1'2345'6789; }});
            device.add({.name = "DeviceModelName", .kind = FeatureKind::string, .category = "DeviceControl", .access = Access::RO,
                        .constant = "Wrist <L>"});
            device.add({.name = "DeviceSerialNumber", .kind = FeatureKind::string, .category = "DeviceControl", .access = Access::RO,
                        .constant = "replaced"});
            load(source());
        }

        std::string source() const
        {
            return device.xml("Synthetic 2000", "KickCam", {"DeviceControl", "ImageFormatControl", "AcquisitionControl",
                                                            "TransportLayerControl"});
        }

        void load(std::string_view xml, bool extended_ids_only = false)
        {
            auto served = gev::serve_xml(xml, 0x10000, 9000, extended_ids_only);
            ASSERT_TRUE(served) << served.error();
            url = served->url;
            auto parsed = NodeMap::parse(served->xml, port);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<NodeMap>(std::move(*parsed));
        }

        template<typename T>
        T& node(std::string_view name)
        {
            T* found = map->get<T>(name);
            EXPECT_NE(found, nullptr) << name;
            return *found;
        }

        int64_t width{640};
        VirtualRegisters device{"Test"};
        SparsePort port{device};
        std::string url;
        std::unique_ptr<NodeMap> map;
    };
}

TEST_F(ServedXmlTest, PacketSizeKeepsTheFlags)
{
    port.store_be(bootstrap::SCPS, bootstrap::SCPS_DO_NOT_FRAGMENT | 1500, 4);
    Integer& size = node<Integer>("GevSCPSPacketSize");
    EXPECT_EQ(size.get(), 1500);
    EXPECT_EQ(size.min(), 576);
    EXPECT_EQ(size.max(), 9000);
    EXPECT_TRUE(size.set(8192));
    EXPECT_EQ(port.load_be(bootstrap::SCPS, 4), bootstrap::SCPS_DO_NOT_FRAGMENT | 8192);
    EXPECT_EQ(error_of(size.set(9001)), Errc::out_of_range);
    EXPECT_EQ(error_of(size.set(575)), Errc::out_of_range);

    EXPECT_EQ(node<Boolean>("GevSCPSDoNotFragment").get(), true);
    EXPECT_EQ(node<Boolean>("GevSCPSFireTestPacket").get(), false);
    EXPECT_TRUE(node<Boolean>("GevSCPSFireTestPacket").set(true));
    EXPECT_EQ(port.load_be(bootstrap::SCPS, 4), bootstrap::SCPS_FIRE_TEST_PACKET | bootstrap::SCPS_DO_NOT_FRAGMENT | 8192);
    EXPECT_TRUE(node<Boolean>("GevSCPSDoNotFragment").set(false));
    EXPECT_EQ(port.load_be(bootstrap::SCPS, 4), bootstrap::SCPS_FIRE_TEST_PACKET | 8192);
}

TEST_F(ServedXmlTest, StreamChannel)
{
    port.store_be(bootstrap::SCP, 0x8000'0000 | 50000, 4);
    port.store_be(bootstrap::SCSP, 0x1234'C350, 4);
    EXPECT_EQ(node<Integer>("GevSCPHostPort").get(), 50000);
    EXPECT_TRUE(node<Integer>("GevSCPHostPort").set(40000));
    EXPECT_EQ(port.load_be(bootstrap::SCP, 4), 0x8000'0000 | 40000);
    EXPECT_EQ(node<Integer>("GevSCSP").get(), 50000);
    EXPECT_TRUE(node<Integer>("GevSCDA").set(0xC0A8'0102));
    EXPECT_EQ(port.load_be(bootstrap::SCDA, 4), 0xC0A8'0102);
    EXPECT_TRUE(node<Integer>("GevSCPD").set(100));
    EXPECT_EQ(port.load_be(bootstrap::SCPD, 4), 100);
}

TEST_F(ServedXmlTest, ControlAndTimestamp)
{
    EXPECT_TRUE(node<Enumeration>("GevCCP").set("ControlAccess"));
    EXPECT_EQ(port.load_be(bootstrap::CCP, 4), bootstrap::CCP_CONTROL);
    EXPECT_EQ(node<Enumeration>("GevCCP").get(), "ControlAccess");
    EXPECT_TRUE(node<Integer>("GevHeartbeatTimeout").set(3000));
    EXPECT_EQ(port.load_be(bootstrap::HEARTBEAT_TIMEOUT, 4), 3000);

    port.store_be(bootstrap::TIMESTAMP_TICK_FREQUENCY_HIGH, 1'000'000'000, 8);
    EXPECT_EQ(node<Integer>("GevTimestampTickFrequency").get(), 1'000'000'000);

    for (std::string_view latch : {"TimestampLatch", "GevTimestampControlLatch"})
    {
        port.bytes.clear();
        EXPECT_TRUE(node<Command>(latch).execute()) << latch;
        EXPECT_EQ(port.load_be(bootstrap::TIMESTAMP_CONTROL, 4), bootstrap::TIMESTAMP_LATCH) << latch;
    }
    port.store_be(bootstrap::TIMESTAMP_VALUE_HIGH, 0x0000'0001'FFFF'FFFE, 8);
    EXPECT_EQ(node<Integer>("TimestampLatchValue").get(), 0x0000'0001'FFFF'FFFE);
    EXPECT_EQ(node<Integer>("GevTimestampValue").get(), 0x0000'0001'FFFF'FFFE);
}

TEST_F(ServedXmlTest, ExtendedIdMode)
{
    port.store_be(bootstrap::STREAMING_CONFIGURATION, bootstrap::STREAMING_EXTENDED_IDS, 4);
    EXPECT_EQ(node<Enumeration>("GevGVSPExtendedIDMode").get(), "On");
    EXPECT_TRUE(node<Enumeration>("GevGVSPExtendedIDMode").set("Off"));
    EXPECT_EQ(port.load_be(bootstrap::STREAMING_CONFIGURATION, 4), 0);

    load(source(), true);
    EXPECT_EQ(node<Enumeration>("GevGVSPExtendedIDMode").access(), Access::RO);
}

TEST_F(ServedXmlTest, DeviceIdentityFromBootstrap)
{
    EXPECT_EQ(node<Enumeration>("DeviceTLType").get(), "GigEVision");
    std::string_view const serial = "SN-0042";
    for (std::size_t i = 0; i < serial.size(); ++i)
    {
        port.bytes[bootstrap::SERIAL_NUMBER + i] = static_cast<uint8_t>(serial[i]);
    }
    EXPECT_EQ(node<String>("DeviceSerialNumber").get(), "SN-0042");
    EXPECT_EQ(error_of(node<String>("DeviceSerialNumber").set("x")), Errc::not_writable);
    EXPECT_TRUE(node<String>("DeviceUserID").set("left"));
    EXPECT_EQ(port.load_be(bootstrap::USER_DEFINED_NAME, 4), 0x6C65'6674);
    EXPECT_EQ(node<String>("DeviceUserID").get(), "left");

    std::vector<std::string> features;
    for (Node const* feature : node<Category>("DeviceControl").features())
    {
        features.push_back(feature->name());
    }
    EXPECT_EQ(std::ranges::count(features, "DeviceSerialNumber"), 1);
    EXPECT_EQ(std::ranges::count(features, "DeviceUserID"), 1);
    EXPECT_EQ(std::ranges::count(features, "DeviceTLType"), 1);
}

TEST_F(ServedXmlTest, SourceFeaturesUnchanged)
{
    EXPECT_EQ(node<Integer>("Width").get(), 640);
    EXPECT_TRUE(node<Integer>("Width").set(800));
    EXPECT_EQ(width, 800);
    EXPECT_EQ(node<Integer>("FrameCount").get(), 0x1'2345'6789);
    EXPECT_EQ(node<String>("DeviceModelName").get(), "Wrist <L>");
    EXPECT_EQ(node<Integer>("TLParamsLocked").get(), 0);
}

TEST_F(ServedXmlTest, CategoryCreatedWhenAbsent)
{
    VirtualRegisters bare{"Bare"};
    load(bare.xml("Bare", "KickCam", {"DeviceControl"}));
    std::vector<std::string> root;
    for (Node const* category : node<Category>("Root").features())
    {
        root.push_back(category->name());
    }
    EXPECT_EQ(root, (std::vector<std::string>{"DeviceControl", "TransportLayerControl"}));
    EXPECT_EQ(node<Category>("TransportLayerControl").features().size(), 15);
}

TEST_F(ServedXmlTest, CollisionRefused)
{
    device.add({.name = "GevSCPD", .kind = FeatureKind::integer, .category = "TransportLayerControl", .get = [] -> result<int64_t> { return 0; }});
    auto served = gev::serve_xml(source(), 0x10000, 9000, false);
    ASSERT_FALSE(served);
    EXPECT_NE(served.error().find("GevSCPD"), std::string::npos) << served.error();
}

TEST_F(ServedXmlTest, UrlNamesTheContent)
{
    auto served = gev::serve_xml(source(), 0x10000, 9000, false);
    ASSERT_TRUE(served);
    EXPECT_EQ(served->url, url);
    EXPECT_TRUE(url.starts_with("Local:kickcam_Wrist__L__")) << url;
    EXPECT_TRUE(url.ends_with(std::format(".xml;10000;{:x}", served->xml.size()))) << url;
    EXPECT_EQ(served->xml.find("VersionGuid=\"00000000-0000-0000-0000-000000000000\""), std::string::npos);
    EXPECT_NE(served->xml.find("StandardNameSpace=\"GEV\""), std::string::npos);

    auto smaller = gev::serve_xml(source(), 0x10000, 1500, false);
    ASSERT_TRUE(smaller);
    EXPECT_NE(smaller->url, url);
    auto extended = gev::serve_xml(source(), 0x10000, 9000, true);
    ASSERT_TRUE(extended);
    EXPECT_NE(extended->url, url);
}

TEST_F(ServedXmlTest, VersionsTheRootElementAtTheAddressGiven)
{
    std::string const zero = "VersionGuid=\"00000000-0000-0000-0000-000000000000\"";
    std::string const comment = std::format("<!-- {} -->", zero);
    std::string xml = source();
    xml.insert(xml.find("<RegisterDescription"), comment + "\n");
    auto served = gev::serve_xml(xml, 0xB000, 9000, false);
    ASSERT_TRUE(served) << served.error();
    EXPECT_NE(served->xml.find(comment), std::string::npos);
    std::size_t const guid = served->xml.find("VersionGuid=\"", served->xml.find("<RegisterDescription"));
    ASSERT_NE(guid, std::string::npos);
    EXPECT_NE(served->xml.substr(guid, zero.size()), zero);
    EXPECT_NE(served->url.find(".xml;b000;"), std::string::npos) << served->url;
}
