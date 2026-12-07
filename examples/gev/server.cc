// A software GigE Vision camera: serves a small GenICam XML and streams a moving Mono8 gradient while an application
// holds control, has opened the stream channel and executed AcquisitionStart. Stops on Ctrl-C.
//
// Usage: gev_server [IP address reported to applications, 127.0.0.1 by default] [GVCP port, 3956 by default]

#include <arpa/inet.h>

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <vector>

#include "kickcam/Error.h"
#include "kickcam/PixelFormat.h"
#include "kickcam/bytes.h"
#include "kickcam/duration.h"
#include "kickcam/genapi/Port.h"
#include "kickcam/gev/Server.h"

using namespace kickcam;

namespace
{
    constexpr uint32_t WIDTH = 640;
    constexpr uint32_t HEIGHT = 480;
    constexpr milliseconds FRAME_PERIOD{33};

    constexpr uint32_t WIDTH_REGISTER = 0xA000;
    constexpr uint32_t HEIGHT_REGISTER = 0xA004;
    constexpr uint32_t PIXEL_FORMAT_REGISTER = 0xA008;
    constexpr uint32_t PAYLOAD_SIZE_REGISTER = 0xA00C;
    constexpr uint32_t ACQUISITION_START_REGISTER = 0xA010;
    constexpr uint32_t ACQUISITION_STOP_REGISTER = 0xA014;
    constexpr uint32_t XML_ADDRESS = 0xB000;
    constexpr uint32_t SPACE_SIZE = 0x10000;

    constexpr std::string_view XML = R"(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="SoftwareCamera" VendorName="KickCam" StandardNameSpace="GEV"
    SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
    MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
    ProductGuid="5d1ea3a0-8f3c-4e0b-9a51-2f6c0e4b7a10" VersionGuid="5d1ea3a0-8f3c-4e0b-9a51-2f6c0e4b7a11"
    xmlns="http://www.genicam.org/GenApi/Version_1_1">
    <Category Name="Root">
        <pFeature>ImageFormatControl</pFeature>
        <pFeature>AcquisitionControl</pFeature>
        <pFeature>TransportLayerControl</pFeature>
    </Category>
    <Category Name="ImageFormatControl">
        <pFeature>Width</pFeature>
        <pFeature>Height</pFeature>
        <pFeature>PixelFormat</pFeature>
    </Category>
    <Category Name="AcquisitionControl">
        <pFeature>AcquisitionStart</pFeature>
        <pFeature>AcquisitionStop</pFeature>
    </Category>
    <Category Name="TransportLayerControl">
        <pFeature>PayloadSize</pFeature>
        <pFeature>GevSCPSPacketSize</pFeature>
        <pFeature>GevSCPD</pFeature>
    </Category>
    <IntReg Name="Width"><Address>0xA000</Address><Length>4</Length><AccessMode>RO</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <IntReg Name="Height"><Address>0xA004</Address><Length>4</Length><AccessMode>RO</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <Enumeration Name="PixelFormat">
        <EnumEntry Name="Mono8"><Value>0x01080001</Value></EnumEntry>
        <pValue>PixelFormatRegister</pValue>
    </Enumeration>
    <IntReg Name="PixelFormatRegister"><Address>0xA008</Address><Length>4</Length><AccessMode>RO</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <IntReg Name="PayloadSize"><Address>0xA00C</Address><Length>4</Length><AccessMode>RO</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <Command Name="AcquisitionStart"><pValue>AcquisitionStartRegister</pValue><CommandValue>1</CommandValue></Command>
    <IntReg Name="AcquisitionStartRegister"><Address>0xA010</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <Command Name="AcquisitionStop"><pValue>AcquisitionStopRegister</pValue><CommandValue>1</CommandValue></Command>
    <IntReg Name="AcquisitionStopRegister"><Address>0xA014</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <Integer Name="GevSCPSPacketSize"><pValue>GevSCPSPacketSizeRegister</pValue><Min>576</Min><Max>1500</Max></Integer>
    <MaskedIntReg Name="GevSCPSPacketSizeRegister"><Address>0x0D04</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort><LSB>31</LSB><MSB>16</MSB><Endianess>BigEndian</Endianess></MaskedIntReg>
    <IntReg Name="GevSCPD"><Address>0x0D08</Address><Length>4</Length><AccessMode>RW</AccessMode><pPort>Device</pPort><Endianess>BigEndian</Endianess></IntReg>
    <Port Name="Device"/>
</RegisterDescription>
)";

    // The camera's own registers, from 0xA000; the server keeps the bootstrap registers below.
    class Registers : public genapi::Port
    {
    public:
        Registers()
            : memory_(SPACE_SIZE)
        {
            store32(WIDTH_REGISTER, WIDTH);
            store32(HEIGHT_REGISTER, HEIGHT);
            store32(PIXEL_FORMAT_REGISTER, pfnc::Mono8);
            store32(PAYLOAD_SIZE_REGISTER, WIDTH * HEIGHT);
            std::ranges::copy(XML, memory_.begin() + XML_ADDRESS);
        }

        result<void> read(uint64_t address, std::span<uint8_t> data) override
        {
            if (address + data.size() > memory_.size())
            {
                return make_unexpected(Errc::invalid_address);
            }
            std::ranges::copy_n(memory_.begin() + static_cast<std::ptrdiff_t>(address), static_cast<std::ptrdiff_t>(data.size()), data.begin());
            return {};
        }

        // Only the acquisition commands are writable; they act and keep reading 0, which tells they are done.
        result<void> write(uint64_t address, std::span<uint8_t const> data) override
        {
            if (address == ACQUISITION_START_REGISTER and data.size() == 4)
            {
                acquiring = true;
                return {};
            }
            if (address == ACQUISITION_STOP_REGISTER and data.size() == 4)
            {
                acquiring = false;
                return {};
            }
            return make_unexpected(Errc::write_protect);
        }

        bool acquiring{false};

    private:
        void store32(uint32_t address, uint32_t value)
        {
            store<std::endian::big, uint32_t>(&memory_[address], value);
        }

        std::vector<uint8_t> memory_;
    };

    std::sig_atomic_t volatile stopping = 0;

    void stop(int)
    {
        stopping = 1;
    }
}

