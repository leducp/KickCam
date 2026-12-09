#include <gtest/gtest.h>

#include <array>
#include <memory>
#include <type_traits>

#include "common/helpers.h"
#include "kickcam/VirtualRegisters.h"
#include "kickcam/bytes.h"
#include "kickcam/genapi/NodeMap.h"

using namespace kickcam;
using namespace kickcam::genapi;

static_assert(not std::is_copy_assignable_v<VirtualRegisters>);

namespace
{
    class VirtualRegistersTest : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto value = [](int64_t& at) { return [&at]() -> result<int64_t> { return at; }; };
            auto store = [](int64_t& at) { return [&at](int64_t set) -> result<void> { at = set; return {}; }; };
            device.add_params_lock([this] { return acquiring != 0; });
            device.add({.name = "Width", .kind = FeatureKind::integer, .category = "ImageFormatControl", .stream_locked = true,
                        .min = "16", .p_max = "WidthMax", .inc = "4", .get = value(width), .set = store(width)});
            device.add({.name = "WidthMax", .kind = FeatureKind::integer, .access = Access::RO, .get = value(width_max)});
            device.add({.name = "PixelFormat", .kind = FeatureKind::enumeration, .category = "ImageFormatControl", .stream_locked = true,
                        .entries = {{"Mono8", 1}, {"Mono16", 2, "16 bits", "Test_Mono16Available"}},
                        .get = value(format), .set = store(format)});
            device.add({.name = "Test_Mono16Available", .kind = FeatureKind::integer, .access = Access::RO, .get = value(mono16)});
            device.add({.name = "OffsetX", .kind = FeatureKind::integer, .category = "ImageFormatControl", .is_signed = true,
                        .min = "-8", .max = "8", .get = value(offset), .set = store(offset)});
            device.add({.name = "ExposureTime", .kind = FeatureKind::floating, .category = "AcquisitionControl", .min = "10",
                        .max = "1000.5", .unit = "us", .get_float = [this]() -> result<double> { return exposure; },
                        .set_float = [this](double set) -> result<void> { exposure = set; return {}; }});
            device.add({.name = "Gain", .kind = FeatureKind::integer, .category = "AnalogControl", .min = "0", .max = "240", .unit = "dB",
                        .formula_to = "ROUND(FROM * 10)", .formula_from = "TO / 10", .get = value(gain), .set = store(gain)});
            device.add({.name = "LaserPower", .kind = FeatureKind::integer, .category = "AnalogControl", .visibility = FeatureVisibility::expert, .custom = true,
                        .locked = [this]() -> result<bool> { return emitter == 0; }, .get = value(laser), .set = store(laser)});
            device.add({.name = "EmitterEnable", .kind = FeatureKind::boolean, .category = "AnalogControl", .get = value(emitter),
                        .set = store(emitter)});
            device.add({.name = "TemperatureSelector", .kind = FeatureKind::enumeration, .category = "DeviceControl",
                        .entries = {{"Main", 0}, {"Aux", 1}}, .selected = {"Temperature"}, .get = value(sensor),
                        .set = store(sensor)});
            device.add({.name = "Temperature", .kind = FeatureKind::floating, .category = "DeviceControl", .access = Access::RO,
                        .unit = "C", .get_float = [this]() -> result<double> { return 30.0 + static_cast<double>(sensor); }});
            device.add({.name = "DeviceModelName", .kind = FeatureKind::string, .category = "DeviceControl", .access = Access::RO,
                        .constant = "Synthetic <&> Co"});
            device.add({.name = "AcquisitionStart", .kind = FeatureKind::command, .category = "AcquisitionControl", .access = Access::WO,
                        .set = store(started)});
            device.add({.name = "Broken", .kind = FeatureKind::integer,
                        .get = []() -> result<int64_t> { return make_unexpected(Errc::device_error); },
                        .set = [](int64_t) -> result<void> { return make_unexpected(Errc::busy); }});

