#include <gtest/gtest.h>

#include <cstring>
#include <optional>
#include <string>

#include "kickcam/Requests.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/NodeMap.h"
#include "MemoryPort.h"
#include "common/allocations.h"
#include "genapi/helpers.h"

using namespace kickcam;

template<typename T>
concept settable = requires(Request& request, T value, steady_clock::time_point deadline) {
    request.set(value, deadline);
};
static_assert(settable<int64_t> and settable<double> and settable<bool>);
static_assert(not settable<int> and not settable<float>, "a literal names its type: set<int64_t>(640, deadline)");

namespace
{
    class BusyDevice final : public Device
    {
    public:
        result<void> read(uint64_t address, std::span<uint8_t> data) override
        {
            return memory.read(address, data);
        }

        result<void> write(uint64_t address, std::span<uint8_t const> data) override
        {
            ++write_attempts;
            if (busy > 0)
            {
                --busy;
                return make_unexpected(Errc::busy);
            }
            return memory.write(address, data);
        }

        result<std::string> xml() override
        {
            return make_unexpected(Errc::not_implemented);
        }

        steady_clock::time_point ready_at() const override
        {
            return ready;
        }

        genapi::MemoryPort memory;
        int busy{0};
        int write_attempts{0};
        steady_clock::time_point ready{steady_clock::time_point::min()};
    };

    constexpr steady_clock::time_point T0{1h};
    constexpr auto MIN = steady_clock::time_point::min();
    constexpr auto MAX = steady_clock::time_point::max();

    class RequestQueue : public testing::Test
    {
    protected:
        void SetUp() override
        {
            auto parsed = genapi::NodeMap::parse(genapi::description(R"(
<Integer Name="Width"><pValue>WidthReg</pValue><Min>0</Min><Max>4096</Max></Integer>
<IntReg Name="WidthReg"><Address>0</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
<FloatReg Name="Gain"><Address>8</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></FloatReg>
<Boolean Name="Reverse"><pValue>ReverseReg</pValue></Boolean>
<IntReg Name="ReverseReg"><Address>16</Address><Length>1</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
<Command Name="Start"><pValue>StartReg</pValue><CommandValue>1</CommandValue></Command>
<IntReg Name="StartReg"><Address>20</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
<Enumeration Name="Mode"><EnumEntry Name="Off"><Value>0</Value></EnumEntry><EnumEntry Name="On"><Value>2</Value></EnumEntry><pValue>ModeReg</pValue></Enumeration>
<IntReg Name="ModeReg"><Address>24</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></IntReg>
<StringReg Name="UserName"><Address>32</Address><Length>8</Length><AccessMode>RW</AccessMode><pPort>Device</pPort></StringReg>)"), device);
            ASSERT_TRUE(parsed) << parsed.error().message();
            map.emplace(std::move(*parsed));
        }

        genapi::Node& feature(std::string_view name)
        {
            return *map->get(name);
        }

        int32_t width() const
        {
            int32_t value;
            std::memcpy(&value, &device.memory.memory[0], sizeof(value));
            return value;
        }

        double gain() const
        {
            double value;
            std::memcpy(&value, &device.memory.memory[8], sizeof(value));
            return value;
        }

        BusyDevice device;
        std::optional<genapi::NodeMap> map;
        Requests queue{device};
    };
}

TEST_F(RequestQueue, RunsOneRequestPerStepInSubmissionOrder)
{
    Request gain_command{queue, feature("Gain")};
    Request width_command{queue, feature("Width")};
    EXPECT_EQ(width_command.status(), RequestStatus::idle);
    EXPECT_TRUE(queue.empty());

    gain_command.set(2.5, T0 + 1s);
    width_command.set<int64_t>(640, T0 + 1s);
    EXPECT_EQ(gain_command.status(), RequestStatus::queued);
    EXPECT_FALSE(queue.empty());

    queue.step(T0);
    EXPECT_EQ(gain_command.status(), RequestStatus::done);
    EXPECT_EQ(width_command.status(), RequestStatus::queued);
    EXPECT_EQ(gain(), 2.5);
    EXPECT_EQ(width(), 0);

    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::done);
    EXPECT_EQ(width(), 640);
    EXPECT_TRUE(queue.empty());

    queue.step(T0);
    EXPECT_EQ(device.write_attempts, 2);
}

TEST_F(RequestQueue, ResubmittingKeepsThePlaceAndTakesTheLastValueAndDeadline)
{
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    width_command.set<int64_t>(100, T0 + 1ms);
    gain_command.set(1.5, T0 + 1s);
    width_command.set<int64_t>(300, T0 + 1s);

    queue.step(T0 + 10ms);
    EXPECT_EQ(width_command.status(), RequestStatus::done);
    EXPECT_EQ(width(), 300);
    EXPECT_EQ(gain_command.status(), RequestStatus::queued);
    EXPECT_EQ(device.write_attempts, 1);

    width_command.set<int64_t>(400, T0 + 1s);
    queue.step(T0 + 10ms);
    EXPECT_EQ(gain_command.status(), RequestStatus::done);
    EXPECT_EQ(width_command.status(), RequestStatus::queued);
    queue.step(T0 + 10ms);
    EXPECT_EQ(width(), 400);
}

