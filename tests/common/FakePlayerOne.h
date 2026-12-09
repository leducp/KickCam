#ifndef KICKCAM_TESTS_COMMON_FAKE_PLAYER_ONE_H
#define KICKCAM_TESTS_COMMON_FAKE_PLAYER_ONE_H

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <system_error>
#include <vector>

#include "common/FakeTransfers.h"
#include "common/UsbRequest.h"

namespace kickcam
{
    // Models a Saturn-C SQR. The window register sets frame size. Full 1024-byte packets have no terminating
    // zero-length packet.
    class FakePlayerOne : public FakeTransfers
    {
    public:
        static constexpr uint16_t BRIDGE = 0x12;

        static uint8_t pixel(uint32_t frame, std::size_t i);

        result<std::size_t> control(usb::Setup setup, std::span<uint8_t> data, milliseconds timeout) override;
        result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override;
        result<void> clear_halt(uint8_t endpoint) override;
        result<void> reset() override;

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

        std::function<bool(UsbRequest const&)> fails; // a matching control transfer fails, once sent
        std::error_code failure{make_error_code(Errc::device_error)};

    private:
        void next_frame();
        bool progress() override;

        uint32_t payload_{0};
        bool streaming_{false};
        bool long_mode_{false};
        uint32_t credits_{0};        // frames a long exposure lets out
        uint32_t frame_{0};
        std::vector<uint8_t> bytes_;
        std::size_t position_{0};
    };
}

#endif
