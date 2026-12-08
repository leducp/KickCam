# Architecture

A camera has two paths. Feature calls read or write named values through a
register port. Capture delivers frames to memory supplied by the application.
Opening a camera prepares its features. Starting a stream is a separate choice.

```mermaid
flowchart TD
    app[Application] --> camera[BasicCamera]
    camera --> map[genapi::NodeMap]
    camera --> device[Device]
    map --> port[genapi::Port]
    port --> device
    device --> native[gev / u3v]
    device --> local[uvc / realsense / playerone / touptek]
    device --> virtual[VirtualDevice]
    local --> registers[VirtualRegisters]
    virtual --> registers
    app --> stream[Stream]
    stream --> frame[Frame in a caller buffer]
    frame --> selector[processing::Selector]
    selector --> cpu[Demosaic on CPU]
    selector --> gpu[VulkanDemosaic]
    app --> loop[Readiness and wait_any]
```

## From a feature name to a camera register

The public interfaces live under `include/kickcam/`. `genapi::NodeMap::parse`
turns XML into typed nodes backed by a `genapi::Port`. The port implements byte
reads and writes. The node handles register encoding, bounds and access
conditions. Unsupported node types fail at load. Unit tests can exercise this
layer with synthetic XML and a memory port.

Each backend's `Camera` is a `BasicCamera<Device>` for that backend.
`BasicCamera::opening(std::move(device))` reads the device XML, one `xml()`
call per step, and parses the map. Through
`features()`, look up a node and check its current access mode. Through
`device()`, open a stream or use backend-specific controls.

A camera that needs time to come up returns an `Opening<Device>` from
`Device::open()`: RealSense, Player One and Touptek. `step()` runs what is due
and returns `Errc::busy` until the device is complete, then yields the device.
`ready_at()` tells when to step again; `Errc::again` asks for the next step at
once. `BasicCamera::opening(std::move(device))` then builds the camera. A device
is never handed out half-open.

`AnyCamera` hides the backend behind one interface. `AnyCamera::open(spec)`
picks the backend from a spec such as `gev:192.168.4.101` or `u3v:<serial>` and
returns an `Opening` of the camera. `start(buffers)` and `stop()` carry the
transport bring-up: GigE Vision packet size, `TLParamsLocked` and acquisition
commands, one device transaction per call until they stop returning
`Errc::again`. See [Any camera by spec](guide/any-camera.md).

| Backend | Source of features and frames |
|---|---|
| [gev](guide/gige-vision.md) | Camera XML, GVCP register access and GVSP packets over UDP |
| [u3v](guide/usb3-vision.md) | Camera XML from a GenCP manifest, USB control and bulk stream transfers |
| [uvc](guide/uvc.md) | Linux V4L2 controls, formats and capture buffers, including Jetson VI |
| [realsense](guide/realsense.md) | V4L2 capture plus D455 extension controls, calibration and metadata |
| [playerone](guide/playerone.md) | Saturn-C SQR settings and frames over Linux usbfs |
| [touptek](guide/touptek.md) | Altair 178C3 settings and frames over Linux usbfs |

The last four use `VirtualRegisters` (`kickcam/VirtualRegisters.h`). A
feature definition supplies its name, access rules and callbacks. The same
definition produces the XML and handles reads and writes at its virtual
address. This is how a camera without GenICam XML can serve an ordinary
`NodeMap`. The [GigE bridge](guide/bridge.md) also uses those addresses.
[`VirtualDevice`](guide/virtual.md) puts the same registers behind a public
device whose frames the caller pushes, for tests and simulators.

## Drive capture from your event loop

A call waits for at most one device transaction (one register access, control
transfer or ioctl), bounded by its timeout. Work that needs more is split into
steps the caller schedules: `Opening::step()`, the camera's `step()`, `start()`
and `stop()`, `gev::Stream::negotiate_packet_size()`, the `Requests` queue. A
call with steps left returns `Errc::again`; a busy device returns `Errc::busy`
with `ready_at()`. Only event waits, `wait()` and `wait_any()`, take a caller
timeout. Known exceptions remain:

