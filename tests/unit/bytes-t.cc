#include <gtest/gtest.h>

#include <array>

#include "kickcam/bytes.h"

using namespace kickcam;
using enum std::endian;

namespace
{
    constexpr std::array<uint8_t, 4> WORD{0x01, 0x02, 0x03, 0x04};

    static_assert(load<big, uint32_t>(WORD.data()) == 0x01020304);
    static_assert(load<little, uint32_t>(WORD.data()) == 0x04030201);
    static_assert(load<big, uint16_t>(WORD.data() + 2) == 0x0304);
    static_assert(load<big>(std::span{WORD}.first(3)) == 0x010203);
    static_assert(load<little>(std::span{WORD}.first(3)) == 0x030201);
}

TEST(Bytes, StoresInEitherOrder)
{
    std::array<uint8_t, 8> bytes{};
    store<big>(bytes.data(), uint32_t{0x01020304});
    store<little>(bytes.data() + 4, uint16_t{0x0506});
    EXPECT_EQ(bytes, (std::array<uint8_t, 8>{0x01, 0x02, 0x03, 0x04, 0x06, 0x05, 0x00, 0x00}));

    store<big>(std::span{bytes}.first(3), 0xAABBCC);
    store<little>(std::span{bytes}.subspan(3, 3), 0xDDEEFF);
    EXPECT_EQ(bytes, (std::array<uint8_t, 8>{0xAA, 0xBB, 0xCC, 0xFF, 0xEE, 0xDD, 0x00, 0x00}));
}

TEST(Bytes, RoundTripsEightBytes)
{
    std::array<uint8_t, 8> bytes{};
    store<big>(bytes.data(), uint64_t{0x0102030405060708});
    EXPECT_EQ((load<big, uint64_t>(bytes.data())), 0x0102030405060708u);
    EXPECT_EQ(load<big>(std::span<uint8_t const>{bytes}), 0x0102030405060708u);
    EXPECT_EQ((load<little, uint64_t>(bytes.data())), 0x0807060504030201u);
}
