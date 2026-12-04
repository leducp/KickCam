#ifndef KICKCAM_TESTS_INTEGRATION_GEV_FAKE_DEVICE_H
#define KICKCAM_TESTS_INTEGRATION_GEV_FAKE_DEVICE_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#include "kickcam/duration.h"
#include "kickcam/gev/Address.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    struct Fault
    {
        enum Kind
        {
            drop_command, // ignore the command
        };

        Kind kind;
    };

    // A GigE Vision device on loopback UDP, with a register map and injected faults.
    class FakeDevice
    {
    public:
        FakeDevice();
        ~FakeDevice();

        Endpoint endpoint() const;

        // Faults apply in order, one per command received.
        void inject(Fault fault);

        void store(uint32_t address, std::span<uint8_t const> bytes);
        void store32(uint32_t address, uint32_t value);

        // Flags of the last discovery command received.
        uint8_t discovery_flags() const;

        static constexpr MacAddress MAC{{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}};

    private:
        void serve();
        void handle(std::span<uint8_t const> datagram, Endpoint const& from);
        void answer(Endpoint const& to, uint16_t status, gvcp::Command command, uint16_t id, std::span<uint8_t const> payload);
        void store_text(uint32_t address, std::string_view text);

        Socket socket_;
        mutable std::mutex mutex_;
        std::vector<uint8_t> memory_;
        std::deque<Fault> faults_;
        uint8_t discovery_flags_{0};
        std::atomic<bool> stopping_{false};
        std::thread thread_;
    };
}

#endif
