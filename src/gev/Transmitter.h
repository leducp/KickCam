#ifndef KICKCAM_GEV_TRANSMITTER_H
#define KICKCAM_GEV_TRANSMITTER_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/duration.h"
#include "kickcam/gev/Sender.h"
#include "gev/Gvcp.h"
#include "gev/Socket.h"

namespace kickcam::gev
{
    class Transmitter final : public Sender
    {
    public:
        // bootstrap must outlive the transmitter. history counts frames available for resend. pace_rate is wire bytes/s
        // with zero GevSCPD, or 0 for no pacing.
        Transmitter(Socket socket, std::span<uint8_t const> bootstrap, uint32_t interface_index, uint16_t max_packet_size, std::size_t history,
                    uint64_t pace_rate);

        result<std::optional<std::span<uint8_t>>> send(Frame const& frame) override;
        result<std::optional<std::span<uint8_t>>> step() override;
        void forget() override;
        std::optional<std::span<uint8_t>> reclaim() override;

        uint16_t port() const;

        // The next block id is 1.
        void open();

        // A test packet of size bytes with IP and UDP headers, never fragmented.
        void send_test_packet(uint16_t size);

        // Resends through the trailer or the last packet sent, at most 64 packets. For discarded blocks, replies with
        // PACKET_UNAVAILABLE per packet ID. Socket errors drop the affected packets.
        void resend(gvcp::Resend const& request);

    private:
        Readiness current_readiness() const override;

        struct Block
        {
            Frame frame;
            uint64_t id;
            std::size_t data_per_packet;
            uint32_t color_space; // EnumCS of a JPEG block
            bool extended;
            bool held;
            bool released; // let go of by forget, until reclaimed
            uint32_t trailer;
            uint32_t sent; // packets that left, from the leader
            steady_clock::time_point due;
            nanoseconds delay;            // GevSCPD, or 0 to pace by rate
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
        result<void> set_dont_fragment(bool enable);
        result<std::size_t> send_packet(Endpoint const& to, Block const& block, uint32_t packet_id, bool resent);
        result<void> send_due(Endpoint const& to, Block& block, steady_clock::time_point now);
        std::optional<std::span<uint8_t>> retire();

        Socket socket_;
        std::span<uint8_t const> bootstrap_;
        uint32_t interface_index_;
        uint64_t pace_rate_;
        std::vector<Block> history_; // a ring, allocated once
        std::size_t next_slot_{0};
        Block current_{}; // in progress while held, until it joins the history
        std::vector<uint8_t> test_data_;
        std::optional<bool> dont_fragment_; // as set on the socket
        uint64_t next_block_{1};
        uint32_t max_packets_{0}; // in a block sent since the channel opened
    };
}

#endif
