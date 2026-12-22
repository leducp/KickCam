#include <gtest/gtest.h>

#include <array>
#include <cmath>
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

    uint64_t sampled(Statistics const& statistics)
    {
        uint64_t cells = 0;
        for (uint64_t count : statistics.bin_cells)
        {
            cells += count;
        }
        return cells;
    }

    uint64_t level(Statistics const& statistics)
    {
        uint64_t sum = 0;
        for (uint64_t luminance : statistics.bin_sums)
        {
            sum += luminance;
        }
        return sum;
    }
}

TEST(Statistics, sums_follow_the_pattern_and_the_depth)
{
    for (uint32_t pixel_format : {pfnc::BayerRG8, pfnc::BayerGR10, pfnc::BayerGB12Packed, pfnc::BayerBG12, pfnc::BayerRG10p,
                                  pfnc::BayerGB12p})
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {200, 100, 50}), 16, format.depth);
        Statistics const statistics = measure(frame_of(payload, pixel_format, 16, 16));
        EXPECT_EQ(statistics.range, full_scale(format.depth));
        EXPECT_EQ(sampled(statistics), 4u);
        EXPECT_EQ(level(statistics), 4u * ((200 + 2 * 100 + 50 + 2) / 4));
        EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{800, 400, 200})) << std::hex << pixel_format;
        EXPECT_EQ(statistics.cells[0], 1u);
        EXPECT_EQ(statistics.cells[ZONES / 2], 1u);
        EXPECT_EQ(statistics.cells[ZONES / 2 * ZONES], 1u);
        EXPECT_EQ(statistics.cells[ZONES / 2 * ZONES + ZONES / 2], 1u);
    }
}

TEST(Statistics, black_is_removed_and_white_clamps)
{
    Format const format = *format_of(pfnc::BayerBG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {200, 110, 20}), 16, format.depth);
    Statistics const statistics = measure(frame_of(payload, pfnc::BayerBG8, 16, 16), 50.0f / 255.0f, 150.0f / 255.0f);
    EXPECT_EQ(statistics.range, 100u);
    EXPECT_EQ(level(statistics), 4u * ((100 + 2 * 60 + 0 + 2) / 4));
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
    EXPECT_EQ(sampled(statistics), 4u);
    EXPECT_EQ(statistics.cells[0], 0u);
    EXPECT_EQ(statistics.cells[ZONES / 2], 0u);
    EXPECT_EQ(statistics.cells[ZONES / 2 * ZONES], 1u);
    EXPECT_EQ(statistics.sums[ZONES / 2 * ZONES], (std::array<uint64_t, 3>{1000, 82, 1500}));
    EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{2000, 2082, 3000}));
    EXPECT_EQ(level(statistics), uint64_t{(1000 + 2 * 80 + 1500 + 2) / 4 + (1000 + 2 * 2946 + 1500 + 2) / 4 + (1000 + 2 * 82 + 1500 + 2) / 4
                                          + (1000 + 2 * 2000 + 1500 + 2) / 4});
}

TEST(Statistics, dark_threshold_is_exact_and_counts_do_not_wrap)
{
    // BayerRG8: 2% of 255 is 5.1, so green 5 is dark and 6 is not.
    Format const format = *format_of(pfnc::BayerRG8);
    uint64_t const wrap = uint64_t{1} << 32;
    Statistics statistics;
    statistics.bin_cells[0] = wrap - 1;
    statistics.cells[0] = wrap - 1;
    for (uint16_t green : {5, 6})
    {
        std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {100, green, 100}), 16, format.depth);
        ASSERT_TRUE(accumulate(frame_of(payload, pfnc::BayerRG8, 16, 16), 0.0f, 1.0f, 0, 16, statistics));
    }
    EXPECT_EQ(sampled(statistics), wrap + 7);
    EXPECT_EQ(statistics.cells[0], wrap);
    EXPECT_EQ(total(statistics), (std::array<uint64_t, 3>{400, 24, 400}));
}

TEST(Statistics, row_ranges_stitch_into_the_whole_image)
{
    for (uint32_t pixel_format : {pfnc::BayerGB8, pfnc::BayerRG12Packed, pfnc::BayerBG12p})
    {
        Format const format = *format_of(pixel_format);
        std::vector<uint8_t> payload = pattern(line_bytes(format, 22) * 41);
        Frame const frame = frame_of(payload, pixel_format, 22, 41);
        Statistics const whole = measure(frame, 0.01f, 0.99f);
        EXPECT_GT(sampled(whole), 0u);
        Statistics pieces;
        for (auto [first, last] : {std::pair{0u, 3u}, std::pair{3u, 3u}, std::pair{3u, 8u}, std::pair{8u, 17u}, std::pair{17u, 41u}})
        {
            ASSERT_TRUE(accumulate(frame, 0.01f, 0.99f, first, last, pieces));
        }
        EXPECT_EQ(pieces.range, whole.range);
        EXPECT_EQ(pieces.sums, whole.sums);
        EXPECT_EQ(pieces.cells, whole.cells);
        EXPECT_EQ(pieces.bin_cells, whole.bin_cells);
        EXPECT_EQ(pieces.bin_sums, whole.bin_sums);
    }
}

