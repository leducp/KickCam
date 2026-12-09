#include <gtest/gtest.h>

#include <limits>
#include <thread>

#include "kickcam/Error.h"
#include "kickcam/Readiness.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Device.h"
#include "gev/Bootstrap.h"
#include "gev/Register32.h"
#include "FakeDevice.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::gev;

static_assert(Waitable<gev::Device>);

class DeviceTest : public testing::Test
{
protected:
    void SetUp() override
    {
        open();
    }

    void open()
    {
        auto opened = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
        ASSERT_TRUE(opened) << opened.error().message();
        device = std::move(*opened);
    }

    // Opening uses only READREG. The first READMEM belongs to the port read.
    int reads() const
    {
        return fake.received(gvcp::Command::read_mem);
    }

    FakeDevice fake;
    std::unique_ptr<gev::Device> device;
};

TEST_F(DeviceTest, ReadsAndWritesRegisters)
{
    ASSERT_TRUE(device->take_control(false));
    fake.store32(0xA000, 0x12345678);
    EXPECT_EQ(read32(*device, 0xA000), 0x12345678u);

    std::array<uint8_t, 4> const value{0xCA, 0xFE, 0xBE, 0xEF};
    EXPECT_TRUE(device->write(0xA004, value));
    EXPECT_EQ(fake.load32(0xA004), 0xCAFEBEEFu);

    EXPECT_EQ(reads(), 1);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 1);
}

TEST_F(DeviceTest, SplitsMemoryAccessIntoBlocks)
{
    ASSERT_TRUE(device->take_control(false));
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
    ASSERT_TRUE(device->take_control(false));
    int const before = fake.received(gvcp::Command::write_reg);
    auto const bytes = pattern(12);
    EXPECT_TRUE(device->write(0xC000, bytes));
    EXPECT_EQ(fake.load(0xC000, bytes.size()), bytes);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg) - before, 3);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 0);
}

TEST_F(DeviceTest, ReadsAnyAddressAndSize)
{
    auto const bytes = pattern(16);
    fake.store(0xA000, bytes);
    std::array<uint8_t, 2> two{};
    EXPECT_TRUE(device->read(0xA006, two));
    EXPECT_EQ(two, (std::array<uint8_t, 2>{bytes[6], bytes[7]}));
    std::array<uint8_t, 7> seven{};
    EXPECT_TRUE(device->read(0xA003, seven));
    EXPECT_EQ(std::vector<uint8_t>(seven.begin(), seven.end()), std::vector<uint8_t>(bytes.begin() + 3, bytes.begin() + 10));
}

TEST_F(DeviceTest, ReadsAndWritesBootstrapRegistersWithRegisterCommands)
{
    ASSERT_TRUE(device->take_control(false));
    int const before = fake.received(gvcp::Command::write_reg);
    std::array<uint8_t, 4> word{};
    EXPECT_TRUE(device->read(bootstrap::DEVICE_MODE, word));
    EXPECT_EQ((load<std::endian::big, uint32_t>(word.data())), bootstrap::DEVICE_MODE_BIG_ENDIAN | 0x00000001);
    EXPECT_TRUE(device->write(0x0D08, word));
    EXPECT_EQ(fake.load32(0x0D08), bootstrap::DEVICE_MODE_BIG_ENDIAN | 0x00000001);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg) - before, 1);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 0);

    std::array<uint8_t, bootstrap::NAME_SIZE> name{};
    EXPECT_TRUE(device->read(bootstrap::MANUFACTURER_NAME, name));
    EXPECT_EQ(reads(), 1); // strings go through READMEM
}

TEST_F(DeviceTest, ReadsSchema10RegistersWithRegisterCommands)
{
    device->set_schema_version({1, 0, 1});
    ASSERT_TRUE(device->take_control(false));
    fake.store32(0xA000, 0x12345678);
    EXPECT_EQ(read32(*device, 0xA000), 0x12345678u);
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
    EXPECT_EQ(read32(*device, 0x20000).error(), Errc::invalid_address);
    fake.inject({Fault::status, {}, 0x8007});
    EXPECT_EQ(read32(*device, 0xA000).error(), Errc::busy);
    fake.inject({Fault::status, {}, 0x8FFF});
    EXPECT_EQ(read32(*device, 0xA000).error(), Errc::device_error);
}

TEST_F(DeviceTest, ResendsALostCommand)
{
    fake.store32(0xA000, 7);
    fake.inject({Fault::drop_command});
    EXPECT_EQ(read32(*device, 0xA000), 7u);
    EXPECT_EQ(reads(), 2);
}

