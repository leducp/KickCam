#ifndef KICKCAM_TESTS_COMMON_FAKE_U3V_H
#define KICKCAM_TESTS_COMMON_FAKE_U3V_H

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "usb/Usb.h"

namespace kickcam
{
    // A USB3 Vision camera at the transfer level, without threads: each command sent to the control interface queues
    // its replies for the next bulk IN transfers, from a memory of byte-addressed regions; an address outside them
    // answers GENCP_INVALID_ADDRESS. Endpoint 0 answers string descriptors and endpoint halts. Its bytes are decoded
    // and encoded here, independently of the host's GenCP code.
    //
    // With Stream Enable and AcquisitionStart set, it sends image blocks as the SIRM latched at enable lays them out,
    // in 1024-byte packets; a transfer sent short ends with a short or zero-length packet. Packets arrive while reap()
    // waits, or through arrive(); past its deadline reap() returns only transfers already complete. descriptor() polls
    // ready while a complete transfer waits for reap().
    class FakeU3v : public usb::Usb
    {
    public:
        static constexpr uint8_t COMMAND = 0x01;
        static constexpr uint8_t ACK = 0x81;
        static constexpr uint8_t EVENT = 0x82;
        static constexpr uint8_t STREAM = 0x83;
        static constexpr uint64_t SBRM = 0x20000;
        static constexpr uint64_t SIRM = 0x30000;
        static constexpr uint64_t EIRM = 0x40000;
        static constexpr uint64_t MANIFEST = 0x50000;
        static constexpr uint64_t XML = 0x60000;
        static constexpr uint64_t FEATURES = 0x100000;
        static constexpr std::size_t LEADER = 52;
        static constexpr std::size_t TRAILER = 32;

        // GenCP 1.3, USB3 Vision 1.0, a 100 ms response time, 1024-byte commands and acknowledges, a stream aligned to
        // 1024 bytes and events, and the XML of features() in plain text.
        FakeU3v();
        ~FakeU3v() override;
        FakeU3v(FakeU3v const&) = delete;
        FakeU3v& operator=(FakeU3v const&) = delete;

        // The camera's XML: Width, Height, PixelFormat, PayloadSize, AcquisitionMode, AcquisitionStart and Stop,
        // TestPendingAck, DeviceReset and TLParamsLocked, which AcquisitionStart needs set. PayloadSize and SI
        // Required Payload Size follow Width x Height.
        static std::string features();

        // An acknowledge: the "U3VC" prefix, the CCD, then the SCD.
        static std::vector<uint8_t> ack(uint16_t status, uint16_t command, uint16_t id, std::vector<uint8_t> const& scd);

        // Payload byte i of the block-th block since construction; its leader timestamp is (block + 1) us.
        static uint8_t pixel(uint64_t block, std::size_t i);

        // A region; writing at its base again replaces it.
        void store(uint64_t address, std::vector<uint8_t> bytes);
        void store(uint64_t address, uint64_t value, std::size_t size); // little-endian, within a region
        uint64_t value(uint64_t address, std::size_t size);
        void remove(uint64_t address); // the region at that base

        // The XML at XML, as the manifest's only entry: format 0 plain, 1 zipped.
        void serve_xml(std::vector<uint8_t> const& file, uint8_t format);

        // Sends up to that many packets into the transfers submitted.
        void arrive(std::size_t packets);
        std::size_t in_flight() const;

        // The transfers in flight finish with ESHUTDOWN; then every call fails with Errc::device_lost.
        void unplug();

