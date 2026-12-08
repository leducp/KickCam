# Open any camera by spec

`AnyCamera::open(spec)` in `kickcam/camera.h` returns an opening. The spec
selects a backend and a device. GigE Vision runs on Linux and macOS. The
other physical backends require Linux.

| Example spec | Device identifier |
|---|---|
| `gev:192.168.4.101` | IPv4 address |
| `u3v:4-1` | USB node, port, serial or GUID |
| `uvc:/dev/video4` | Video node or udev link |
| `realsense:/dev/video8` | Video node or udev link for the desired source |
| `playerone:4-1` | USB node, port or serial |
| `touptek:4-1` | USB node, port or serial |

USB3 Vision, Player One and Touptek resolve the identifier on each open.
A port or serial can still match after the USB node changes. A malformed
spec returns `Errc::invalid_parameter`. A USB lookup with no match returns
`Errc::device_lost`. Open can also return backend I/O errors.

## Open a virtual device

Pass a `VirtualDevice&` to `AnyCamera::open(device)`. The caller owns the
device and must keep it alive through opening and camera destruction. The
same thread can push frames or inject a failure while the application
uses the ordinary camera API. See [Virtual camera](virtual.md).

## Finish opening

Check the result of `open()` before taking its `Opening<AnyCamera>`. Each
time the opening is ready, call `step()` once and handle its result.

| Result | Next action |
|---|---|
| Camera | Move the camera out of the result. Opening is complete. |
| `Errc::again` | Schedule another step. Even an in-memory XML read leaves a separate step to build the camera. |
| `Errc::busy` | Wait until `ready_at()`. If the device gives no time, choose a retry interval. |
| Other error | End this open and report `error().message()`. |

`readiness(*opening)` has no descriptors. Its deadline is the opening's
`ready_at()`. GigE Vision and USB3 Vision read XML in chunks. The final GigE
step also takes nonexclusive control. It returns `Errc::access_denied` if
another application holds control.

## Start and stop

Set the pixel format and dimensions, then read `PayloadSize`. Allocate that
many bytes per buffer and pass their writable spans to `start(buffers)`.
On `Errc::again`, wait for `readiness(camera)` and repeat **start with the
same buffers**. Keep doing this during cleanup if a step fails.

Start opens the stream, queues the spans and executes `AcquisitionStart`.
For non-GigE cameras it sets a writable `TLParamsLocked` before stream open. On GigE it
opens the stream and negotiates packet size first. The route MTU limits the
probe. A nonzero `CameraOptions::gev_stream.packet_size` sets a lower cap if
it is smaller. Packet negotiation can make the next start step due later.

`stream()` is available only after start succeeds and before stop begins.
To change the format, finish `stop()`, change the features and size the next
buffers. Stop sends `AcquisitionStop`, unlocks parameters and closes the
stream in separate calls. Repeat **stop** on `Errc::again`. A close failure
keeps the stream for another stop attempt. Keep the buffers alive. Stopping
during start cancels it. Stopping an idle camera succeeds.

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

If a control timeout or device loss means the camera is gone, call
`abandon()` before teardown. Stop skips the acquisition and unlock writes.
GigE also skips control release. Stream close still follows its backend's
buffer lifetime rules.
