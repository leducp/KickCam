#ifndef KICKCAM_USB_USB_H
#define KICKCAM_USB_USB_H

#include <poll.h>

#include <cstddef>
#include <cstdint>
#include <span>

#include "kickcam/Error.h"
#include "kickcam/duration.h"

namespace kickcam::usb
{
    struct Setup
    {
        uint8_t request_type; // bit 7 set: IN
        uint8_t request;
        uint16_t value;
        uint16_t index;
    };

    struct Completion
    {
        std::size_t slot;
        std::size_t length; // bytes received
        int error;          // 0, else the transfer's errno: EOVERFLOW, ENOENT or ECONNRESET once discarded...
    };

    class Usb
    {
    public:
        static constexpr std::size_t SLOTS = 64;

        virtual ~Usb() = default;

        // data.size() is wLength. Returns the bytes transferred.
        virtual result<std::size_t> control(Setup setup, std::span<uint8_t> data, milliseconds timeout) = 0;

        // Endpoint bit 7 selects IN. Returns the byte count, or std::errc::broken_pipe on a stall.
        virtual result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) = 0;

        virtual result<void> clear_halt(uint8_t endpoint) = 0;

        // Use a free slot and keep its buffer untouched until reap.
        virtual result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) = 0;

        // Returns the next completed transfer or Errc::timeout at the deadline. A past deadline polls.
        virtual result<Completion> reap(steady_clock::time_point deadline) = 0;

        // The transfer still comes back from reap, with an error.
        virtual void discard(std::size_t slot) = 0;

        // Polls ready while a finished transfer waits for reap.
        virtual pollfd descriptor() const = 0;

        // Requires no transfers in flight. Setting the configuration again resets endpoints after a transfer error.
        virtual result<void> reset() = 0;
    };
}

#endif
