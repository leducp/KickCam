#include <algorithm>
#include <cassert>

#include <gtest/gtest.h>

#include "gev/Bootstrap.h"
#include "FakeDevice.h"

namespace kickcam::gev
{
    namespace
    {
        constexpr std::size_t MEMORY_SIZE = 0x10000;

        Socket open_socket()
        {
            auto socket = Socket::open(0);
            assert(socket);
            return std::move(*socket);
        }
    }

    FakeDevice::FakeDevice()
        : socket_{open_socket()}
        , memory_(MEMORY_SIZE)
    {
        using namespace bootstrap;
        store32(VERSION, 0x00010002);
        store32(DEVICE_MODE, DEVICE_MODE_BIG_ENDIAN | 0x00000001);
        store32(MAC_HIGH, gvcp::load16(&MAC.bytes[0]));
        store32(MAC_LOW, gvcp::load32(&MAC.bytes[2]));
        store32(CURRENT_IP, 0x7F000001);
        store32(CURRENT_NETMASK, 0xFF000000);
        store32(CURRENT_GATEWAY, 0x7F0000FE);
        store_text(MANUFACTURER_NAME, "KickCam");
        store_text(MODEL_NAME, "FakeDevice");
        store_text(DEVICE_VERSION, "1.0");
        store_text(SERIAL_NUMBER, "0123456789abcdef");
        store_text(USER_DEFINED_NAME, "bench");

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
        gvcp::store32(&memory_[address], value);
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
            auto received = socket_.receive(buffer, std::chrono::steady_clock::now() + std::chrono::milliseconds{20});
            if (received)
            {
                handle(std::span{buffer}.first(received->size), received->from);
            }
        }
    }

    uint8_t FakeDevice::discovery_flags() const
    {
        std::scoped_lock lock{mutex_};
        return discovery_flags_;
    }

    void FakeDevice::handle(std::span<uint8_t const> datagram, Endpoint const& from)
    {
        if (datagram.size() < gvcp::HEADER_SIZE or datagram[0] != gvcp::KEY)
        {
            return;
        }
        auto const command = static_cast<gvcp::Command>(gvcp::load16(&datagram[2]));
        uint16_t const id = gvcp::load16(&datagram[6]);

        std::unique_lock lock{mutex_};
        if (not faults_.empty())
        {
            Fault const fault = faults_.front();
            faults_.pop_front();
            if (fault.kind == Fault::drop_command)
            {
                return;
            }
        }
        if (command != gvcp::Command::discovery)
        {
            return;
        }
        discovery_flags_ = datagram[1];
        std::vector<uint8_t> const block{memory_.begin(), memory_.begin() + bootstrap::DISCOVERY_SIZE};
        lock.unlock();
        answer(from, 0, gvcp::Command::discovery_ack, id, block);
    }

    void FakeDevice::answer(Endpoint const& to, uint16_t status, gvcp::Command command, uint16_t id, std::span<uint8_t const> payload)
    {
        gvcp::Packet packet;
        gvcp::store16(&packet[0], status);
        gvcp::store16(&packet[2], static_cast<uint16_t>(command));
        gvcp::store16(&packet[4], static_cast<uint16_t>(payload.size()));
        gvcp::store16(&packet[6], id);
        std::ranges::copy(payload, packet.begin() + gvcp::HEADER_SIZE);
        EXPECT_TRUE(socket_.send({to.address, to.port, 0}, std::span{packet}.first(gvcp::HEADER_SIZE + payload.size())));
    }
}