TEST_F(DeviceTest, ResendsWhenTheAnswerIsLost)
{
    ASSERT_TRUE(device->take_control(false));
    std::array<uint8_t, 4> const value{0, 0, 0, 9};
    fake.inject({Fault::drop_ack});
    EXPECT_TRUE(device->write(0xA000, value));
    EXPECT_EQ(fake.load32(0xA000), 9u);
    EXPECT_EQ(fake.received(gvcp::Command::write_mem), 2);
    EXPECT_EQ(fake.memory_writes(), 1);
}

TEST_F(DeviceTest, TimesOutAfterTheRetries)
{
    for (int i = 0; i < 3; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    auto const start = steady_clock::now();
    EXPECT_EQ(read32(*device, 0xA000).error(), Errc::timeout);
    EXPECT_GE(steady_clock::now() - start, 3 * LOOPBACK_CONTROL.timeout);
    EXPECT_EQ(reads(), 3);
}

TEST_F(DeviceTest, ResendsForThePendingTimeoutExceptTheHeartbeat)
{
    fake.store32(bootstrap::PENDING_TIMEOUT, 2000);
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 600);
    ASSERT_TRUE(device->take_control(false));
    fake.store32(0xA000, 7);
    for (int i = 0; i < 5; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    EXPECT_EQ(read32(*device, 0xA000), 7u);
    EXPECT_EQ(reads(), 6);

    std::this_thread::sleep_for(250ms);
    for (int i = 0; i < 3; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    EXPECT_EQ(error_of(device->heartbeat()), Errc::timeout);
}

TEST_F(DeviceTest, TakesControlOfADeviceWithoutPendingTimeout)
{
    fake.inject({Fault::delay});
    fake.inject({Fault::status, {}, gvcp::status::INVALID_ADDRESS}); // mandatory only since GigE Vision 2.0
    ASSERT_TRUE(device->take_control(false));
    EXPECT_TRUE(device->has_control());
}

TEST_F(DeviceTest, KeepsThePreviousHeartbeatUntilAHigherTimeoutApplies)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 600);
    ASSERT_TRUE(device->take_control(false));
    ASSERT_TRUE(write32(*device, bootstrap::HEARTBEAT_TIMEOUT, 6000));
    auto const written = steady_clock::now();
    EXPECT_LE(readiness(*device).due, written + 200ms);

    for (int i = 0; i < 10 and readiness(*device).due < written + 1s; ++i)
    {
        std::this_thread::sleep_until(readiness(*device).due);
        ASSERT_TRUE(device->heartbeat());
    }
    EXPECT_GT(readiness(*device).due, written + 2s);
}

TEST_F(DeviceTest, IgnoresADuplicatedAnswer)
{
    fake.store32(0xA000, 1);
    fake.store32(0xA004, 2);
    fake.inject({Fault::duplicate_ack});
    EXPECT_EQ(read32(*device, 0xA000), 1u);
    EXPECT_EQ(read32(*device, 0xA004), 2u);
}

TEST_F(DeviceTest, IgnoresAnAnswerWithAnotherId)
{
    fake.store32(0xA000, 5);
    fake.inject({Fault::wrong_id});
    EXPECT_EQ(read32(*device, 0xA000), 5u);
    EXPECT_EQ(reads(), 1);
}

TEST_F(DeviceTest, IgnoresALateAnswerToAResentCommand)
{
    // The reply must fall between the first retry at 100 ms and timeout at 500 ms.
    auto patient = gev::Device::open(fake.endpoint(), {.timeout = 100ms, .retries = 4});
    ASSERT_TRUE(patient) << patient.error().message();
    device = std::move(*patient);
    fake.store32(0xA000, 1);
    fake.store32(0xA004, 2);
    fake.inject({Fault::delay, 300ms});
    EXPECT_EQ(read32(*device, 0xA000), 1u);
    EXPECT_EQ(read32(*device, 0xA004), 2u);
    EXPECT_GE(reads(), 3);
}

TEST_F(DeviceTest, WaitsAsLongAsAPendingAckAnnounces)
{
    auto patient = gev::Device::open(fake.endpoint(), {.timeout = LOOPBACK_CONTROL.timeout, .retries = 0});
    ASSERT_TRUE(patient) << patient.error().message();
    device = std::move(*patient);
    fake.store32(0xA000, 3);
    fake.inject({Fault::pending_ack, 1s});
    EXPECT_EQ(read32(*device, 0xA000), 3u);
}

