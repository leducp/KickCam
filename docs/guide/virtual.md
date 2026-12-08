# Virtual camera

Use `VirtualDevice` to run a camera application against features and frames
you supply. Drive the device, camera and stream from one thread.

## Describe the features

Call `add(VirtualFeature)` before opening the camera or requesting its XML. Each
name must be unique. For a writable float, supply callbacks and bounds in
the feature's units. Keep the state used by the callbacks alive.

```cpp
#include "kickcam/VirtualDevice.h"

double exposure = 100.0;
kickcam::VirtualDevice sensor{"Simulated sensor"};
sensor.add({.name = "ExposureTime", .kind = kickcam::FeatureKind::floating,
            .category = "AcquisitionControl", .min = "10", .max = "100000", .unit = "us",
            .get_float = [&]() -> kickcam::result<double> { return exposure; },
            .set_float = [&](double value) -> kickcam::result<void> { exposure = value; return {}; }});
auto opening = kickcam::AnyCamera::open(sensor);
```

The device supplies SFNC version features, `DeviceTLType`, `DeviceScanType`,
`TLParamsLocked` and the acquisition commands. Add `PayloadSize`, `Width`,
`Height` and `PixelFormat` if the application reads them. Features marked
`stream_locked` lock during acquisition or while the host holds `TLParamsLocked`.

## Drive it as any camera

Step the opening until it yields the camera. It returns `Errc::again` after
reading XML even when the sensor is ready. Keep `sensor` alive through
camera destruction. Call `start(buffers)` and repeat on `Errc::again`.
`readiness(camera)` covers both queued requests and frames. See the
[AnyCamera guide](any-camera.md) for start, service and stop.

For direct control, `VirtualCamera::opening(std::move(device))` takes
ownership of a `std::unique_ptr<VirtualDevice>`. Open one
`VirtualStream` on the device, queue buffers and execute `AcquisitionStart`.
Start without an open stream returns `Errc::not_available`.
`AcquisitionStop` can run without a stream.

## Push frames

While acquiring, `sensor.push(payload, header)` copies into the oldest free
buffer, so `status().capture_mode` is `CaptureMode::copy`. The header
supplies format, geometry, block ID, status, device timestamp, capture
timestamp and capture event. Push sets
the returned buffer, size and host timestamp. A short buffer receives a
truncated payload marked `FrameStatus::too_large`.

The stream holds up to 32 buffers. A successful push makes it ready.
`wait()` returns filled buffers in order or `Errc::timeout` immediately
when empty. Push returns false while stopped, lost or out of free buffers.
Only the last case during acquisition increments `frames_dropped`.
Queued buffers survive the acquisition stop command. Closing the stream
releases them, including when `AnyCamera::stop()` closes it.

## Inject failures

- `busy_until(time)` makes register access, XML reads and stream open
  return `Errc::busy` until that time. The request queue, openings and
  start and stop use `ready_at()` to schedule the next attempt.
- `lose()` stops acquisition permanently. Register access, XML reads,
  stream open, open-stream waits and `AnyCamera::step()` return
  `Errc::device_lost`. Camera readiness becomes due immediately.
- A feature callback can return its own error without affecting other features.

## Build a register map

`VirtualRegisters` in `kickcam/VirtualRegisters.h` implements `genapi::Port`.
Its feature definitions supply both XML and register access. A backend can
forward `read` and `write` to this port and call
`xml(model, vendor, categories)`. List every nonempty feature category.
Root uses the given order and omits empty categories.

`add_acquisition()` adds `AcquisitionStart` and `AcquisitionStop` and forwards
them to the `VirtualRegisters::Acquisition` passed to `attach()`, usually the
open stream. Start returns `Errc::not_available` with nothing attached and does
nothing while acquiring. Stop is forwarded even while not acquiring.

The map holds at most `VIRTUAL_FEATURES_MAX` (4096) features, including built-ins.
Each has a 16-byte slot starting at 0x10000000. A lock register, when
present, sits eight bytes after the value. Register access must match both
address and size. Give each bound or increment as a literal or a feature
reference. Choose either `stream_locked` or a dynamic `locked` callback.
A write to a locked feature returns `Errc::locked`.
