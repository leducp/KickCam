# USB3 Vision cameras

This page covers USB3 Vision cameras on Linux: finding and opening a camera, then streaming its
frames. KickCam talks to the camera through its USB device node, without a kernel driver; the
udev rule in [Tools](../TOOLS.md#usb3-vision-access) grants access to it.

## Finding and opening a camera

```cpp
auto cameras = u3v::discover();
auto camera = u3v::Camera::open((*cameras)[0].id);
genapi::NodeMap& features = camera->features();
```

Discovery lists one entry per USB device with a USB3 Vision function, in USB port order. Each
`u3v::Discovered` holds the identity strings, the device node to open (`/dev/bus/usb/002/005`),
the USB port (`2-1`, stable across replugs) and the GUID (stable across ports). Opening claims the
camera: another process that holds it gives `Errc::access_denied`. Feature access needs no
heartbeat. Events stay disabled.

## Streaming

`u3v::Stream::open` reads the payload, leader and trailer sizes the camera requires and programs
its transfers once. It never writes a feature, so the caller sets them first, in this order:

```cpp
features.get<genapi::Integer>("TLParamsLocked")->set(1);     // when the XML has it
auto stream = u3v::Stream::open(camera->device());
auto size = features.get<genapi::Integer>("PayloadSize")->get();
std::vector<std::vector<uint8_t>> buffers(4, std::vector<uint8_t>(*size));
for (auto& buffer : buffers)
{
    (*stream)->queue(buffer);
}
features.get<genapi::Command>("AcquisitionStart")->execute();
auto frame = (*stream)->wait(1s);
// ...
features.get<genapi::Command>("AcquisitionStop")->execute();
(*stream)->close();
features.get<genapi::Integer>("TLParamsLocked")->set(0);
```

After a change of `PayloadSize`, or of any feature that shapes the payload, close the stream and
open another. Payload transfers land in the caller's buffer without a copy. Frames come out of
`wait()`, or of `wait(0ns)` once `readiness(*stream)` shows work in a `wait_any()` loop; no thread
runs behind the caller's back.

`u3v::StreamOptions` sets the bytes of USB transfers kept in flight and the size of each payload
transfer. By default the stream keeps two frames in flight, at most half of the kernel's
`usbfs_memory_mb` budget, which every usbfs user on the host shares; raise that parameter for
large frames at high rates.

A frame's `block_id` is the camera's: it restarts at 0 whenever the stream is enabled again. A
camera that finds no buffer queued waits, then may drop a frame (a `block_id` gap), cut one short
(`FrameStatus::missing_packets`) or deliver an older frame into the next buffer queued: its
`device_timestamp` tells. A trailer that reports an overrun gives `FrameStatus::too_large`; a
buffer smaller than `PayloadSize` comes back unused with the same status. When the stream loses
its place or the camera stalls it, `wait()` recovers it: the frames in flight come back with
`FrameStatus::aborted`, one per call, and the next frame starts again at `block_id` 0. An
unplugged camera fails `wait()` with `Errc::device_lost`; `close()` then gives the queued buffers
back.
