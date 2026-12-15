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

For a backend-specific camera, open its `Device` first. RealSense, Player One
and Touptek return an `Opening<Device>` that must finish before the device
can be used. Pass the open device to `BasicCamera<D>::opening` to read its
XML and parse the map. If you already have its XML, use
`BasicCamera<D>::parse(std::move(device), xml)`.

`AnyCamera::open(spec)` chooses the transport and returns an
`Opening<AnyCamera>`. The overload taking a `VirtualDevice&` borrows the
device. Both expose the same features, request queue and stream. See
[Open any camera by spec](guide/any-camera.md).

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

The scheduling rule is at most one device transaction per call, bounded by its timeout.
A transaction can be a register access, control transfer or ioctl. The library
starts no worker thread and never sleeps between steps. The caller schedules
further work.

Stepped operations (openings, a camera's `step()` during start and stop,
packet-size probes, `Acquisition::step()`) return `Errc::again` while work remains, including
while the device answers busy. Repeat the operation when its readiness is due:
at once, or at `retry_at(device, now)`, the device's `ready_at()` or
`BUSY_RETRY` (10 ms) later when it gives no time. The `Requests` queue keeps a
busy request queued on the same rule. `Errc::busy` is left for a one-off
call the device refused for now, such as a direct feature write, or an
`AcquisitionStart` whose start sequence pauses: execute it again from
`ready_at()`. A device another application holds returns `Errc::access_denied`
instead, including a V4L2 node another process streams from. The library
never decides to stop retrying: it reports, and the caller reopens when its
policy says so. Only event waits take a caller-supplied wait limit. A zero
frame timeout can still run due device work. A stream `wait()` returns
`Errc::timeout` at once when no frame can arrive yet: the stream is stopped
or a timed step is pending in `readiness()`.

A step makes at most one device call, but the device decides how long that
call takes. A driver call can block: on a robot, a UVC open took 0.4 s and a
control write right after a replug 1.9 s. Objects driven from one loop share
such stalls, so `gev::Serving`'s isolation between sources holds per step, for
devices that answer busy, not for a blocking driver call. A caller that must
keep one USB camera's stall away from another runs each in its own thread,
for example one single-source `Serving` per thread.

Several paths group transactions in one call:

- GigE discovery waits for replies until its timeout. A GVCP command can wait
  for retries or pending acknowledgements within the configured limits.
- `discover()` and `find()` query every local USB device and video node.
  `AnyCamera::open(spec)` runs `find()` for an identifier that is not a node
  or a GigE Vision address.
- Device setup reads GigE and USB3 Vision bootstrap registers or enumerates
  V4L2 controls and formats. Taking GigE control can read and write several
  registers. RealSense probing, Player One sensor setup and Touptek identity
  reads can also issue several requests in an opening step.
- A RealSense hardware monitor command sends its request and reads the reply
  in the same call, in an opening step, a depth `AcquisitionStart` or
  `calibration()`. A reply not ready yet returns `Errc::busy`, and the next
  call only reads it.
- Stream setup configures the GigE channel or programs USB3 Vision transfer
  sizes. A V4L2 zero-copy stream whose driver refuses the first caller buffer
  reallocates driver buffers for a copy, in `AcquisitionStart` or, while
  capturing, in the `queue()` of that buffer, which also restarts capture. USB3 Vision recovery and close can cancel transfers and reset the
  channel.
