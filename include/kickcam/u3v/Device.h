#ifndef KICKCAM_U3V_DEVICE_H
#define KICKCAM_U3V_DEVICE_H

#include <memory>
#include <string_view>

#include "kickcam/Device.h"
#include "kickcam/Error.h"

namespace kickcam::u3v
{
    // GenCP control interface of a USB3 Vision camera. Reads and writes take any address and size; the XML comes from
    // the manifest. A missing reply fails with Errc::timeout after the channel is resynchronized; a write that fails
    // may have taken effect, and is never sent again. Event Enable stays off: events are not read.
    class Device : public kickcam::Device
    {
    public:
        // id: a USB device node, as Discovered::id. Claims the control, event and streaming interfaces. Fails with
        // Errc::access_denied when the OS refuses the node or another process holds the camera, Errc::device_lost when
        // it is gone, Errc::not_available when it has no USB3 Vision function, Errc::not_implemented for a GenCP or
        // USB3 Vision major version other than 1 or capabilities its GenCP revision forbids.
        static result<std::unique_ptr<Device>> open(std::string_view id);
    };
}

#endif
