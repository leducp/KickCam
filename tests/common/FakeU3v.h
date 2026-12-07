#ifndef KICKCAM_TESTS_COMMON_FAKE_U3V_H
#define KICKCAM_TESTS_COMMON_FAKE_U3V_H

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

        // GenCP 1.3, USB3 Vision 1.0, a 100 ms response time, 1024-byte commands and acknowledges, a stream and events,
        // and the XML of features() in plain text.
        FakeU3v();

        // The camera's XML: Width, Height, PixelFormat, PayloadSize, AcquisitionMode, AcquisitionStart and Stop,
        // TestPendingAck, DeviceReset and TLParamsLocked, which AcquisitionStart needs set.
        static std::string features();

        // An acknowledge: the "U3VC" prefix, the CCD, then the SCD.
        static std::vector<uint8_t> ack(uint16_t status, uint16_t command, uint16_t id, std::vector<uint8_t> const& scd);

        // A region; writing at its base again replaces it.
        void store(uint64_t address, std::vector<uint8_t> bytes);
        void store(uint64_t address, uint64_t value, std::size_t size); // little-endian, within a region
        uint64_t value(uint64_t address, std::size_t size);
        void remove(uint64_t address); // the region at that base

        // The XML at XML, as the manifest's only entry: format 0 plain, 1 zipped.
        void serve_xml(std::vector<uint8_t> const& file, uint8_t format);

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

    private:
        // The byte at address when one region holds [address, address + size), else nullptr.
        uint8_t* at(uint64_t address, std::size_t size);

        std::map<uint64_t, std::vector<uint8_t>> memory_;
        std::vector<std::vector<uint8_t>> replies_;
        std::set<uint8_t> halted_;
        int last_id_{-1};
    };
}

#endif
