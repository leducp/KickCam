#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <format>
#include <utility>

#include "common/FakeU3v.h"
#include "kickcam/bytes.h"

namespace kickcam
{
    namespace
    {
        uint64_t le(std::span<uint8_t const> bytes, std::size_t at, std::size_t size)
        {
            return load<std::endian::little>(bytes.subspan(at, size));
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
        store(EIRM, std::vector<uint8_t>(0x0C));

        store(FEATURES, std::vector<uint8_t>(0x28));
        store(FEATURES + 0x00, 640, 4);
        store(FEATURES + 0x04, 480, 4);
        store(FEATURES + 0x08, 0x01080001, 4);
        store(FEATURES + 0x0C, 640 * 480, 4);

        std::string const xml = features();
        serve_xml({xml.begin(), xml.end()}, 0);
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
        assert(bytes != nullptr);
        kickcam::store<std::endian::little>(std::span{bytes, size}, value);
    }

    uint64_t FakeU3v::value(uint64_t address, std::size_t size)
    {
        uint8_t const* bytes = at(address, size);
        assert(bytes != nullptr);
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
        if (setup.request_type == 0x02 and setup.request == 0x03 and setup.value == 0)
        {
            uint8_t const endpoint = static_cast<uint8_t>(setup.index);
            halts.push_back({endpoint, true});
            halted_.insert(endpoint);
            if (endpoint == COMMAND or endpoint == ACK)
            {
                replies_.clear();
            }
            return 0;
        }
        assert(setup.request_type == 0x80 and setup.request == 0x06 and setup.value >> 8 == 0x03);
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

        assert(endpoint == COMMAND);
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
                std::ranges::copy(data.subspan(20), bytes);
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
        halts.push_back({endpoint, false});
        halted_.erase(endpoint);
        return {};
    }

    result<void> FakeU3v::submit(std::size_t, uint8_t, std::span<uint8_t>)
    {
        assert(false);
        return {};
    }

    result<usb::Completion> FakeU3v::reap(steady_clock::time_point)
    {
        assert(false);
        return make_unexpected(Errc::timeout);
    }

    void FakeU3v::discard(std::size_t)
    {
        assert(false);
    }

    pollfd FakeU3v::descriptor() const
    {
        return {-1, 0, 0};
    }

    result<void> FakeU3v::reset()
    {
        assert(false);
        return {};
    }
}
