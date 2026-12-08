#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <format>
#include <thread>
#include <tuple>
#include <utility>

#include "common/FakeU3v.h"
#include "common/helpers.h"
#include "kickcam/bytes.h"

namespace kickcam
{
    namespace
    {
        constexpr std::size_t PACKET = 1024;

        uint64_t le(std::span<uint8_t const> bytes, std::size_t at, std::size_t size)
        {
            return load<std::endian::little>(bytes.subspan(at, size));
        }

        bool covers(uint64_t address, std::size_t size, uint64_t target)
        {
            return target >= address and target < address + size;
        }
    }

    FakeU3v::FakeU3v()
        : descriptors{
            0x12, 0x01, 0x00, 0x03, 0xEF, 0x02, 0x01, 0x09, 0x76, 0x26, 0x01, 0x00, 0x00, 0x01, 0x01, 0x02, 0x03, 0x01,
            0x09, 0x02, 0x74, 0x00, 0x03, 0x01, 0x00, 0x80, 0x32,
            0x08, 0x0B, 0x00, 0x03, 0xEF, 0x05, 0x00, 0x04,
            0x09, 0x04, 0x00, 0x00, 0x02, 0xEF, 0x05, 0x00, 0x04,
            0x14, 0x24, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x05, 0x06, 0x07, 0x00, 0x08, 0x00, 0x09, 0x0A, 0x08,
            0x07, 0x05, 0x01, 0x02, 0x00, 0x04, 0x00, 0x06, 0x30, 0x00, 0x00, 0x00, 0x00,
            0x07, 0x05, 0x81, 0x02, 0x00, 0x04, 0x00, 0x06, 0x30, 0x00, 0x00, 0x00, 0x00,
            0x09, 0x04, 0x01, 0x00, 0x01, 0xEF, 0x05, 0x01, 0x00,
            0x07, 0x05, 0x82, 0x02, 0x00, 0x04, 0x00, 0x06, 0x30, 0x00, 0x00, 0x00, 0x00,
            0x09, 0x04, 0x02, 0x00, 0x01, 0xEF, 0x05, 0x02, 0x00,
            0x07, 0x05, 0x83, 0x02, 0x00, 0x04, 0x00, 0x06, 0x30, 0x0F, 0x00, 0x00, 0x00}
        , strings{{5, "2676FA4E0001"}, {6, "KickCam"}, {7, "FakeU3v"}, {8, "1.0.0"}, {9, "FA4E0001"}, {10, "bench"}}
    {
        store(0, std::vector<uint8_t>(0x250));
        store(0x0000, 0x00010003, 4);
        store(0x01C4, 0xA0C, 8); // the bits GenCP 1.3 requires, and the message channel events need
        store(0x01CC, 100, 4);
        store(0x01D0, MANIFEST, 8);
        store(0x01D8, SBRM, 8);

        store(SBRM, std::vector<uint8_t>(0x44));
        store(SBRM + 0x00, 0x00010000, 4);
        store(SBRM + 0x04, 0x3, 8);
        store(SBRM + 0x14, 1024, 4);
        store(SBRM + 0x18, 1024, 4);
        store(SBRM + 0x1C, 1, 4);
        store(SBRM + 0x20, SIRM, 8);
        store(SBRM + 0x28, 0x40, 4);
        store(SBRM + 0x2C, EIRM, 8);
        store(SBRM + 0x34, 0x0C, 4);
        store(SBRM + 0x40, 0x08, 4);

        store(SIRM, std::vector<uint8_t>(0x40));
        store(SIRM + 0x00, 10u << 24, 4);
        store(SIRM + 0x08, 640 * 480, 8);
        store(SIRM + 0x10, LEADER, 4);
        store(SIRM + 0x14, TRAILER, 4);
        store(EIRM, std::vector<uint8_t>(0x0C));

        store(FEATURES, std::vector<uint8_t>(0x28));
        store(FEATURES + 0x00, 640, 4);
        store(FEATURES + 0x04, 480, 4);
        store(FEATURES + 0x08, 0x01080001, 4);
        store(FEATURES + 0x0C, 640 * 480, 4);

        std::string const xml = features();
        serve_xml({xml.begin(), xml.end()}, 0);

        require(::pipe(pipe_.data()) == 0, "FakeU3v: pipe failed");
        for (int fd : pipe_)
        {
            ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
        }
        pending_.reserve(usb::Usb::SLOTS);
        completed_.reserve(usb::Usb::SLOTS);
    }

