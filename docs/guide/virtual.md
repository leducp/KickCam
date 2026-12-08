# Virtual camera

`VirtualDevice` is a camera made of your own features and frames, for tests
and simulators. It parses into an ordinary `NodeMap`, so code written against a
real camera runs against it unchanged: feature access, `Requests`, streams and
readiness.

## Describe the features

Construct the device with a model name, then `add()` one `Feature` per
feature before parsing. A feature names its type, its category, its bounds
(a number or another feature) and the callbacks that read and write its
value. The callbacks may fail with any error, `Errc::busy` included.

```cpp
#include "kickcam/VirtualDevice.h"

auto device = std::make_unique<kickcam::VirtualDevice>("Simulated sensor");
kickcam::VirtualDevice& sensor = *device;
sensor.add({.name = "ExposureTime", .kind = kickcam::Kind::floating, .category = "AcquisitionControl",
            .min = "10", .max = "100000", .unit = "us",
            .get_float = [&]() -> kickcam::result<double> { return exposure; },
            .set_float = [&](double value) -> kickcam::result<void> { exposure = value; return {}; }});
auto camera = kickcam::VirtualCamera::opening(std::move(device))->step(); // a virtual device answers at once
```

The device brings the SFNC version features, `TLParamsLocked`,
`AcquisitionStart` and `AcquisitionStop`. Features marked `stream_locked`
lock while acquiring or while the host holds `TLParamsLocked`. Add
`PayloadSize`, `Width`, `Height` and `PixelFormat` when the code under test
reads them.

## Push frames

Open `VirtualStream::open(sensor)`, queue buffers and execute
`AcquisitionStart`, which needs an open stream. Then `sensor.push(payload,
header)` copies a frame into the oldest free buffer. The header supplies the
pixel format, geometry, block ID, status and device timestamp. The push sets
the buffer, size and host timestamp. A payload too large for the buffer is
truncated and marked `FrameStatus::too_large`. A push returns false and drops
the frame while stopped, when no buffer is free, or after the device is lost.

The stream holds at most 32 buffers. `wait()` returns pushed frames in order.
Without a pushed frame it returns `Errc::timeout` at once: only a push adds a
frame, and pushes run on the caller's thread. The stream's readiness is due
while a frame waits. Buffers survive stop and start. `close()` stops
acquisition and releases them.

## Inject failures

- `busy_until(time)`: register access, `xml()` and stream opens return
  `Errc::busy` until then, and `ready_at()` returns the time. Queued
  `Requests` retry at that time.
- `lose()`: register access, `xml()`, stream opens and `wait()` return
  `Errc::device_lost` from then on. Pushes are dropped. `lost()` tells.

A single feature fails on its own through its callbacks.

## Drive it as any camera

`AnyCamera::open(device)` wraps a device you keep in the camera type that
`AnyCamera::open(spec)` returns, so code written for real cameras runs on it:
`start(buffers)` opens the `VirtualStream`, `readiness()` and `step()` cover
its frames and requests, and `lose()` reaches the caller as
`Errc::device_lost`. See [Any camera by spec](any-camera.md).

## Build a backend on it

`VirtualRegisters` (`kickcam/VirtualRegisters.h`) is the register space
behind `VirtualDevice`. The UVC, RealSense, Player One and Touptek backends
derive from it. A `Device` of your own can hold one and forward its register
reads and writes, then serve `VirtualRegisters::xml()`.