TEST_F(DeviceTest, StopsExtendingACommandAtThePendingLimit)
{
    auto limited = gev::Device::open(fake.endpoint(), {.timeout = LOOPBACK_CONTROL.timeout, .retries = 0, .pending_limit = 600ms});
    ASSERT_TRUE(limited) << limited.error().message();
    device = std::move(*limited);
    fake.store32(0xA000, 3);
    fake.inject({Fault::pending_acks, 400ms});
    auto const start = steady_clock::now();
    EXPECT_EQ(error_of(read32(*device, 0xA000)), Errc::timeout);
    EXPECT_LT(steady_clock::now() - start, 900ms);
}

TEST_F(DeviceTest, CapsTheDevicePendingTimeoutAtThePendingLimit)
{
    auto limited = gev::Device::open(fake.endpoint(), {.timeout = LOOPBACK_CONTROL.timeout, .retries = 2, .pending_limit = 1s});
    ASSERT_TRUE(limited) << limited.error().message();
    device = std::move(*limited);
    fake.store32(bootstrap::PENDING_TIMEOUT, 0xFFFFFFFF);
    ASSERT_TRUE(device->take_control(false));
    for (int i = 0; i < 20; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    EXPECT_EQ(error_of(read32(*device, 0xA000)), Errc::timeout);
    EXPECT_LT(reads(), 20);
    device->abandon();
}

TEST_F(DeviceTest, RejectsAMemoryAnswerForAnotherAddress)
{
    std::array<uint8_t, 8> eight{};
    fake.inject({Fault::wrong_address});
    EXPECT_EQ(error_of(device->read(0xA000, eight)), Errc::protocol_error);
}

TEST_F(DeviceTest, RejectsAWriteAnswerThatCountsLess)
{
    ASSERT_TRUE(device->take_control(false));
    std::array<uint8_t, 8> const eight{};
    fake.inject({Fault::short_count});
    EXPECT_EQ(error_of(device->write(0xA000, eight)), Errc::protocol_error);

    fake.store32(bootstrap::GVCP_CAPABILITY, 0);
    open();
    ASSERT_TRUE(device->take_control(false));
    fake.inject({Fault::short_count});
    EXPECT_EQ(error_of(device->write(0xA000, std::span{eight}.first(4))), Errc::protocol_error);
}

TEST(Device, RefusesALittleEndianDevice)
{
    FakeDevice fake;
    fake.store32(bootstrap::DEVICE_MODE, 0x00000001);
    auto device = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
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
    auto device = gev::Device::open(fake.endpoint(), {.timeout = 20ms, .retries = 1});
    ASSERT_FALSE(device);
    EXPECT_EQ(device.error(), Errc::timeout);
}

TEST_F(DeviceTest, TakesAndReleasesControl)
{
    EXPECT_FALSE(device->has_control());
    ASSERT_TRUE(device->take_control(false));
    EXPECT_TRUE(device->has_control());
    EXPECT_EQ(fake.load32(bootstrap::CCP), bootstrap::CCP_CONTROL);

    EXPECT_TRUE(device->release_control());
    EXPECT_FALSE(device->has_control());
    EXPECT_EQ(fake.load32(bootstrap::CCP), 0u);
}

TEST_F(DeviceTest, KeepsControlUntilTheReleaseIsAcknowledged)
{
    ASSERT_TRUE(device->take_control(false));
    fake.inject({Fault::status, {}, gvcp::status::BUSY});
    EXPECT_EQ(error_of(device->release_control()), Errc::busy);
    EXPECT_TRUE(device->has_control());
    EXPECT_NE(fake.load32(bootstrap::CCP), 0u);

    EXPECT_TRUE(device->release_control());
    EXPECT_FALSE(device->has_control());
    EXPECT_EQ(fake.load32(bootstrap::CCP), 0u);
}

TEST_F(DeviceTest, HeartbeatKeepsControlUntilItStops)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 600);
    ASSERT_TRUE(device->take_control(false));
    int const before = fake.received(gvcp::Command::read_reg);
    auto const end = steady_clock::now() + 1300ms;
    while (steady_clock::now() < end)
    {
        ASSERT_TRUE(device->heartbeat());
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_TRUE(device->has_control());
    EXPECT_NE(fake.load32(bootstrap::CCP), 0u);
    EXPECT_GE(fake.received(gvcp::Command::read_reg) - before, 4); // a read every 200 ms, a third of the timeout

    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 100);
    std::this_thread::sleep_for(300ms);
    // The fake checks expiry only after draining its socket.
    auto const deadline = steady_clock::now() + 5s;
    while (fake.load32(bootstrap::CCP) != 0 and steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_EQ(fake.load32(bootstrap::CCP), 0u);
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
    EXPECT_FALSE(device->has_control());
}

