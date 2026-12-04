# KickCam

KickCam is a lean C++23 library to configure and stream from cameras. It reads the camera's GenICam
XML to find its features, like aravis does, but with no glib, no hidden thread, and frames written
straight into buffers the caller owns.

Status: early development. GigE Vision cameras can be discovered, controlled, and every feature of
their XML read and written. Streaming comes next. The [plan](PLAN.md) lists the scope and the
roadmap: UVC and USB3 Vision cameras, then a bridge that serves any camera to another board.

## Design

- **Two layers per transport.** The low layer keeps every step explicit and reusable: find a
  device, open its control channel, read its XML, parse it into a node map. `gev::Camera` writes
  that sequence once for the usual case.
- **Nothing hidden.** KickCam starts no thread. Periodic duties, such as keeping control of a
  GigE Vision camera, are calls the application makes from its own loop, so it decides the
  scheduling. The [examples](EXAMPLES.md) show that loop.
- **Errors as values.** Everything that talks to a device returns
  `kickcam::result<T>` (`std::expected<T, std::error_code>`), with camera conditions in the `kickcam` error category.
  No exceptions; breaking a contract asserts.
- **One feature model.** Every camera is described by a GenApi node map with the SFNC names, so the
  same code reads `Width` or `ExposureTime` whatever the transport.

## A first look

```cpp
#include "kickcam/duration.h"
#include "kickcam/gev/Camera.h"
#include "kickcam/gev/Discovery.h"

using namespace kickcam;

auto devices = gev::discover(1s);                        // every GigE Vision camera on every interface
auto camera = gev::Camera::open(devices->front().control);
auto width = camera->features().get<genapi::Integer>("Width")->get();
```

Start with [Building](BUILDING.md), then [GigE Vision cameras](guide/gige-vision.md).
