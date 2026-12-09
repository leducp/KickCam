#include <gtest/gtest.h>

#include <array>
#include <cerrno>
#include <functional>
#include <limits>
#include <vector>

#include "common/FakeU3v.h"
#include "common/helpers.h"
#include "kickcam/Error.h"
#include "u3v/Control.h"

using namespace kickcam;
using namespace kickcam::u3v;

namespace
{
    using Replies = std::vector<std::vector<uint8_t>>;
    using Answer = std::function<void(FakeU3v::Command const&, Replies&)>;

    constexpr uint64_t DATA = 0x70000;
    std::vector<FakeU3v::Halt> const RESYNC{{0x01, true}, {0x81, true}, {0x01, false}, {0x81, false}};

    class U3vControl : public testing::Test
    {
    protected:
        void SetUp() override
        {
            fake.store(DATA, pattern(0x20000));
            ASSERT_EQ(control.resync(), 0x00010003u);
            control.set_limits(1024, 1024);
            clear();
        }

        void clear()
        {
            fake.commands.clear();
            fake.halts.clear();
            fake.waits.clear();
        }

        void once(Answer change)
        {
            fake.answer = [done = false, change](FakeU3v::Command const& command, Replies& replies) mutable
            {
                if (not done)
                {
                    done = true;
                    change(command, replies);
                }
            };
        }

        std::vector<std::size_t> sizes() const
        {
            std::vector<std::size_t> sizes;
            for (auto const& command : fake.commands)
            {
                sizes.push_back(command.size);
            }
            return sizes;
        }

        FakeU3v fake;
        Control control{fake, FakeU3v::COMMAND, FakeU3v::ACK, 1024};
        std::array<uint8_t, 4> word{};
    };
}

TEST(FakeU3v, AnswersAHandWrittenRead)
{
    FakeU3v fake;
    std::vector<uint8_t> command{0x55, 0x33, 0x56, 0x43, 0x00, 0x40, 0x00, 0x08, 0x0C, 0x00, 0x00, 0x00,
                                 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00};
    ASSERT_EQ(fake.bulk(FakeU3v::COMMAND, command, 100ms), command.size());
    std::vector<uint8_t> reply(1024);
    auto received = fake.bulk(FakeU3v::ACK, reply, 100ms);
    ASSERT_TRUE(received);
    reply.resize(*received);
    EXPECT_EQ(reply, (std::vector<uint8_t>{0x55, 0x33, 0x56, 0x43, 0x00, 0x00, 0x01, 0x08, 0x04, 0x00, 0x00, 0x00, 0x03, 0x00, 0x01, 0x00}));
    EXPECT_EQ(fake.id_errors, 0);
}

TEST_F(U3vControl, ResyncsWithAReadOfTheGencpVersion)
{
    ASSERT_TRUE(control.resync());
    EXPECT_EQ(fake.halts, RESYNC);
    EXPECT_EQ(fake.commands, (std::vector<FakeU3v::Command>{{0x0800, 0, 0, 4}}));
    ASSERT_TRUE(control.read(DATA, word));
    ASSERT_TRUE(control.write(DATA, word));
    EXPECT_EQ(fake.commands[1], (FakeU3v::Command{0x0800, 1, DATA, 4}));
    EXPECT_EQ(fake.commands[2], (FakeU3v::Command{0x0802, 2, DATA, 4}));
    EXPECT_EQ(fake.id_errors, 0);
}

TEST_F(U3vControl, WrapsTheRequestIdToOne)
{
    for (int i = 0; i < 0x10000; ++i)
    {
        ASSERT_TRUE(control.read(DATA, word));
    }
    EXPECT_EQ(fake.commands[0xFFFE].id, 0xFFFF);
    EXPECT_EQ(fake.commands.back().id, 1);
    EXPECT_EQ(fake.id_errors, 0);
}

TEST_F(U3vControl, SplitsAtTheTransferLimits)
{
    std::vector<uint8_t> data(1013);
    ASSERT_TRUE(control.read(DATA, std::span{data}.first(1012)));
    ASSERT_TRUE(control.read(DATA + 1, data));
    EXPECT_EQ(sizes(), (std::vector<std::size_t>{1012, 1012, 1}));
    EXPECT_EQ(fake.commands[2].address, DATA + 1 + 1012);
    std::vector<uint8_t> const expected = pattern(1014);
    EXPECT_EQ(data, std::vector<uint8_t>(expected.begin() + 1, expected.end()));

    clear();
    ASSERT_TRUE(control.write(DATA, std::span{data}.first(1004)));
    ASSERT_TRUE(control.write(DATA, std::span{data}.first(1005)));
    EXPECT_EQ(sizes(), (std::vector<std::size_t>{1004, 1004, 1}));
    EXPECT_EQ(fake.commands[2].address, DATA + 1004);
    EXPECT_EQ(fake.id_errors, 0);
}

