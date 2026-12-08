#include <algorithm>
#include <cassert>

#include "BufferQueue.h"

namespace kickcam
{
    void BufferQueue::queue(std::span<uint8_t> buffer)
    {
        assert(not buffer.empty());
        auto const idle = std::ranges::find(slots_, State::idle, &Slot::state);
        assert(idle != slots_.end());
        idle->buffer = buffer;
        idle->order = next_order_++;
        idle->state = State::pending;
    }

    BufferQueue::Slot* BufferQueue::take(std::size_t payload)
    {
        while (true)
        {
            Slot* slot = oldest(State::pending);
            if (slot == nullptr)
            {
                return nullptr;
            }
            if (slot->buffer.size() >= payload)
            {
                slot->state = State::taken;
                return slot;
            }
            give_back(*slot, FrameStatus::too_large);
        }
    }

    void BufferQueue::requeue(Slot& slot)
    {
        slot.state = State::pending;
    }

    void BufferQueue::give_back(Slot& slot, FrameStatus status)
    {
        slot.state = State::returned;
        slot.status = status;
    }

    void BufferQueue::release(Slot& slot)
    {
        slot.state = State::idle;
    }

    void BufferQueue::clear()
    {
        for (Slot& slot : slots_)
        {
            slot.state = State::idle;
        }
    }

    bool BufferQueue::has(State state) const
    {
        return std::ranges::find(slots_, state, &Slot::state) != slots_.end();
    }

    std::optional<Frame> BufferQueue::returned()
    {
        Slot* slot = oldest(State::returned);
        if (slot == nullptr)
        {
            return std::nullopt;
        }
        return unused(*slot, slot->status);
    }

    Frame BufferQueue::unused(Slot& slot, FrameStatus status)
    {
        slot.state = State::idle;
        Frame frame{};
        frame.buffer = slot.buffer;
        frame.status = status;
        frame.host_timestamp = steady_clock::now();
        return frame;
    }

    BufferQueue::Slot* BufferQueue::oldest(State state)
    {
        Slot* found = nullptr;
        for (Slot& slot : slots_)
        {
            if (slot.state == state and (found == nullptr or slot.order < found->order))
            {
                found = &slot;
            }
        }
        return found;
    }
}
