#include <gtest/gtest.h>

#include <algorithm>

#include "common/helpers.h"
#include "u3v/Plan.h"

using namespace kickcam;
using namespace kickcam::u3v;

namespace
{
    constexpr uint32_t ALIGN_1K = 10u << 24;
    constexpr std::size_t MIB = std::size_t{1} << 20;

    Required required(uint64_t payload, uint32_t info = ALIGN_1K)
    {
        return {info, payload, 52, 32};
    }

    uint64_t capacity(Plan const& plan)
    {
        return uint64_t{plan.transfer} * plan.count + plan.final1 + plan.final2;
    }
}

TEST(Plan, BayerRG8At1920x1200TakesFiveTransfers)
{
    auto plan = make_plan(required(1920 * 1200), 1024, MIB, 0, 16 * MIB);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->alignment, 1024u);
    EXPECT_EQ(plan->leader, 1024u);
    EXPECT_EQ(plan->transfer, MIB);
    EXPECT_EQ(plan->count, 2u);
    EXPECT_EQ(plan->final1, 206'848u);
    EXPECT_EQ(plan->final2, 0u);
    EXPECT_EQ(plan->trailer, 1024u);
    EXPECT_EQ(transfers(*plan), 5u);
    EXPECT_EQ(plan->budget, 2 * (2048 + 1920 * 1200));
}

TEST(Plan, APayloadOffTheAlignmentTakesASecondFinalTransfer)
{
    // BayerRG12p at 1936 x 1216: 512 modulo 1024.
    auto plan = make_plan(required(3'531'264), 1024, MIB, 0, 0);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->count, 3u);
    EXPECT_EQ(plan->final1, 3'531'264u - 3 * MIB - 512);
    EXPECT_EQ(plan->final2, 1024u);
    EXPECT_EQ(transfers(*plan), 7u);
    EXPECT_EQ(plan->budget, 2 * (1024 + 3'531'264 + 1024));
}

TEST(Plan, APayloadBelowOnePacketHasNoEqualTransfers)
{
    auto plan = make_plan(required(700, 0), 1024, MIB, 0, 0);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->alignment, 1u);
    EXPECT_EQ(plan->transfer, 0u);
    EXPECT_EQ(plan->count, 0u);
    EXPECT_EQ(plan->final1, 700u);
    EXPECT_EQ(plan->final2, 0u);
    EXPECT_EQ(plan->leader, 52u);
    EXPECT_EQ(plan->trailer, 32u);
}

TEST(Plan, TransfersAreMultiplesOfTheLargerOfAlignmentAndPacket)
{
    auto plan = make_plan(required(100'000, 12u << 24), 1024, 10'000, 0, 0);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->alignment, 4096u);
    EXPECT_EQ(plan->transfer, 8192u);
    EXPECT_EQ(plan->count, 12u);
    EXPECT_EQ(plan->final1, 0u);
    EXPECT_EQ(plan->final2, 4096u);
    EXPECT_EQ(plan->leader, 4096u);

    auto small = make_plan(required(100'000, 8u << 24), 1024, 10'000, 0, 0);
    ASSERT_TRUE(small);
    EXPECT_EQ(small->transfer, 9216u);
    EXPECT_EQ(small->count, 10u);
    EXPECT_EQ(small->final1, 7680u);
    EXPECT_EQ(small->final2, 256u);
}

TEST(Plan, AMissingLeaderOrTrailerSizeStillLeavesRoom)
{
    auto plan = make_plan({ALIGN_1K, 4096, 0, 0}, 1024, MIB, 0, 0);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->leader, 1024u);
    EXPECT_EQ(plan->trailer, 1024u);
}

TEST(Plan, TheBudgetCapsTheTransferSize)
{
    auto plan = make_plan(required(16 * MIB), 1024, 4 * MIB, 3 * MIB, 0);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->transfer, 3 * MIB);
    EXPECT_EQ(plan->count, 5u);
    EXPECT_EQ(plan->final1, MIB);
    EXPECT_EQ(plan->budget, 3 * MIB);
}