    FakeU3v::~FakeU3v()
    {
        ::close(pipe_[0]);
        ::close(pipe_[1]);
    }

    uint8_t FakeU3v::pixel(uint64_t block, std::size_t i)
    {
        return static_cast<uint8_t>(i * 7 + i / 251 + block * 13);
    }

    std::string FakeU3v::features()
    {
        std::string xml = R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="FakeU3v" VendorName="KickCam" StandardNameSpace="None"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="00000000-0000-0000-0000-000000000000" VersionGuid="00000000-0000-0000-0000-000000000000"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
    <Category Name="Root">
        <pFeature>Width</pFeature><pFeature>Height</pFeature><pFeature>PixelFormat</pFeature><pFeature>PayloadSize</pFeature>
        <pFeature>AcquisitionMode</pFeature><pFeature>AcquisitionStart</pFeature><pFeature>AcquisitionStop</pFeature>
        <pFeature>TestPendingAck</pFeature><pFeature>DeviceReset</pFeature><pFeature>TLParamsLocked</pFeature>
    </Category>
    <Port Name="Device"/>
    <Enumeration Name="PixelFormat">
        <EnumEntry Name="Mono8"><Value>0x01080001</Value></EnumEntry>
        <EnumEntry Name="BayerRG8"><Value>0x01080009</Value></EnumEntry>
        <pValue>PixelFormatReg</pValue>
    </Enumeration>
    <Enumeration Name="AcquisitionMode">
        <EnumEntry Name="Continuous"><Value>0</Value></EnumEntry>
        <pValue>AcquisitionModeReg</pValue>
    </Enumeration>
    <Command Name="AcquisitionStart"><pIsAvailable>TLParamsLocked</pIsAvailable><pValue>AcquisitionStartReg</pValue><CommandValue>1</CommandValue></Command>
    <Command Name="AcquisitionStop"><pValue>AcquisitionStopReg</pValue><CommandValue>1</CommandValue></Command>
    <Command Name="DeviceReset"><pValue>DeviceResetReg</pValue><CommandValue>1</CommandValue></Command>
)";
        constexpr std::array<std::pair<char const*, char const*>, 10> registers{{
            {"Width", "RW"}, {"Height", "RW"}, {"PixelFormatReg", "RW"}, {"PayloadSize", "RO"}, {"AcquisitionModeReg", "RW"},
            {"AcquisitionStartReg", "WO"}, {"AcquisitionStopReg", "WO"}, {"TestPendingAck", "RW"}, {"DeviceResetReg", "WO"},
            {"TLParamsLocked", "RW"},
        }};
        for (std::size_t i = 0; i < registers.size(); ++i)
        {
            xml += std::format("    <IntReg Name=\"{}\"><Address>0x{:X}</Address><Length>4</Length><AccessMode>{}</AccessMode>"
                               "<pPort>Device</pPort><Sign>Unsigned</Sign></IntReg>\n",
                               registers[i].first, FEATURES + 4 * i, registers[i].second);
        }
        xml += "</RegisterDescription>\n";
        return xml;
    }

    std::vector<uint8_t> FakeU3v::ack(uint16_t status, uint16_t command, uint16_t id, std::vector<uint8_t> const& scd)
    {
        std::vector<uint8_t> bytes{0x55, 0x33, 0x56, 0x43, 0, 0, 0, 0, 0, 0, 0, 0};
        kickcam::store<std::endian::little, uint16_t>(bytes.data() + 4, status);
        kickcam::store<std::endian::little, uint16_t>(bytes.data() + 6, command);
        kickcam::store<std::endian::little, uint16_t>(bytes.data() + 8, static_cast<uint16_t>(scd.size()));
        kickcam::store<std::endian::little, uint16_t>(bytes.data() + 10, id);
        bytes.insert(bytes.end(), scd.begin(), scd.end());
        return bytes;
    }

    void FakeU3v::store(uint64_t address, std::vector<uint8_t> bytes)
    {
        memory_[address] = std::move(bytes);
    }

    void FakeU3v::store(uint64_t address, uint64_t value, std::size_t size)
    {
        uint8_t* bytes = at(address, size);
        require(bytes != nullptr, "FakeU3v::store: no memory at this address");
        kickcam::store<std::endian::little>(std::span{bytes, size}, value);
    }

    uint64_t FakeU3v::value(uint64_t address, std::size_t size)
    {
        uint8_t const* bytes = at(address, size);
        require(bytes != nullptr, "FakeU3v::value: no memory at this address");
        return load<std::endian::little>(std::span{bytes, size});
    }

    void FakeU3v::remove(uint64_t address)
    {
        memory_.erase(address);
    }

    void FakeU3v::serve_xml(std::vector<uint8_t> const& file, uint8_t format)
    {
        store(XML, file);
        store(MANIFEST, std::vector<uint8_t>(8 + 64));
        store(MANIFEST, 1, 8);
        store(MANIFEST + 8, 0x01000000, 4);
        store(MANIFEST + 12, uint64_t{0x01010000} | uint64_t{format} << 10, 4);
        store(MANIFEST + 16, XML, 8);
        store(MANIFEST + 24, file.size(), 8);
    }

    uint8_t* FakeU3v::at(uint64_t address, std::size_t size)
    {
        auto found = memory_.upper_bound(address);
        if (found == memory_.begin())
        {
            return nullptr;
        }
        --found;
        if (address - found->first > found->second.size() or size > found->second.size() - (address - found->first))
        {
            return nullptr;
        }
        return found->second.data() + (address - found->first);
    }

    result<std::size_t> FakeU3v::control(usb::Setup setup, std::span<uint8_t> data, milliseconds)
    {
        if (lost_)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (setup.request_type == 0x02 and setup.request == 0x03 and setup.value == 0)
        {
            uint8_t const endpoint = static_cast<uint8_t>(setup.index);
            halts.push_back({endpoint, true});
            halted_.insert(endpoint);
            if (endpoint == COMMAND or endpoint == ACK)
            {
                replies_.clear();
            }
            if (endpoint == STREAM and at(SIRM + 0x04, 4) != nullptr)
            {
                // Halting the endpoint clears Stream Enable and drops the rest of the block.
                store(SIRM + 0x04, 0, 4);
                enabled_ = false;
                packets_.clear();
                next_packet_ = 0;
            }
            return 0;
        }
        require(setup.request_type == 0x80 and setup.request == 0x06 and setup.value >> 8 == 0x03, "FakeU3v: unexpected control request");
        std::vector<uint8_t> descriptor{0, 0x03};
        uint8_t const index = static_cast<uint8_t>(setup.value);
        if (index == 0)
        {
            descriptor.insert(descriptor.end(), {0x09, 0x04, 0x07, 0x04});
        }
        else if (setup.index != 0x0409 or not strings.contains(index))
        {
            return std::unexpected(std::make_error_code(std::errc::broken_pipe));
        }
        else
        {
            for (char c : strings.at(index))
            {
                descriptor.insert(descriptor.end(), {static_cast<uint8_t>(c), 0});
            }
        }
        descriptor[0] = static_cast<uint8_t>(descriptor.size());
        std::size_t const size = std::min(descriptor.size(), data.size());
        std::copy_n(descriptor.begin(), size, data.begin());
        return size;
    }

    result<std::size_t> FakeU3v::bulk(uint8_t endpoint, std::span<uint8_t> data, milliseconds timeout)
    {
        if (lost_)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (endpoint == ACK)
        {
            waits.push_back(timeout);
            if (in_error)
            {
                return std::unexpected(std::exchange(in_error, {}));
            }
            if (halted_.contains(ACK))
            {
                return std::unexpected(std::make_error_code(std::errc::broken_pipe));
            }
            if (replies_.empty())
            {
                return make_unexpected(Errc::timeout);
            }
            std::vector<uint8_t> const reply = replies_.front();
            replies_.erase(replies_.begin());
            if (reply.size() > data.size())
            {
                return std::unexpected(std::error_code{EOVERFLOW, std::system_category()});
            }
            std::ranges::copy(reply, data.begin());
            return reply.size();
        }

        require(endpoint == COMMAND, "FakeU3v: bulk transfer outside the command endpoints");
        if (out_error)
        {
            return std::unexpected(std::exchange(out_error, {}));
        }
        if (halted_.contains(COMMAND))
        {
            return std::unexpected(std::make_error_code(std::errc::broken_pipe));
        }
        // A packet without the prefix and CCD, or whose length disagrees, is ignored.
        if (data.size() < 20 or le(data, 0, 4) != 0x43563355 or le(data, 8, 2) != data.size() - 12)
        {
            return data.size();
        }
        uint16_t const command = static_cast<uint16_t>(le(data, 6, 2));
        uint16_t const id = static_cast<uint16_t>(le(data, 10, 2));
        uint64_t const address = le(data, 12, 8);
        std::size_t size = data.size() - 20;
        if (command == 0x0800)
        {
            size = static_cast<std::size_t>(le(data, 22, 2));
        }
        Command const received{command, id, address, size};
        commands.push_back(received);

        int expected = last_id_ + 1;
        if (last_id_ == 0xFFFF)
        {
            expected = 1;
        }
        if (not (id == 0 and command == 0x0800) and (last_id_ < 0 or id != expected))
        {
            ++id_errors;
        }
        last_id_ = id;

        std::vector<std::vector<uint8_t>> replies;
        uint8_t* bytes = at(address, size);
        if (command == 0x0800)
        {
            if (bytes == nullptr)
            {
                replies.push_back(ack(0x8003, 0x0801, id, {}));
            }
            else
            {
                replies.push_back(ack(0x0000, 0x0801, id, {bytes, bytes + size}));
            }
        }
        else if (command == 0x0802)
        {
            uint16_t status = 0x0000;
            if (id == 0)
            {
                status = 0x8002;
            }
            else if (bytes == nullptr)
            {
                status = 0x8003;
            }
            else
            {
                status = refuse(address, data.subspan(20));
            }
            if (status == 0)
            {
                std::ranges::copy(data.subspan(20), bytes);
                written(address, size);
            }
            uint16_t length = 0;
            if (status == 0)
            {
                length = static_cast<uint16_t>(size);
            }
            replies.push_back(ack(status, 0x0803, id, {0, 0, static_cast<uint8_t>(length), static_cast<uint8_t>(length >> 8)}));
        }
        else
        {
            replies.push_back(ack(0x8001, static_cast<uint16_t>(command | 1), id, {}));
        }
        if (answer)
        {
            answer(received, replies);
        }
        replies_.insert(replies_.end(), replies.begin(), replies.end());

        if (short_send != 0)
        {
            return std::exchange(short_send, 0);
        }
        return data.size();
    }

    result<void> FakeU3v::clear_halt(uint8_t endpoint)
    {
        if (lost_)
        {
            return make_unexpected(Errc::device_lost);
        }
        halts.push_back({endpoint, false});
        halted_.erase(endpoint);
        return {};
    }

    uint16_t FakeU3v::refuse(uint64_t address, std::span<uint8_t const> data)
    {
        if (not covers(address, data.size(), SIRM + 0x04) or (data[SIRM + 0x04 - address] & 1) == 0)
        {
            return 0;
        }
        if (halted_.contains(STREAM))
        {
            return 0xA002;
        }
        uint64_t const alignment = uint64_t{1} << (value(SIRM + 0x00, 4) >> 24);
        uint64_t const leader = value(SIRM + 0x18, 4);
        uint64_t const trailer = value(SIRM + 0x2C, 4);
        for (uint64_t offset : {0x18, 0x1C, 0x24, 0x28, 0x2C})
        {
            if (value(SIRM + offset, 4) % alignment != 0)
            {
                return 0xA004;
            }
        }
        if (leader < LEADER or trailer < TRAILER)
        {
            return 0xA004;
        }
        return 0;
    }

    void FakeU3v::written(uint64_t address, std::size_t size)
    {
        if (covers(address, size, SIRM + 0x04))
        {
            bool const enable = (value(SIRM + 0x04, 4) & 1) != 0;
            if (enable and not enabled_)
            {
                for (std::size_t i = 0; i < latched_.size(); ++i)
                {
                    latched_[i] = static_cast<uint32_t>(value(SIRM + 0x18 + 4 * i, 4));
                }
                block_id_ = 0;
                submitted_ = 0;
                ++enables;
            }
            // Disabled mid-block, the device still sends the rest of it into the transfers queued.
            enabled_ = enable;
        }
        if (covers(address, size, FEATURES + 0x00) or covers(address, size, FEATURES + 0x04))
        {
            uint64_t const payload = value(FEATURES + 0x00, 4) * value(FEATURES + 0x04, 4);
            store(FEATURES + 0x0C, payload, 4);
            store(SIRM + 0x08, payload, 8);
        }
        if (covers(address, size, FEATURES + 0x14))
        {
            acquiring_ = true;
        }
        if (covers(address, size, FEATURES + 0x18))
        {
            acquiring_ = false;
        }
    }

    std::size_t FakeU3v::transfers() const
    {
        std::size_t count = 2 + latched_[2];
        if (latched_[3] != 0)
        {
            ++count;
        }
        if (latched_[4] != 0)
        {
            ++count;
        }
        return count;
    }

    std::size_t FakeU3v::layout(std::size_t index) const
    {
        if (index == 0)
        {
            return latched_[0];
        }
        if (index <= latched_[2])
        {
            return latched_[1];
        }
        if (index + 1 == transfers())
        {
            return latched_[5];
        }
        if (index == latched_[2] + 1 and latched_[3] != 0)
        {
            return latched_[3];
        }
        return latched_[4];
    }

    result<void> FakeU3v::submit(std::size_t slot, uint8_t endpoint, std::span<uint8_t> buffer)
    {
        require(endpoint == STREAM, "FakeU3v: transfer submitted outside the stream endpoint");
        if (lost_)
        {
            return make_unexpected(Errc::device_lost);
        }
        if (enomem > 0)
        {
            --enomem;
            return std::unexpected(std::make_error_code(std::errc::not_enough_memory));
        }
        if (buffer.size() != layout(submitted_ % transfers()))
        {
            ++urb_errors;
        }
        ++submitted_;
        pending_.push_back({slot, buffer, 0});
        std::size_t bytes = 0;
        for (Pending const& transfer : pending_)
        {
            bytes += transfer.buffer.size();
        }
        peak_bytes = std::max(peak_bytes, bytes);
        return {};
    }

    result<usb::Completion> FakeU3v::reap(steady_clock::time_point deadline)
    {
        if (reap_error)
        {
            return std::unexpected(reap_error);
        }
        while (completed_.empty() and steady_clock::now() < deadline and progress())
        {
        }
        if (completed_.empty())
        {
            if (lost_)
            {
                return make_unexpected(Errc::device_lost);
            }
            std::this_thread::sleep_until(deadline);
            return make_unexpected(Errc::timeout);
        }
        usb::Completion const completion = completed_.front();
        completed_.erase(completed_.begin());
        signal();
        return completion;
    }

    void FakeU3v::discard(std::size_t slot)
    {
        auto const found = std::ranges::find(pending_, slot, &Pending::slot);
        if (stuck or found == pending_.end())
        {
            return;
        }
        completed_.push_back({found->slot, found->filled, ENOENT});
        pending_.erase(found);
        signal();
    }

    pollfd FakeU3v::descriptor() const
    {
        return {pipe_[0], POLLIN, 0};
    }

    void FakeU3v::arrive(std::size_t packets)
    {
        for (std::size_t i = 0; i < packets and progress(); ++i)
        {
        }
    }

    std::size_t FakeU3v::in_flight() const
    {
        return pending_.size();
    }

    void FakeU3v::unplug()
    {
        lost_ = true;
        for (Pending const& transfer : pending_)
        {
            completed_.push_back({transfer.slot, transfer.filled, ESHUTDOWN});
        }
        pending_.clear();
        signal();
    }

    void FakeU3v::send(std::size_t offset, std::size_t size, std::size_t programmed)
    {
        for (std::size_t sent = 0; sent < size; sent += PACKET)
        {
            packets_.push_back({offset + sent, std::min(PACKET, size - sent)});
        }
        if (size < programmed and size % PACKET == 0)
        {
            packets_.push_back({offset + size, 0});
        }
    }

    bool FakeU3v::next_block()
    {
        if (not enabled_ or not acquiring_)
        {
            return false;
        }
        while (dropped.contains(blocks))
        {
            ++blocks;
            ++block_id_;
        }
        uint64_t const sequence = blocks++;
        uint64_t const id = block_id_++;
        if (stalled.contains(sequence))
        {
            halted_.insert(STREAM);
            store(SIRM + 0x04, 0, 4);
            enabled_ = false;
            return true;
        }

        std::size_t const payload = static_cast<std::size_t>(value(SIRM + 0x08, 8));
        uint32_t const height = static_cast<uint32_t>(value(FEATURES + 0x04, 4));
        bytes_.assign(LEADER + payload + TRAILER, 0);
        uint8_t* leader = bytes_.data();
        kickcam::store<std::endian::little, uint32_t>(leader, 0x4C563355);
        if (bad_leader.contains(sequence))
        {
            kickcam::store<std::endian::little, uint32_t>(leader, 0);
        }
        kickcam::store<std::endian::little, uint16_t>(leader + 6, LEADER);
        kickcam::store<std::endian::little, uint64_t>(leader + 8, id);
        uint16_t type = 0x0001;
        if (chunk_only.contains(sequence))
        {
            type = 0x4000;
        }
        kickcam::store<std::endian::little, uint16_t>(leader + 18, type);
        kickcam::store<std::endian::little, uint64_t>(leader + 20, (sequence + 1) * 1000);
        kickcam::store<std::endian::little, uint32_t>(leader + 28, static_cast<uint32_t>(value(FEATURES + 0x08, 4)));
        kickcam::store<std::endian::little, uint32_t>(leader + 32, static_cast<uint32_t>(value(FEATURES + 0x00, 4)));
        kickcam::store<std::endian::little, uint32_t>(leader + 36, height);
        for (std::size_t i = 0; i < payload; ++i)
        {
            bytes_[LEADER + i] = pixel(sequence, i);
        }

        uint16_t status = 0;
        std::size_t sent = payload;
        if (short_payload.contains(sequence))
        {
            sent = payload / 2;
            status = 0xA100;
        }
        if (overrun.contains(sequence))
        {
            status = 0xA101;
        }
        std::size_t const capacity = std::size_t{latched_[1]} * latched_[2] + latched_[3] + latched_[4];
        if (sent > capacity)
        {
            sent = capacity;
            status = 0xA101;
        }
        uint8_t* trailer = bytes_.data() + LEADER + payload;
        kickcam::store<std::endian::little, uint32_t>(trailer, 0x54563355);
        kickcam::store<std::endian::little, uint16_t>(trailer + 6, TRAILER);
        uint64_t trailer_id = id;
        if (wrong_trailer.contains(sequence))
        {
            trailer_id = id + 1;
        }
        kickcam::store<std::endian::little, uint64_t>(trailer + 8, trailer_id);
        kickcam::store<std::endian::little, uint16_t>(trailer + 16, status);
        kickcam::store<std::endian::little, uint32_t>(trailer + 28, height);

        packets_.clear();
        next_packet_ = 0;
        send(0, LEADER, latched_[0]);
        std::size_t done = 0;
        for (std::size_t index = 1; index + 1 < transfers(); ++index)
        {
            std::size_t size = std::min<std::size_t>(sent - done, layout(index));
            if (index == 1 and padded.contains(sequence))
            {
                size = layout(index) / 2;
            }
            send(LEADER + done, size, layout(index));
            done += size;
        }
        send(LEADER + payload, TRAILER, latched_[5]);
        kickcam::store<std::endian::little, uint64_t>(trailer + 20, done);
        return true;
    }

    bool FakeU3v::progress()
    {
        if (lost_ or pending_.empty())
        {
            return false;
        }
        if (not halted_.contains(STREAM) and next_packet_ == packets_.size() and not next_block())
        {
            return false;
        }
        if (halted_.contains(STREAM))
        {
            complete(EPIPE);
            return true;
        }

        Packet const packet = packets_[next_packet_++];
        Pending& transfer = pending_.front();
        std::size_t const space = transfer.buffer.size() - transfer.filled;
        std::size_t const taken = std::min(packet.size, space);
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(packet.offset), taken,
                    transfer.buffer.begin() + static_cast<std::ptrdiff_t>(transfer.filled));
        transfer.filled += taken;
        if (packet.size > space)
        {
            complete(EOVERFLOW);
        }
        else if (packet.size < PACKET or transfer.filled == transfer.buffer.size())
        {
            complete(0);
        }
        return true;
    }

    void FakeU3v::complete(int error)
    {
        Pending const transfer = pending_.front();
        pending_.erase(pending_.begin());
        completed_.push_back({transfer.slot, transfer.filled, error});
        signal();
    }

    void FakeU3v::signal()
    {
        std::array<uint8_t, 16> drained{};
        while (::read(pipe_[0], drained.data(), drained.size()) > 0)
        {
        }
        if (not completed_.empty())
        {
            uint8_t const one = 1;
            std::ignore = ::write(pipe_[1], &one, 1);
        }
    }

    result<void> FakeU3v::reset()
    {
        require(false, "FakeU3v: no device reset");
        return {};
    }
}