- opening a device: `uvc::Device::open()` enumerates controls and formats,
  `gev::Device::open()` and `u3v::Device::open()` read their bootstrap
  registers, and a GigE Vision opening takes control in one step;
- `gev::Stream::open()` configures the stream channel, and `gev::Bridge::open()`
  reads the source and opens its stream;
- U3V stream restart and `close()`, to be challenged when a USB3 Vision camera
  is available;
- destroying a started `AnyCamera`, which runs what is left of its stop.

KickCam starts no worker thread or background polling loop. The caller
schedules acquisition, heartbeats, processing and buffer return. To integrate with an existing event loop, call
`readiness(object)` and use both its poll descriptors and its steady-clock
deadline (`due`). A timer alone can make a heartbeat or a USB start sequence
ready. Refresh the borrowed descriptor span after each step.

`wait_any(set, ready, deadline)` is an explicit blocking wait. Give it one
boolean per entry and at most 32 active descriptors in total. It marks all
entries with work, including expired timers and descriptor errors. A signal
or the caller's deadline can leave all flags clear. The flags identify which
object to service:

| Ready object | Call |
|---|---|
| Stream | `wait(0ns)` repeatedly until `Errc::timeout`, another error or a frame count the caller sets |
| GigE device under control | `heartbeat()` |
| Standalone GigE server | `poll(steady_clock::now())` |
| Server's paced sender | `step()` on the sender. It has its own readiness. |
| Bridge | `step()` on the bridge. It covers the server, sender and source. |
| Camera requests | `step()` on `camera.requests()`. It runs one queued feature access. |
| AnyCamera | `step()`, then drain `stream()`. It covers the stream, heartbeat and requests. During `start()` or `stop()`, call it again. |
| Opening | `step()` until it yields the device. Its readiness has no descriptor. |
| Serving | `step()`. It covers every source's opening, settings and bridge. |

An application can also call `stream.wait(timeout)` for a single camera.
Zero timeout avoids waiting for a future frame. Due USB control transfers,
recovery, synchronous feature I/O and teardown can still take time on the
calling thread. For a complete loop, see [Examples](EXAMPLES.md).

