# KickCam

KickCam is a C++23 library for reading camera features and capturing frames into
buffers you own. GigE Vision runs on Linux and macOS. Linux also supports USB3
Vision, V4L2 cameras (including Jetson VI), RealSense D455, Player One Saturn-C
SQR and Touptek Altair 178C3.

## Open a camera

Start with `kickcam_dump` to find the device and see which features it offers.
For example, to read the width from a discovered GigE Vision camera:

```cpp
#include "kickcam/gev/Camera.h"

kickcam::result<int64_t> read_width(kickcam::gev::Camera& camera)
{
    auto* width = camera.features().get<kickcam::genapi::Integer>("Width");
    if (width == nullptr)
    {
        return kickcam::make_unexpected(kickcam::Errc::not_available);
    }
    return width->get();
}
```

The same lookup works on other backends. To capture, open the backend's stream,
queue buffers and start acquisition. Your loop decides when to wait, process a
frame and return its buffer. See the [examples](EXAMPLES.md) for complete programs.

[Build KickCam](BUILDING.md) to try it. For the interfaces, ownership rules and
source layout, see the [architecture](architecture.md). The [roadmap](PLAN.md)
tracks hardware validation and planned features.