TEST_F(RequestQueue, CancelledAndDestroyedRequestsNeverRun)
{
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    {
        Request reverse_command{queue, feature("Reverse")};
        reverse_command.set(true, T0 + 1s);
        width_command.set<int64_t>(8, T0 + 1s);
    }
    gain_command.set(4.0, T0 + 1s);
    width_command.cancel();
    EXPECT_EQ(width_command.status(), RequestStatus::cancelled);

    queue.step(T0);
    EXPECT_EQ(gain_command.status(), RequestStatus::done);
    EXPECT_TRUE(queue.empty());
    EXPECT_EQ(device.write_attempts, 1);
    EXPECT_EQ(device.memory.memory[16], 0);
    EXPECT_EQ(width(), 0);

    gain_command.cancel();
    EXPECT_EQ(gain_command.status(), RequestStatus::done);
}

TEST_F(RequestQueue, TimesOutWhileQueued)
{
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    width_command.set<int64_t>(8, T0 + 1ms);
    gain_command.set(4.0, T0 + 1s);

    queue.step(T0 + 1ms);
    EXPECT_EQ(width_command.status(), RequestStatus::timed_out);
    EXPECT_EQ(gain_command.status(), RequestStatus::done);
    EXPECT_EQ(device.write_attempts, 1);
}

TEST_F(RequestQueue, ABusyHeadHoldsTheOthersUntilTheirDeadlines)
{
    device.busy = 100;
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    width_command.set<int64_t>(8, T0 + 50ms);
    gain_command.set(4.0, T0 + 20ms);

    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::queued);
    queue.step(T0 + 10ms);
    EXPECT_EQ(gain_command.status(), RequestStatus::queued);
    EXPECT_EQ(device.write_attempts, 2);

    queue.step(T0 + 20ms);
    EXPECT_EQ(gain_command.status(), RequestStatus::timed_out);
    EXPECT_EQ(width_command.status(), RequestStatus::queued);

    queue.step(T0 + 50ms);
    EXPECT_EQ(width_command.status(), RequestStatus::timed_out);
    EXPECT_TRUE(queue.empty());
    EXPECT_EQ(device.write_attempts, 3);
}

TEST_F(RequestQueue, RetriesABusyDeviceAfterTheRequestInterval)
{
    device.busy = 3;
    Request width_command{queue, feature("Width")};
    width_command.retry_after(5ms);
    width_command.set<int64_t>(8, T0 + 1s);

    queue.step(T0);
    EXPECT_EQ(readiness(queue).due, T0 + 5ms);
    queue.step(T0 + 4ms);
    EXPECT_EQ(device.write_attempts, 1);
    queue.step(T0 + 5ms);
    queue.step(T0 + 10ms);
    EXPECT_EQ(width_command.status(), RequestStatus::queued);
    queue.step(T0 + 15ms);
    EXPECT_EQ(width_command.status(), RequestStatus::done);
    EXPECT_EQ(device.write_attempts, 4);
    EXPECT_EQ(width(), 8);
}

TEST_F(RequestQueue, RetriesABusyDeviceWhenItSaysItIsReady)
{
    device.busy = 1;
    device.ready = T0 + 30ms;
    Request width_command{queue, feature("Width")};
    width_command.set<int64_t>(8, T0 + 1s);

    queue.step(T0);
    EXPECT_EQ(readiness(queue).due, T0 + 30ms);
    queue.step(T0 + 29ms);
    EXPECT_EQ(device.write_attempts, 1);
    queue.step(T0 + 30ms);
    EXPECT_EQ(width_command.status(), RequestStatus::done);
    EXPECT_EQ(device.write_attempts, 2);
}

TEST_F(RequestQueue, ReadinessIsDueWhenTheHeadCanRunOrADeadlineComes)
{
    EXPECT_EQ(readiness(queue).due, MAX);
    EXPECT_TRUE(readiness(queue).fds.empty());

    device.busy = 1;
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    width_command.set<int64_t>(8, T0 + 1s);
    EXPECT_EQ(readiness(queue).due, MIN);

    queue.step(T0);
    EXPECT_EQ(readiness(queue).due, T0 + 10ms);
    gain_command.set(4.0, T0 + 3ms);
    EXPECT_EQ(readiness(queue).due, T0 + 3ms);

    queue.step(T0 + 3ms);
    EXPECT_EQ(readiness(queue).due, T0 + 10ms);
    queue.step(T0 + 10ms);
    EXPECT_EQ(readiness(queue).due, MAX);
}

TEST_F(RequestQueue, AFailureFinishesOnlyItsRequest)
{
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    width_command.set<int64_t>(5000, T0 + 1s);
    gain_command.set(4.0, T0 + 1s);

    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::failed);
    EXPECT_EQ(width_command.error(), Errc::out_of_range);
    EXPECT_EQ(gain_command.status(), RequestStatus::queued);

    width_command.set<int64_t>(50, T0 + 1s);
    EXPECT_EQ(width_command.error(), std::error_code{});
    queue.step(T0);
    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::done);
}