TEST(Plan, OptionsThatCannotHoldATransferFail)
{
    EXPECT_EQ(error_of(make_plan(required(MIB), 1024, 512, 0, 0)), Errc::out_of_range);
    EXPECT_EQ(error_of(make_plan(required(MIB), 1024, MIB, 512, 0)), Errc::out_of_range);
    EXPECT_EQ(error_of(make_plan(required(MIB, 12u << 24), 1024, 2048, 0, 0)), Errc::out_of_range);
    EXPECT_EQ(error_of(make_plan({ALIGN_1K, MIB, 4096, 32}, 1024, MIB, 2048, 0)), Errc::out_of_range);
    EXPECT_TRUE(make_plan(required(MIB), 1024, 1024, 1024, 0));
}

TEST(Plan, InFlightMustStayBelowTheUsbfsBudget)
{
    EXPECT_EQ(error_of(make_plan(required(MIB), 1024, MIB, 16 * MIB, 16 * MIB)), std::errc::not_enough_memory);
    EXPECT_TRUE(make_plan(required(MIB), 1024, MIB, 16 * MIB, 0));
    auto plan = make_plan(required(32 * MIB), 1024, MIB, 0, 16 * MIB);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->budget, 8 * MIB);
}

TEST(Plan, SizesBeyondTheRegistersFail)
{
    EXPECT_EQ(error_of(make_plan(required(MIB, 32u << 24), 1024, MIB, 0, 0)), Errc::protocol_error);
    EXPECT_EQ(error_of(make_plan(required(uint64_t{1} << 43), 1024, 1024, 4 * MIB, 0)), Errc::out_of_range);
    EXPECT_EQ(error_of(make_plan(required(UINT64_MAX), 1024, MIB, 0, 0)), Errc::out_of_range);
}

TEST(Plan, LeadersTrailersAndAlignmentStayWithinSixteenBits)
{
    EXPECT_EQ(error_of(make_plan(required(MIB, 17u << 24), 1024, MIB, 0, 0)), Errc::protocol_error);
    EXPECT_EQ(error_of(make_plan(required(MIB, 31u << 24), 1024, MIB, 0, 0)), Errc::protocol_error);
    EXPECT_EQ(error_of(make_plan({ALIGN_1K, MIB, 0x10000, 32}, 1024, MIB, 0, 0)), Errc::protocol_error);
    EXPECT_EQ(error_of(make_plan({ALIGN_1K, MIB, 52, UINT32_MAX}, 1024, MIB, 0, 0)), Errc::protocol_error);

    auto plan = make_plan({16u << 24, MIB, 0xFFFF, 0xFFFF}, 1024, MIB, 0, 0);
    ASSERT_TRUE(plan);
    EXPECT_EQ(plan->leader, 0x10000u);
    EXPECT_EQ(plan->trailer, 0x10000u);
}

TEST(Plan, ThePieceCountDoesNotWrap)
{
    Plan plan{};
    plan.count = UINT32_MAX;
    plan.final1 = 1024;
    EXPECT_EQ(transfers(plan), std::size_t{UINT32_MAX} + 3);
}

TEST(Plan, EveryAcceptedPlanCarriesThePayload)
{
    for (uint32_t exponent : {0u, 2u, 9u, 10u, 12u})
    {
        for (uint64_t payload : {uint64_t{0}, uint64_t{1}, uint64_t{1023}, uint64_t{1024}, uint64_t{4097}, uint64_t{307'200},
                                 uint64_t{3'531'264}, uint64_t{40 * MIB + 3}})
        {
            for (std::size_t in_flight : {std::size_t{0}, std::size_t{4096}, std::size_t{64 * 1024}, 4 * MIB})
            {
                auto plan = make_plan(required(payload, exponent << 24), 1024, 256 * 1024, in_flight, 16 * MIB);
                if (not plan)
                {
                    EXPECT_EQ(plan.error(), Errc::out_of_range) << exponent << " " << payload << " " << in_flight;
                    continue;
                }
                uint64_t const unit = std::max<uint64_t>(plan->alignment, 1024);
                EXPECT_GE(capacity(*plan), payload);
                EXPECT_LT(capacity(*plan), payload + plan->alignment);
                EXPECT_EQ(plan->transfer % unit, 0u);
                for (uint32_t size : {plan->leader, plan->final1, plan->final2, plan->trailer})
                {
                    EXPECT_EQ(size % plan->alignment, 0u);
                }
                for (uint32_t size : {plan->leader, plan->transfer, plan->final1, plan->final2, plan->trailer})
                {
                    EXPECT_LE(size, plan->budget) << exponent << " " << payload << " " << in_flight;
                }
            }
        }
    }
}