            auto parsed = NodeMap::parse(xml(), device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map = std::make_unique<NodeMap>(std::move(*parsed));
        }

        std::string xml() const
        {
            return device.xml("Synthetic 2000", "KickCam", {"DeviceControl", "Empty", "ImageFormatControl", "AcquisitionControl",
                                                            "AnalogControl", "TransportLayerControl", "Scan3dControl", "TestControl"});
        }

        template<typename T>
        T& node(std::string_view name)
        {
            T* found = map->get<T>(name);
            EXPECT_NE(found, nullptr) << name;
            return *found;
        }

        result<void> write32(std::string_view name, uint32_t value, uint64_t offset = 0)
        {
            std::array<uint8_t, 4> data{};
            store<std::endian::little>(data.data(), value);
            return device.write(device.address(name) + offset, data);
        }

        int64_t acquiring{0};
        int64_t width{640};
        int64_t width_max{1280};
        int64_t format{1};
        int64_t mono16{1};
        int64_t offset{0};
        double exposure{100.0};
        int64_t gain{125};
        int64_t laser{150};
        int64_t emitter{1};
        int64_t sensor{0};
        int64_t started{0};
        VirtualRegisters device{"Test"};
        std::unique_ptr<NodeMap> map;
    };
}

TEST_F(VirtualRegistersTest, EveryFeatureReads)
{
    Reads const reads = read_all(*map);
    EXPECT_TRUE(reads.failed.empty()) << testing::PrintToString(reads.failed);
    EXPECT_EQ(reads.count, 16);
    std::vector<std::string> root;
    for (Node const* category : node<Category>("Root").features())
    {
        root.push_back(category->name());
    }
    EXPECT_EQ(root, (std::vector<std::string>{"DeviceControl", "ImageFormatControl", "AcquisitionControl", "AnalogControl",
                                              "TransportLayerControl"}));
}

TEST_F(VirtualRegistersTest, EveryKindReadsAndWrites)
{
    EXPECT_TRUE(node<Integer>("Width").set(800));
    EXPECT_EQ(width, 800);
    EXPECT_TRUE(node<Integer>("OffsetX").set(-5));
    EXPECT_EQ(offset, -5);
    EXPECT_EQ(node<Integer>("OffsetX").get(), -5);
    EXPECT_TRUE(node<Float>("ExposureTime").set(250.5));
    EXPECT_EQ(exposure, 250.5);
    EXPECT_EQ(node<Float>("Gain").get(), 12.5);
    EXPECT_TRUE(node<Float>("Gain").set(3.0));
    EXPECT_EQ(gain, 30);
    EXPECT_TRUE(node<Boolean>("EmitterEnable").set(false));
    EXPECT_EQ(emitter, 0);
    EXPECT_TRUE(node<Enumeration>("PixelFormat").set("Mono16"));
    EXPECT_EQ(format, 2);
    EXPECT_TRUE(node<Enumeration>("TemperatureSelector").set("Aux"));
    EXPECT_EQ(node<Float>("Temperature").get(), 31.0);
    EXPECT_TRUE(node<Command>("AcquisitionStart").execute());
    EXPECT_EQ(started, 1);
    EXPECT_EQ(node<String>("DeviceModelName").get(), "Synthetic <&> Co");
    EXPECT_EQ(error_of(node<String>("DeviceModelName").set("Other")), Errc::not_writable);
    EXPECT_NE(xml().find("<pSelected>Temperature</pSelected>"), std::string::npos);
}

TEST_F(VirtualRegistersTest, BoundsByValueAndByFeature)
{
    Integer& feature = node<Integer>("Width");
    EXPECT_EQ(feature.min(), 16);
    EXPECT_EQ(feature.max(), 1280);
    EXPECT_EQ(feature.inc(), 4);
    width_max = 1920;
    EXPECT_EQ(feature.max(), 1920);
    EXPECT_EQ(error_of(feature.set(1922)), Errc::out_of_range);
    EXPECT_EQ(node<Float>("ExposureTime").max(), 1000.5);
    EXPECT_EQ(node<Float>("Gain").max(), 24.0);
}

