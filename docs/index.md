# KickCam

KickCam is a C++23 library to configure cameras and stream frames into caller-owned buffers.
GigE Vision discovery, control and streaming are implemented. Linux also supports V4L2 capture,
including UVC and Tegra cameras, the RealSense D455 and the Player One Saturn-C SQR.
Status: early development. See the [plan](PLAN.md) for the scope and roadmap.

## Design

- **Two layers per transport.** Applications can open a device, read its XML and parse it into
  a node map. The camera classes combine those steps.
- **Nothing hidden.** KickCam starts no thread. The application queues buffers, waits for
  frames and calls the GigE Vision heartbeat from its own loop. The [examples](EXAMPLES.md) show
  that loop.
- **Errors as values.** Device I/O and feature access return `kickcam::result<T>`
  (`std::expected<T, std::error_code>`), with camera conditions in the `kickcam` error category.
  Opening a camera also returns diagnostic text on XML errors. No exceptions; misuse asserts.
- **One feature model.** Every camera is described by a GenApi node map with SFNC names. GigE
  Vision cameras supply their XML; the V4L2, RealSense and Player One backends generate one. The
  same code reads `Width` or `ExposureTime` whatever the transport.

## A first look

This snippet assumes discovery found a camera, open succeeded and the XML defines an integer
`Width`. The `gev_camera` [example](EXAMPLES.md) checks those results.

```cpp
#include "kickcam/duration.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"

using namespace kickcam;

int main()
{
    auto devices = gev::discover(1s);
    auto camera = gev::Camera::open(devices->front().control);
    auto width = camera->features().get<genapi::Integer>("Width")->get();
}
```

Start with [Building](BUILDING.md), then [GigE Vision cameras](guide/gige-vision.md).
