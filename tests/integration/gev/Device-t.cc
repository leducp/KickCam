#include <gtest/gtest.h>

#include <limits>
#include <numeric>
#include <thread>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "gev/Bootstrap.h"
#include "FakeDevice.h"

using namespace kickcam;
using namespace kickcam::gev;

namespace
{
    std::error_code error_of(result<void> const& done)
    {
        if (done)
        {
            return {};
        }
        return done.error();
    }

    std::vector<uint8_t> pattern(std::size_t size)
    {
        std::vector<uint8_t> bytes(size);
        std::iota(bytes.begin(), bytes.end(), uint8_t{1});
        return bytes;
    }
}

class DeviceTest : public testing::Test
{
protected:
    void SetUp() override
    {
        open();
    }

    void open()
    {
        auto opened = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
        ASSERT_TRUE(opened) << opened.error().message();
        device = std::move(*opened);
    }

    // Port reads go through READMEM; opening the device uses READREG only.
    int reads() const
    {
        return fake.received(gvcp::Command::read_mem);
    }

    result<uint32_t> read32(uint32_t address)
    {
        std::array<uint8_t, 4> bytes;
        auto done = device->read(address, bytes);
        if (not done)
        {
            return std::unexpected(done.error());
        }
        return load<std::endian::big, uint32_t>(bytes.data());
    }

    FakeDevice fake;
    std::unique_ptr<Device> device;
};

TEST_F(DeviceTest, ReadsAndWritesRegisters)
{
    fake.store32(0xA000, 0x12345678);
    EXPECT_EQ(read32(0xA000), 0x12345678u);

    std::array<uint8_t, 4> const value{0xCA, 0xFE, 0xBE, 0xEF};
    EXPECT_TRUE(device->write(0xA004, value));
    EXPECT_EQ(fake.load32(0xA004), 0xCAFEBEEFu);

    EXPECT_EQ(reads(), 1);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 1);
}

TEST_F(DeviceTest, SplitsMemoryAccessIntoBlocks)
{
    auto const bytes = pattern(1300);
    fake.store(0xB000, bytes);
    std::vector<uint8_t> read(bytes.size());
    EXPECT_TRUE(device->read(0xB000, read));
    EXPECT_EQ(read, bytes);
    EXPECT_EQ(fake.received(gvcp::Command::read_mem), 3);

    EXPECT_TRUE(device->write(0xC000, bytes));
    EXPECT_EQ(fake.load(0xC000, bytes.size()), bytes);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 3);
}

TEST_F(DeviceTest, WritesRegisterByRegisterWithoutWriteMemory)
{
    fake.store32(bootstrap::GVCP_CAPABILITY, 0);
    open();
    auto const bytes = pattern(12);
    EXPECT_TRUE(device->write(0xC000, bytes));
    EXPECT_EQ(fake.load(0xC000, bytes.size()), bytes);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), 3);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 0);
}

TEST_F(DeviceTest, ReadsAnyAddressAndSize)
{
    auto const bytes = pattern(16);
    fake.store(0xA000, bytes);
    std::array<uint8_t, 2> two{};
    EXPECT_TRUE(device->read(0xA006, two));
    EXPECT_EQ(two, (std::array<uint8_t, 2>{7, 8}));
    std::array<uint8_t, 7> seven{};
    EXPECT_TRUE(device->read(0xA003, seven));
    EXPECT_EQ(std::vector<uint8_t>(seven.begin(), seven.end()), std::vector<uint8_t>(bytes.begin() + 3, bytes.begin() + 10));
}

