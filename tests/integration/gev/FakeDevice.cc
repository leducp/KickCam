#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <deque>
#include <numeric>
#include <tuple>

#include <gtest/gtest.h>

#include "kickcam/Error.h"
#include "kickcam/bytes.h"
#include "kickcam/gev/Server.h"
#include "gev/Bootstrap.h"
#include "gev/Gvsp.h"
#include "gev/Socket.h"
#include "MemoryPort.h"
#include "common/helpers.h"
#include "FakeDevice.h"

namespace kickcam::gev
{
    namespace
    {
        // Test registers, answered before the server sees them: no privilege check, no fault, not counted.
        constexpr uint32_t MIRROR = 0x0F00'0000;
        constexpr uint32_t MEMORY_SIZE = 0x10000;
        constexpr uint32_t REGISTERS = MIRROR + MEMORY_SIZE;
        constexpr uint32_t FAULT = REGISTERS;
        constexpr uint32_t MEMORY_WRITES = REGISTERS + 0x100;
        constexpr uint32_t DISCOVERY_FLAGS = REGISTERS + 0x104;
        constexpr uint32_t STREAM_DATAGRAMS = REGISTERS + 0x108;
        constexpr uint32_t PATH_MTU = REGISTERS + 0x200;
        constexpr uint32_t RECEIVED = REGISTERS + 0x400; // 4 bytes per command code
        constexpr uint32_t FRAME = REGISTERS + 0x800;
        constexpr uint32_t STOP = REGISTERS + 0xFFC;
        constexpr uint32_t FRAME_DATA = REGISTERS + 0x10000;
        constexpr uint32_t END = FRAME_DATA + 0x10000;

        // FRAME and FAULT carry native structs between threads of the same process.
        struct FrameHeader
        {
            uint64_t block_id;
            uint64_t timestamp;
            uint64_t lost; // bit n: packet n
            uint64_t lost_again;
            uint32_t size;
            uint32_t width;
            uint32_t height;
            uint32_t pixel_format;
            uint32_t stride;
            uint32_t shortened;
            uint32_t trailer_height;
            uint16_t trailer_status;
            bool extended;
            bool reversed;
            bool forgotten;
            bool marked_resent;
            bool jpeg;
            bool padded;
        };
        static_assert(sizeof(FrameHeader) % 4 == 0 and sizeof(Fault) % 4 == 0);

        bool has(uint64_t ids, uint32_t id)
        {
            return id < 64 and ((ids >> id) & 1) != 0;
        }

        gvcp::Command acknowledge(gvcp::Command command)
        {
            return static_cast<gvcp::Command>(static_cast<uint16_t>(command) + 1);
        }

        class Fake
        {
        public:
            Fake()
            {
                memory_.memory.resize(MEMORY_SIZE);
                ServerOptions options;
                options.identity.info = {"KickCam", "FakeDevice", "0123456789abcdef", "1.0", "bench"};
                options.identity.mac = FakeDevice::MAC;
                options.identity.control = {{{127, 0, 0, 1}}, 0, 0};
                options.identity.netmask = {{255, 0, 0, 0}};
                options.identity.gateway = {{127, 0, 0, 254}};
                options.max_packet_size = 9000;
                auto server = Server::open(options, memory_);
                assert(server);
                server_ = std::move(*server);
                store32(MIRROR + bootstrap::GVCP_CAPABILITY, bootstrap::CAPABILITY_WRITEMEM);
                store32(MIRROR + bootstrap::SCPS, 1400);
                store32(MIRROR + bootstrap::SCSP, stream_socket_.port());
                store32(PATH_MTU, UINT16_MAX);
            }

            Endpoint endpoint() const
            {
                return server_->endpoint();
            }

            void run()
            {
                while (not stopped_)
                {
                    auto request = server_->receive(steady_clock::now() + 100ms);
                    if (not request and request.error() != Errc::timeout)
                    {
                        return;
                    }
                    std::array<uint8_t, 64> datagram;
                    while (stream_socket_.receive(datagram, steady_clock::now()))
                    {
                        increment(STREAM_DATAGRAMS);
                    }
                    if (request)
                    {
                        handle(*request);
                    }
                }
            }

