#ifndef KICKCAM_TESTS_INTEGRATION_GEV_FAKE_DEVICE_H
#define KICKCAM_TESTS_INTEGRATION_GEV_FAKE_DEVICE_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

#include "kickcam/PixelFormat.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Address.h"
#include "kickcam/gev/Device.h"
#include "gev/Gvcp.h"

namespace kickcam::gev
{
    struct Fault
    {
        enum Kind
        {
            drop_command,
            drop_ack,      // execute the command, do not answer
            duplicate_ack,
            wrong_id,      // answer first with another request id
            pending_ack,   // send a PENDING_ACK announcing time, execute and answer after half of it
            pending_acks,  // send five PENDING_ACKs announcing time, half of it apart, then execute and answer
            delay,
            status,        // answer with this error status, without executing
            wrong_address, // answer a READMEM with another address
            short_count,   // answer a write with one less register or byte written
        };

        Kind kind;
        milliseconds time{};
        uint16_t error{};
    };

    struct FrameSpec
    {
        uint64_t block_id{1};
        std::vector<uint8_t> payload{};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t pixel_format{pfnc::Mono8};
        uint64_t timestamp{0};
        bool extended{false};
        uint16_t trailer_status{0};
        std::vector<uint32_t> lost{};      // packet ids not sent, below 64
        bool reversed{false};
        std::vector<uint32_t> lost_again{}; // ids lost again on the first PACKETRESEND, below 64
        bool forgotten{false};             // PACKETRESEND gets PACKET_UNAVAILABLE
        bool marked_resent{false};
        std::size_t stride{0};             // payload bytes per packet; 0 follows SCPS
        uint32_t shortened{0};             // payload packet id sent 100 bytes short
        bool jpeg{false};                  // a JPEG block, its leader bound the payload's size
        bool padded{false};                // the last payload packet filled to the stride with zeros
        uint32_t trailer_height{0};        // the image trailer's height; 0 repeats the leader's
    };

    // The peer thread shares no test state. Test methods use loopback GVCP to access the fake's registers.
    class FakeDevice
    {
    public:
        FakeDevice();
        ~FakeDevice();

        Endpoint endpoint() const;

        // Faults apply in order, one per command received.
        void inject(Fault fault);

        // Direct accesses below 0x10000 have no side effects except that clearing CCP drops control.
        void store(uint32_t address, std::span<uint8_t const> bytes);
        void store32(uint32_t address, uint32_t value);
        void store_text(uint32_t address, std::string_view text);
        uint32_t load32(uint32_t address) const;
        std::vector<uint8_t> load(uint32_t address, std::size_t size) const;

        // Commands received, faulty and resent ones included.
        int received(gvcp::Command command) const;

        int memory_writes() const;

        uint8_t discovery_flags() const;

        // Test packets larger than this are lost, as on a network path with that MTU.
        void set_path_mtu(uint16_t mtu);

        // Datagrams the host sent to the stream source port, such as firewall packets.
        int stream_datagrams() const;

        // Sends the frame on the stream channel, cut to the packet size in SCPS, and returns once it left.
        void send_frame(FrameSpec const& spec);

        static constexpr MacAddress MAC{{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}};

    private:
        uint32_t read_word(uint32_t address) const;
        void write_word(uint32_t address, uint32_t value);
        void write_register(uint32_t address, std::span<uint8_t const> bytes);

        Endpoint endpoint_;
        std::thread thread_;
        std::unique_ptr<Device> backdoor_;
    };
}

#endif