TEST(Statistics, refuses_what_it_cannot_measure)
{
    std::vector<uint8_t> payload(16 * 16);
    Statistics statistics;
    std::vector<uint8_t> depth(16 * 16 * 2);
    EXPECT_EQ(accumulate(frame_of(depth, pfnc::Coord3D_C16, 16, 16), 0.0f, 1.0f, 0, 16, statistics).error(), Errc::not_implemented);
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
    statistics.bin_sums[7] = 600;
    statistics.bin_cells[7] = 3;
    EXPECT_DOUBLE_EQ(*mean_level(statistics), 0.2);
}

TEST(Statistics, cells_fall_in_luminance_bins)
{
    Format const format = *format_of(pfnc::BayerRG8);
    std::vector<uint8_t> payload = encode(mosaic(format, 16, 16, {100, 100, 100}), 16, format.depth);
    Statistics const statistics = measure(frame_of(payload, pfnc::BayerRG8, 16, 16));
    EXPECT_EQ(statistics.bin_cells[100 * BINS / 256], 4u);
    EXPECT_EQ(statistics.bin_sums[100 * BINS / 256], 400u);

    payload.assign(payload.size(), 255);
    EXPECT_EQ(measure(frame_of(payload, pfnc::BayerRG8, 16, 16)).bin_cells[BINS - 1], 4u);
}

TEST(Statistics, a_few_saturated_cells_do_not_move_the_highlight_tolerant_level)
{
    // 128x128: 16 x 16 cells sampled, 2% of them is 5.12.
    Format const format = *format_of(pfnc::BayerRG8);
    std::vector<uint16_t> samples = mosaic(format, 128, 128, {100, 100, 100});
    for (std::size_t lamp = 0; lamp < 5; ++lamp)
    {
        std::size_t const corner = 8 * lamp * 128 + 8 * lamp;
        for (std::size_t offset : {std::size_t{0}, std::size_t{1}, std::size_t{128}, std::size_t{129}})
        {
            samples[corner + offset] = 255;
        }
    }
    std::vector<uint8_t> payload = encode(samples, 128, format.depth);
    Statistics const statistics = measure(frame_of(payload, pfnc::BayerRG8, 128, 128));
    EXPECT_NEAR(*mean_level(statistics, 0.02), 100.0 / 255.0, 1e-12);
    EXPECT_NEAR(*mean_level(statistics), (251.0 * 100.0 + 5.0 * 255.0) / 256.0 / 255.0, 1e-12);
    // 1% is 2.56 cells: part of the brightest bin stays.
    EXPECT_NEAR(*mean_level(statistics, 0.01), (251.0 * 100.0 + 2.44 * 255.0) / 253.44 / 255.0, 1e-12);
}

TEST(Statistics, grey_world_prefers_the_zones_that_look_grey)
{
    Statistics statistics;
    for (std::size_t zone = 0; zone < 8; ++zone)
    {
        statistics.sums[zone] = {400, 100, 100};
    }
    statistics.sums[8] = {110, 100, 90};
    statistics.sums[9] = {110, 100, 90};
    std::array<float, 3> const one{1.0f, 1.0f, 1.0f};
    auto gains = grey_world(statistics, one);
    ASSERT_TRUE(gains);
    EXPECT_FLOAT_EQ((*gains)[0], 100.0f / 110.0f);
    EXPECT_FLOAT_EQ((*gains)[1], 1.0f);
    EXPECT_FLOAT_EQ((*gains)[2], 100.0f / 90.0f);

    EXPECT_EQ(grey_world(statistics, one, GreyZones{.tint = 1.5}).value(), grey_world(statistics).value());

    // A zone without red or blue is not usable: two grey of ten usable is enough at 20%.
    statistics.sums[10] = {0, 100, 100};
    EXPECT_EQ(grey_world(statistics, one, GreyZones{.share = 0.2}).value(), gains.value());
}

TEST(Statistics, grey_world_falls_back_to_all_zones_when_few_look_grey)
{
    Statistics statistics;
    for (std::size_t zone = 0; zone < 19; ++zone)
    {
        statistics.sums[zone] = {400, 100, 100};
    }
    statistics.sums[19] = {100, 100, 100};
    std::array<float, 3> const one{1.0f, 1.0f, 1.0f};
    EXPECT_EQ(grey_world(statistics, one).value(), grey_world(statistics).value());
    EXPECT_EQ(grey_world(statistics, one, GreyZones{.share = 0.05, .grid = ZONES}), (std::array<float, 3>{1.0f, 1.0f, 1.0f}));

    Statistics none;
    EXPECT_EQ(grey_world(none, one).error(), Errc::out_of_range);
}

