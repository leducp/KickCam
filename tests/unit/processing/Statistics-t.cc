#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/processing/Format.h"
#include "kickcam/processing/Statistics.h"
#include "common/helpers.h"

using namespace kickcam;
using namespace kickcam::processing;

namespace
{
    Statistics measure(Frame const& frame, float black = 0.0f, float white = 1.0f)
    {
        Statistics statistics;
        EXPECT_TRUE(accumulate(frame, black, white, 0, frame.height, statistics));
        return statistics;
    }

    std::array<uint64_t, 3> total(Statistics const& statistics)
    {
        std::array<uint64_t, 3> sums{};
        for (auto const& zone : statistics.sums)
        {
            for (std::size_t channel = 0; channel < 3; ++channel)
            {
                sums[channel] += zone[channel];
            }
        }
        return sums;
    }
}

TEST(Statistics, sums_follow_the_pattern_and_the_depth)
{
    // 16x16: 8x8 cells, one in four sampled along each axis.
    for (uint32_t pixel_format : {pfnc::BayerRG8, pfnc::BayerGR10, pfnc::BayerGB12Packed, pfnc::BayerBG12, pfnc::BayerRG10p,
                                  pfnc::BayerGB12p})
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {200, 100, 50}), 16, format.depth);
        Statistics const statistics = measure(frame_of(payload, pixel_format, 16, 16));
        EXPECT_EQ(statistics.range, full_scale(format.depth));
        EXPECT_EQ(statistics.sampled, 4u);
        EXPECT_EQ(statistics.level, 4u * ((200 + 2 * 100 + 50 + 2) / 4));
        EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{800, 400, 200})) << std::hex << pixel_format;
        // Cells 0 and 4 of 8 along each axis: zones 0 and 4.
        EXPECT_EQ(statistics.cells[0], 1u);
        EXPECT_EQ(statistics.cells[4], 1u);
        EXPECT_EQ(statistics.cells[4 * ZONES], 1u);
        EXPECT_EQ(statistics.cells[4 * ZONES + 4], 1u);
    }
}

TEST(Statistics, black_is_removed_and_white_clamps)
{
    // BayerBG8 with black at 50 and white at 150: blue under black, red over white.
    Format const format = *format_of(pfnc::BayerBG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {200, 110, 20}), 16, format.depth);
    Statistics const statistics = measure(frame_of(payload, pfnc::BayerBG8, 16, 16), 50.0f / 255.0f, 150.0f / 255.0f);
    EXPECT_EQ(statistics.range, 100u);
    EXPECT_EQ(statistics.level, 4u * ((100 + 2 * 60 + 0 + 2) / 4));
    // Red sits at white: saturated, out of the zones.
    EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{0, 0, 0}));
}

TEST(Statistics, dark_and_saturated_cells_stay_out_of_the_zones)
{
    // BayerRG12, 16x16: the four sampled cells are at (0, 0), (8, 0), (0, 8) and (8, 8).
    Format const format = *format_of(pfnc::BayerRG12);
    std::vector<uint16_t> samples = mosaic(format, 16, 16, {1000, 2000, 1500});
    samples[1] = 80;           // greens under 2% of 4095: dark
    samples[16] = 80;
    samples[9] = 3891;         // a green over 95%: saturated
    samples[8 * 16 + 1] = 82;  // greens at 2%: kept
    samples[9 * 16] = 82;
    std::vector<uint8_t> payload = encode(samples, 16, format.depth);
    Statistics const statistics = measure(frame_of(payload, pfnc::BayerRG12, 16, 16));
    EXPECT_EQ(statistics.sampled, 4u);
    EXPECT_EQ(statistics.cells[0], 0u);
    EXPECT_EQ(statistics.cells[4], 0u);
    EXPECT_EQ(statistics.cells[4 * ZONES], 1u);
    EXPECT_EQ(statistics.sums[4 * ZONES], (std::array<uint64_t, 3>{1000, 82, 1500}));
    EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{2000, 2082, 3000}));
    EXPECT_EQ(statistics.level, uint64_t{(1000 + 2 * 80 + 1500 + 2) / 4 + (1000 + 2 * 2946 + 1500 + 2) / 4 + (1000 + 2 * 82 + 1500 + 2) / 4
                                         + (1000 + 2 * 2000 + 1500 + 2) / 4});
}