- A Player One or Touptek `AcquisitionStart` sends the sensor commands due
  before its next timed pause and returns `Errc::busy` until the last one.
  V4L2 sends the [Jetson controls held](guide/uvc.md#jetson-vi-and-tegra)
  since `AcquisitionStart` from the `wait()` that returns the first frame.
- A V4L2 `wait()` dequeues a frame and requeues its buffer. In copy mode, a
  zero timeout can also discard up to four frames captured before a buffer
  was queued, each a dequeue and a requeue. In zero-copy mode, it gives the
  driver the queued buffers that wait for a free slot. A RealSense `wait()`
  then drains up to eight metadata buffers, each a dequeue and a requeue.
- A GenApi feature access can follow other nodes for access checks, addresses
  and bounds. A request step runs one feature operation, including its
  register accesses. Automatic exposure and white balance may read and write
  several features. A camera step can service both a heartbeat and a request.
- Bridge open reads payload size, opens the source stream and queues
  buffers; a GigE Vision or USB3 Vision source first returns `Errc::again`
  once per XML chunk. A bridge step can service several client commands. A serving
  step can advance several sources.
- `read_parameters()` and `write_parameters()` access every feature in one
  call: run them on a setup path, or write settings through `Acquisition` or
  `Requests` one step at a time.
- Destroying an `AnyCamera` runs the remaining stop steps synchronously.
  Stop explicitly to schedule these steps yourself.

For an existing event loop, use both the descriptors and the steady-clock
deadline in `readiness(object)`. A heartbeat or exposure timer can make work
due without a descriptor event. Refresh the borrowed span after each call.

`wait_any(set, ready, deadline)` is an explicit blocking wait. Give it one
boolean per entry and at most 32 active descriptors in total. It marks all
entries with work, including expired timers and descriptor errors. A signal
or the caller's deadline can leave all flags clear. The flags identify which
object to service:

| Ready object | Call |
|---|---|
| Stream | `wait(0ns)` repeatedly until `Errc::timeout`, another error or a frame count the caller sets. `newest(stream, max_frames)` does so and keeps only the newest complete frame |
| GigE device under control | `heartbeat()` |
| Standalone GigE server | `poll(steady_clock::now())` |
| Server's paced sender | `step()` on the sender. It has its own readiness. |
| Bridge | `step()` on the bridge. It covers the server, sender and source. |
| Camera requests | `step()` on `camera.requests()`. It runs one queued feature access. |
| AnyCamera | `step()`. It runs the start or stop under way, else the heartbeat and one request. Drain the stream once started. |
| Opening | `step()` until it yields the device. Its readiness has no descriptor. |
| Acquisition | `step()`. It covers the opening, settings, start, then the camera's heartbeat and requests. Drain `stream()` once streaming. |
| Serving | `step()`. It covers every source's acquisition and bridge. |

An application can also call `stream.wait(timeout)` for a single camera.
Zero timeout avoids waiting for a future frame. Due USB control transfers,
recovery, synchronous feature I/O and teardown can still take time on the
calling thread. For a complete loop, see [Examples](EXAMPLES.md).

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

A frame carries a PFNC pixel format, geometry, block ID and three timestamps,
each on one clock:

- `host_timestamp`: `steady_clock`, when the frame completed on this host.
- `capture_timestamp`: `steady_clock`, when `capture_event` happened: the
  start of exposure, the start of the frame readout or the end of the frame. It is the epoch, with
  `capture_event` unknown, when the backend cannot tell. UVC and RealSense take
  it from the V4L2 monotonic timestamp, which is `CLOCK_MONOTONIC` like
  `steady_clock` on Linux. GigE Vision, USB3 Vision, Player One and Touptek
  leave it at the epoch.
- `device_timestamp`: nanoseconds of the camera's own clock, zero when it has
  none or its value does not fit in nanoseconds. GigE Vision scales the tick
  counter, USB3 Vision reads its nanosecond counter and RealSense uses the
  metadata PTS. UVC, Player One and Touptek have none.

A virtual device delivers the timestamps the caller pushes.

Keep queued memory valid until the stream returns it or releases it on close. If V4L2 cannot stop, the driver can retain the buffers.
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
| Player One, Touptek | `zero_copy`. Framing can require scratch storage at the head or tail |
| Virtual device | `copy`: `push()` copies the supplied payload |

`Stream::status()` also counts frames since the stream opened. `frames_complete`, `frames_missing_packets`,
`frames_too_large` and `frames_aborted` count what `wait()` returned, by `FrameStatus`; a backend adds frames it
discarded half-received to `frames_missing_packets`. `frames_dropped` counts frames the backend saw arrive without a
queued buffer. `frames_missed` counts gaps in the device's frame numbering: frames lost before the backend saw them.
A counter a backend does not fill stays 0. `packet_size` and `receive_buffer` are 0 outside GigE Vision.

`check(before, now, limits)` judges a window between two snapshots the caller takes, for example after a settling
period at start. `StreamLimits` caps the incomplete, missed and dropped shares of all frames in the window and sets a
minimum frame count, which a stalled stream fails. The error names the first limit exceeded. A counter the backend does
not fill passes. `newest()` returns `Errc::timeout` both for an empty stream and for one whose USB transfers time out:
`check()` with `min_frames` tells them apart.

| Stream | Incomplete | Dropped | Missed |
|---|---|---|---|
| GigE Vision | returned frames with missing packets, truncated or aborted | blocks whose first packet found no buffer | block ids skipped between the first packets of blocks. The legacy wrap from 65535 to 1 skips nothing; a block 1 restarts the numbering |
| V4L2 and RealSense | returned frames the driver flagged, truncated or unused | copy mode: driver buffers dequeued with no caller buffer, or captured before it; zero-copy: 0 | kernel sequence numbers skipped since stream-on, which include frames the driver discarded for want of a buffer |
| USB3 Vision | returned frames short, truncated or aborted | 0: the device holds frames until transfers are queued | leader block ids skipped; an id at or below the previous one restarts the numbering, as after recovery |
| Player One | returned frames aborted or unused | frames read into discard storage | gaps in the camera's 8-bit frame counter: 256 or more lost in a row go unseen |
| Touptek | returned unused buffers; buffers discarded to get back in step count as missing packets | frames read into discard storage | 0: no frame counter |
| Virtual device | pushed frames truncated | `push()` while acquiring with no free buffer | 0 |

Processing has separate costs. CPU scratch rows and GPU staging memory are
sized at setup. A selector may grow storage for a larger frame, and the JPEG
decoder may allocate during decode. Pinning the stream's buffers in the
selector lets Vulkan read frames in place, and a frame already in the output
format is copied or handed out without conversion. See
[Processing](guide/processing.md).

## Target-specific performance

1. Paths follow queried capabilities, never vendor or device ids: memory
   types (device-local and host-visible is unified memory), host memory
   and dma-buf import, subgroup size and operations, shared memory, 16-bit storage,
   shader clock.
2. Where only measurement decides (tile shape, multiply forms, one or two
   dispatches), a specialization constant picks a pipeline variant at
   `create()`, from an options field with a neutral default that the
   integrator sets from its target profile. A variant needs a measured gain
   of about 10% on a real target; otherwise the neutral form stays. Every
   variant gives byte-identical output.
3. Build-time tuning (flags, architecture) belongs to Conan profiles, not
   KickCam's CMake.
4. KickCam ships the measuring tools: `kickcam_benchmark_vulkan dispatch`,
   `stages`, `end-to-end`, `dma-buf` and `registers`. Per-target numbers and tuning live with the
   integrator.

## Handle errors at the call site

`kickcam::result<T>` is `std::expected<T, kickcam::Error>`. Check the result
before using its value. Compare `error()` directly to an `Errc`, for example
`frame.error() == Errc::timeout`. The `code` field holds a
`std::error_code` in the KickCam or a system category. `detail` can name
a feature, value, bound or XML construct. Log `message()` to include both.
Frame-path errors leave `detail` empty to avoid allocation.

| Condition | How to handle it |
|---|---|
| `timeout` | On a stream poll, return to the event loop. On a control request, check the device and transport. |
| `again`, `busy` | Not finished, or refused for now: see [the scheduling rule](#drive-capture-from-your-event-loop). |
| `device_lost` | The device disappeared. Retire the stream and device, observe buffer lifetime on close, and rediscover before opening again. |
| `access_denied` | Check permissions or another controller. On GigE, a heartbeat can also report lost control. |
| `locked`, `not_writable`, `out_of_range` | Check acquisition state, selectors, bounds and increments before writing again. |

`NodeMap::parse` and the camera openings return `Errc::invalid_xml` with the
node and construct in `detail` when available. For example, an out-of-range
write can produce detail such as `ExposureTime 20000 above maximum 16000`.
A missing typed lookup returns null. Exceeding a fixed queue limit can assert.

## Where to make a change

Each transport has a matching directory under `src/`. The Linux usbfs code is
shared in `src/usb/`. GenApi parsing and register evaluation live in
`src/genapi/`. To add a supported XML construct, start with a synthetic case in
`tests/unit/genapi/`. Keep vendor XML private. For capture changes, use the
fake USB devices or the GigE loopback tests in `tests/integration/`. These
exercise ordering, error recovery and allocation on the frame path.
