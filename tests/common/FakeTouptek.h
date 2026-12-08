#ifndef KICKCAM_TESTS_COMMON_FAKE_TOUPTEK_H
#define KICKCAM_TESTS_COMMON_FAKE_TOUPTEK_H

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "touptek/VendorRequests.h"
#include "common/UsbRequest.h"
#include "usb/Usb.h"

namespace kickcam
{
    // Models an Altair 178C3. Control transfers use the announced key. Streaming sends stale runs first, then four
    // bytes and the requested frames at the programmed size and format. Each run ends in a short packet. reap() and
    // arrive() deliver packets. After the deadline reap() returns only completed transfers. The descriptor stays
    // readable while a completion waits.
    class FakeTouptek : public usb::Usb
    {
    public:
        FakeTouptek();
        ~FakeTouptek() override;
        FakeTouptek(FakeTouptek const&) = delete;
        FakeTouptek& operator=(FakeTouptek const&) = delete;

        static uint8_t pixel(uint32_t frame, std::size_t i);

        result<std::size_t> control(usb::Setup setup, std::span<uint8_t> data, milliseconds timeout) override;
        result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override;
        result<void> clear_halt(uint8_t endpoint) override;
        result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) override;
        result<usb::Completion> reap(steady_clock::time_point deadline) override;
        void discard(std::size_t slot) override;
        pollfd descriptor() const override;
        result<void> reset() override;

        void arrive(std::size_t packets);

        std::size_t in_flight() const;
        bool sending() const; // runs or frames are left to send
        uint16_t controller(uint16_t reg) const;
        uint8_t sensor(uint16_t reg) const;

        std::vector<UsbRequest> requests;
        std::string firmware{"1.5.0.20180706"};
        std::string hardware{"2.0"};
        std::string serial{"AA220823131143178C3E2ABF50A30D9"};
        uint32_t serial_offset{7341}; // where the EEPROM keeps the serial number
        uint16_t temperature{0x16a0}; // 22.625 C
        uint8_t written{touptek::WRITTEN};

        // Frame 0 follows the first frame count write.
        std::vector<std::size_t> stale;        // sizes of runs left from an earlier stream, sent at the next start
        std::map<uint32_t, std::size_t> extra; // a run of that size before the frame
        std::set<uint32_t> truncated;
        std::set<uint32_t> stalled;            // the transfer that would take the frame's first packet fails
        bool unplugged{false};                 // every request and transfer fails with Errc::device_lost
        bool stuck{false};                     // discard does nothing: the transfers stay in flight
        std::error_code reap_error{};
        std::function<bool(UsbRequest const&)> fails; // a matching control transfer fails, once recorded

        uint32_t frames_sent{0};
        std::size_t peak_bytes{0}; // of the transfers submitted at once
        uint32_t resets{0};
        uint32_t discards{0};

    private:
        struct Pending
        {
            std::size_t slot;
            std::span<uint8_t> buffer;
            std::size_t filled;
        };

        bool progress();
        bool next_run();
        void complete(int error);
        void signal();

        // Allocation tests include the fake's frame path.
        std::vector<Pending> pending_;
        std::vector<usb::Completion> completed_;
        int completions_; // an eventfd, readable while completed_ is not empty
        uint16_t key_{0};
        bool keyed_{false};
        std::array<uint16_t, 0x10000> controllers_{};
        std::array<uint8_t, 0x10000> sensors_{};
        std::vector<uint8_t> eeprom_;
        bool woken_{false};
        uint16_t run_state_{0};
        std::vector<std::size_t> small_; // runs to send before the frames
        uint32_t frames_left_{0};        // 0xffff: until stopped
        uint32_t frame_{0};
        std::vector<uint8_t> bytes_;
        std::size_t position_{0};
        bool stalling_{false};
    };
}

#endif