TEST_F(DeviceTest, ReadinessIsDueAtEachHeartbeatWhileControlling)
{
    EXPECT_EQ(readiness(*device).due, steady_clock::time_point::max());
    EXPECT_EQ(polled(*device), -1);
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 600);
    ASSERT_TRUE(device->take_control(false));
    int const before = fake.received(gvcp::Command::read_reg);
    std::array<bool, 1> ready{};
    int wakes = 0;
    auto const end = steady_clock::now() + 1300ms;
    while (steady_clock::now() < end)
    {
        std::array const set{readiness(*device)};
        ASSERT_TRUE(wait_any(set, ready, end));
        if (ready[0])
        {
            ++wakes;
            ASSERT_TRUE(device->heartbeat());
        }
    }
    EXPECT_GE(fake.received(gvcp::Command::read_reg) - before, 4); // a read every 200 ms, a third of the timeout
    EXPECT_LE(wakes, 7);
    ASSERT_TRUE(device->release_control());
    EXPECT_EQ(readiness(*device).due, steady_clock::time_point::max());
}

TEST_F(DeviceTest, HeartbeatFollowsANewTimeout)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 3000);
    ASSERT_TRUE(device->take_control(false));
    ASSERT_TRUE(write32(*device, bootstrap::HEARTBEAT_TIMEOUT, 600));
    auto const end = steady_clock::now() + 1500ms;
    while (steady_clock::now() < end)
    {
        ASSERT_TRUE(device->heartbeat());
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_NE(fake.load32(bootstrap::CCP), 0u);
}

TEST_F(DeviceTest, AnAbandonedDeviceGetsNothingMore)
{
    fake.store32(bootstrap::PENDING_TIMEOUT, 500);
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 300);
    ASSERT_TRUE(device->take_control(false));
    std::this_thread::sleep_for(150ms);
    for (int i = 0; i < 3; ++i)
    {
        fake.inject({Fault::drop_command});
    }
    EXPECT_EQ(error_of(device->heartbeat()), Errc::timeout);
    EXPECT_TRUE(device->has_control());
    device->abandon();
    EXPECT_FALSE(device->has_control());
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);

    int const writes = fake.received(gvcp::Command::write_reg);
    auto const start = steady_clock::now();
    device.reset();
    EXPECT_LT(steady_clock::now() - start, LOOPBACK_CONTROL.timeout);
    EXPECT_EQ(fake.received(gvcp::Command::write_reg), writes);
}

TEST_F(DeviceTest, HeartbeatSendsNothingRightAfterACommand)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 60000);
    ASSERT_TRUE(device->take_control(false));
    int const before = fake.received(gvcp::Command::read_reg);
    EXPECT_TRUE(device->heartbeat());
    EXPECT_EQ(fake.received(gvcp::Command::read_reg), before);
}

TEST_F(DeviceTest, HeartbeatNeedsControl)
{
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
}

TEST_F(DeviceTest, NoticesAnExclusiveTakeover)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 300);
    ASSERT_TRUE(device->take_control(false));
    fake.store32(bootstrap::CCP, 0);
    auto other = gev::Device::open(fake.endpoint(), LOOPBACK_CONTROL);
    ASSERT_TRUE(other);
    ASSERT_TRUE((*other)->take_control(true));
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
    EXPECT_FALSE(device->has_control());
}

TEST_F(DeviceTest, TakesControlAgainAfterLosingIt)
{
    fake.store32(bootstrap::HEARTBEAT_TIMEOUT, 300);
    ASSERT_TRUE(device->take_control(false));
    ASSERT_TRUE(device->take_control(true));
    EXPECT_EQ(fake.load32(bootstrap::CCP), bootstrap::CCP_EXCLUSIVE);
    fake.store32(bootstrap::CCP, 0);
    std::this_thread::sleep_for(150ms);
    EXPECT_EQ(error_of(device->heartbeat()), Errc::access_denied);
    ASSERT_FALSE(device->has_control());
    EXPECT_TRUE(device->take_control(false));
    EXPECT_TRUE(device->has_control());
    EXPECT_NE(fake.load32(bootstrap::CCP), 0u);
}

TEST_F(DeviceTest, ReleasesControlWhenDestroyed)
{
    ASSERT_TRUE(device->take_control(false));
    device.reset();
    EXPECT_EQ(fake.load32(bootstrap::CCP), 0u);
}
