#include <gtest/gtest.h>

#include "GencpStatus.h"
#include "kickcam/Error.h"

using namespace kickcam;

TEST(GencpStatus, MapsTheStatusesSharedWithGvcp)
{
    EXPECT_EQ(gencp::status_error(0x8001), Errc::not_implemented);
    EXPECT_EQ(gencp::status_error(0x8002), Errc::invalid_parameter);
    EXPECT_EQ(gencp::status_error(0x8003), Errc::invalid_address);
    EXPECT_EQ(gencp::status_error(0x8004), Errc::write_protect);
    EXPECT_EQ(gencp::status_error(0x8005), Errc::bad_alignment);
    EXPECT_EQ(gencp::status_error(0x8006), Errc::access_denied);
    EXPECT_EQ(gencp::status_error(0x8007), Errc::busy);
}

TEST(GencpStatus, OtherStatusesAreDeviceErrors)
{
    for (uint16_t status : {0x8008, 0x800B, 0x800E, 0x800F, 0x8FFF})
    {
        EXPECT_EQ(gencp::status_error(status), Errc::device_error);
    }
}
