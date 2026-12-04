#include <gtest/gtest.h>

#include <vector>

#include "kickcam/Error.h"
#include "gev/Register32.h"
#include "MemoryPort.h"

using namespace kickcam;
using namespace kickcam::gev;

TEST(Register32, ReadsAndWritesBigEndian)
{
    genapi::MemoryPort port;
    port.store(8, {0x12, 0x34, 0x56, 0x78});
    EXPECT_EQ(read32(port, 8), 0x12345678u);

    ASSERT_TRUE(write32(port, 16, 0xCAFEBEEF));
    EXPECT_EQ(port.load(16, 4), (std::vector<uint8_t>{0xCA, 0xFE, 0xBE, 0xEF}));
}

TEST(Register32, ForwardsThePortError)
{
    genapi::MemoryPort port;
    EXPECT_EQ(read32(port, 0x1000).error(), Errc::invalid_address);
    EXPECT_EQ(write32(port, 0x1000, 1).error(), Errc::invalid_address);
}
