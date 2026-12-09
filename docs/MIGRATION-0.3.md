# Migrating to 0.3

0.3 batches every API break since 0.2: fewer ways to do one thing, at the same features. Each section gives the old
and new form, one line of why, and a before/after where it helps. Sections marked *behaviour* change what a call does
without changing its signature.

## Camera layer

### `AnyCamera::start()` and `stop()` begin, `step()` drives

`start(buffers)` and `stop()` return `void` and are called once: they begin the transition, and `step()` runs it,
returning `Errc::again` until it ends, then the start or stop failure once cleanup is done. `start` copies the spans
and asserts the camera is stopped; `stop` on a stopped or stopping camera does nothing. Why: one call to repeat
instead of three, and the caller no longer resends the same buffers.

```cpp
// 0.2: call camera.start(buffers) again while it returns Errc::again
// 0.3: call once, then camera.step() when readiness(camera) is due while it returns Errc::again
camera.start(buffers);
```

### `Request::set(std::string_view)` -> `Request::set_text()`

The queued text write now takes any kind of feature, as the new `genapi::set_from_text()` does, not only strings. Text
that does not parse fails the request when it runs. `genapi::to_text()` reads a feature as text.

```cpp
name.set("left", deadline);       // 0.2
name.set_text("left", deadline);  // 0.3
```

### Player One and Touptek: `AcquisitionStart` returns busy until the start ends (*behaviour*)

`AcquisitionStart` sends the start requests due and returns `Errc::busy` while the sequence pauses (30 ms for Player
One, about 0.26 s for Touptek). Execute it again from the device's `ready_at()`; `wait()` no longer runs the start.
`AnyCamera`, `Acquisition`, the `Requests` queue and `gev::Bridge` already retry. A failed request fails
`AcquisitionStart` and stops the camera (Player One used to fail `wait()` and retry). Why: one convention for a start
in several steps, the RealSense one, instead of a second sequencer hidden in `wait()`.

```cpp
execute(map, "AcquisitionStart");  // 0.2: then wait() ran the rest when readiness(stream) was due
Request start{camera.requests(), *map.get("AcquisitionStart")}; start.execute(deadline);  // 0.3, or retry busy yourself
```

What still runs in `wait()`: Player One's long-exposure steps and the restart each long exposure or malformed frame
takes, and Touptek's read of old data after a start (it needs the bulk endpoint until 20 ms of quiet) with the trigger
that follows it. `TriggerSoftware` stays `Errc::busy` until then; retry it from `ready_at()`.

### Touptek: `AcquisitionStop` is immediate (*behaviour*)

`AcquisitionStop` (and `close()`) send halt and stop back to back and drain at once. The 0.1 s stop pause and its
`wait()` step are gone, so a start no longer waits for a stop under way. Why: on the Altair 178C3, 57 start/stop
cycles without the pause (full, 2x2 binned and 1280x720, 5 ms and 100 ms exposures, new or same stream) restarted with
456 complete frames out of 456 and no block ID gap, as 9 cycles with it did.

## Discovery and specs

### One discovery: `kickcam::discover()` and `find()`

`u3v::`, `playerone::`, `touptek::`, `uvc::` and `realsense::discover()`, the `find()` of the first three, their five
`Discovered` structs and their `Discovery.h` headers are gone. `kickcam/Discovery.h` has one `Discovered` (`spec`,
`info`, `location`, `source`, `detail`, `aliases`), `discover(gev_timeout)` over every transport (one error per failed
transport, the others still listed) and `find(id, gev_timeout)`. `gev::discover()` and `gev::Discovered` stay. Why: one
way to list and name a camera, and its result opens with `AnyCamera::open(found.spec)`.

```cpp
for (auto& c : *u3v::discover()) { u3v::Device::open(c.id); }      // 0.2
for (auto& c : discover(1s).cameras) { AnyCamera::open(c.spec); }  // 0.3; the node is c.spec after the colon
```

`id` -> the spec's part after the colon; `bus` -> `location`; u3v `guid` -> `aliases`, `speed` -> `detail`.

### `AnyCamera::open(spec)`: one identifier grammar

- `gev:` also takes a MAC address, serial number or user-defined name, resolved by a broadcast for the new
  `CameraOptions::gev_discovery` (1 s), and `<IPv4>%<interface>`. A non-IPv4 identifier now fails with
  `Errc::device_lost` after the broadcast, not `Errc::invalid_parameter`.