TEST(Statistics, dark_threshold_is_exact_and_counts_do_not_wrap)
{
    // BayerRG8: 2% of 255 is 5.1, so green 5 is dark and 6 is not.
    Format const format = *format_of(pfnc::BayerRG8);
    uint64_t const wrap = uint64_t{1} << 32;
    Statistics statistics;
    statistics.sampled = wrap - 1;
    statistics.cells[0] = wrap - 1;
    for (uint16_t green : {5, 6})
    {
        std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {100, green, 100}), 16, format.depth);
        ASSERT_TRUE(accumulate(frame_of(payload, pfnc::BayerRG8, 16, 16), 0.0f, 1.0f, 0, 16, statistics));
    }
    EXPECT_EQ(statistics.sampled, wrap + 7);
    EXPECT_EQ(statistics.cells[0], wrap);
    EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{400, 24, 400}));
}

TEST(Statistics, row_ranges_stitch_into_the_whole_image)
{
    // 22x41: odd height, cells of a partial zone at the edges.
    for (uint32_t pixel_format : {pfnc::BayerGB8, pfnc::BayerRG12Packed, pfnc::BayerBG12p})
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = pattern(line_bytes(format, 22) * 41);
        Frame const frame = frame_of(payload, pixel_format, 22, 41);
        Statistics const whole = measure(frame, 0.01f, 0.99f);
        EXPECT_GT(whole.sampled, 0u);
        Statistics pieces;
        for (auto [first, last] : {std::pair{0u, 3u}, std::pair{3u, 3u}, std::pair{3u, 8u}, std::pair{8u, 17u}, std::pair{17u, 41u}})
        {
            ASSERT_TRUE(accumulate(frame, 0.01f, 0.99f, first, last, pieces));
        }
        EXPECT_EQ(pieces.range, whole.range);
        EXPECT_EQ(pieces.sums, whole.sums);
        EXPECT_EQ(pieces.cells, whole.cells);
        EXPECT_EQ(pieces.level, whole.level);
        EXPECT_EQ(pieces.sampled, whole.sampled);
    }
}

TEST(Statistics, refuses_what_it_cannot_measure)
{
    std::vector<uint8_t> payload(16 * 16);
    Statistics statistics;
    EXPECT_EQ(accumulate(frame_of(payload, pfnc::Mono8, 16, 16), 0.0f, 1.0f, 0, 16, statistics).error(), Errc::not_implemented);
    EXPECT_EQ(accumulate(frame_of(payload, pfnc::BayerRG16, 16, 16), 0.0f, 1.0f, 0, 16, statistics).error(), Errc::out_of_range);
}

TEST(Statistics, grey_world_balances_red_and_blue_on_green)
{
    Statistics statistics;
    EXPECT_EQ(grey_world(statistics).error(), Errc::out_of_range);
    statistics.sums[3] = {100, 300, 200};
    statistics.sums[9] = {100, 100, 200};
    auto gains = grey_world(statistics);
    ASSERT_TRUE(gains);
    EXPECT_EQ(*gains, (std::array<float, 3>{2.0f, 1.0f, 1.0f}));
}

TEST(Statistics, mean_level_is_a_fraction_of_the_range)
{
    Statistics statistics;
    EXPECT_EQ(mean_level(statistics).error(), Errc::out_of_range);
    statistics.range = 1000;
    statistics.level = 600;
    statistics.sampled = 3;
    EXPECT_DOUBLE_EQ(*mean_level(statistics), 0.2);
}