        private:
            struct Sent
            {
                FrameHeader header;
                std::vector<uint8_t> payload;
                bool resent;
            };

            void handle(Server::Request request)
            {
                auto const command = gvcp::decode_command(request.datagram);
                if (serve_test_registers(*command, request.from))
                {
                    return;
                }
                increment(RECEIVED + 4 * static_cast<uint32_t>(command->command));
                if (command->command == gvcp::Command::discovery)
                {
                    store32(DISCOVERY_FLAGS, command->flags);
                }
                // The fake keeps its own frames. The server sender has no resend history.
                if (command->command == gvcp::Command::packet_resend)
                {
                    if (not resend(*command))
                    {
                        std::ignore = server_->answer(request);
                    }
                    return;
                }

                Fault fault{Fault::delay};
                if (not faults_.empty())
                {
                    fault = faults_.front();
                    faults_.pop_front();
                }
                if (fault.kind == Fault::drop_command)
                {
                    return;
                }
                if (fault.kind == Fault::status)
                {
                    reply(request.from, gvcp::encode_ack(packet_, fault.error, acknowledge(command->command), command->id, {}));
                    return;
                }
                int pending_acks = 0;
                if (fault.kind == Fault::pending_ack)
                {
                    pending_acks = 1;
                }
                if (fault.kind == Fault::pending_acks)
                {
                    pending_acks = 5;
                }
                for (int i = 0; i < pending_acks; ++i)
                {
                    std::array<uint8_t, 4> announce{};
                    store<std::endian::big, uint16_t>(&announce[2], static_cast<uint16_t>(fault.time.count()));
                    reply(request.from, gvcp::encode_ack(packet_, 0, gvcp::Command::pending_ack, command->id, announce));
                    std::this_thread::sleep_for(fault.time / 2);
                }

                gvcp::Packet limited;
                if (command->command == gvcp::Command::write_reg)
                {
                    request.datagram = limit_test_packets(request.datagram, limited);
                }
                Server::Answer const answer = server_->answer(request);
                store32(MEMORY_WRITES, static_cast<uint32_t>(memory_.writes));
                if (answer.datagram.empty() or fault.kind == Fault::drop_ack)
                {
                    return;
                }
                if (fault.kind == Fault::wrong_id)
                {
                    std::vector<uint8_t> const garbage(answer.datagram.size() - gvcp::HEADER_SIZE, 0xEE);
                    reply(answer.to, gvcp::encode_ack(packet_, 0, acknowledge(command->command), static_cast<uint16_t>(command->id + 0x100), garbage));
                }
                std::ranges::copy(answer.datagram, packet_.begin());
                auto const altered = std::span{packet_}.first(answer.datagram.size());
                if (fault.kind == Fault::wrong_address)
                {
                    altered[gvcp::HEADER_SIZE + 3] ^= 0x04;
                }
                if (fault.kind == Fault::short_count)
                {
                    uint16_t const written = load<std::endian::big, uint16_t>(&altered[gvcp::HEADER_SIZE + 2]);
                    store<std::endian::big, uint16_t>(&altered[gvcp::HEADER_SIZE + 2], static_cast<uint16_t>(written - 1));
                }
                if (fault.kind == Fault::duplicate_ack)
                {
                    reply(answer.to, altered);
                }
                if (fault.kind == Fault::delay)
                {
                    std::this_thread::sleep_for(fault.time);
                }
                reply(answer.to, altered);
            }