TEST_F(VirtualRegistersTest, EntryAvailability)
{
    auto entries = node<Enumeration>("PixelFormat").entries();
    ASSERT_EQ(entries.size(), 2);
    EXPECT_EQ(entries[1]->access(), Access::RW);
    mono16 = 0;
    EXPECT_EQ(entries[1]->access(), Access::NA);
    EXPECT_EQ(error_of(node<Enumeration>("PixelFormat").set("Mono16")), Errc::not_available);
}

TEST_F(VirtualRegistersTest, StreamLock)
{
    acquiring = 1;
    EXPECT_EQ(node<Integer>("Width").access(), Access::RO);
    EXPECT_EQ(error_of(node<Integer>("Width").set(800)), Errc::locked);
    EXPECT_EQ(error_of(write32("Width", 800)), Errc::locked);
    EXPECT_EQ(error_of(write32("PixelFormat", 2)), Errc::locked);
    EXPECT_EQ(width, 640);
    EXPECT_TRUE(node<Float>("Gain").set(3.0));
}

TEST_F(VirtualRegistersTest, DynamicLock)
{
    EXPECT_TRUE(write32("LaserPower", 100));
    EXPECT_EQ(node<Integer>("Test_LaserPowerLocked").get(), 0);
    emitter = 0;
    EXPECT_EQ(node<Integer>("Test_LaserPowerLocked").get(), 1);
    EXPECT_EQ(node<Integer>("LaserPower").access(), Access::RO);
    EXPECT_EQ(error_of(node<Integer>("LaserPower").set(200)), Errc::locked);
    EXPECT_EQ(error_of(write32("LaserPower", 200)), Errc::locked);
    EXPECT_EQ(laser, 100);
    EXPECT_EQ(error_of(write32("LaserPower", 0, 8)), Errc::not_writable);
}