TEST(Statistics, grey_map_marks_every_zone_of_a_grey_area)
{
    Statistics statistics;
    statistics.sums[0] = {100, 100, 100};
    statistics.sums[1] = {400, 100, 100};
    std::array<float, 3> const one{1.0f, 1.0f, 1.0f};

    auto fine = grey_map(statistics, one, GreyZones{.grid = ZONES});
    ASSERT_TRUE(fine);
    EXPECT_EQ(fine->grey.count(), 1u);
    EXPECT_TRUE(fine->grey.test(0));
    EXPECT_TRUE(fine->enough);

    // At 8 x 8, the grey zone shares its area with the red one.
    auto medium = grey_map(statistics, one);
    ASSERT_TRUE(medium);
    EXPECT_TRUE(medium->grey.none());
    EXPECT_FALSE(medium->enough);

    statistics.sums[1] = {};
    auto coarse = grey_map(statistics, one, GreyZones{.grid = 4});
    ASSERT_TRUE(coarse);
    EXPECT_EQ(coarse->grey.count(), (ZONES / 4) * (ZONES / 4));
    EXPECT_TRUE(coarse->grey.test((ZONES / 4 - 1) * ZONES + ZONES / 4 - 1));
    EXPECT_FALSE(coarse->grey.test(ZONES / 4));

    EXPECT_EQ(grey_map(statistics, std::array{1.0f, 0.0f, 1.0f}).error(), Errc::out_of_range);
}

TEST(Statistics, edges_and_powers_follow_the_kept_cells)
{
    // BayerRG8, 16x16: sampled cells at cell columns 0 and 4, rows 0 and 4; their right neighbours at cell columns 2
    // and 6 start at x = 4 and x = 12.
    Format const format = *format_of(pfnc::BayerRG8);
    std::vector<uint16_t> samples = mosaic(format, 16, 16, {100, 100, 100});
    std::vector<uint16_t> const right = mosaic(format, 16, 16, {200, 150, 50});
    for (std::size_t y = 0; y < 16; ++y)
    {
        for (std::size_t x = 10; x < 16; ++x)
        {
            samples[y * 16 + x] = right[y * 16 + x];
        }
    }
    std::vector<uint8_t> payload = encode(samples, 16, format.depth);
    Statistics const statistics = measure(frame_of(payload, pfnc::BayerRG8, 16, 16));
    std::array<double, 3> edges{};
    std::array<double, 3> powers{};
    for (std::size_t zone = 0; zone < ZONES * ZONES; ++zone)
    {
        for (std::size_t channel = 0; channel < 3; ++channel)
        {
            edges[channel] += statistics.edges[zone][channel];
            powers[channel] += statistics.powers[zone][channel];
        }
    }
    EXPECT_EQ(edges, (std::array<double, 3>{200.0, 100.0, 100.0}));
    double const sixth = std::pow(100.0 / 255.0, 6.0);
    EXPECT_NEAR(powers[0], 4.0 * sixth, 1e-12);
    EXPECT_NEAR(powers[1], 4.0 * sixth, 1e-12);
}

TEST(Statistics, edges_do_not_depend_on_the_packing)
{
    Format const unpacked = *format_of(pfnc::BayerRG10);
    std::vector<uint16_t> samples = mosaic(unpacked, 32, 16, {300, 300, 300});
    std::vector<uint16_t> const right = mosaic(unpacked, 32, 16, {600, 450, 150});
    for (std::size_t y = 0; y < 16; ++y)
    {
        for (std::size_t x = 10; x < 32; ++x)
        {
            samples[y * 32 + x] = right[y * 32 + x];
        }
    }
    std::vector<uint8_t> plain_payload = encode(samples, 32, unpacked.depth);
    Statistics const plain = measure(frame_of(plain_payload, pfnc::BayerRG10, 32, 16));
    EXPECT_NE(plain.edges, (Statistics{}.edges));
    // Samples below 1024 read the same at 10 and 12 bits; both ranges keep every cell.
    for (uint32_t packed_format : {pfnc::BayerRG10p, pfnc::BayerRG12p, pfnc::BayerRG12Packed})
    {
        std::vector<uint8_t> packed_payload = encode(samples, 32, format_of(packed_format)->depth);
        Statistics const tight = measure(frame_of(packed_payload, packed_format, 32, 16));
        EXPECT_EQ(tight.edges, plain.edges) << std::hex << packed_format;
    }
}