- `uvc:` and `realsense:` also take a USB port, V4L2 bus, `bus/source` or serial number.
- A node path opens at once for every transport: a `u3v:`, `playerone:` or `touptek:` node of another kind of device
  returns `Errc::not_available` instead of `Errc::device_lost`. Other identifiers fail with `find()`'s detail.

Why: one grammar for the library and every tool.

### `gev::Interface::up`, `gev::interface_of()`

`gev::Interface` gains `bool up` after `broadcast`; aggregate initialisers need the extra field. The new
`interface_of(Ipv4)` returns the interface holding an address. Why: one interface lookup for discovery and serving.

## Streams and GigE Vision

### `gev::BridgeSource::keep` takes `std::vector<FrameBuffer>`

The bridge pool is page aligned (`kickcam/FrameBuffer.h`), so `keep` receives `std::vector<kickcam::FrameBuffer>`
instead of `std::vector<std::vector<uint8_t>>`. Why: tegra-video refuses zero-copy buffers not 64-byte aligned.

### `CaptureEvent::start_of_frame`

`CaptureEvent` gains `start_of_frame`, between `start_of_exposure` and `end_of_frame`: the frame's readout started.
`tegra-video` frames report it. Exhaustive switches over `CaptureEvent` must handle it. Why: the Jetson VI stamps the
start of frame, one sensor readout before the end of frame its flags imply.

### `gev::Sender` returns buffers through `reclaim()` only

`send()` and `step()` return `result<void>` instead of `result<std::optional<std::span<uint8_t>>>`. Every buffer the
sender lets go of (evicted from history, forgotten, refused by a closed channel) comes back once from `reclaim()`.
Drain `reclaim()` before each `send()`. Why: one return channel instead of four.

```cpp
if (auto sent = sender.send(frame); sent and *sent) { reuse(**sent); }  // 0.2
while (auto buffer = sender.reclaim()) { reuse(*buffer); }             // 0.3, then
auto sent = sender.send(frame);
```

### `gev::ServingOptions` embeds `BridgeOptions`

`max_packet_size`, `buffers`, `resend_frames`, `priority` and `dscp` move into `ServingOptions::bridge`, which also
exposes the other server options. `pace_rate` (-1 for half the link speed), `camera` and `period` stay. Invalid buffer
counts or packet sizes report `Bridge::check()`'s detail text. Why: one declaration of the bridge options instead of a
copy.

- `buffers` -> `bridge.queued`; `resend_frames` -> `bridge.server.resend_history`
- `max_packet_size` -> `bridge.server.max_packet_size` (default still 65535, capped by the MTU)
- `priority`, `dscp` -> `bridge.server.priority`, `bridge.server.dscp`

```cpp
options.buffers = 3;        // 0.2
options.bridge.queued = 3;  // 0.3
```

### `gev::Bridge` acknowledges a busy source start (*behaviour*)

A client's `AcquisitionStart` that the source answers with `Errc::busy` now succeeds for the client; `step()` executes
it again from the source's `ready_at()` and fails if it fails. The client's `AcquisitionStop` ends it. Why: GigE Vision
clients do not retry a BUSY status.

### V4L2: a refused user pointer (*behaviour*)

In zero-copy mode, a driver that refuses the first buffer queued switches the stream to copy. A buffer refused after
one was accepted still comes back with `FrameStatus::aborted`, but the `wait()` before it fails with the driver's error.
Why: tegra-video refuses buffers not 64-byte aligned, and the error names the cause.

## GenApi

### `NodeMap::evaluation()`, `set_schema_version()` and `genapi::Evaluation` removed

`NodeMap` keeps `parse`, `schema_version`, `add` and `get`. The evaluation epoch and the schema setter were the
parser's internals. A map you fill with `add` reports schema version 0.0.0, as before. `gev::Device::set_schema_version`
stays. Why: nothing outside the parser could use them correctly.

## Processing

### `processing::Converter` and its header removed

`processing::Converter` and `kickcam/processing/Converter.h` are gone. `Demosaic`, `VulkanDemosaic` and `Selector` keep
their `convert` methods; `image_bytes`, `scaled` and the output format contract move to `Settings.h`. Why: nothing took
a `Converter&`; `Selector` already picks the backend at run time.

```cpp
#include "kickcam/processing/Converter.h"  // 0.2
#include "kickcam/processing/Settings.h"   // 0.3; hold a Selector, Demosaic or VulkanDemosaic, not a Converter&
```

### `Demosaic::jpeg_header()` removed

