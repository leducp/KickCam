# Open any camera by spec

`AnyCamera::open(spec)` in `kickcam/camera.h` returns an opening. The spec
`<transport>:<id>` selects a backend and a camera. GigE Vision runs on Linux
and macOS, as does the fake camera. The other physical backends require Linux.

| Example spec | Identifiers the transport accepts |
|---|---|
| `gev:192.168.4.101` | IPv4 address, optionally `:<port>` then `%<interface>`, MAC address, serial number or user-defined name |
| `uvc:/dev/video4` | Video node or link, USB port, V4L2 bus, `<bus>/<source>` or serial number |
| `realsense:/dev/video8` | As `uvc`, for a D455 source |
| `u3v:4-1` | USB node, port, serial number, user-defined name or GUID |
| `playerone:4-1` | USB node, port or serial number |
| `touptek:4-1` | USB node, port or serial number |
| `fake:` | Nothing for test patterns, or a directory of images: see [Fake camera](fake.md) |

A node path and a `gev:` IPv4 address open at once. Any other identifier
resolves through `find()` on each open, so a port or serial still matches
after the node changes. A GigE Vision one waits
`CameraOptions::gev_discovery` (1 s) for broadcast replies. Append
`%<interface>` to reach a camera through one interface, such as a camera
outside every local subnet: `gev:169.254.181.223%eth1`. A device that listens
on another port than 3956 needs `:<port>` before any `%<interface>`, such as
`gev:127.0.0.1:4000%lo`. Discovery only reaches port 3956, so such a device is
always named with its port. A malformed spec
returns `Errc::invalid_parameter`, an identifier nothing matches
`Errc::device_lost`. Open can also return backend I/O errors.

## Discover cameras

`discover(gev_timeout)` in `kickcam/Discovery.h` lists every camera: GigE
Vision devices that answer a broadcast, UVC and RealSense sources, then
Player One, Touptek and USB3 Vision cameras. Each `Discovered` carries the
`spec` to open it, its `DeviceInfo`, a `location` (IP address, USB port or
V4L2 bus), the `source` name of a multi-source device and a free-text
`detail` (MAC and interface, GUID and link speed). A transport whose
discovery fails adds one error to `errors`; the others are still listed.
The fake camera is never listed: `fake_camera()` gives its entry to a tool
that offers it.

`find(id, gev_timeout)` takes a spec or a bare identifier from the table and
returns the first match: local cameras first, then GigE Vision by broadcast,
then a direct query of an IPv4 address. A RealSense source comes before the
UVC view of its node. A path that nothing lists keeps the spec's transport,
UVC when bare. The tools accept the same identifiers.

The part of a spec after the colon is what the backend's `Device::open`
takes, the node for local cameras.

## Open a virtual device

Pass a `VirtualDevice&` to `AnyCamera::open(device)`. The caller owns the
device and must keep it alive through opening and camera destruction. The
same thread can push frames or inject a failure while the application
uses the ordinary camera API. See [Virtual camera](virtual.md).

## Open a device you opened

`AnyCamera::open` also takes a device the caller opened: a `gev::Device`, a
`u3v::Device` or a `uvc::Device`, or the opening that `realsense::Device`,
`playerone::Device` or `touptek::Device` return. The opening is the one a spec
gives.

## Finish opening