TEST_F(RequestQueue, ALostDeviceFailsTheQueue)
{
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    Request reverse_command{queue, feature("Reverse")};
    width_command.set<int64_t>(8, T0 + 1s);
    gain_command.set(4.0, T0 + 1s);
    device.memory.failure = Errc::device_lost;

    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::failed);
    EXPECT_EQ(width_command.error(), Errc::device_lost);
    EXPECT_EQ(gain_command.status(), RequestStatus::failed);
    EXPECT_EQ(gain_command.error(), Errc::device_lost);
    EXPECT_TRUE(queue.empty());

    device.memory.failure = {};
    reverse_command.set(true, T0 + 1s);
    EXPECT_EQ(reverse_command.status(), RequestStatus::failed);
    EXPECT_EQ(reverse_command.error(), Errc::device_lost);
    EXPECT_TRUE(queue.empty());
}

TEST_F(RequestQueue, ReadsAndWritesEveryFeatureType)
{
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    Request reverse_command{queue, feature("Reverse")};
    Request start_command{queue, feature("Start")};
    Request mode_command{queue, feature("Mode")};
    Request name_command{queue, feature("UserName")};

    mode_command.set<int64_t>(2, T0 + 1s);
    start_command.execute(T0 + 1s);
    reverse_command.set(true, T0 + 1s);
    name_command.set_text("left", T0 + 1s);
    for (int i = 0; i < 4; ++i)
    {
        queue.step(T0);
    }
    EXPECT_EQ(device.memory.memory[24], 2);
    EXPECT_EQ(device.memory.memory[20], 1);
    EXPECT_EQ(device.memory.memory[16], 1);
    EXPECT_EQ(map->get<genapi::Enumeration>("Mode")->get(), "On");
    EXPECT_EQ(name_command.status(), RequestStatus::done);
    EXPECT_EQ(map->get<genapi::String>("UserName")->get(), "left");

    device.memory.store(0, {0x40, 0x01, 0x00, 0x00});
    device.memory.store(8, {0, 0, 0, 0, 0, 0, 0x0C, 0x40});
    width_command.get(T0 + 1s);
    gain_command.get(T0 + 1s);
    reverse_command.get(T0 + 1s);
    start_command.get(T0 + 1s);
    mode_command.get(T0 + 1s);
    for (int i = 0; i < 5; ++i)
    {
        queue.step(T0);
    }
    EXPECT_EQ(width_command.status(), RequestStatus::done);
    EXPECT_EQ(width_command.value_int(), 320);
    EXPECT_EQ(gain_command.value_float(), 3.5);
    EXPECT_EQ(reverse_command.value_bool(), true);
    EXPECT_EQ(start_command.value_bool(), false);
    EXPECT_EQ(mode_command.value_int(), 2);
}

TEST_F(RequestQueue, SetsAnyFeatureFromTextWhenItRuns)
{
    Request width_command{queue, feature("Width")};
    Request mode_command{queue, feature("Mode")};
    width_command.set_text("4x", T0 + 1s);
    mode_command.set_text("On", T0 + 1s);
    EXPECT_EQ(width_command.status(), RequestStatus::queued);

    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::failed);
    EXPECT_EQ(width_command.error(), Errc::invalid_value);
    EXPECT_EQ(width_command.error().detail, "Width: 4x is not an integer");
    queue.step(T0);
    EXPECT_EQ(mode_command.status(), RequestStatus::done);
    EXPECT_EQ(device.memory.memory[24], 2);

    width_command.set_text("640", T0 + 1s);
    queue.step(T0);
    EXPECT_EQ(width_command.status(), RequestStatus::done);
    EXPECT_EQ(map->get<genapi::Integer>("Width")->get(), 640);
}

TEST_F(RequestQueue, SubmitsStepsAndReadsResultsWithoutAllocating)
{
    device.busy = 1;
    Request width_command{queue, feature("Width")};
    Request gain_command{queue, feature("Gain")};
    Request mode_command{queue, feature("Mode")};

    std::size_t const before = allocations();
    width_command.set<int64_t>(8, T0 + 1s);
    gain_command.set(4.0, T0 + 1s);
    mode_command.set<int64_t>(2, T0 + 1s);
    width_command.set<int64_t>(16, T0 + 1s);
    queue.step(T0);
    auto const due = readiness(queue).due;
    for (int i = 0; i < 3; ++i)
    {
        queue.step(T0 + 10ms);
    }
    gain_command.get(T0 + 1s);
    queue.step(T0 + 10ms);
    bool const empty = queue.empty();
    double const read = gain_command.value_float();
    RequestStatus const status = width_command.status();
    std::size_t const during = allocations() - before;

    EXPECT_EQ(during, 0u);
    EXPECT_EQ(due, T0 + 10ms);
    EXPECT_TRUE(empty);
    EXPECT_EQ(read, 4.0);
    EXPECT_EQ(status, RequestStatus::done);
    EXPECT_EQ(width(), 16);
}
