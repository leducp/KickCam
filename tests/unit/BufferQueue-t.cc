#include <gtest/gtest.h>

#include <array>
#include <optional>

#include "BufferQueue.h"

using namespace kickcam;

TEST(BufferQueue, HandsOutTheOldestBufferThatFitsAndReturnsTheSmallerOnesFirst)
{
    std::array<uint8_t, 4> small{};
    std::array<uint8_t, 8> first{};
    std::array<uint8_t, 8> second{};
    BufferQueue queue;
    queue.queue(small);
    queue.queue(first);
    queue.queue(second);

    BufferQueue::Slot* taken = queue.take(8);
    ASSERT_NE(taken, nullptr);
    EXPECT_EQ(taken->buffer.data(), first.data());
    EXPECT_TRUE(queue.has(BufferQueue::State::returned));

    queue.give_back(*taken, FrameStatus::aborted);
    std::optional<Frame> returned = queue.returned();
    ASSERT_TRUE(returned);
    EXPECT_EQ(returned->buffer.data(), small.data());
    EXPECT_EQ(returned->status, FrameStatus::too_large);
    returned = queue.returned();
    ASSERT_TRUE(returned);
    EXPECT_EQ(returned->buffer.data(), first.data());
    EXPECT_EQ(returned->status, FrameStatus::aborted);
    EXPECT_FALSE(queue.returned());
}

TEST(BufferQueue, ARequeuedBufferKeepsItsPlace)
{
    std::array<uint8_t, 8> first{};
    std::array<uint8_t, 8> second{};
    BufferQueue queue;
    queue.queue(first);
    queue.queue(second);
    BufferQueue::Slot* taken = queue.take(8);
    ASSERT_NE(taken, nullptr);
    queue.requeue(*taken);
    EXPECT_EQ(queue.take(8)->buffer.data(), first.data());

    queue.clear();
    EXPECT_FALSE(queue.has(BufferQueue::State::pending));
    EXPECT_EQ(queue.take(1), nullptr);
}
