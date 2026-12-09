#ifndef KICKCAM_TESTS_COMMON_FAKE_TRANSFERS_H
#define KICKCAM_TESTS_COMMON_FAKE_TRANSFERS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <system_error>
#include <vector>

#include "usb/Usb.h"

namespace kickcam
{
    // The bulk transfer queue of a fake USB camera. reap() and arrive() deliver packets through progress(). After
    // the deadline reap() returns only completed transfers. The descriptor stays readable while a completion waits.
    class FakeTransfers : public usb::Usb
    {
    public:
        static constexpr std::size_t PACKET = 1024;

        FakeTransfers();
        ~FakeTransfers() override;
        FakeTransfers(FakeTransfers const&) = delete;
        FakeTransfers& operator=(FakeTransfers const&) = delete;

        result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) override;
        result<usb::Completion> reap(steady_clock::time_point deadline) override;
        void discard(std::size_t slot) override;
        pollfd descriptor() const override;

        void arrive(std::size_t packets);
        std::size_t in_flight() const;

        bool unplugged{false};      // submit fails with Errc::device_lost, and reap once no completion waits
        bool stuck{false};          // discard does nothing: the transfers stay in flight
        std::error_code reap_error{};
        std::size_t reaps_ok{0};    // reaps that still succeed once reap_error is set
        std::error_code submit_error{};
        std::size_t peak_bytes{0};  // of the transfers submitted at once
        uint32_t discards{0};

    protected:
        struct Pending
        {
            std::size_t slot;
            std::span<uint8_t> buffer;
            std::size_t filled;
        };

        // Called with a transfer in flight. False when no data can come before the device's state changes.
        virtual bool progress() = 0;
        // Checks a submit before it is queued.
        virtual result<void> accept(uint8_t endpoint, std::span<uint8_t const> buffer);

        // Into the oldest transfer, which completes on a short packet, when full, or with EOVERFLOW.
        void deliver(std::span<uint8_t const> packet);
        void complete(int error);

        // Allocation tests include the fake's frame path.
        std::vector<Pending> pending_;

    private:
        bool advance();
        void signal();

        std::vector<usb::Completion> completed_;
        std::array<int, 2> pipe_{-1, -1}; // readable while completed_ is not empty
    };
}

#endif
