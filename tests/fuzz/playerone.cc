#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <tuple>

#include "common/FakePlayerOne.h"
#include "kickcam/genapi/NodeMap.h"
#include "playerone/CameraDevice.h"
#include "playerone/Framing.h"

using namespace kickcam;
using namespace kickcam::playerone;

namespace
{
    std::string_view line(std::string_view& text)
    {
        std::size_t const end = std::min(text.find('\n'), text.size());
        std::string_view const first = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        return first;
    }
}

// The 20 serial number bytes, then the vendor, product and firmware strings on a line each. The XML the camera's
// identity goes into must parse. The whole input also passes as a frame's head and tail.
extern "C" int LLVMFuzzerTestOneInput(uint8_t const* data, std::size_t size)
{
    std::span const input{data, size};
    if (input.size() >= HEADER)
    {
        std::ignore = frame_counter(input, input);
    }

    FakePlayerOne camera;
    camera.serial.assign(input.begin(), input.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(input.size(), 20)));
    std::string_view rest{reinterpret_cast<char const*>(data), size};
    rest.remove_prefix(std::min<std::size_t>(rest.size(), 20));

    Requests requests{camera};
    auto serial = read_serial(requests);
    if (not serial)
    {
        std::abort();
    }
    Identity identity;
    identity.serial = *serial;
    identity.vendor = line(rest);
    identity.model = line(rest);
    identity.firmware = line(rest);
    Registers registers{SATURN_C_SQR, requests, identity};
    std::string const xml = registers.xml();
    auto map = genapi::NodeMap::parse(xml, registers);
    if (not map)
    {
        std::abort();
    }
    for (std::string_view name : {"DeviceVendorName", "DeviceModelName", "DeviceSerialNumber", "DeviceFirmwareVersion"})
    {
        std::ignore = map->get<genapi::String>(name)->get();
    }
    return 0;
}
