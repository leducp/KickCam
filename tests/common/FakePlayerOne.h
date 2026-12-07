#ifndef KICKCAM_TESTS_COMMON_FAKE_PLAYER_ONE_H
#define KICKCAM_TESTS_COMMON_FAKE_PLAYER_ONE_H

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "usb/Usb.h"

namespace kickcam
{
    struct UsbRequest
    {
        uint8_t request_type;
        uint8_t request;
        uint16_t value;
        uint16_t index;
        std::vector<uint8_t> data;

        bool operator==(UsbRequest const&) const = default;
    };

    // A Saturn-C SQR at the transfer level: records control transfers, answers the reads, and once started sends
    // frames as 1024-byte packets sized from the window register, with no zero-length packet. Packets arrive while
    // reap() waits, or through arrive(); past its deadline reap() returns only transfers already complete. descriptor()
    // polls ready while a complete transfer waits for reap().
    class FakePlayerOne : public usb::Usb
    {
    public:
        static constexpr uint16_t BRIDGE = 0x12;

        FakePlayerOne();
        ~FakePlayerOne() override;
        FakePlayerOne(FakePlayerOne const&) = delete;
        FakePlayerOne& operator=(FakePlayerOne const&) = delete;

        // Payload byte i of the frame-th frame since the start.
        static uint8_t pixel(uint32_t frame, std::size_t i);

        result<std::size_t> control(usb::Setup setup, std::span<uint8_t> data, milliseconds timeout) override;
        result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override;
        result<void> clear_halt(uint8_t endpoint) override;
        result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) override;
        result<usb::Completion> reap(steady_clock::time_point deadline) override;
        void discard(std::size_t slot) override;
        pollfd descriptor() const override;
        result<void> reset() override;

        std::size_t in_flight() const;

        // Sends up to that many packets into the transfers submitted.
        void arrive(std::size_t packets);

        std::vector<UsbRequest> requests;
        std::string serial{"CAMTEST0000000000042"};
        int16_t temperature{261};

        // Frames since the start, as the camera numbers them from 0.
        std::set<uint32_t> bad_headers;
        std::set<uint32_t> bad_trailers;
        std::set<uint32_t> skipped;   // the camera drops them: a counter gap
        std::set<uint32_t> truncated; // cut short, as after a long host stall

        steady_clock::time_point started{};                                  // when C 00 = 10 came
        std::vector<std::pair<uint8_t, steady_clock::time_point>> phases{}; // C 06 writes
        uint32_t starts{0};
        uint32_t resets{0};
        uint32_t frames_sent{0};
        std::size_t peak_bytes{0}; // of the transfers submitted at once

        std::function<bool(UsbRequest const&)> fails; // a matching control transfer fails, once sent
        std::error_code reap_error{};
        bool stuck{false}; // discard does nothing: the transfers stay in flight

    private:
        struct Pending
        {
            std::size_t slot;
            std::span<uint8_t> buffer;
            std::size_t filled;
        };

        void next_frame();
        // False when no data can come before the camera's state changes.
        bool progress();
        void complete(int error);
        void signal();

        // Not deques: a frame path that allocates nothing stays so with the fake.
        std::vector<Pending> pending_;
        std::vector<usb::Completion> completed_;
        int completions_; // an eventfd, readable while completed_ is not empty
        uint32_t payload_{0};
        bool streaming_{false};
        bool long_mode_{false};
        uint32_t credits_{0};        // frames a long exposure lets out
        uint32_t frame_{0};          // since the start
        std::vector<uint8_t> bytes_; // the frame being sent
        std::size_t position_{0};
    };
}

#endif