            bool serve_test_registers(gvcp::Cmd const& command, Endpoint const& from)
            {
                bool const reads = command.command == gvcp::Command::read_mem;
                if ((not reads and command.command != gvcp::Command::write_mem) or command.payload.size() < 8)
                {
                    return false;
                }
                uint32_t const address = load<std::endian::big, uint32_t>(command.payload.data());
                std::size_t size = command.payload.size() - 4;
                if (reads)
                {
                    size = load<std::endian::big, uint16_t>(&command.payload[6]);
                }
                if (address < MIRROR or address + size > END or size > gvcp::MAX_MEMORY_BLOCK)
                {
                    return false;
                }

                std::array<uint8_t, 4 + gvcp::MAX_MEMORY_BLOCK> answer{};
                std::size_t length = 4;
                if (reads)
                {
                    store<std::endian::big, uint32_t>(answer.data(), address);
                    for (std::size_t i = 0; i < size; ++i)
                    {
                        answer[4 + i] = at(address + i);
                    }
                    length += size;
                }
                else
                {
                    for (std::size_t i = 0; i < size; ++i)
                    {
                        at(address + i) = command.payload[4 + i];
                    }
                    store<std::endian::big, uint32_t>(answer.data(), static_cast<uint32_t>(size));
                }
                if (address == FAULT and not reads)
                {
                    Fault fault;
                    std::memcpy(&fault, &at(FAULT), sizeof fault);
                    faults_.push_back(fault);
                }
                if (address == FRAME and not reads)
                {
                    send_frame();
                }
                if (address == STOP and not reads)
                {
                    stopped_ = true;
                }
                reply(from, gvcp::encode_ack(packet_, gvcp::status::SUCCESS, acknowledge(command.command), command.id, std::span{answer}.first(length)));
                return true;
            }

            // Clears the fire bit of an SCPS write above PATH_MTU: the test packet would not cross the path.
            std::span<uint8_t const> limit_test_packets(std::span<uint8_t const> datagram, gvcp::Packet& copy)
            {
                std::ranges::copy(datagram, copy.begin());
                for (std::size_t offset = gvcp::HEADER_SIZE; offset + 8 <= datagram.size(); offset += 8)
                {
                    uint32_t const value = load<std::endian::big, uint32_t>(&copy[offset + 4]);
                    if (load<std::endian::big, uint32_t>(&copy[offset]) == bootstrap::SCPS and (value & bootstrap::SCPS_SIZE) > load32(PATH_MTU))
                    {
                        store<std::endian::big, uint32_t>(&copy[offset + 4], value & ~bootstrap::SCPS_FIRE_TEST_PACKET);
                    }
                }
                return std::span{copy}.first(datagram.size());
            }

            void send_frame()
            {
                Sent sent{};
                std::memcpy(&sent.header, &at(FRAME), sizeof sent.header);
                auto const data = std::span{test_}.subspan(FRAME_DATA - REGISTERS, sent.header.size);
                sent.payload.assign(data.begin(), data.end());
                sent_.push_back(std::move(sent));
                if (sent_.size() > 4)
                {
                    sent_.pop_front();
                }
                Sent const& frame = sent_.back();

                std::vector<uint32_t> order(trailer_id(frame) + 1);
                std::iota(order.begin(), order.end(), 0u);
                if (frame.header.reversed)
                {
                    std::reverse(order.begin() + 1, order.end() - 1);
                }
                for (uint32_t packet_id : order)
                {
                    if (not has(frame.header.lost, packet_id))
                    {
                        send_packet(frame, packet_id, frame.header.marked_resent);
                    }
                }
            }

            bool resend(gvcp::Cmd const& command)
            {
                auto const request = gvcp::decode_resend(command);
                if (not request)
                {
                    return true;
                }
                auto sent = std::ranges::find_if(sent_, [&](Sent const& frame) { return frame.header.block_id == request->block_id; });
                if (sent == sent_.end() or sent->header.forgotten)
                {
                    return false;
                }
                bool const first_round = not sent->resent;
                sent->resent = true;

                uint32_t const last = std::min(request->last, trailer_id(*sent));
                for (uint32_t packet_id = request->first; packet_id <= last; ++packet_id)
                {
                    if (not first_round or not has(sent->header.lost_again, packet_id))
                    {
                        send_packet(*sent, packet_id, true);
                    }
                }
                return true;
            }

            std::size_t data_per_packet(FrameHeader const& header)
            {
                if (header.stride != 0)
                {
                    return header.stride;
                }
                return gvsp::data_per_packet(load32(MIRROR + bootstrap::SCPS) & bootstrap::SCPS_SIZE, header.extended);
            }

            uint32_t trailer_id(Sent const& frame)
            {
                return gvsp::trailer_id(frame.payload.size(), data_per_packet(frame.header));
            }