        result<std::size_t> control(usb::Setup setup, std::span<uint8_t> data, milliseconds timeout) override;
        result<std::size_t> bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout) override;
        result<void> clear_halt(uint8_t endpoint) override;
        result<void> submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer) override;
        result<usb::Completion> reap(steady_clock::time_point deadline) override;
        void discard(std::size_t slot) override;
        pollfd descriptor() const override;
        result<void> reset() override;

        struct Command
        {
            uint16_t command;
            uint16_t id;
            uint64_t address;
            std::size_t size; // read length, or bytes written

            bool operator==(Command const&) const = default;
        };

        struct Halt
        {
            uint8_t endpoint;
            bool set; // false: cleared

            bool operator==(Halt const&) const = default;
        };

        std::vector<uint8_t> descriptors; // as sysfs gives them: configuration 1 holds the function
        std::map<uint8_t, std::string> strings;

        std::vector<Command> commands;
        std::vector<Halt> halts;
        std::vector<milliseconds> waits; // the timeout of each bulk IN
        int id_errors{0};                // request ids out of sequence, or 0 for a write

        // Rewrites the replies to a command: none for silence, a PENDING_ACK first, any bytes.
        std::function<void(Command const&, std::vector<std::vector<uint8_t>>& replies)> answer;
        std::error_code out_error; // the next bulk OUT fails with it
        std::error_code in_error;  // the next bulk IN fails with it
        std::size_t short_send{0}; // the next bulk OUT reports that many bytes sent

        // Blocks numbered from 0 since construction; block ids restart at 0 at every Stream Enable.
        std::set<uint64_t> dropped;       // never sent: a block id gap
        std::set<uint64_t> short_payload; // half the payload, the other transfers zero-length, status 0xA100
        std::set<uint64_t> overrun;       // status 0xA101
        std::set<uint64_t> padded;        // the first payload transfer short, the others full, all of it claimed valid
        std::set<uint64_t> bad_leader;    // no leader magic
        std::set<uint64_t> wrong_trailer; // the trailer of the next block id
        std::set<uint64_t> chunk_only;    // payload type 0x4000
        std::set<uint64_t> stalled;       // the device halts its stream endpoint instead

        uint64_t blocks{0};         // started
        int enables{0};             // Stream Enable set
        int urb_errors{0};          // stream transfers submitted with another length than the device sends next
        std::size_t peak_bytes{0};  // of the stream transfers in flight at once
        int enomem{0};              // the next submits fail with ENOMEM
        std::error_code reap_error; // every reap fails with it
        bool stuck{false};          // discard does nothing: the transfers stay in flight

    private:
        struct Pending
        {
            std::size_t slot;
            std::span<uint8_t> buffer;
            std::size_t filled;
        };

        struct Packet
        {
            std::size_t offset; // in bytes_
            std::size_t size;   // 0: zero-length
        };

        // The byte at address when one region holds [address, address + size), else nullptr.
        uint8_t* at(uint64_t address, std::size_t size);

        // A write's status before it lands, and what it does after.
        uint16_t refuse(uint64_t address, std::span<uint8_t const> data);
        void written(uint64_t address, std::size_t size);

        // The transfer sizes of a block, as latched at enable: leader, payload transfers, trailer.
        std::size_t layout(std::size_t index) const;
        std::size_t transfers() const;
        void send(std::size_t offset, std::size_t size, std::size_t programmed);
        // False when the device has no block to send; a stall halts the endpoint instead.
        bool next_block();
        // False when no data can come before the device's state changes.
        bool progress();
        void complete(int error);
        void signal();

        std::map<uint64_t, std::vector<uint8_t>> memory_;
        std::vector<std::vector<uint8_t>> replies_;
        std::set<uint8_t> halted_;
        int last_id_{-1};

        // Not deques: a frame path that allocates nothing stays so with the fake.
        std::vector<Pending> pending_;
        std::vector<usb::Completion> completed_;
        std::array<int, 2> pipe_{-1, -1}; // readable while completed_ is not empty
        bool lost_{false};
        bool enabled_{false};
        bool acquiring_{false};
        std::array<uint32_t, 6> latched_{}; // leader, transfer size, count, final 1, final 2, trailer
        uint64_t block_id_{0};
        std::size_t submitted_{0};          // stream transfers since the enable
        std::vector<uint8_t> bytes_;        // the block being sent
        std::vector<Packet> packets_;
        std::size_t next_packet_{0};
    };
}

#endif