TEST_F(DeviceTest, ReadsAndWritesBootstrapRegistersWithRegisterCommands)
{
    std::array<uint8_t, 4> word{};
    EXPECT_TRUE(device->read(bootstrap::DEVICE_MODE, word));
    EXPECT_EQ((load<std::endian::big, uint32_t>(word.data())), bootstrap::DEVICE_MODE_BIG_ENDIAN | 0x00000001);
    EXPECT_TRUE(device->write(0x0D08, word));
    EXPECT_EQ(fake.load32(0x0D08), bootstrap::DEVICE_MODE_BIG_ENDIAN | 0x00000001);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), 1);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 0);

    std::array<uint8_t, bootstrap::NAME_SIZE> name{};
    EXPECT_TRUE(device->read(bootstrap::MANUFACTURER_NAME, name));
    EXPECT_EQ(reads(), 1); // strings go through READMEM
}

TEST_F(DeviceTest, ReadsSchema10RegistersWithRegisterCommands)
{
    device->set_schema_version({1, 0, 1});
    fake.store32(0xA000, 0x12345678);
    EXPECT_EQ(read32(0xA000), 0x12345678u);
    std::array<uint8_t, 4> const value{0xCA, 0xFE, 0xBE, 0xEF};
    EXPECT_TRUE(device->write(0xA004, value));
    EXPECT_EQ(fake.load32(0xA004), 0xCAFEBEEFu);
    EXPECT_EQ(reads(), 0);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 0);

    std::array<uint8_t, 8> eight{};
    EXPECT_TRUE(device->read(0xA000, eight));
    EXPECT_EQ(reads(), 1); // registers longer than 4 bytes still go through READMEM
}

TEST_F(DeviceTest, RejectsUnalignedWritesWithoutAsking)
{
    std::array<uint8_t, 4> four{};
    std::array<uint8_t, 6> six{};
    EXPECT_EQ(error_of(device->write(0xA001, four)), Errc::bad_alignment);
    EXPECT_EQ(error_of(device->write(0xA000, six)), Errc::bad_alignment);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), 0);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 0);
}

TEST_F(DeviceTest, RejectsAddressesBeyond32Bits)
{
    std::array<uint8_t, 8> eight{};
    EXPECT_EQ(error_of(device->read(0xFFFFFFFC, eight)), Errc::invalid_address);
    EXPECT_EQ(error_of(device->read(uint64_t{1} << 32, std::span{eight}.first(4))), Errc::invalid_address);
    EXPECT_EQ(error_of(device->read(std::numeric_limits<uint64_t>::max() - 3, eight)), Errc::invalid_address);
}

TEST_F(DeviceTest, ReportsDeviceStatus)
{
    EXPECT_EQ(read32(0x20000).error(), Errc::invalid_address);
    fake.inject({Fault::status, {}, 0x8007});
    EXPECT_EQ(read32(0xA000).error(), Errc::busy);
    fake.inject({Fault::status, {}, 0x8FFF});
    EXPECT_EQ(read32(0xA000).error(), Errc::device_error);
}

TEST_F(DeviceTest, ResendsALostCommand)
{
    fake.store32(0xA000, 7);
    fake.inject({Fault::drop_command});
    EXPECT_EQ(read32(0xA000), 7u);
    EXPECT_EQ(reads(), 2);
}

TEST_F(DeviceTest, ResendsWhenTheAnswerIsLost)
{
    std::array<uint8_t, 4> const value{0, 0, 0, 9};
    fake.inject({Fault::drop_ack});
    EXPECT_TRUE(device->write(0xA000, value));
    EXPECT_EQ(fake.load32(0xA000), 9u);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 2);
    EXPECT_EQ(fake.executed(gvcp::Command::write_mem), 1);
}

