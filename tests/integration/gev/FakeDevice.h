#ifndef KICKCAM_TESTS_INTEGRATION_GEV_FAKE_DEVICE_H
#define KICKCAM_TESTS_INTEGRATION_GEV_FAKE_DEVICE_H

#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

#include "kickcam/PixelFormat.h"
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
            drop_command,  // ignore the command
            drop_ack,      // execute the command, do not answer
            duplicate_ack, // answer twice
            wrong_id,      // answer first with another request id
            pending_ack,   // send a PENDING_ACK announcing time, execute and answer after half of it
            delay,         // answer after time
            status,        // answer with this error status, without executing
            wrong_address, // answer a READMEM with another address
            short_count,   // answer a write with one less register or byte written
        };

        Kind kind;
        milliseconds time{};
        uint16_t error{};
    };

    // A frame the fake device streams, and the faults to inject while sending it.
    struct FrameSpec
    {
        uint64_t block_id{1};
        std::vector<uint8_t> payload{};
        uint32_t width{0};
        uint32_t height{0};
        uint32_t pixel_format{pfnc::Mono8};
        uint64_t timestamp{0};
        bool extended{false};              // 64-bit block ids instead of 16-bit ones
        uint16_t trailer_status{0};
        std::vector<uint32_t> lost{};      // packet ids not sent
        bool reversed{false};              // payload packets in reverse order
        std::vector<uint32_t> lost_again{}; // ids lost again on the first PACKETRESEND
        bool forgotten{false};             // PACKETRESEND gets PACKET_UNAVAILABLE
        bool resent{false};                // set by the fake once it answered a PACKETRESEND
        bool marked_resent{false};         // every packet carries the resent marker
        std::size_t stride{0};             // payload bytes per packet; 0 follows SCPS
        uint32_t shortened{0};             // payload packet id sent 100 bytes short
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
        void store_text(uint32_t address, std::string_view text);
        uint32_t load32(uint32_t address) const;
        std::vector<uint8_t> load(uint32_t address, std::size_t size) const;

        // Commands received, faulty and resent ones included.
        int received(gvcp::Command command) const;

        // Commands executed: a resent command is answered again, not executed again.
        int executed(gvcp::Command command) const;

        // Flags of the last discovery command received.
        uint8_t discovery_flags() const;

        // The application holding control, if any.
        std::optional<Endpoint> controller() const;

        // Drops control, as when the heartbeat expires.
        void revoke_control();

        // READREG of this address fails with INVALID_ADDRESS.
        void refuse_read(uint32_t address);

        // Test packets larger than this are lost, as on a network path with that MTU.
        void set_path_mtu(uint16_t mtu);

        // Datagrams the host sent to the stream source port, such as firewall packets.
        int stream_datagrams() const;

        // Sends the frame on the stream channel, cut to the packet size in SCPS.
        void send_frame(FrameSpec const& spec);

        static constexpr MacAddress MAC{{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}};

    private:
        void serve();
        void handle(std::span<uint8_t const> datagram, Endpoint const& from);

        struct Answer
        {
            uint16_t status;
            std::vector<uint8_t> payload;
        };
        Answer execute(gvcp::Command command, std::span<uint8_t const> payload, Endpoint const& from);
        void expire_control();
        void answer(Endpoint const& to, uint16_t status, gvcp::Command command, uint16_t id, std::span<uint8_t const> payload);
        std::size_t data_per_packet(FrameSpec const& spec) const;
        uint32_t trailer_id(FrameSpec const& spec) const;
        void send_packet(FrameSpec const& spec, uint32_t packet_id, uint16_t status, bool resent = false);
        void resend(gvcp::Cmd const& command);

        Socket socket_;
        Socket stream_socket_;
        mutable std::mutex mutex_;
        std::vector<uint8_t> memory_;
        std::deque<Fault> faults_;
        std::map<gvcp::Command, int> received_;
        std::map<gvcp::Command, int> executed_;
        std::optional<uint16_t> last_id_;
        Endpoint last_sender_;
        Answer last_answer_{};
        uint8_t discovery_flags_{0};
        std::optional<Endpoint> controller_;
        uint16_t path_mtu_{UINT16_MAX};
        std::vector<uint32_t> unreadable_;
        uint16_t pending_test_packet_{0};
        int stream_datagrams_{0};
        std::deque<FrameSpec> sent_frames_;
        steady_clock::time_point last_seen_;
        std::atomic<bool> stopping_{false};
        std::thread thread_;
    };
}

#endif
