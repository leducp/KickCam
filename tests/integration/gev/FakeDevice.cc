#include <algorithm>
#include <array>
#include <cassert>
#include <numeric>
#include <optional>

#include <gtest/gtest.h>

#include "kickcam/bytes.h"
#include "gev/Bootstrap.h"
#include "FakeDevice.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr std::size_t MEMORY_SIZE = 0x10000;
        constexpr std::size_t MAX_BLOCK = 512;

        Socket open_socket()
        {
            auto socket = Socket::open(0);
            assert(socket);
            return std::move(*socket);
        }
    }

    FakeDevice::FakeDevice()
        : socket_{open_socket()}
        , stream_socket_{open_socket()}
        , memory_(MEMORY_SIZE)
    {
        using namespace bootstrap;
        store32(VERSION, 0x00010002);
        store32(DEVICE_MODE, DEVICE_MODE_BIG_ENDIAN | 0x00000001);
        store32(MAC_HIGH, kickcam::load<std::endian::big, uint16_t>(&MAC.bytes[0]));
        store32(MAC_LOW, kickcam::load<std::endian::big, uint32_t>(&MAC.bytes[2]));
        store32(CURRENT_IP, 0x7F000001);
        store32(CURRENT_NETMASK, 0xFF000000);
        store32(CURRENT_GATEWAY, 0x7F0000FE);
        store_text(MANUFACTURER_NAME, "KickCam");
        store_text(MODEL_NAME, "FakeDevice");
        store_text(DEVICE_VERSION, "1.0");
        store_text(SERIAL_NUMBER, "0123456789abcdef");
        store_text(USER_DEFINED_NAME, "bench");
        store32(GVCP_CAPABILITY, CAPABILITY_WRITEMEM);
        store32(HEARTBEAT_TIMEOUT, 300);
        store32(STREAMING_CAPABILITY, STREAMING_SCSP);
        store32(SCSP, stream_socket_.port());
        store32(SCPS, 1400);
        store32(TIMESTAMP_TICK_FREQUENCY_HIGH, 0);
        store32(TIMESTAMP_TICK_FREQUENCY_LOW, 1'000'000);

        thread_ = std::thread{[this] { serve(); }};
    }

    FakeDevice::~FakeDevice()
    {
        stopping_ = true;
        thread_.join();
    }

    Endpoint FakeDevice::endpoint() const
    {
        return {{{127, 0, 0, 1}}, socket_.port(), 0};
    }

    void FakeDevice::inject(Fault fault)
    {
        std::scoped_lock lock{mutex_};
        faults_.push_back(fault);
    }

    void FakeDevice::store(uint32_t address, std::span<uint8_t const> bytes)
    {
        std::scoped_lock lock{mutex_};
        std::ranges::copy(bytes, memory_.begin() + address);
    }

    void FakeDevice::store32(uint32_t address, uint32_t value)
    {
        std::scoped_lock lock{mutex_};
        kickcam::store<std::endian::big, uint32_t>(&memory_[address], value);
    }

    uint32_t FakeDevice::load32(uint32_t address) const
    {
        std::scoped_lock lock{mutex_};
        return kickcam::load<std::endian::big, uint32_t>(&memory_[address]);
    }

    int FakeDevice::executed(gvcp::Command command) const
    {
        std::scoped_lock lock{mutex_};
        auto it = executed_.find(command);
        if (it == executed_.end())
        {
            return 0;
        }
        return it->second;
    }

    void FakeDevice::store_text(uint32_t address, std::string_view text)
    {
        store(address, {reinterpret_cast<uint8_t const*>(text.data()), text.size()});
    }

    void FakeDevice::serve()
    {
        gvcp::Packet buffer;
        while (not stopping_)
        {
            auto received = socket_.receive(buffer, steady_clock::now() + milliseconds{20});
            if (received)
            {
                handle(std::span{buffer}.first(received->size), received->from);
            }
            if (stream_socket_.receive(buffer, steady_clock::now()))
            {
                std::scoped_lock lock{mutex_};
                ++stream_datagrams_;
            }
            expire_control();
        }
    }

    std::vector<uint8_t> FakeDevice::load(uint32_t address, std::size_t size) const
    {
        std::scoped_lock lock{mutex_};
        return {memory_.begin() + address, memory_.begin() + address + static_cast<std::ptrdiff_t>(size)};
    }

    int FakeDevice::received(gvcp::Command command) const
    {
        std::scoped_lock lock{mutex_};
        auto it = received_.find(command);
        if (it == received_.end())
        {
            return 0;
        }
        return it->second;
    }

    uint8_t FakeDevice::discovery_flags() const
    {
        std::scoped_lock lock{mutex_};
        return discovery_flags_;
    }

    std::optional<Endpoint> FakeDevice::controller() const
    {
        std::scoped_lock lock{mutex_};
        return controller_;
    }

    void FakeDevice::refuse_read(uint32_t address)
    {
        std::scoped_lock lock{mutex_};
        unreadable_.push_back(address);
    }

    void FakeDevice::set_path_mtu(uint16_t mtu)
    {
        std::scoped_lock lock{mutex_};
        path_mtu_ = mtu;
    }

    int FakeDevice::stream_datagrams() const
    {
        std::scoped_lock lock{mutex_};
        return stream_datagrams_;
    }

    void FakeDevice::send_frame(FrameSpec const& spec)
    {
        std::unique_lock lock{mutex_};
        sent_frames_.push_back(spec);
        if (sent_frames_.size() > 4)
        {
            sent_frames_.pop_front();
        }
        lock.unlock();

        uint32_t const trailer = trailer_id(spec);
        std::vector<uint32_t> order(trailer - 1);
        std::iota(order.begin(), order.end(), 1u);
        if (spec.reversed)
        {
            std::ranges::reverse(order);
        }
        order.insert(order.begin(), 0);
        order.push_back(trailer);
        for (uint32_t packet_id : order)
        {
            if (std::ranges::find(spec.lost, packet_id) == spec.lost.end())
            {
                send_packet(spec, packet_id, 0, spec.marked_resent);
            }
        }
    }

    std::size_t FakeDevice::data_per_packet(FrameSpec const& spec) const
    {
        if (spec.stride != 0)
        {
            return spec.stride;
        }
        std::size_t header_size = 8;
        if (spec.extended)
        {
            header_size = 20;
        }
        std::scoped_lock lock{mutex_};
        return (kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::SCPS]) & bootstrap::SCPS_SIZE) - 28 - header_size;
    }

    uint32_t FakeDevice::trailer_id(FrameSpec const& spec) const
    {
        std::size_t const per_packet = data_per_packet(spec);
        return static_cast<uint32_t>((spec.payload.size() + per_packet - 1) / per_packet) + 1;
    }

    // Leader (id 0), payload packets, trailer; an error status sends the header alone.
    void FakeDevice::send_packet(FrameSpec const& spec, uint32_t packet_id, uint16_t status, bool resent)
    {
        std::unique_lock lock{mutex_};
        Endpoint destination;
        std::ranges::copy(std::span{memory_}.subspan(bootstrap::SCDA, 4), destination.address.bytes.begin());
        destination.port = static_cast<uint16_t>(kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::SCP]) & 0xFFFF);
        lock.unlock();

        uint32_t const trailer = trailer_id(spec);
        uint8_t format = 3;
        std::vector<uint8_t> data;
        if (packet_id == 0)
        {
            // Image leader: field info, payload type, timestamp, pixel format, size, offset, padding.
            format = 1;
            data.resize(36);
            kickcam::store<std::endian::big, uint16_t>(&data[2], 0x0001);
            kickcam::store<std::endian::big, uint64_t>(&data[4], spec.timestamp);
            kickcam::store<std::endian::big, uint32_t>(&data[12], spec.pixel_format);
            kickcam::store<std::endian::big, uint32_t>(&data[16], spec.width);
            kickcam::store<std::endian::big, uint32_t>(&data[20], spec.height);
        }
        else if (packet_id == trailer)
        {
            // Trailer: reserved, payload type, height.
            format = 2;
            data.resize(8);
            kickcam::store<std::endian::big, uint16_t>(&data[2], 0x0001);
            kickcam::store<std::endian::big, uint32_t>(&data[4], spec.height);
            if (status == 0)
            {
                status = spec.trailer_status;
            }
        }
        else
        {
            std::size_t const per_packet = data_per_packet(spec);
            std::size_t const offset = (packet_id - 1) * per_packet;
            auto const bytes = std::span{spec.payload}.subspan(offset, std::min(per_packet, spec.payload.size() - offset));
            data.assign(bytes.begin(), bytes.end());
            if (packet_id == spec.shortened)
            {
                data.resize(data.size() - 100);
            }
        }
        if ((status & 0x8000) != 0 and packet_id != trailer)
        {
            data.clear();
        }

        std::size_t header_size = 8;
        if (spec.extended)
        {
            header_size = 20;
        }
        std::vector<uint8_t> packet(header_size);
        packet[4] = format;
        if (spec.extended)
        {
            packet[4] |= 0x80;
            kickcam::store<std::endian::big, uint64_t>(&packet[8], spec.block_id);
            kickcam::store<std::endian::big, uint32_t>(&packet[16], packet_id);
            if (resent)
            {
                packet[3] = 0x01; // flag bit 15: resent
            }
        }
        else
        {
            kickcam::store<std::endian::big, uint16_t>(&packet[2], static_cast<uint16_t>(spec.block_id));
            kickcam::store<std::endian::big>(std::span{packet}.subspan(5, 3), packet_id);
            if (resent and status == 0)
            {
                status = 0x0100; // legacy marker of a resent packet
            }
        }
        kickcam::store<std::endian::big, uint16_t>(&packet[0], status);
        packet.insert(packet.end(), data.begin(), data.end());
        EXPECT_TRUE(stream_socket_.send(destination, packet));
    }

    void FakeDevice::resend(std::span<uint8_t const> payload, bool extended)
    {
        if (payload.size() < 12 or (extended and payload.size() < 20))
        {
            return;
        }
        uint64_t block_id = kickcam::load<std::endian::big, uint16_t>(&payload[2]);
        if (extended)
        {
            block_id = kickcam::load<std::endian::big, uint64_t>(&payload[12]);
        }
        uint32_t const first = kickcam::load<std::endian::big, uint32_t>(&payload[4]);
        uint32_t last = kickcam::load<std::endian::big, uint32_t>(&payload[8]);

        std::unique_lock lock{mutex_};
        auto stored = std::ranges::find(sent_frames_, block_id, &FrameSpec::block_id);
        if (stored == sent_frames_.end())
        {
            return;
        }
        FrameSpec spec = *stored;
        bool const first_round = not stored->resent;
        stored->resent = true;
        lock.unlock();

        // 0xFFFFFFFF asks for every packet up to the trailer.
        last = std::min(last, trailer_id(spec));

        for (uint32_t packet_id = first; packet_id <= last; ++packet_id)
        {
            if (spec.forgotten)
            {
                send_packet(spec, packet_id, 0x800C);
            }
            else if (not first_round or std::ranges::find(spec.lost_again, packet_id) == spec.lost_again.end())
            {
                send_packet(spec, packet_id, 0, true);
            }
        }
    }

    void FakeDevice::revoke_control()
    {
        std::scoped_lock lock{mutex_};
        controller_.reset();
        kickcam::store<std::endian::big, uint32_t>(&memory_[bootstrap::CCP], 0);
    }

    void FakeDevice::expire_control()
    {
        std::scoped_lock lock{mutex_};
        milliseconds const timeout{kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::HEARTBEAT_TIMEOUT])};
        if (controller_ and steady_clock::now() - last_seen_ > timeout)
        {
            controller_.reset();
            kickcam::store<std::endian::big, uint32_t>(&memory_[bootstrap::CCP], 0);
        }
    }

    void FakeDevice::handle(std::span<uint8_t const> datagram, Endpoint const& from)
    {
        if (datagram.size() < gvcp::HEADER_SIZE or datagram[0] != gvcp::KEY)
        {
            return;
        }
        auto const command = static_cast<gvcp::Command>(kickcam::load<std::endian::big, uint16_t>(&datagram[2]));
        uint16_t const length = kickcam::load<std::endian::big, uint16_t>(&datagram[4]);
        uint16_t const id = kickcam::load<std::endian::big, uint16_t>(&datagram[6]);
        auto const payload = datagram.subspan(gvcp::HEADER_SIZE, std::min<std::size_t>(length, datagram.size() - gvcp::HEADER_SIZE));
        auto const reply = static_cast<gvcp::Command>(static_cast<uint16_t>(command) + 1);

        std::unique_lock lock{mutex_};
        ++received_[command];
        if (command == gvcp::Command::packet_resend)
        {
            lock.unlock();
            resend(payload, (datagram[1] & gvcp::EXTENDED_IDS) != 0);
            return;
        }
        if (command == gvcp::Command::discovery)
        {
            discovery_flags_ = datagram[1];
        }
        std::optional<Fault> fault;
        if (not faults_.empty())
        {
            fault = faults_.front();
            faults_.pop_front();
        }
        if (fault and fault->kind == Fault::drop_command)
        {
            return;
        }
        // A device answers a resent command with its last answer, without executing the command again.
        Endpoint const sender{from.address, from.port, 0};
        if (command != gvcp::Command::discovery and last_id_ == id and last_sender_ == sender)
        {
            Answer const cached = last_answer_;
            lock.unlock();
            answer(from, cached.status, reply, id, cached.payload);
            return;
        }
        if (fault and fault->kind == Fault::status)
        {
            lock.unlock();
            answer(from, fault->error, reply, id, {});
            return;
        }
        if (fault and fault->kind == Fault::pending_ack)
        {
            lock.unlock();
            std::array<uint8_t, 4> announce{};
            kickcam::store<std::endian::big, uint16_t>(&announce[2], static_cast<uint16_t>(fault->time.count()));
            answer(from, 0, gvcp::Command::pending_ack, id, announce);
            std::this_thread::sleep_for(fault->time / 2);
            lock.lock();
        }
        Answer const outcome = execute(command, payload, from);
        ++executed_[command];
        last_id_ = id;
        last_sender_ = sender;
        last_answer_ = outcome;
        uint16_t const test_packet = pending_test_packet_;
        pending_test_packet_ = 0;
        bool const carried = test_packet <= path_mtu_;
        Endpoint destination;
        kickcam::store<std::endian::big, uint32_t>(destination.address.bytes.data(), kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::SCDA]));
        destination.port = static_cast<uint16_t>(kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::SCP]) & 0xFFFF);
        lock.unlock();

        // No test packet while the channel is closed (port 0), as on a real device.
        if (test_packet != 0 and carried and destination.port != 0)
        {
            // GVSP test packet: block id 0, its UDP payload filling the packet size minus the IP and UDP headers.
            std::vector<uint8_t> const datagram(test_packet - 28u);
            EXPECT_TRUE(stream_socket_.send(destination, datagram));
        }

        if (not fault)
        {
            answer(from, outcome.status, reply, id, outcome.payload);
            return;
        }
        switch (fault->kind)
        {
            case Fault::drop_ack:
            {
                return;
            }
            case Fault::duplicate_ack:
            {
                answer(from, outcome.status, reply, id, outcome.payload);
                break;
            }
            case Fault::wrong_id:
            {
                std::vector<uint8_t> const garbage(outcome.payload.size(), 0xEE);
                answer(from, 0, reply, static_cast<uint16_t>(id + 0x100), garbage);
                break;
            }
            case Fault::delay:
            {
                std::this_thread::sleep_for(fault->time);
                break;
            }
            case Fault::wrong_address:
            {
                Answer moved = outcome;
                if (moved.payload.size() >= 4)
                {
                    moved.payload[3] ^= 0x04;
                }
                answer(from, moved.status, reply, id, moved.payload);
                return;
            }
            case Fault::short_count:
            {
                Answer shorter = outcome;
                kickcam::store<std::endian::big, uint16_t>(&shorter.payload[2], static_cast<uint16_t>(kickcam::load<std::endian::big, uint16_t>(&shorter.payload[2]) - 1));
                answer(from, shorter.status, reply, id, shorter.payload);
                return;
            }
            case Fault::drop_command:
            case Fault::status:
            case Fault::pending_ack:
            {
                break;
            }
        }
        answer(from, outcome.status, reply, id, outcome.payload);
    }

    FakeDevice::Answer FakeDevice::execute(gvcp::Command command, std::span<uint8_t const> payload, Endpoint const& from)
    {
        constexpr uint16_t INVALID_PARAMETER = 0x8002;
        constexpr uint16_t INVALID_ADDRESS = 0x8003;
        constexpr uint16_t BAD_ALIGNMENT = 0x8005;
        constexpr uint16_t NOT_IMPLEMENTED = 0x8001;
        constexpr uint16_t ACCESS_DENIED = 0x8006;

        Endpoint const sender{from.address, from.port, 0};
        bool const other = controller_.has_value() and controller_ != sender;
        if (not other and controller_)
        {
            last_seen_ = steady_clock::now();
        }
        bool const exclusive = (kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::CCP]) & bootstrap::CCP_EXCLUSIVE) != 0;
        if (other and command != gvcp::Command::discovery)
        {
            bool const writes = command == gvcp::Command::write_reg or command == gvcp::Command::write_mem;
            if (exclusive or writes)
            {
                return {ACCESS_DENIED, {}};
            }
        }

        auto check = [this](uint32_t address, std::size_t size) -> uint16_t
        {
            if (address % 4 != 0 or size % 4 != 0)
            {
                return BAD_ALIGNMENT;
            }
            if (address + size > memory_.size())
            {
                return INVALID_ADDRESS;
            }
            return 0;
        };

        switch (command)
        {
            case gvcp::Command::discovery:
            {
                return {0, {memory_.begin(), memory_.begin() + bootstrap::DISCOVERY_SIZE}};
            }
            case gvcp::Command::read_reg:
            {
                std::vector<uint8_t> values;
                for (std::size_t offset = 0; offset + 4 <= payload.size(); offset += 4)
                {
                    uint32_t const address = kickcam::load<std::endian::big, uint32_t>(&payload[offset]);
                    uint16_t status = check(address, 4);
                    if (std::ranges::find(unreadable_, address) != unreadable_.end())
                    {
                        status = INVALID_ADDRESS;
                    }
                    if (status != 0)
                    {
                        return {status, {}};
                    }
                    values.insert(values.end(), memory_.begin() + address, memory_.begin() + address + 4);
                }
                return {0, values};
            }
            case gvcp::Command::write_reg:
            {
                uint16_t written = 0;
                for (std::size_t offset = 0; offset + 8 <= payload.size(); offset += 8)
                {
                    uint32_t const address = kickcam::load<std::endian::big, uint32_t>(&payload[offset]);
                    uint16_t const status = check(address, 4);
                    if (status != 0)
                    {
                        return {status, {}};
                    }
                    std::ranges::copy(payload.subspan(offset + 4, 4), memory_.begin() + address);
                    uint32_t const value = kickcam::load<std::endian::big, uint32_t>(&memory_[address]);
                    if (address == bootstrap::SCPS and (value & bootstrap::SCPS_FIRE_TEST_PACKET) != 0)
                    {
                        pending_test_packet_ = static_cast<uint16_t>(value & bootstrap::SCPS_SIZE);
                        kickcam::store<std::endian::big, uint32_t>(&memory_[address], value & ~bootstrap::SCPS_FIRE_TEST_PACKET);
                    }
                    if (address == bootstrap::CCP)
                    {
                        controller_.reset();
                        if (kickcam::load<std::endian::big, uint32_t>(&memory_[address]) != 0)
                        {
                            controller_ = sender;
                            last_seen_ = steady_clock::now();
                        }
                    }
                    ++written;
                }
                std::vector<uint8_t> index(4);
                kickcam::store<std::endian::big, uint16_t>(&index[2], written);
                return {0, index};
            }
            case gvcp::Command::read_mem:
            {
                if (payload.size() < 8)
                {
                    return {INVALID_PARAMETER, {}};
                }
                uint32_t const address = kickcam::load<std::endian::big, uint32_t>(&payload[0]);
                uint16_t const size = kickcam::load<std::endian::big, uint16_t>(&payload[6]);
                if (size > MAX_BLOCK)
                {
                    return {INVALID_PARAMETER, {}};
                }
                uint16_t const status = check(address, size);
                if (status != 0)
                {
                    return {status, {}};
                }
                std::vector<uint8_t> answer{payload.begin(), payload.begin() + 4};
                answer.insert(answer.end(), memory_.begin() + address, memory_.begin() + address + size);
                return {0, answer};
            }
            case gvcp::Command::write_mem:
            {
                if (payload.size() < 4 or (kickcam::load<std::endian::big, uint32_t>(&memory_[bootstrap::GVCP_CAPABILITY]) & bootstrap::CAPABILITY_WRITEMEM) == 0)
                {
                    return {NOT_IMPLEMENTED, {}};
                }
                uint32_t const address = kickcam::load<std::endian::big, uint32_t>(&payload[0]);
                auto const data = payload.subspan(4);
                uint16_t const status = check(address, data.size());
                if (status != 0)
                {
                    return {status, {}};
                }
                std::ranges::copy(data, memory_.begin() + address);
                std::vector<uint8_t> index(4);
                kickcam::store<std::endian::big, uint16_t>(&index[2], static_cast<uint16_t>(data.size()));
                return {0, index};
            }
            default:
            {
                return {NOT_IMPLEMENTED, {}};
            }
        }
    }

    void FakeDevice::answer(Endpoint const& to, uint16_t status, gvcp::Command command, uint16_t id, std::span<uint8_t const> payload)
    {
        gvcp::Packet packet;
        kickcam::store<std::endian::big, uint16_t>(&packet[0], status);
        kickcam::store<std::endian::big, uint16_t>(&packet[2], static_cast<uint16_t>(command));
        kickcam::store<std::endian::big, uint16_t>(&packet[4], static_cast<uint16_t>(payload.size()));
        kickcam::store<std::endian::big, uint16_t>(&packet[6], id);
        std::ranges::copy(payload, packet.begin() + gvcp::HEADER_SIZE);
        EXPECT_TRUE(socket_.send({to.address, to.port, 0}, std::span{packet}.first(gvcp::HEADER_SIZE + payload.size())));
    }
}