TEST_F(VirtualRegistersTest, ExactAccessesOnly)
{
    for (std::string_view name : {"TLParamsLocked", "Width", "WidthMax", "PixelFormat"})
    {
        EXPECT_EQ(device.address(name) % 16, 0);
        EXPECT_GE(device.address(name), 0x1000'0000);
        EXPECT_LT(device.address(name), 0x1001'0000);
    }
    EXPECT_EQ(device.address("Width"), 0x1000'0000 + 6 * 16);
    std::array<uint8_t, 8> eight{};
    std::array<uint8_t, 4> four{};
    EXPECT_EQ(error_of(device.read(device.address("Width"), eight)), Errc::invalid_address);
    EXPECT_EQ(error_of(device.read(device.address("Width") + 4, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(device.read(device.address("Width") + 8, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(device.read(device.address("DeviceModelName"), four)), Errc::invalid_address);
    EXPECT_EQ(error_of(device.read(0xFFF0, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(device.read(6 * 16, four)), Errc::invalid_address);
    EXPECT_EQ(error_of(device.read(0x1000'FFF0, four)), Errc::invalid_address);
    EXPECT_TRUE(device.read(device.address("ExposureTime"), eight));
    EXPECT_EQ(std::bit_cast<double>(load<std::endian::little>(eight)), 100.0);
}

TEST_F(VirtualRegistersTest, ErrorMapping)
{
    std::array<uint8_t, 4> data{};
    EXPECT_EQ(error_of(device.read(device.address("Broken"), data)), Errc::device_error);
    EXPECT_EQ(error_of(write32("Broken", 1)), Errc::busy);
    EXPECT_EQ(error_of(device.read(device.address("AcquisitionStart"), data)), Errc::not_readable);
    EXPECT_EQ(error_of(write32("WidthMax", 1)), Errc::not_writable);
}

TEST_F(VirtualRegistersTest, HostLocksTheParameters)
{
    Integer& locked = node<Integer>("TLParamsLocked");
    EXPECT_TRUE(locked.set(1));
    EXPECT_EQ(locked.get(), 1);
    EXPECT_EQ(error_of(node<Integer>("Width").set(800)), Errc::locked);
    acquiring = 1;
    EXPECT_TRUE(locked.set(0));
    EXPECT_EQ(locked.get(), 1);
    acquiring = 0;
    EXPECT_EQ(locked.get(), 0);
    EXPECT_TRUE(node<Integer>("Width").set(800));
}

TEST_F(VirtualRegistersTest, SfncDeviceFeatures)
{
    EXPECT_EQ(node<Integer>("DeviceSFNCVersionMajor").get(), 2);
    EXPECT_EQ(node<Integer>("DeviceSFNCVersionMinor").get(), 8);
    EXPECT_EQ(node<Integer>("DeviceSFNCVersionSubMinor").get(), 0);
    EXPECT_EQ(node<Integer>("DeviceSFNCVersionMajor").access(), Access::RO);
    EXPECT_EQ(node<Enumeration>("DeviceTLType").get(), "Custom");
    EXPECT_EQ(node<Enumeration>("DeviceScanType").get(), "Areascan");
    device.add({.name = "Scan3dBaseline", .kind = FeatureKind::floating, .category = "Scan3dControl", .access = Access::RO, .constant = "0.05"});
    EXPECT_EQ(node<Enumeration>("DeviceScanType").get(), "Areascan3D");
}

TEST_F(VirtualRegistersTest, XmlFollowsTheSchema)
{
    device.add({.name = "Test_Mode", .kind = FeatureKind::integer, .category = "TestControl", .custom = true,
                .get = []() -> result<int64_t> { return 0; }});
    device.add({.name = "AcquisitionFrameCount", .kind = FeatureKind::integer, .category = "AcquisitionControl",
                .get = []() -> result<int64_t> { return 1; }});
    std::string const text = xml();
    EXPECT_NE(text.find("ModelName=\"Synthetic2000\" VendorName=\"KickCam\""), std::string::npos);
    EXPECT_NE(text.find("<Category Name=\"Root\" NameSpace=\"Standard\">"), std::string::npos);
    EXPECT_NE(text.find("<Category Name=\"AnalogControl\" NameSpace=\"Standard\">"), std::string::npos);
    EXPECT_NE(text.find("<Category Name=\"TestControl\">"), std::string::npos);
    EXPECT_NE(text.find("<Port Name=\"Device\" NameSpace=\"Standard\"/>"), std::string::npos);
    EXPECT_NE(text.find("<Integer Name=\"Width\" NameSpace=\"Standard\">"), std::string::npos);
    EXPECT_NE(text.find("<Integer Name=\"LaserPower\">\n        <Visibility>Expert</Visibility>\n        <pIsLocked>"), std::string::npos);
    EXPECT_NE(text.find("<IntReg Name=\"Test_Mode\">"), std::string::npos);
    EXPECT_NE(text.find("<IntReg Name=\"AcquisitionFrameCount\" NameSpace=\"Standard\">"), std::string::npos);
    EXPECT_NE(text.find("<IntReg Name=\"WidthMax\">"), std::string::npos);
    EXPECT_NE(text.find("<IntReg Name=\"Test_WidthReg\">"), std::string::npos);
    EXPECT_NE(text.find("<Visibility>Invisible</Visibility>"), std::string::npos);
    EXPECT_EQ(text.find("<Visibility>Beginner</Visibility>"), std::string::npos);
    EXPECT_NE(text.find("<pValue>Test_TemperatureSelectorReg</pValue>\n        <pSelected>Temperature</pSelected>"), std::string::npos);
}

namespace
{
    // Acquiring from the first start, which answers busy twice.
    class SteppedAcquisition final : public VirtualRegisters::Acquisition
    {
    public:
        result<void> start() override
        {
            ++starts;
            if (starts < 3)
            {
                return make_unexpected(Errc::busy);
            }
            return {};
        }

        result<void> stop() override
        {
            return {};
        }

        bool acquiring() const override
        {
            return starts > 0;
        }

        int starts{0};
    };
}

TEST(VirtualRegistersAcquisition, AcquisitionStartResumesABusyStartUntilAStop)
{
    VirtualRegisters device{"Test"};
    device.add_acquisition();
    SteppedAcquisition acquisition;
    device.attach(&acquisition);
    std::array<uint8_t, 4> const one{1, 0, 0, 0};
    uint64_t const start = device.address("AcquisitionStart");
    EXPECT_EQ(error_of(device.write(start, one)), Errc::busy);
    EXPECT_EQ(error_of(device.write(start, one)), Errc::busy);
    EXPECT_TRUE(device.write(start, one));
    EXPECT_TRUE(device.write(start, one));
    EXPECT_EQ(acquisition.starts, 3);

    acquisition.starts = 0;
    EXPECT_EQ(error_of(device.write(start, one)), Errc::busy);
    EXPECT_TRUE(device.write(device.address("AcquisitionStop"), one));
    EXPECT_TRUE(device.write(start, one));
    EXPECT_EQ(acquisition.starts, 1);
}

TEST(VirtualRegistersWriteOnly, ReadsFailWithoutAskingTheGetter)
{
    VirtualRegisters device{"Test"};
    int reads = 0;
    device.add({.name = "Trigger", .kind = FeatureKind::integer, .category = "AcquisitionControl", .access = Access::WO,
                .locked = []() -> result<bool> { return false; },
                .get = [&]() -> result<int64_t> { ++reads; return 0; },
                .set = [](int64_t) -> result<void> { return {}; }});
    std::array<uint8_t, 4> data{};
    EXPECT_EQ(error_of(device.read(device.address("Trigger"), data)), Errc::not_readable);
    EXPECT_EQ(reads, 0);
    EXPECT_TRUE(device.read(device.address("Trigger") + 8, data));
}

TEST(VirtualRegistersSigned, ShortRegistersSignExtend)
{
    VirtualRegisters device{"Test"};
    int64_t written = 0;
    auto store = [&](int64_t value) -> result<void> { written = value; return {}; };
    device.add({.name = "Short", .kind = FeatureKind::integer, .length = 2, .is_signed = true, .set = store});
    device.add({.name = "Byte", .kind = FeatureKind::integer, .length = 1, .is_signed = true, .set = store});
    device.add({.name = "Unsigned", .kind = FeatureKind::integer, .length = 2, .set = store});

    EXPECT_TRUE(device.write(device.address("Short"), std::array<uint8_t, 2>{0xFF, 0xFF}));
    EXPECT_EQ(written, -1);
    EXPECT_TRUE(device.write(device.address("Short"), std::array<uint8_t, 2>{0xFF, 0x7F}));
    EXPECT_EQ(written, 0x7FFF);
    EXPECT_TRUE(device.write(device.address("Byte"), std::array<uint8_t, 1>{0x80}));
    EXPECT_EQ(written, -128);
    EXPECT_TRUE(device.write(device.address("Unsigned"), std::array<uint8_t, 2>{0xFF, 0xFF}));
    EXPECT_EQ(written, 0xFFFF);
}

TEST(VirtualRegistersAdd, RefusesUnsupportedAccessAndLength)
{
    VirtualRegisters device{"Test"};
    EXPECT_DEBUG_DEATH(device.add({.name = "Hidden", .kind = FeatureKind::integer, .access = Access::NA}), "");
    EXPECT_DEBUG_DEATH(device.add({.name = "Absent", .kind = FeatureKind::integer, .access = Access::NI}), "");
    EXPECT_DEBUG_DEATH(device.add({.name = "Odd", .kind = FeatureKind::integer, .length = 3}), "");
}