Work a device can do only once frames flow also runs from `wait()`. A Jetson VI
sensor ignores control writes until it streams, so the V4L2 stream sends the
writes held since `AcquisitionStart` when it returns the first frame (see
[UVC](guide/uvc.md#jetson-vi-and-tegra)).

## Own the buffers through close

The device must outlive its stream and any node map that uses its port.
Pointers from `get<T>()` belong to the map. Drive a device, its features and
its stream from one thread, or serialize access yourself. When another thread
processes a frame, hand it the buffer only after `wait()` returns it. Requeue
it only after that thread finishes.

Allocate stable buffers for `PayloadSize`, then `queue()` their spans.
Keep enough queued to cover the time your application holds each frame.
A source can drop frames when it runs out of buffers. A
returned `Frame` describes the original span. Only `size` bytes belong to
this payload. Check `status` before using them:

- `complete` means the frame arrived intact.
- `missing_packets` means data is missing. Gaps can contain old buffer bytes.
- `too_large` means the payload did not fit. Some backends return the buffer
  unused.
- `aborted` means the device or transport could not finish this frame.

A frame carries a PFNC pixel format, geometry, block ID and two timestamps.
The host timestamp uses the steady clock. The device timestamp is zero when
the source has no clock or its value does not fit in nanoseconds. Keep queued memory valid until the stream returns it
or releases it on close. If V4L2 cannot stop, the driver can retain the buffers.
If usbfs cannot cancel transfers, they can still write. Retry close or keep
the storage alive until the stream and then the device have been destroyed.

## Keep allocation off the capture path

Set up the queue and transfer storage before capture. Transfer completion,
leader and trailer parsing, and returning a buffer should reuse that storage.
For GigE, queuing more than 64 buffers or a new largest buffer can allocate.
Receive itself places packet payloads in the queued buffer without allocating.
V4L2 can use caller storage directly or copy from a driver mapping. USB
backends can use scratch space for framing and alignment.

`Stream::status().capture_mode` tells whether frames land in the caller's
buffers (`CaptureMode::zero_copy`) or are copied into them (`CaptureMode::copy`):

| Stream | Mode |
|---|---|
| V4L2 and RealSense | `zero_copy` with user pointers, else `copy` from driver mappings |
| GigE Vision | `copy`: each packet payload is copied from the receive buffer |
| USB3 Vision | `zero_copy`. A final transfer that does not fit lands in scratch first |
| Player One, Touptek | `zero_copy`. Only the frame's head or tail is copied |

`Stream::status()` also counts frames since the stream opened, with plain
increments. `frames_complete` and `frames_incomplete` count what `wait()`
returned, by `FrameStatus`; a backend adds frames it discarded half-received.
`frames_dropped` counts frames the backend saw arrive without a queued buffer.
A frame the device or driver drops unseen counts nowhere: `block_id` skips.
`packet_size` and `receive_buffer` are 0 outside GigE Vision.

| Stream | Incomplete | Dropped |
|---|---|---|
| GigE Vision | returned frames with missing packets, truncated or aborted | blocks whose first packet found no buffer |
| V4L2 and RealSense | returned frames the driver flagged, truncated or unused | copy mode: driver buffers dequeued with no caller buffer, or captured before it; zero-copy: 0 |
| USB3 Vision | returned frames short, truncated or aborted | 0: the device holds frames until transfers are queued |
| Player One | returned frames aborted or unused | frames read into discard storage |
| Touptek | returned unused buffers, and buffers discarded to get back in step | frames read into discard storage |
| Virtual device | pushed frames truncated | `push()` while acquiring with no free buffer |

Processing has separate costs. CPU scratch rows and GPU staging memory are
sized at setup. A selector may grow storage for a larger frame, and the JPEG
decoder may allocate during decode. Pinning the stream's buffers in the
selector lets Vulkan read frames in place, and a frame already in the output
format is copied or handed out without conversion. See
[Processing](guide/processing.md).

## Handle errors at the call site

`kickcam::result<T>` is `std::expected<T, kickcam::Error>`. Check the result
before using its value. Compare its error directly to a `kickcam::Errc`:
`error == Errc::busy`. `error.code` is a `std::error_code`; system failures
retain their OS code. `error.detail` names the feature, bound or node when a
person reads the failure, such as a refused write
(`ExposureTime 20000 above maximum 16000`); `error.message()` gives both.
Frame path errors such as `timeout` from `wait()` carry no detail and never
allocate.

| Condition | How to handle it |
|---|---|
| `timeout` | On a stream poll, return to the event loop. On a control request, check the device and transport. |
| `busy` | The device is still handling work. Retry from `ready_at()`. For a Touptek trigger during start, service the stream and try the trigger once armed. |
| `device_lost` | The device disappeared. Retire the stream and device, observe buffer lifetime on close, and rediscover before opening again. |
| `access_denied` | Check permissions or another controller. On GigE, a heartbeat can also report lost control. |
| `locked`, `not_writable`, `out_of_range` | Check acquisition state, selectors, bounds and increments before writing again. |

`NodeMap::parse` and the camera openings return `Errc::invalid_xml` with the
node and construct in `detail`: log `message()`. A missing typed lookup returns null. Violating
an API precondition, such as a fixed queue limit, can assert.

## Where to make a change

Each transport has a matching directory under `src/`. The Linux usbfs code is
shared in `src/usb/`. GenApi parsing and register evaluation live in
`src/genapi/`. To add a supported XML construct, start with a synthetic case in
`tests/unit/genapi/`. Keep vendor XML private. For capture changes, use the
fake USB devices or the GigE loopback tests in `tests/integration/`. These
exercise ordering, error recovery and allocation on the frame path.