TEST_F(U3vControl, SplitsAtTheSixteenBitLengths)
{
    control.set_limits(0x20000, 0x20000);
    std::vector<uint8_t> data(0x10000);
    ASSERT_TRUE(control.read(DATA, data));
    EXPECT_EQ(data, std::vector<uint8_t>(pattern(0x10000)));
    ASSERT_TRUE(control.write(DATA, std::span{data}.first(65528)));
    EXPECT_EQ(sizes(), (std::vector<std::size_t>{0xFFFF, 1, 65527, 1}));
}

TEST_F(U3vControl, WaitsThroughPendingReplies)
{
    once([](FakeU3v::Command const& command, Replies& replies)
    {
        replies.insert(replies.begin(), {FakeU3v::ack(0, 0x0805, command.id, {0, 0, 0xF4, 0x01}),
                                         FakeU3v::ack(0, 0x0805, command.id, {0, 0, 0xE8, 0x03})});
    });
    ASSERT_TRUE(control.read(DATA, word));
    EXPECT_EQ(fake.waits, (std::vector<milliseconds>{500ms, 700ms, 1200ms}));

    control.set_response_time(100ms);
    ASSERT_TRUE(control.read(DATA, word));
    EXPECT_EQ(fake.waits.back(), 300ms);
    EXPECT_TRUE(fake.halts.empty());
}

TEST_F(U3vControl, CapsTheResponseTimeAtTheGencpLimit)
{
    control.set_response_time(milliseconds{0xFFFFFF38});
    ASSERT_TRUE(control.read(DATA, word));
    EXPECT_EQ(fake.waits.back(), 500ms);
}

TEST_F(U3vControl, PendingRepliesExtendACommandByAtMostTheLongestOne)
{
    std::vector<uint8_t> const half_a_minute{0, 0, 0x30, 0x75};
    once([&](FakeU3v::Command const& command, Replies& replies)
    {
        replies.insert(replies.begin(), 2, FakeU3v::ack(0, 0x0805, command.id, half_a_minute));
    });
    ASSERT_TRUE(control.read(DATA, word));

    once([&](FakeU3v::Command const& command, Replies& replies)
    {
        replies.insert(replies.begin(), 3, FakeU3v::ack(0, 0x0805, command.id, half_a_minute));
    });
    EXPECT_EQ(error_of(control.read(DATA, word)), Errc::timeout);
    EXPECT_EQ(fake.halts, RESYNC);
    EXPECT_TRUE(control.read(DATA, word));
}

TEST_F(U3vControl, PendingRepliesWithoutExtensionCannotExtendForever)
{
    once([](FakeU3v::Command const& command, Replies& replies)
    {
        replies.insert(replies.begin(), 1000, FakeU3v::ack(0, 0x0805, command.id, {0, 0, 0, 0}));
    });
    EXPECT_EQ(error_of(control.read(DATA, word)), Errc::timeout);
    EXPECT_LT(fake.waits.size(), 1000u);
    EXPECT_EQ(fake.halts, RESYNC);
    EXPECT_TRUE(control.read(DATA, word));
}