TEST_F(DeviceTest, TimesOutAfterTheRetries)
{
    for (int i = 0; i < 3; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    auto const start = steady_clock::now();
    EXPECT_EQ(read32(0xA000).error(), Errc::timeout);
    EXPECT_GE(steady_clock::now() - start, 150ms);
    EXPECT_EQ(reads(), 3);
}

TEST_F(DeviceTest, IgnoresADuplicatedAnswer)
{
    fake.store32(0xA000, 1);
    fake.store32(0xA004, 2);
    fake.inject({Fault::duplicate_ack});
    EXPECT_EQ(read32(0xA000), 1u);
    EXPECT_EQ(read32(0xA004), 2u);
}

TEST_F(DeviceTest, IgnoresAnAnswerWithAnotherId)
{
    fake.store32(0xA000, 5);
    fake.inject({Fault::wrong_id});
    EXPECT_EQ(read32(0xA000), 5u);
    EXPECT_EQ(reads(), 1);
}

TEST_F(DeviceTest, IgnoresALateAnswerToAResentCommand)
{
    // The late answer lands between the first resend (200 ms) and the second (400 ms), with room for a loaded host.
    auto patient = Device::open(fake.endpoint(), {.timeout = 200ms, .retries = 2});
    ASSERT_TRUE(patient) << patient.error().message();
    device = std::move(*patient);
    fake.store32(0xA000, 1);
    fake.store32(0xA004, 2);
    fake.inject({Fault::delay, 300ms});
    EXPECT_EQ(read32(0xA000), 1u);
    EXPECT_EQ(read32(0xA004), 2u);
    EXPECT_EQ(reads(), 3); // 0xA000 twice, 0xA004
}

TEST_F(DeviceTest, WaitsAsLongAsAPendingAckAnnounces)
{
    fake.store32(0xA000, 3);
    fake.inject({Fault::pending_ack, 300ms});
    EXPECT_EQ(read32(0xA000), 3u);
    EXPECT_EQ(reads(), 1);
}

TEST_F(DeviceTest, RejectsAMemoryAnswerForAnotherAddress)
{
    std::array<uint8_t, 8> eight{};
    fake.inject({Fault::wrong_address});
    EXPECT_EQ(error_of(device->read(0xA000, eight)), Errc::protocol_error);
}

TEST_F(DeviceTest, RejectsAWriteAnswerThatCountsLess)
{
    std::array<uint8_t, 8> const eight{};
    fake.inject({Fault::short_count});
    EXPECT_EQ(error_of(device->write(0xA000, eight)), Errc::protocol_error);

    fake.store32(bootstrap::GVCP_CAPABILITY, 0);
    open();
    fake.inject({Fault::short_count});
    EXPECT_EQ(error_of(device->write(0xA000, std::span{eight}.first(4))), Errc::protocol_error);
}

TEST(Device, RefusesALittleEndianDevice)
{
    FakeDevice fake;
    fake.store32(bootstrap::DEVICE_MODE, 0x00000001);
    auto device = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
    ASSERT_FALSE(device);
    EXPECT_EQ(device.error(), Errc::not_implemented);
}

TEST(Device, OpenFailsWhenNoDeviceAnswers)
{
    FakeDevice fake;
    for (int i = 0; i < 2; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    auto device = Device::open(fake.endpoint(), {.timeout = 20ms, .retries = 1});
    ASSERT_FALSE(device);
    EXPECT_EQ(device.error(), Errc::timeout);
}

TEST_F(DeviceTest, TakesAndReleasesControl)
{
    EXPECT_FALSE(device->has_control());
    ASSERT_TRUE(device->take_control(false));
    EXPECT_TRUE(device->has_control());
    EXPECT_TRUE(fake.controller());
    EXPECT_EQ(fake.load32(bootstrap::CCP), bootstrap::CCP_CONTROL);

    EXPECT_TRUE(device->release_control());
    EXPECT_FALSE(device->has_control());
    EXPECT_FALSE(fake.controller());
}

TEST_F(DeviceTest, KeepsControlUntilTheReleaseIsAcknowledged)
{
    ASSERT_TRUE(device->take_control(false));
    fake.inject({Fault::status, {}, gvcp::status::BUSY});
    EXPECT_EQ(error_of(device->release_control()), Errc::busy);
    EXPECT_TRUE(device->has_control());
    EXPECT_TRUE(fake.controller());

    EXPECT_TRUE(device->release_control());
    EXPECT_FALSE(device->has_control());
    EXPECT_FALSE(fake.controller());
}

TEST_F(DeviceTest, ControlKeepsOtherApplicationsFromWriting)
{
    ASSERT_TRUE(device->take_control(false));
    auto other = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
    ASSERT_TRUE(other);
    EXPECT_EQ(error_of((*other)->take_control(false)), Errc::access_denied);
    std::array<uint8_t, 4> value{};
    EXPECT_TRUE((*other)->read(0xA000, value));
    EXPECT_EQ(error_of((*other)->write(0xA000, value)), Errc::access_denied);

    EXPECT_TRUE(device->release_control());
    EXPECT_TRUE((*other)->take_control(false));
}

TEST_F(DeviceTest, ExclusiveControlKeepsOtherApplicationsFromReading)
{
    ASSERT_TRUE(device->take_control(true));
    auto other = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error(), Errc::access_denied);
}

TEST_F(DeviceTest, HeartbeatKeepsControl)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 600);
    ASSERT_TRUE(device->take_control(false));
    auto const end = steady_clock::now() + 1500ms;
    while (steady_clock::now() < end)
    {
        ASSERT_TRUE(device->heartbeat());
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_TRUE(device->has_control());
    EXPECT_TRUE(fake.controller());
    EXPECT_GE(fake.received(gvcp::Command::read_reg), 5);
}