Decoding reads the JPEG header once and returns the same errors. `Selector` now checks a JPEG frame's size limit before
its header, so an oversize malformed frame returns `Errc::out_of_range` instead of `Errc::protocol_error`. Why: the
header was parsed twice per frame.

### Auto helpers: one `Settling`, symmetric camera steps

`AutoExposure` and `AutoWhiteBalance` share a `Settling` member; `update` is gone. Both camera helpers take the
controller and start the settling only on a write. Why: one settling rule and one glue shape for both controllers.

- `automatic.measure_frame()` -> `automatic.settling.measure_frame()`; `settle_frames` -> `settling.frames`.
- `AutoExposure::update(level, current, min, max)` -> `next(...)`, const: call `settling.start()` after applying a
  change yourself (`step_exposure` does it).
- `AutoWhiteBalance::update(stats, gains)` -> `grey_world(stats, gains, balance.zones)`.
- `step_white_balance(features, factors, balance.step)` -> `step_white_balance(features, balance, factors)`.
  White balance now settles after a write, not after a measurement beyond tolerance.

```cpp
auto factors = balance.update(stats, gains);            step_white_balance(map, *factors, balance.step); // 0.2
auto factors = grey_world(stats, gains, balance.zones); step_white_balance(map, balance, *factors);      // 0.3
```

### `read_balance` refuses reversed bounds (*behaviour*)

`read_balance` returns `Errc::out_of_range` when a feature reports min above max, as `step_feature` and `step_exposure`
already did. Why: one bounds check in the shared read.

## Virtual devices

### Virtual register types renamed

The feature description types of `kickcam/VirtualRegisters.h` sat in the root namespace with generic names next to
`genapi`. Why: `Feature` and `Kind` read as GenICam nodes of any camera, not virtual registers.

- `kickcam::Feature` -> `kickcam::VirtualFeature`
- `kickcam::Kind` -> `kickcam::FeatureKind`
- `kickcam::Entry` -> `kickcam::FeatureEntry`
- `kickcam::Visibility` -> `kickcam::FeatureVisibility`
- `kickcam::FEATURES_MAX` -> `kickcam::VIRTUAL_FEATURES_MAX`

```cpp
sensor.add({.name = "Gain", .kind = kickcam::Kind::floating, .visibility = kickcam::Visibility::expert});  // 0.2
sensor.add({.name = "Gain", .kind = kickcam::FeatureKind::floating,
            .visibility = kickcam::FeatureVisibility::expert});                                             // 0.3
```

### `kickcam::identifier()` removed

`identifier(label, prefix)` left `kickcam/VirtualRegisters.h`: only the register engine and the UVC backend used it.
Copy the function if you relied on it. Why: a label-to-PascalCase helper is not part of the camera API.

### `VirtualRegisters::Acquisition`: a busy start resumes

`add_acquisition()` adds `AcquisitionStart` and `AcquisitionStop` and forwards them to the
`VirtualRegisters::Acquisition` given to `attach()`. Its `start()` may return `Errc::busy`: the next `AcquisitionStart`
calls it again even while `acquiring()` is true, until it answers something else or `AcquisitionStop` runs.
`Acquisition::ready_at()` (default `min`) and `VirtualRegisters::ready_at()` tell when; a device built on the registers
returns it from its own `ready_at()`. Implementations that never return busy need no change. Why: the backends built
on the registers share one start and stop hook.

## Tools and examples

### Examples replaced; `gev_receive` -> `kickcam_receive`

`examples/gev/camera.cc` and `examples/uvc/camera.cc` are replaced by `examples/camera.cc` (`build/examples/camera
SPEC [Feature=value...]`), which opens any spec with `Acquisition`. `gev_receive` is now the tool `kickcam_receive`
(built with `--with=tools`): it takes specs or bare identifiers, as `kickcam_dump` does, and argparse options.
`examples/gev/server.cc` serves a `VirtualDevice` through `gev::Serving` instead of a hand-written XML and port. Why:
the examples teach the `Acquisition` path, and a measuring tool belongs with the tools.

```bash
build/examples/gev_receive --seconds 10 192.168.4.101   # 0.2
build/kickcam_receive --seconds 10 192.168.4.101        # 0.3
```

### `kickcam_viewer`: Apply on the packet size reopens the camera (*behaviour*)

The viewer drives an `AnyCamera`. Apply stops the camera, reopens it with the new cap and starts it again if it was
acquiring, instead of renegotiating on the open stream. Viewer settings such as KickCam auto restart from their
defaults. Why: the viewer no longer re-implements `AnyCamera`'s start.