TEST_F(U3vControl, ResyncsAfterAFault)
{
    auto reply = [this](Answer change) { return [this, change] { once(change); }; };
    struct Fault
    {
        char const* name;
        std::function<void()> inject;
        std::error_code error;
        bool write{false};
    };
    std::vector<Fault> const faults{
        {"silence", reply([](auto const&, Replies& r) { r.clear(); }), Errc::timeout},
        {"wrong id", reply([](auto const& c, Replies& r) { r[0][10] = static_cast<uint8_t>(c.id + 1); }), Errc::protocol_error},
        {"wrong answer", reply([](auto const&, Replies& r) { r[0][6] = 0x03; }), Errc::protocol_error},
        {"truncated", reply([](auto const&, Replies& r) { r[0].pop_back(); }), Errc::protocol_error},
        {"length", reply([](auto const&, Replies& r) { r[0][8] = 5; }), Errc::protocol_error},
        {"prefix", reply([](auto const&, Replies& r) { r[0][0] = 0; }), Errc::protocol_error},
        {"short read", reply([](auto const&, Replies& r) { r[0][8] = 3; r[0].pop_back(); }), Errc::protocol_error},
        {"busy", reply([](auto const& c, Replies& r) { r[0] = FakeU3v::ack(0x8007, 0x0801, c.id, {}); }), Errc::protocol_error},
        {"pending for another id", reply([](auto const& c, Replies& r)
                                         { r.insert(r.begin(), FakeU3v::ack(0, 0x0805, static_cast<uint16_t>(c.id + 1), {0, 0, 1, 0})); }),
         Errc::protocol_error},
        {"short pending", reply([](auto const& c, Replies& r) { r.insert(r.begin(), FakeU3v::ack(0, 0x0805, c.id, {0, 0})); }),
         Errc::protocol_error},
        {"pending then silence", reply([](auto const& c, Replies& r) { r = {FakeU3v::ack(0, 0x0805, c.id, {0, 0, 1, 0})}; }),
         Errc::timeout},
        {"short length_written", reply([](auto const&, Replies& r) { r[0][14] = 3; }), Errc::protocol_error, true},
        {"no length_written", reply([](auto const& c, Replies& r) { r[0] = FakeU3v::ack(0, 0x0803, c.id, {}); }), Errc::protocol_error,
         true},
        {"stall in", [this] { fake.in_error = std::make_error_code(std::errc::broken_pipe); }, Errc::protocol_error},
        {"stall out", [this] { fake.out_error = std::make_error_code(std::errc::broken_pipe); }, Errc::protocol_error, true},
        {"short send", [this] { fake.short_send = 10; }, Errc::protocol_error, true},
        {"overflow", [this] { fake.in_error = std::error_code{EOVERFLOW, std::system_category()}; },
         std::error_code{EOVERFLOW, std::system_category()}},
    };
    for (Fault const& fault : faults)
    {
        SCOPED_TRACE(fault.name);
        fault.inject();
        result<void> done;
        if (fault.write)
        {
            done = control.write(DATA, word);
        }
        else
        {
            done = control.read(DATA, word);
        }
        EXPECT_EQ(error_of(done), fault.error);
        EXPECT_EQ(fake.halts, RESYNC);
        EXPECT_EQ(fake.commands.back(), (FakeU3v::Command{0x0800, 0, 0, 4}));

        clear();
        ASSERT_TRUE(control.read(DATA, word));
        EXPECT_EQ(fake.commands.back().id, 1);
        EXPECT_TRUE(fake.halts.empty());
        EXPECT_EQ(fake.id_errors, 0);
        clear();
    }
}

TEST_F(U3vControl, ReportsErrorStatusesInStep)
{
    std::vector<std::pair<uint16_t, Errc>> const statuses{
        {0x8001, Errc::not_implemented}, {0x8002, Errc::invalid_parameter}, {0x8003, Errc::invalid_address},
        {0x8004, Errc::write_protect},   {0x8005, Errc::bad_alignment},     {0x8006, Errc::access_denied},
        {0x800B, Errc::device_error},    {0x8FFF, Errc::device_error},      {0xA001, Errc::device_error},
        {0xC001, Errc::device_error},
    };
    for (auto [status, error] : statuses)
    {
        once([status](FakeU3v::Command const& command, Replies& replies) { replies[0] = FakeU3v::ack(status, 0x0801, command.id, {}); });
        EXPECT_EQ(error_of(control.read(DATA, word)), error) << std::hex << status;
    }
    EXPECT_TRUE(fake.halts.empty());

    fake.remove(DATA);
    EXPECT_EQ(error_of(control.write(DATA, word)), Errc::invalid_address);
    EXPECT_TRUE(fake.halts.empty());
}

TEST_F(U3vControl, AcceptsAWarning)
{
    once([](FakeU3v::Command const&, Replies& replies) { replies[0][4] = 0x01; });
    word = {9, 9, 9, 9};
    ASSERT_TRUE(control.write(DATA, word));
    EXPECT_EQ(fake.value(DATA, 4), 0x09090909u);
    EXPECT_TRUE(fake.halts.empty());
}

TEST_F(U3vControl, StopsWhenTheDeviceIsGone)
{
    fake.in_error = Errc::device_lost;
    EXPECT_EQ(error_of(control.read(DATA, word)), Errc::device_lost);
    EXPECT_TRUE(fake.halts.empty());

    fake.answer = [this](FakeU3v::Command const& command, Replies& replies)
    {
        replies.clear();
        if (command.id == 0)
        {
            fake.in_error = Errc::device_lost;
        }
    };
    EXPECT_EQ(error_of(control.read(DATA, word)), Errc::device_lost);
    EXPECT_EQ(fake.halts, RESYNC);
}

TEST_F(U3vControl, RejectsASpanThatWraps)
{
    EXPECT_EQ(error_of(control.read(std::numeric_limits<uint64_t>::max() - 2, word)), Errc::invalid_address);
    EXPECT_EQ(error_of(control.write(std::numeric_limits<uint64_t>::max() - 2, word)), Errc::invalid_address);
    EXPECT_TRUE(fake.commands.empty());
}
