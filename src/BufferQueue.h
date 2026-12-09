#ifndef KICKCAM_BUFFER_QUEUE_H
#define KICKCAM_BUFFER_QUEUE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "kickcam/Frame.h"

namespace kickcam
{
    // The caller's buffers of a stream, handed out oldest queued first.
    class BufferQueue
    {
    public:
        static constexpr std::size_t CAPACITY = 32;

        enum class State : uint8_t
        {
            idle,     // the caller's, or never used
            pending,  // queued by the caller, not yet taken
            taken,
            returned, // comes back unused from the next wait, with its status
        };

        struct Slot
        {
            std::span<uint8_t> buffer;
            State state{State::idle};
            FrameStatus status{FrameStatus::complete};
            uint64_t order{0}; // when the caller queued it
        };

        // Asserts a free slot.
        void queue(std::span<uint8_t> buffer);

        // The oldest pending buffer that holds payload bytes, or nullptr. Smaller ones are returned too_large.
        Slot* take(std::size_t payload);

        // Pending again, in its place in the queue.
        void requeue(Slot& slot);
        void give_back(Slot& slot, FrameStatus status);
        void release(Slot& slot);
        void clear();

        bool has(State state) const;

        // The oldest returned buffer, released, as an unused frame.
        std::optional<Frame> returned();

        // Releases the slot and returns its buffer as an unused frame.
        Frame unused(Slot& slot, FrameStatus status);

    private:
        Slot* oldest(State state);

        std::array<Slot, CAPACITY> slots_{};
        uint64_t next_order_{0};
    };
}

#endif
