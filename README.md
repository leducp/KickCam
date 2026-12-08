# KickCam

KickCam is a C++23 library to configure cameras and capture their frames into buffers you own.
All backends share one GenICam feature model and one frame API. GigE Vision and USB3 Vision
cameras supply their own XML. The other backends generate it.

KickCam starts no thread: it runs inside your event loop. Each object reports when it needs you
through `readiness()`, and `wait_any` waits on many at once, so one thread can drive several
cameras. A call waits for at most one device reply, never on a timer of its own. Longer work, such
as opening a camera or starting a stream, returns `Errc::again` until its last step, and a busy
device answers `Errc::busy` with the time to come back. The few calls that still chain several
transactions are listed in the [architecture notes](docs/architecture.md).

KickCam is in early development.

## Cameras

| Camera | Platforms | Notes |
|---|---|---|
| GigE Vision | Linux, macOS | discovery, control with heartbeats, streaming with packet resend, JPEG payloads |
| USB3 Vision | Linux | control and streaming over usbfs (hardware validation pending) |
| UVC / V4L2 | Linux | webcams, MJPEG, and the Jetson VI (Tegra) Bayer path |
| Intel RealSense D455 | Linux | depth, infrared and colour, calibration, frame metadata |
| Player One Saturn-C SQR | Linux | own usbfs backend, no vendor SDK |
| Touptek Altair 178C3 | Linux | own usbfs backend, no vendor SDK |
| Virtual device | Linux, macOS | features and frames from your code, for tests and simulators |

## A first look

Open a physical camera by its spec string. This sketch leaves out buffer setup and error handling.

```cpp
#include "kickcam/camera.h"
using namespace std::chrono_literals;

auto opening = kickcam::AnyCamera::open("gev:192.168.4.101"); // or uvc:/dev/video4, u3v:<serial>
// One device transaction per step: step again on Errc::again or, once readiness(**opening) is due, Errc::busy.
auto camera = (*opening)->step();

auto* width = (*camera)->features().get<kickcam::genapi::Integer>("Width");
// Each span in buffers points to writable storage sized from PayloadSize. Like the opening, start()
// returns Errc::again until the stream runs: call it again when readiness(**camera) is due.
auto started = (*camera)->start(buffers);

// In your loop, when wait_any marks this camera ready:
(*camera)->step();                           // heartbeat if due, then at most one queued request
auto frame = (*camera)->stream()->wait(0ns); // Errc::timeout if no frame is ready
if (frame)
{
    // Check frame->status and use the frame before returning its buffer.
    (*camera)->stream()->queue(frame->buffer);
}
```

Camera operations report errors through `kickcam::result` (`std::expected<T, kickcam::Error>`):
compare an error to an `Errc` (`frame.error() == kickcam::Errc::timeout`) and show its
`message()`, which names the feature or bound when there is one. A feature lookup
returns a null pointer if the name or type does not match. The [AnyCamera guide](docs/guide/any-camera.md)
shows how to drive the loop. See [examples/](examples/) for full programs.

## Processing and tools

- **Processing** converts Bayer and YUV to RGB or Y'CbCr on the CPU or with Vulkan on Linux.
  JPEG decoding runs on the CPU. Bayer processing supports black level, gains, a colour matrix
  and the sRGB curve. The library also provides Bayer statistics, auto exposure, white balance
  and a ColorChecker fit. See the [processing guide](docs/guide/processing.md).
- **`kickcam_dump`** lists cameras. Give it a camera ID to see that camera's features.
- **`kickcam_viewer`** shows live frames and lets you edit features and conversion settings.
  Build it with `--with=viewer`.
- **`kickcam_bridge`** serves local UVC, RealSense and Player One cameras as GigE Vision devices
  on Linux. See the [bridge guide](docs/guide/bridge.md).

## Install

- For **C++**, build from source (below) or use the [Conan recipe](conan/all/conanfile.py).
  Its `jpeg` option defaults to on for Linux and off for macOS. Its Linux-only `vulkan` option
  defaults to off.
- For **Python**, use `pip install kickcam`. Wheels target CPython 3.12+ on manylinux x86_64 and
  aarch64, and on macOS 14+ arm64. The package exposes the version and the ColorChecker fit.
  Camera access from Python is planned.

## Build

The C++ build needs CMake 3.20+, Conan 2.10+ and a C++23 compiler with `<print>`, such as
GCC 14+ on Linux or Apple Clang 16+ on macOS. Building the Python wheel needs CMake 3.30+.

```bash
scripts/configure.sh build --with=unit_tests --with=tools   # record the option set
scripts/setup_build.sh build                                 # conan install + cmake configure
cmake --build build
ctest --test-dir build --output-on-failure
```

See [docs/BUILDING.md](docs/BUILDING.md) for options, cross-compiling and the Python wheel.

## Documentation

The site at <https://leducp.github.io/KickCam/> is built from the [documentation](docs/index.md).

- [Architecture](docs/architecture.md) covers layers, ownership, the event loop and errors.
- The [guides](docs/guide/) cover each camera family, processing, the bridge and the virtual device.
- [Tools](docs/TOOLS.md) and [examples](docs/EXAMPLES.md).
- The [roadmap](docs/PLAN.md) covers scope, hardware validation and planned work.

## License

KickCam uses the [CeCILL-C license](LICENSE), governed by French law.