TEST(Statistics, shades_of_grey_balances_the_norms)
{
    Statistics statistics;
    statistics.powers[3] = {64.0, 1.0, 1.0 / 64.0};
    EXPECT_EQ(shades_of_grey(statistics, {1.0f, 1.0f, 1.0f}), (std::array<float, 3>{0.5f, 1.0f, 2.0f}));
    EXPECT_EQ(shades_of_grey(statistics, {2.0f, 1.0f, 1.0f}), (std::array<float, 3>{0.25f, 1.0f, 2.0f}));
    EXPECT_EQ(shades_of_grey(statistics, {0.0f, 1.0f, 1.0f}).error(), Errc::out_of_range);
    EXPECT_EQ(shades_of_grey(Statistics{}, {1.0f, 1.0f, 1.0f}).error(), Errc::out_of_range);
}

TEST(Statistics, grey_edge_balances_the_gradients)
{
    Statistics statistics;
    statistics.edges[3] = {2.0, 1.0, 3.0};
    statistics.edges[200] = {2.0, 1.0, 1.0};
    EXPECT_EQ(grey_edge(statistics, {1.0f, 1.0f, 1.0f}), (std::array<float, 3>{0.5f, 1.0f, 0.5f}));
    EXPECT_EQ(grey_edge(statistics, {1.0f, 0.0f, 1.0f}).error(), Errc::out_of_range);
    EXPECT_EQ(grey_edge(Statistics{}, {1.0f, 1.0f, 1.0f}).error(), Errc::out_of_range);
}

TEST(Statistics, grey_world_judges_zones_under_the_gains)
{
    Statistics statistics;
    for (std::size_t zone = 0; zone < 5; ++zone)
    {
        statistics.sums[zone] = {50, 100, 200};
        statistics.sums[zone + 5] = {300, 100, 20};
    }
    std::array<float, 3> const gains{2.0f, 1.0f, 0.5f};
    EXPECT_EQ(grey_world(statistics, gains), (std::array<float, 3>{1.0f, 1.0f, 1.0f}));
    EXPECT_EQ(grey_world(statistics, std::array<float, 3>{1.0f, 1.0f, 1.0f}).value(), grey_world(statistics).value());
}

TEST(Statistics, grey_world_refuses_a_gain_no_factor_can_correct)
{
    Statistics statistics;
    statistics.sums[0] = {200, 100, 50};
    for (std::array<float, 3> const gains : {std::array{0.0f, 1.0f, 1.0f}, std::array{1.0f, 0.0f, 1.0f}, std::array{1.0f, 1.0f, 0.0f}})
    {
        EXPECT_EQ(grey_world(statistics, gains).error(), Errc::out_of_range);
    }
}

TEST(Statistics, other_layouts_fill_only_the_luminance_bins)
{
    std::vector<uint8_t> mono(16 * 17, 100);
    Statistics const grey = measure(frame_of(mono, pfnc::Mono8, 16, 17));
    EXPECT_EQ(grey.range, 255u);
    EXPECT_EQ(grey.bin_cells[100 * BINS / 256], 6u);
    EXPECT_EQ(grey.bin_sums[100 * BINS / 256], 600u);
    EXPECT_EQ(grey.cells, (std::array<uint64_t, ZONES * ZONES>{}));

    std::vector<uint8_t> rgb;
    std::vector<uint8_t> uyvy;
    for (int pixel = 0; pixel < 16 * 16; ++pixel)
    {
        rgb.insert(rgb.end(), {20, 100, 60});
    }
    for (int pair = 0; pair < 16 * 16 / 2; ++pair)
    {
        uyvy.insert(uyvy.end(), {0, 70, 255, 70});
    }
    EXPECT_EQ(measure(frame_of(rgb, pfnc::RGB8, 16, 16)).bin_sums[70 * BINS / 256], 4u * 70u);
    auto const channels = measure(frame_of(rgb, pfnc::RGB8, 16, 16)).channel_cells;
    EXPECT_EQ(channels[0][20 * BINS / 256], 4u);
    EXPECT_EQ(channels[1][100 * BINS / 256], 4u);
    EXPECT_EQ(channels[2][60 * BINS / 256], 4u);
    EXPECT_EQ(measure(frame_of(rgb, pfnc::BGR8, 16, 16)).channel_cells[0][60 * BINS / 256], 4u);
    EXPECT_EQ(measure(frame_of(uyvy, pfnc::YUV422_8_UYVY, 16, 16)).channel_cells[1], (std::array<uint64_t, BINS>{}));
    EXPECT_EQ(measure(frame_of(uyvy, pfnc::YUV422_8_UYVY, 16, 16), 0.1f, 0.9f).bin_sums[(70 - 26) * BINS / 205], 4u * 44u);
}