TEST_F(DeviceTest, HeartbeatFollowsANewTimeout)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 3000);
    ASSERT_TRUE(device->take_control(false));
    std::array<uint8_t, 4> timeout;
    store<std::endian::big, uint32_t>(timeout.data(), 600);
    ASSERT_TRUE(device->write(bootstrap::HEARTBEAT_TIMEOUT, timeout));
    auto const end = steady_clock::now() + 1500ms;
    while (steady_clock::now() < end)
    {
        ASSERT_TRUE(device->heartbeat());
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_TRUE(fake.controller());
}

TEST_F(DeviceTest, HeartbeatSendsNothingRightAfterACommand)
{
    ASSERT_TRUE(device->take_control(false));
    int const before = fake.received(gvcp::Command::read_reg);
    EXPECT_TRUE(device->heartbeat());
    EXPECT_EQ(fake.received(gvcp::Command::read_reg), before);
}

TEST_F(DeviceTest, HeartbeatNeedsControl)
{
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
}

TEST_F(DeviceTest, DeviceDropsControlWithoutHeartbeat)
{
    ASSERT_TRUE(device->take_control(false));
    std::this_thread::sleep_for(500ms); // past the fake's 300 ms heartbeat timeout
    EXPECT_FALSE(fake.controller());
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
    EXPECT_FALSE(device->has_control());
}

TEST_F(DeviceTest, NoticesAnExclusiveTakeover)
{
    ASSERT_TRUE(device->take_control(false));
    fake.revoke_control();
    auto other = Device::open(fake.endpoint(), {.timeout = 50ms, .retries = 2});
    ASSERT_TRUE(other);
    ASSERT_TRUE((*other)->take_control(true));
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
    EXPECT_FALSE(device->has_control());
}

TEST_F(DeviceTest, TakesControlAgainAfterLosingIt)
{
    ASSERT_TRUE(device->take_control(false));
    ASSERT_TRUE(device->take_control(true));
    EXPECT_EQ(fake.load32(bootstrap::CCP), bootstrap::CCP_EXCLUSIVE);
    fake.revoke_control();
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
    ASSERT_FALSE(device->has_control());
    EXPECT_TRUE(device->take_control(false));
    EXPECT_TRUE(device->has_control());
    EXPECT_TRUE(fake.controller());
}

TEST_F(DeviceTest, ReleasesControlWhenDestroyed)
{
    ASSERT_TRUE(device->take_control(false));
    device.reset();
    EXPECT_FALSE(fake.controller());
}
