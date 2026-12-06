#include <gtest/gtest.h>

#include <array>

#include "common/helpers.h"
#include "playerone/Framing.h"

using namespace kickcam;
using namespace kickcam::playerone;

TEST(PlayerOneFraming, TheTailHoldsTheWholeTrailer)
{
    // T = P + 16; r = T - (n - 1) x 1024.
    Plan const exact = plan(1512 * 342);
    EXPECT_EQ(exact.tail, 1024u);
    EXPECT_EQ(HEAD + exact.middle + exact.tail, 1512u * 342 + 16);

    Plan const four = plan(4096 + 1024 - 16 + 4);
    EXPECT_EQ(four.tail, 4u);

    Plan const three = plan(4096 + 1024 - 16 + 3);
    EXPECT_EQ(three.tail, 1027u);
    EXPECT_EQ(three.middle % PACKET, 0u);

    Plan const one = plan(4096 + 1024 - 16 + 1);
    EXPECT_EQ(one.tail, 1025u);
    EXPECT_EQ(HEAD + one.middle + one.tail, 4096u + 1024 + 1);

    Plan const full = plan(3008 * 3008 * 2);
    EXPECT_EQ(full.middle % PACKET, 0u);
    EXPECT_EQ(HEAD + full.middle + full.tail, 3008u * 3008 * 2 + 16);
}

TEST(PlayerOneFraming, TheCounterMustMatch)
{
    std::array<uint8_t, HEAD> head{0x77, 0xee, 0x05, 0x0c};
    std::array<uint8_t, 8> tail{1, 2, 3, 4, 0x04, 0x05, 0x55, 0xaa};
    EXPECT_EQ(frame_counter(head, tail), 5);
    tail[5] = 6;
    EXPECT_EQ(error_of(frame_counter(head, tail)), Errc::protocol_error);
    tail[5] = 5;
    head[1] = 0;
    EXPECT_EQ(error_of(frame_counter(head, tail)), Errc::protocol_error);
}