            void send_packet(Sent const& frame, uint32_t packet_id, bool resent)
            {
                FrameHeader const& spec = frame.header;
                Endpoint destination;
                std::ranges::copy(server_->bootstrap().subspan(bootstrap::SCDA, 4), destination.address.bytes.begin());
                destination.port = static_cast<uint16_t>(load32(MIRROR + bootstrap::SCP) & bootstrap::SCP_HOST_PORT);

                uint32_t const trailer = trailer_id(frame);
                gvsp::Packet header{};
                header.block_id = spec.block_id;
                header.packet_id = packet_id;
                header.format = gvsp::Format::payload;
                header.extended = spec.extended;
                std::array<uint8_t, gvsp::IMAGE_LEADER_SIZE> fields{};
                std::span<uint8_t const> data;
                std::vector<uint8_t> padded;
                uint16_t status = 0;
                uint16_t payload_type = gvsp::IMAGE;
                if (spec.jpeg)
                {
                    payload_type = gvsp::JPEG;
                }
                if (packet_id == 0)
                {
                    header.format = gvsp::Format::leader;
                    gvsp::Leader leader{};
                    leader.payload_type = payload_type;
                    leader.timestamp = spec.timestamp;
                    leader.pixel_format = spec.pixel_format;
                    leader.width = spec.width;
                    leader.height = spec.height;
                    leader.payload_data_size = frame.payload.size();
                    leader.tick_frequency = 1'000'000'000;
                    leader.data_format = gvsp::ENUMCS_SYCC;
                    leader.jpeg_flag = gvsp::JPEG_ENUMCS;
                    data = gvsp::encode_leader(fields, leader);
                }
                else if (packet_id == trailer)
                {
                    header.format = gvsp::Format::trailer;
                    uint32_t height = spec.height;
                    if (spec.trailer_height != 0)
                    {
                        height = spec.trailer_height;
                    }
                    data = gvsp::encode_trailer(fields, payload_type, height);
                    status = spec.trailer_status;
                }
                else
                {
                    std::size_t const per_packet = data_per_packet(spec);
                    std::size_t const offset = (packet_id - 1) * per_packet;
                    data = std::span{frame.payload}.subspan(offset, std::min(per_packet, frame.payload.size() - offset));
                    if (packet_id == spec.shortened)
                    {
                        data = data.first(data.size() - 100);
                    }
                    if (spec.padded)
                    {
                        padded.assign(data.begin(), data.end());
                        padded.resize(per_packet);
                        data = padded;
                    }
                }
                if (resent and spec.extended)
                {
                    header.flag = gvsp::RESENT_FLAG;
                }
                if (resent and not spec.extended and status == 0)
                {
                    status = gvsp::RESENT_STATUS;
                }
                header.status = status;

                std::array<uint8_t, gvsp::EXTENDED_HEADER_SIZE> encoded;
                std::ignore = stream_socket_.send(destination, gvsp::encode(encoded, header), data);
            }

            void reply(Endpoint const& to, std::span<uint8_t const> datagram)
            {
                std::ignore = server_->reply(to, datagram);
            }

            // A test register address: the bootstrap image, the memory map, then the registers past the mirror.
            uint8_t& at(uint64_t address)
            {
                uint64_t const offset = address - MIRROR;
                if (offset < bootstrap::MANUFACTURER_SPACE)
                {
                    return server_->bootstrap()[offset];
                }
                if (offset < MEMORY_SIZE)
                {
                    return memory_.memory[offset];
                }
                return test_[offset - MEMORY_SIZE];
            }

            uint32_t load32(uint32_t address)
            {
                return load<std::endian::big, uint32_t>(&at(address));
            }

            void store32(uint32_t address, uint32_t value)
            {
                store<std::endian::big, uint32_t>(&at(address), value);
            }

            void increment(uint32_t address)
            {
                store32(address, load32(address) + 1);
            }

            genapi::MemoryPort memory_;
            std::unique_ptr<Server> server_;
            Socket stream_socket_ = open_socket();
            std::vector<uint8_t> test_ = std::vector<uint8_t>(END - REGISTERS);
            std::deque<Fault> faults_;
            std::deque<Sent> sent_;
            gvcp::Packet packet_;
            bool stopped_{false};
        };
    }

