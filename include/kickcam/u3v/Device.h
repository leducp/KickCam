#ifndef KICKCAM_U3V_DEVICE_H
#define KICKCAM_U3V_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"

namespace kickcam::u3v
{
    // GenCP reads and writes accept any address and size. The XML comes from the manifest. A missing reply returns
    // Errc::timeout after channel recovery. A failed write may have taken effect and is never retried. Event Enable
    // stays off.
    class Device : public kickcam::Device
    {
    public:
        // Opens Discovered::id and claims control, event and streaming interfaces. Returns Errc::access_denied for
        // denied access or a camera in use, Errc::device_lost if unplugged, or Errc::not_available without a USB3
        // Vision function. Errc::not_implemented means the GenCP or USB3 Vision major version differs from 1, or GenCP
        // capabilities violate the reported revision.
        static result<std::unique_ptr<Device>> open(std::string_view id);
    };
}

#endif
