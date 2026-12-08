# USB3 Vision cameras

On Linux, `u3v::discover()` lists USB3 Vision devices in port order. Open
`u3v::Device::open(found.id)` with the USB device node, then step
`u3v::Camera::opening(std::move(device))` until it yields the camera. Use the port to
recognise a replug at the same socket, or the GUID across ports. Identity
strings can be empty when access to the node is denied.

Open claims the USB interfaces and reads the bootstrap registers. The camera
opening reads plain or zipped XML from the GenCP manifest, at most one chunk
per step. Repeat on `Errc::again`. `Errc::access_denied` can mean missing
permissions or another process holding the camera. There is no heartbeat. Event reception stays disabled.
A control write that times out may already have reached the camera.

## USB access

A udev rule can grant the logged-in user access to devices with a USB3 Vision
control interface:

```text
# /etc/udev/rules.d/70-kickcam-u3v.rules
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ENV{ID_USB_INTERFACES}=="*:ef0500:*", TAG+="uaccess"
```

On a host without login sessions, use a suitable group and mode instead, for
example `GROUP="plugdev", MODE="0660"`.

## Capture on channel 0

1. Set the image format and dimensions. Set `TLParamsLocked` to 1 if present.
2. Open `u3v::Stream` on the device. It programs the transfer sizes for this
   payload. Queue up to 32 buffers of at least `PayloadSize` bytes each.
3. Execute `AcquisitionStart`. Take frames with `wait(timeout)`, or drain with
   `wait(0ns)` when the stream is ready. Requeue a buffer after consuming it.
4. Execute `AcquisitionStop`, close the stream, then unlock the parameters.
   Reopen after any change that affects the payload shape.

`StreamOptions::transfer_size` defaults to 1 MiB. The stream rounds it down for
packet size and alignment. The default `in_flight` budget aims for two frames
and uses at most half the shared Linux `usbfs_memory_mb` limit. Most payload
transfers land directly in queued buffers. The leader, trailer and a final
transfer that cannot fit use internal storage.

An undersized buffer comes back unused with `FrameStatus::too_large`. If buffers
run out, the camera can drop, truncate or delay a frame. Check block IDs, status
and device timestamps. On a stall or loss of framing, `wait()` recovers the
stream and returns aborted frames one at a time. Block IDs restart at zero on
re-enable. Unplug gives `Errc::device_lost`. If close fails to cancel transfers,
keep queued storage alive through device destruction or a successful close.