int main(int argc, char* argv[])
{
    std::string address = "127.0.0.1";
    if (argc > 1)
    {
        address = argv[1];
    }
    uint16_t port = gev::GVCP_PORT;
    if (argc > 2)
    {
        port = static_cast<uint16_t>(std::atoi(argv[2]));
    }

    gev::ServerOptions options;
    if (::inet_pton(AF_INET, address.c_str(), options.identity.control.address.bytes.data()) != 1)
    {
        std::println(stderr, "not an IPv4 address: {}", address);
        return 2;
    }
    options.identity.control.port = port;
    options.identity.netmask = {{255, 255, 255, 0}};
    options.identity.mac = {{0x02, 0x00, 0x00, 0x00, 0x00, 0x01}}; // locally administered
    options.identity.info = {"KickCam", "SoftwareCamera", "0000000001", "1.0", ""};
    options.first_url = std::format("Local:kickcam_server.xml;{:X};{:X}", XML_ADDRESS, XML.size());

    Registers registers;
    auto opened = gev::Server::open(options, registers);
    if (not opened)
    {
        std::println(stderr, "open: {}", opened.error().message());
        return 1;
    }
    auto& server = **opened;
    std::println("serving on {}:{}", address, server.endpoint().port);

    // Frames stay with the sender while it sends them and then for PACKETRESEND: one buffer more is always free to fill.
    std::vector<std::vector<uint8_t>> buffers(options.resend_history + 2, std::vector<uint8_t>(WIDTH * HEIGHT));
    std::size_t next_buffer = 0;
    uint64_t frames = 0;
    auto const started = steady_clock::now();
    auto next_frame = started;

    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);

    // KickCam starts no thread: this loop answers the applications and sends the frames.
    while (not stopping)
    {
        auto served = server.poll(std::min({next_frame, readiness(server.sender()).due, steady_clock::now() + 100ms}));
        if (not served)
        {
            std::println(stderr, "poll: {}", served.error().message());
            return 1;
        }
        auto stepped = server.sender().step();
        if (not stepped)
        {
            std::println(stderr, "send: {}", stepped.error().message());
            return 1;
        }
        // A real camera stops acquiring when its stream channel closes.
        if (not server.channel_open())
        {
            registers.acquiring = false;
        }
        auto const now = steady_clock::now();
        if (not registers.acquiring)
        {
            next_frame = now + FRAME_PERIOD;
            continue;
        }
        if (now < next_frame)
        {
            continue;
        }
        next_frame += FRAME_PERIOD;

        std::vector<uint8_t>& buffer = buffers[next_buffer];
        next_buffer = (next_buffer + 1) % buffers.size();
        for (uint32_t y = 0; y < HEIGHT; ++y)
        {
            for (uint32_t x = 0; x < WIDTH; ++x)
            {
                buffer[y * WIDTH + x] = static_cast<uint8_t>(x + y + frames * 4);
            }
        }

        Frame frame{};
        frame.buffer = buffer;
        frame.size = buffer.size();
        frame.pixel_format = pfnc::Mono8;
        frame.width = WIDTH;
        frame.height = HEIGHT;
        frame.device_timestamp = now - started;
        auto sent = server.sender().send(frame);
        if (not sent)
        {
            std::println(stderr, "send: {}", sent.error().message());
            return 1;
        }
        ++frames;
    }
    std::println("{} frames sent", frames);
    return 0;
}
