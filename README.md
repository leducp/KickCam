# KickCam

KickCam is a C++23 library to configure cameras and capture their frames into buffers you own.
All backends share one GenICam feature model and one frame API. GigE Vision and USB3 Vision
cameras supply their own XML. The other backends generate it.

Your event loop drives the cameras: put each one's `readiness(camera)` in one `wait_any`
call. Opening, starting and stopping run in steps. A step does at most one device transaction,
except on the [grouped paths](docs/architecture.md#drive-capture-from-your-event-loop).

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

Open by spec, such as `gev:192.168.4.101` or `uvc:/dev/video4`, or pass a
caller-owned `VirtualDevice`. Both forms of `AnyCamera::open` return an opening.
Call its `step()` until you get the camera. On `Errc::again`, step again when
`readiness(*opening)` is due. `Acquisition` wraps open, settings and start in one
stepped object that owns its buffers.

Set the image format, read `PayloadSize` and supply writable buffers to `start()`.
Then call `step()` while it returns `Errc::again`. Once it succeeds, the same capture code works
on every backend. For example, this function handles one frame from a started camera.

```cpp
#include "kickcam/camera.h"

kickcam::result<void> poll_frame(kickcam::AnyCamera& camera)
{
    auto& stream = *camera.stream();
    auto frame = stream.wait(std::chrono::nanoseconds{0});
    if (not frame)
    {
        return std::unexpected(frame.error());
    }
    if (frame->status == kickcam::FrameStatus::complete)
    {
        consume(*frame); // application reads the buffer before requeuing it
    }
    stream.queue(frame->buffer);
    return {};
}
```

Here `Errc::timeout` means no frame is ready. Camera calls return
`kickcam::result<T>`. Compare `error()` directly to an `Errc` or log
`error().message()` for the code and any feature or bound details.
The [AnyCamera guide](docs/guide/any-camera.md) covers heartbeats, requests,
stepped stop and buffer lifetime. The [examples](examples/) contain complete programs.

## Processing and tools

- **Processing** converts Bayer and YUV to RGB or Y'CbCr on the CPU or with Vulkan on Linux.
  JPEG decoding runs on the CPU. Bayer processing supports black level, gains, a colour matrix
  and the sRGB curve. The library also provides Bayer statistics, auto exposure, white balance
  and a ColorChecker fit. See the [processing guide](docs/guide/processing.md).
- **`kickcam_dump`** lists cameras. Give it a camera ID to see that camera's features.
- **`kickcam_receive`** streams up to eight cameras without a window and reports rates and gaps.
- **`kickcam_viewer`** shows live frames and lets you edit features and conversion settings.
  **`kickcam_ui`**, its successor, adds task pages and a colour calibration wizard.
  Build both with `--with=viewer`.
- **`kickcam_bridge`** serves local UVC, RealSense and Player One cameras as GigE Vision devices
  on Linux. See the [bridge guide](docs/guide/bridge.md).

## Install

- For **C++**, build from source (below) or use the [Conan recipe](conan/all/conanfile.py).
  Its `jpeg` option defaults to on for Linux and off for macOS. Its Linux-only `vulkan` option
  defaults to off.
- For **Python**, use `pip install kickcam`. Wheels target CPython 3.12+ on manylinux x86_64 and
  aarch64, and on macOS 15+ arm64. The package exposes the version and the ColorChecker fit.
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
- [Migrating to 0.3](docs/MIGRATION-0.3.md) lists every API change since 0.2.

## License

KickCam uses the [CeCILL-C license](LICENSE), governed by French law.
The viewer and kickcam_ui include [portable-file-dialogs](vendor/portable-file-dialogs) by
Sam Hocevar, under the WTFPL in its `COPYING` file.
