# Open any camera by spec

`AnyCamera::open(spec)` in `kickcam/camera.h` opens a camera of any backend
from one string. The result drives every transport the same way: features,
requests, a stream into caller buffers, start and stop.

| Spec | Camera |
|---|---|
| `gev:192.168.4.101` | GigE Vision device at this IPv4 address |
| `u3v:<serial>` | USB3 Vision camera; also its USB node, port or GUID |
| `uvc:/dev/video4` | UVC source by video node or udev link |
| `realsense:/dev/video8` | RealSense source by video node or udev link |
| `playerone:4-1` | Player One camera by USB port; also its USB node or serial |
| `touptek:4-1` | Touptek camera by USB port; also its USB node or serial |

USB3 Vision, Player One and Touptek resolve the camera to its USB node at each
open, so a replugged camera opens again under the same spec. A malformed spec
fails with `Errc::invalid_parameter` and a `detail` saying why. No matching
camera fails with `Errc::device_lost`.

## Open a virtual device

`AnyCamera::open(device, options)` opens the same camera type over a
[virtual device](virtual.md) the caller owns. The device must outlive the
camera. The caller keeps `push()`, `busy_until()` and `lose()`: the opening
returns `Errc::busy` while the device is busy, and once the device is lost,
`step()` and the stream's `wait()` return `Errc::device_lost` and the
camera's readiness is due at once. To reopen, `abandon()` and destroy the
camera, then open a fresh device. No spec names a virtual device.

## Open in two phases

`open()` returns an `Opening`. Step it until it yields the camera. Each step does
at most one device transaction and returns `Errc::again` while more remain:
GigE Vision and USB3 Vision read their XML one chunk per step. RealSense,
Player One and Touptek return `Errc::busy` until their device is up. Wait on
`readiness(opening)` in between. For GigE Vision the opening also takes control:
`Errc::access_denied` means another application holds it.

```cpp
auto opening = kickcam::AnyCamera::open("gev:192.168.4.101");
// handle opening.error(): compare it to an Errc, show its message()
auto camera = (*opening)->step();
while (not camera and (camera.error() == kickcam::Errc::again or camera.error() == kickcam::Errc::busy))
{
    // wait on readiness(**opening), due at once after Errc::again, then:
    camera = (*opening)->step();
}
```

## Stream into your buffers

Write the features that shape the payload first, such as `PixelFormat`,
`Width` and `Height`. Size the buffers from `PayloadSize`, then call
`start(buffers)`. It opens the stream, queues the buffers, sets
`TLParamsLocked` when the camera has it and executes `AcquisitionStart`. For
GigE Vision it first negotiates the packet size up to the MTU of the
interface that reaches the camera, one test packet at a time.
`CameraOptions::gev_stream.packet_size` caps it. Each call does one step and
returns `Errc::again` until the camera streams: call it again, with the same
buffers, when `readiness(camera)` is due. A failure unwinds in the same way,
then returns the error with the camera stopped. `stop()` works alike.

Between start and stop, `stream()` returns the open stream. Take frames from
its `wait(0ns)` and queue each buffer back. `stop()` executes
`AcquisitionStop`, clears `TLParamsLocked` and closes the stream, which hands
the buffers back. To change the payload, stop, write the features and start
again with buffers of the new size.

## One entry in the event loop

`readiness(camera)` covers the stream descriptors, the GigE Vision heartbeat
and the queued requests. When `wait_any` marks it, call `camera.step()`, then
drain the stream:

```cpp
if (auto alive = camera->step(); not alive)
{
    camera->abandon(); // the device stopped answering or control was lost
}
for (int taken = 0; taken < buffers; ++taken)
{
    auto frame = camera->stream()->wait(0ns);
    if (not frame)
    {
        break; // Errc::timeout: nothing more for now
    }
    // use the frame, then
    camera->stream()->queue(frame->buffer);
}
```

`step()` sends the heartbeat when due and runs at most one request.
`abandon()` marks the device as gone: stop and destruction then only close the
stream and write nothing to the device. Destroying a running camera stops it
and, for GigE Vision, releases control.

`device()` and `stream()` return the backend objects. `stream()->status()`
reports what a caller logs or monitors on any backend: the capture mode, the
GigE Vision packet size and receive buffer, and counts of complete, incomplete
and dropped frames. Cast only for backend control: GigE Vision packet size
negotiation, RealSense calibration or Player One transfer size.
`examples/gev/receive.cc` drives several GigE Vision cameras this way.