Check the result of `open()`, then call the opening's `step()` each time
`readiness(*opening)` is due until it yields the camera. `Errc::again` means
not yet, as the [scheduling rule](../architecture.md#drive-capture-from-your-event-loop)
says; any other error ends this open. GigE Vision and USB3 Vision read XML in
chunks. Once the XML parses, a last GigE step takes nonexclusive control:
`Errc::access_denied` if another application holds it.

## Start and stop

Set the pixel format and dimensions, then read `PayloadSize`
(`payload_size(features)` in `kickcam/Control.h` checks it is positive;
`execute(features, name)` and `lock_parameters(features, locked)` there cover
the other SFNC transport calls). Allocate that many bytes per buffer and pass
their writable spans to `start(buffers)` once. Then call `step()` each time `readiness(camera)` is due: it runs one phase of
the start and returns `Errc::again` until the camera streams. A failed start
cleans up over the next steps, then `step()` returns its error. A device that
answers busy makes the same phase run again when it accepts, including the
several `AcquisitionStart` calls a Player One or Touptek start takes.

Start opens the stream, queues the spans and executes `AcquisitionStart`.
It sets a writable `TLParamsLocked` before stream open, except on GigE,
where it negotiates packet size on the open stream first. The route MTU limits the
probe. A nonzero `CameraOptions::gev_stream.packet_size` sets a lower cap if
it is smaller. Packet negotiation can make the next start step due later.
`CameraOptions::u3v_stream`, `playerone_stream` and `touptek_stream` set the
USB transfer memory of those streams.

`stream()` is available only after start succeeds and before stop begins.
To change the format, call `stop()`, step until `step()` stops returning
`Errc::again`, change the features and size the next buffers. The stop sends
`AcquisitionStop`, closes the stream and unlocks parameters in separate steps.
A close failure is returned by `step()` and keeps the stream and the parameter
lock for the next step. Keep the buffers alive. Stopping during start cancels
it. Stopping an idle camera does nothing.

## Run the camera

Once started, put `readiness(camera)` in your `wait_any` set. It includes
the stream descriptors and the earliest stream, heartbeat or request deadline.
Call `camera.step()` when ready. It services a due GigE heartbeat and runs
at most one queued feature access. Inspect each request's own status for its
result. Then drain a bounded number of frames. This example handles one ready
camera and gives other cameras a turn after eight frames.

```cpp
kickcam::result<void> service(kickcam::AnyCamera& camera)
{
    if (auto alive = camera.step(); not alive)
    {
        return alive;
    }
    auto& stream = *camera.stream();
    for (int i = 0; i < 8; ++i)
    {
        auto frame = stream.wait(std::chrono::nanoseconds{0});
        if (not frame)
        {
            if (frame.error() == kickcam::Errc::timeout)
            {
                break;
            }
            return std::unexpected(frame.error());
        }
        if (frame->status == kickcam::FrameStatus::complete)
        {
            consume(*frame); // application reads the buffer here
        }
        stream.queue(frame->buffer);
    }
    return {};
}
```

Frames left in the queue keep the stream ready. `stream.status()` gives
capture mode, packet and socket buffer sizes on GigE, and cumulative frame
counts. See [Architecture](../architecture.md#keep-allocation-off-the-capture-path).

## Change features while streaming

`camera.requests()` is the camera's queue of feature accesses, the one
`camera.step()` runs. A `kickcam::Request` belongs to the caller: keep it
alive while queued and destroy it before its camera. Submitting the same
request again changes its value and absolute deadline in place. Each step runs
at most one due request, a feature access that can use several register reads
and writes.

For example, after checking that `ExposureTime` exists and is a float, keep
a request for it in your camera loop:

```cpp
kickcam::Request exposure{camera.requests(), *exposure_node};
exposure.set(value_us, kickcam::steady_clock::now() + std::chrono::milliseconds{50});
```

After a step, check `exposure.status()`. A busy request stays queued until the
device accepts. Expiry while queued gives `RequestStatus::timed_out`. On
`RequestStatus::failed`, log `exposure.error().message()`. `set()` takes
`int64_t`, `double` or `bool`. A `double` also sets an integer feature, such as
a `Gain` that is an Integer on one camera and a Float on another, when the
value is whole: else the request fails with `Errc::out_of_range`, as for a
value off the increment. `genapi::set_number()` does the same directly.
`set_text()` takes the value as text for any
kind of feature, as `genapi::set_from_text()` does, and text that does not
parse fails the request when it runs. `execute()` runs a command and `get()`
reads a value into `value_int()`, `value_float()` or `value_bool()`.
`genapi::to_text()` reads a feature as text. Direct access through
`features()` bypasses the queue.

## Abandon a lost device

If a control timeout or device loss means the camera is gone, call
`abandon()` before teardown. Stop skips the acquisition and unlock writes.
GigE also skips control release, so teardown does not wait for the absent
peer's pending timeout. Queued and later requests fail with
`Errc::device_lost`, as they do once a lost virtual device is stepped. Stream
close still follows its backend's [buffer lifetime
rules](../architecture.md#own-the-buffers-through-close). Reconnect by opening
a new camera. A typed `gev::Device` has the same `abandon()`.

A stream whose `wait()` returned `Errc::device_lost` reports it in `lost()`.
An `Acquisition` then abandons its camera by itself, at its next step or at
destruction.

## Save and load parameters

`read_parameters(camera.features())` in `kickcam/Parameters.h` returns the
camera's image and acquisition parameters as `Setting{feature, value}`: every
feature under `Root` that is readable and writable now, in category order.
It leaves out commands, raw registers, and the device and link features
(`Device*`, `Gev*`, `TL*` and `UserSet*`), so a file loaded into another
camera of the model keeps its name, network address and startup set. A
camera locks some features while it streams: read and write a stopped one.
The returned `ParameterSnapshot` holds the `settings` and, in `errors`, one
error naming each feature whose access or value could not be read: with an
error, the settings are a partial snapshot, so do not save them over a good
file.

`format_settings()` writes one `FEATURE=VALUE` line per setting, the syntax
`Acquisition` settings, `kickcam_bridge --set` and the camera example take.
`parse_settings()` reads it back, skipping empty lines and `#` comments.
`write_parameters(features, settings)` writes them in passes: a feature
whose bounds depend on another, such as `OffsetX` on `Width`, is retried
after the others. It returns the error of each setting it could not write.

```cpp
kickcam::ParameterSnapshot const parameters = kickcam::read_parameters(camera.features());
if (parameters.errors.empty())
{
    std::ofstream{"left.txt"} << kickcam::format_settings(parameters.settings);
}
// later, on a stopped camera:
auto settings = kickcam::parse_settings(text);
for (kickcam::Error const& error : kickcam::write_parameters(camera.features(), *settings))
{
    std::println(stderr, "{}", error.message());
}
```

`Acquisition` writes its settings in order and stops at the first failure. To
start from a file whose order does not satisfy every dependency, write it with
`write_parameters()` before the start.

## Acquire step by step

`Acquisition` in `kickcam/Acquisition.h` takes one camera from open to frames.
Give it a spec, or an opening such as `AnyCamera::open(sensor)`, the settings
to write in order, and `AcquisitionOptions` (buffer count and camera options).
Each `step()` does one thing: one open step, one setting through the camera's
request queue, one start step, or once streaming the heartbeat and one queued
request. The acquisition sizes and owns its buffers from `PayloadSize`.

| `state()` | What the next step does |
|---|---|
| `opening` | One opening step |
| `configuring` | Submits the next setting and steps the camera, which runs one request |
| `configured` | Starts. Read `camera()->features()` first to check the geometry, or destroy the acquisition to give up. |
| `starting` | Reads `PayloadSize` and starts the camera, then one camera step |
| `streaming` | `camera()->step()`: heartbeat and one queued request |
| `stopped` | After `camera()->stop()`: one phase of the stop, then the heartbeat and one queued request. `stream()` is `nullptr`. |
| `failed` | Returns the same error again |

`step()` returns `Errc::again` until streaming, then success. Any other error
is final: the state becomes `failed`. A lost or silent device is abandoned.
Reopening is the caller's choice: destroy the acquisition and open a new one
when your policy says so. The library keeps no retry timer.

```cpp
auto acquisition = kickcam::Acquisition::open("uvc:/dev/video4", {{"Width", "1280"}, {"Height", "720"}});
// in the event loop, when readiness(*acquisition) is due:
auto stepped = acquisition->step();
if (acquisition->state() == kickcam::Acquisition::State::configured and not geometry_ok(acquisition->camera()->features()))
{
    // destroy it, or report the mismatch
}
if (kickcam::Stream* stream = acquisition->stream())
{
    serve_frames(*stream); // wait(0ns) or newest(), then queue each buffer back
}
```

## Stop an acquisition

Destroying an acquisition stops its camera, but a destructor cannot wait for a
busy device. To stop cleanly, call `camera()->stop()`, step the acquisition
when its readiness is due until `step()` succeeds, then destroy it. The state
is `stopped` from the call on. `camera()->start(buffers())` streams again
instead.

Giving up on a device that went silent is the caller's choice: call
`camera()->abandon()` before destroying the acquisition, and no device write
waits for its timeout. On GigE Vision, abandon also skips the control release:
an immediate reopen can get `Errc::access_denied` until the device's heartbeat
timeout expires, 3 s by default.
