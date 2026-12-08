#include <gtest/gtest.h>

#include <array>
#include <numeric>

#include "ChunkedReads.h"
#include "common/MemoryPort.h"

using namespace kickcam;

namespace
{
    template<typename Reads>
    result<void> run(ChunkedReads& chunked, genapi::MemoryPort& device, Reads const& reads, int& calls)
    {
        while (true)
        {
            int const before = device.reads;
            chunked.rerun();
            auto done = reads();
            EXPECT_LE(device.reads - before, 1);
            ++calls;
            if (done or done.error() != Errc::again)
            {
                return done;
            }
        }
    }
}

TEST(ChunkedReads, ReadsOneChunkPerRun)
{
    genapi::MemoryPort device;
    std::iota(device.memory.begin(), device.memory.end(), uint8_t{0});
    ChunkedReads chunked{device, 16};
    std::array<uint8_t, 4> head{};
    std::array<uint8_t, 40> body{};
    int calls = 0;
    auto done = run(chunked, device, [&]() -> result<void>
    {
        auto read = chunked.read(0, head);
        if (read)
        {
            read = chunked.read(head[3], body);
        }
        return read;
    }, calls);
    ASSERT_TRUE(done);
    EXPECT_EQ(calls, 4); // the head, then three chunks of the body
    EXPECT_EQ(body.front(), 3);
    EXPECT_EQ(body.back(), 42);
}

TEST(ChunkedReads, CopiesOnceTheReadIsComplete)
{
    genapi::MemoryPort device;
    std::iota(device.memory.begin(), device.memory.end(), uint8_t{0});
    ChunkedReads chunked{device, 16};
    std::array<uint8_t, 40> data{};
    data.fill(0xEE);
    for (int run = 0; run < 2; ++run)
    {
        chunked.rerun();
        EXPECT_EQ(chunked.read(0, data).error(), Errc::again);
        EXPECT_EQ(data.front(), 0xEE);
    }
    chunked.rerun();
    ASSERT_TRUE(chunked.read(0, data));
    EXPECT_EQ(data.front(), 0);
    EXPECT_EQ(data.back(), 39);
}

TEST(ChunkedReads, ReplaysAFailedRead)
{
    genapi::MemoryPort device;
    ChunkedReads chunked{device, 16};
    std::array<uint8_t, 8> data{};
    int calls = 0;
    auto done = run(chunked, device, [&] { return chunked.read(300, data); }, calls);
    EXPECT_EQ(done.error(), Errc::invalid_address);
    int const reads = device.reads;
    chunked.rerun();
    EXPECT_EQ(chunked.read(300, data).error(), Errc::invalid_address);
    EXPECT_EQ(device.reads, reads);

    chunked.clear();
    chunked.rerun();
    EXPECT_EQ(chunked.read(300, data).error(), Errc::invalid_address);
    EXPECT_EQ(device.reads, reads + 1);
}