    FakeDevice::FakeDevice()
    {
        auto fake = std::make_unique<Fake>();
        endpoint_ = fake->endpoint();
        thread_ = std::thread{[fake = std::move(fake)] { fake->run(); }};
        auto backdoor = Device::open(endpoint_, {.timeout = 1s, .retries = 0});
        assert(backdoor);
        backdoor_ = std::move(*backdoor);
    }

    FakeDevice::~FakeDevice()
    {
        write_word(STOP, 1);
        thread_.join();
    }

    Endpoint FakeDevice::endpoint() const
    {
        return endpoint_;
    }

    void FakeDevice::inject(Fault fault)
    {
        write_register(FAULT, {reinterpret_cast<uint8_t const*>(&fault), sizeof fault});
    }

    void FakeDevice::store(uint32_t address, std::span<uint8_t const> bytes)
    {
        write_register(MIRROR + address, bytes);
    }

    void FakeDevice::store32(uint32_t address, uint32_t value)
    {
        write_word(MIRROR + address, value);
    }

    void FakeDevice::store_text(uint32_t address, std::string_view text)
    {
        store(address, {reinterpret_cast<uint8_t const*>(text.data()), text.size()});
    }

    uint32_t FakeDevice::load32(uint32_t address) const
    {
        return read_word(MIRROR + address);
    }

    std::vector<uint8_t> FakeDevice::load(uint32_t address, std::size_t size) const
    {
        std::vector<uint8_t> bytes(size);
        EXPECT_TRUE(backdoor_->read(MIRROR + address, bytes));
        return bytes;
    }

    int FakeDevice::received(gvcp::Command command) const
    {
        return static_cast<int>(read_word(RECEIVED + 4 * static_cast<uint32_t>(command)));
    }

    int FakeDevice::memory_writes() const
    {
        return static_cast<int>(read_word(MEMORY_WRITES));
    }

    uint8_t FakeDevice::discovery_flags() const
    {
        return static_cast<uint8_t>(read_word(DISCOVERY_FLAGS));
    }

    void FakeDevice::set_path_mtu(uint16_t mtu)
    {
        write_word(PATH_MTU, mtu);
    }

    int FakeDevice::stream_datagrams() const
    {
        return static_cast<int>(read_word(STREAM_DATAGRAMS));
    }

    void FakeDevice::send_frame(FrameSpec const& spec)
    {
        FrameHeader header{};
        header.block_id = spec.block_id;
        header.timestamp = spec.timestamp;
        for (uint32_t id : spec.lost)
        {
            header.lost |= uint64_t{1} << id;
        }
        for (uint32_t id : spec.lost_again)
        {
            header.lost_again |= uint64_t{1} << id;
        }
        header.size = static_cast<uint32_t>(spec.payload.size());
        header.width = spec.width;
        header.height = spec.height;
        header.pixel_format = spec.pixel_format;
        header.stride = static_cast<uint32_t>(spec.stride);
        header.shortened = spec.shortened;
        header.trailer_height = spec.trailer_height;
        header.trailer_status = spec.trailer_status;
        header.extended = spec.extended;
        header.reversed = spec.reversed;
        header.forgotten = spec.forgotten;
        header.marked_resent = spec.marked_resent;
        header.jpeg = spec.jpeg;
        header.padded = spec.padded;

        write_register(FRAME_DATA, spec.payload);
        write_register(FRAME, {reinterpret_cast<uint8_t const*>(&header), sizeof header});
    }

    uint32_t FakeDevice::read_word(uint32_t address) const
    {
        std::array<uint8_t, 4> bytes{};
        EXPECT_TRUE(backdoor_->read(address, bytes));
        return kickcam::load<std::endian::big, uint32_t>(bytes.data());
    }

    void FakeDevice::write_word(uint32_t address, uint32_t value)
    {
        std::array<uint8_t, 4> bytes;
        kickcam::store<std::endian::big, uint32_t>(bytes.data(), value);
        write_register(address, bytes);
    }

    void FakeDevice::write_register(uint32_t address, std::span<uint8_t const> bytes)
    {
        std::vector<uint8_t> padded(bytes.begin(), bytes.end());
        padded.resize((padded.size() + 3) / 4 * 4);
        EXPECT_TRUE(backdoor_->write(address, padded));
    }
}
