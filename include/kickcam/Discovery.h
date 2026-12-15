#ifndef KICKCAM_DISCOVERY_H
#define KICKCAM_DISCOVERY_H

#include <string>
#include <string_view>
#include <vector>

#include "kickcam/DeviceInfo.h"
#include "kickcam/Error.h"
#include "kickcam/duration.h"

namespace kickcam
{
    struct Discovered
    {
        std::string spec{};     // what AnyCamera::open takes: "gev:192.168.4.101%eth0", "u3v:/dev/bus/usb/002/005"
        DeviceInfo info{};      // without the serial number of a USB camera another process holds
        std::string location{}; // the IPv4 address, USB port or V4L2 bus
        std::string source{};   // which source of a device with several: "Depth", or the UVC product and interface names
        std::string detail{};   // the MAC address and interface, or the USB3 Vision GUID and link speed
        std::vector<std::string> aliases{}; // what find() also accepts: a MAC address, a GUID, the USB port of a video source
    };

    struct Discovery
    {
        std::vector<Discovered> cameras{};
        std::vector<Error> errors{}; // one per transport whose discovery failed, named in the detail
    };

    // GigE Vision devices that answer a broadcast within gev_timeout, then UVC and RealSense sources in node order, then
    // Player One, Touptek and USB3 Vision cameras in port order. Linux opens USB and video nodes only to query them.
    Discovery discover(milliseconds gev_timeout);

    // Takes a spec, which looks at its transport only, or a bare identifier: a node or link, the spec's part after the
    // colon, a location, "<location>/<source>", a serial number, a user-defined name or an alias. Local cameras come
    // first, and a RealSense source before the UVC view of its node. A path nothing lists keeps the spec's transport,
    // UVC when bare. GigE Vision comes last: a broadcast for gev_timeout, then a direct query of an IPv4 address.
    // Errc::device_lost when nothing matches, its detail listing the transports whose discovery failed.
    result<Discovered> find(std::string_view id, milliseconds gev_timeout);

    // The fake camera of AnyCamera::open("fake:<directory>"). discover() leaves it out: a tool that offers it appends
    // this entry. find() returns it for "fake:" and "fake:<directory>" without checking the directory.
    Discovered fake_camera(std::string_view directory = {});

    // "Vendor Model", or the model alone when the vendor is empty or repeats it.
    std::string name_of(DeviceInfo const& info);
}

#endif
