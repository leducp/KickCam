#ifndef KICKCAM_GEV_TRANSMITTER_H
#define KICKCAM_GEV_TRANSMITTER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "kickcam/duration.h"
#include "kickcam/gev/Sender.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    // The Sender of a Server. It reads the channel registers from the server's bootstrap image; the server tells it
    // when the channel opens and closes, and passes it test packet requests and PACKETRESEND commands.
    class Transmitter final : public Sender
    {
    public:
        // bootstrap must outlive the transmitter. history: frames held for PACKETRESEND.
        Transmitter(Socket socket, std::span<uint8_t const> bootstrap, uint32_t interface_index, uint16_t max_packet_size, std::size_t history);

        std::expected<std::optional<std::span<uint8_t>>, std::error_code> send(Frame const& frame) override;

        uint16_t port() const;

        // The next block id is 1.
        void open();

        // Forgets the frames held.
        void close();

        // A test packet of size bytes with IP and UDP headers, never fragmented.
        void send_test_packet(uint16_t size);

        // Sends packets first to last of a held block again, up to its trailer; a block no longer held gets a
        // PACKET_UNAVAILABLE header per packet id instead. Socket errors lose the packets, as on the wire.
        void resend(uint64_t block_id, uint32_t first, uint32_t last, bool extended);

    private:
        struct Block
        {
            Frame frame;
            uint64_t id;
            std::size_t data_per_packet;
            bool extended;
            bool held;
        };

        struct Channel
        {
            Endpoint to;
            uint16_t packet_size;
            nanoseconds delay;
            bool extended;
            bool dont_fragment;
        };

        Channel channel() const;
        std::expected<void, std::error_code> set_dont_fragment(bool enable);
        std::expected<void, std::error_code> send_packet(Endpoint const& to, Block const& block, uint32_t packet_id, bool resent);
        void pace(steady_clock::time_point& due, nanoseconds delay) const;
        uint32_t trailer_id(Block const& block) const;

        Socket socket_;
        std::span<uint8_t const> bootstrap_;
        uint32_t interface_index_;
        std::vector<Block> history_; // a ring, allocated once
        std::size_t next_slot_{0};
        std::vector<uint8_t> test_data_;
        std::optional<bool> dont_fragment_; // as set on the socket
        uint64_t next_block_{1};
        uint32_t max_packets_{0}; // in a block sent since the channel opened
    };
}

#endif
