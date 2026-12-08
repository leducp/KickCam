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
#include "common/FakeTransfers.h"
#include "common/UsbRequest.h"

namespace kickcam
{
    // Models an Altair 178C3. Control transfers use the announced key. Streaming sends stale runs first, then four
    // bytes and the requested frames at the programmed size and format. Each run ends in a short packet. Unplugged,
    // every control request fails with Errc::device_lost too.
    class FakeTouptek : public FakeTransfers
    {
    public:
        FakeTouptek();

        static uint8_t pixel(uint32_t frame, std::size_t i);

        result<std::size_t> control(usb::Setup setup, std::span<uint8_t> data, milliseconds timeout) override;
        result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override;
        result<void> clear_halt(uint8_t endpoint) override;
        result<void> reset() override;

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
        std::function<bool(UsbRequest const&)> fails; // a matching control transfer fails, once recorded

        uint32_t frames_sent{0};
        uint32_t resets{0};

    private:
        bool progress() override;
        bool next_run();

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
