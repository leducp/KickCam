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
    // An Altair 178C3 at the transfer level. It records control transfers, decodes them with the announced key, and
    // answers the reads. Once its run state is streaming, it sends runs as 1024-byte packets, each run ended by a short
    // packet: the stale runs queued for after a start, then 4 bytes and the frames each frame count write asks for,
    // sized from the window and format registers. Packets arrive while reap() waits, or through arrive(); past its
    // deadline reap() returns only transfers already complete. descriptor() polls ready while a complete transfer
    // waits for reap().
    class FakeTouptek : public usb::Usb
    {
    public:
        FakeTouptek();
        ~FakeTouptek() override;
        FakeTouptek(FakeTouptek const&) = delete;
        FakeTouptek& operator=(FakeTouptek const&) = delete;

        // Payload byte i of the frame-th frame since the stream started.
        static uint8_t pixel(uint32_t frame, std::size_t i);

        result<std::size_t> control(usb::Setup setup, std::span<uint8_t> data, milliseconds timeout) override;
        result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override;
        result<void> clear_halt(uint8_t endpoint) override;
        result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) override;
        result<usb::Completion> reap(steady_clock::time_point deadline) override;
        void discard(std::size_t slot) override;
        pollfd descriptor() const override;
        result<void> reset() override;

        // Sends up to that many packets into the transfers submitted.
        void arrive(std::size_t packets);

        std::size_t in_flight() const;
        uint16_t controller(uint16_t reg) const;
        uint8_t sensor(uint16_t reg) const;

        std::vector<UsbRequest> requests;
        std::string firmware{"1.5.0.20180706"};
        std::string hardware{"2.0"};
        std::string serial{"AA220823131143178C3E2ABF50A30D9"};
        uint32_t serial_offset{7341}; // where the EEPROM keeps the serial number
        uint16_t temperature{0x16a0}; // 22.625 C
        uint8_t written{touptek::WRITTEN}; // what a register write answers

        // Faults. Frames count from 0 since the first frame count write.
        std::vector<std::size_t> stale;        // sizes of runs left from an earlier stream, sent at the next start
        std::map<uint32_t, std::size_t> extra; // a run of that size before the frame
        std::set<uint32_t> truncated;          // the frame comes cut short
        std::set<uint32_t> stalled;            // the transfer that would take the frame's first packet fails
        bool unplugged{false};                 // every request and transfer fails with Errc::device_lost
        bool stuck{false};                     // discard does nothing: the transfers stay in flight
        std::error_code reap_error{};          // reap fails with it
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

        // False when no data can come before the camera's state changes.
        bool progress();
        bool next_run();
        void complete(int error);
        void signal();

        // Not deques: a frame path that allocates nothing stays so with the fake.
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
        std::vector<uint8_t> bytes_;     // the run being sent
        std::size_t position_{0};
        bool stalling_{false};
    };
}

#endif
