# Touptek Altair 178C3

On Linux, `discover()` reports the Altair 178C3 (IMX178) under a `touptek:`
spec. Start it through [`AnyCamera`](any-camera.md). For direct control, pass
its USB node to `touptek::Device::open`, which resets the camera: the opening
returns `Errc::again` during the 100 ms wake delay, then reads the identity and
yields the device. Step `touptek::Camera::opening(std::move(device))` to build
the feature map, and open the typed stream with `touptek::Stream::open(device)`.
The USB port is stable across replugs. Discovery can read the serial when the
camera is free.

## USB access

Grant access to this vendor and product pair. The vendor ID is shared with
other makers.

```text
# /etc/udev/rules.d/70-kickcam-touptek.rules
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="16d0", ATTR{idProduct}=="0d80", TAG+="uaccess"
```

## Configure and trigger

Select `BayerRG8` or `BayerRG16`, a crop and full or 2x2 binned capture
before starting. Exposure time, gain and black level can change during
acquisition. The stream takes up to 32 buffers and keeps them across stop and
start. Its default transfer budget targets two frames,
capped at half the host's usbfs limit when set.

`AcquisitionStart` sends the USB requests up to the next required pause and
returns `Errc::busy`. Execute it again from the device's `ready_at()` until
it succeeds; `AnyCamera`, `Acquisition` and the `Requests` queue do so. The pauses total
about 0.26 s. A failed request fails it and stops the camera. Once it
succeeds, `wait()` reads old data until 20 ms of quiet, then sends the
trigger that starts the frames. `AcquisitionStop` halts at once, also during
a start. A request can still block on USB I/O.

In software trigger mode, `TriggerSoftware` returns `Errc::busy` until the
stream has read the old data. Keep servicing the stream and retry from the
device's `ready_at()`. A `TriggerSoftware` that cannot cancel the transfers
of a lost frame fails and stops the camera. In `SingleFrame` mode, acquisition ends after the
frame arrives or is lost.

## Interpret gaps

The camera supplies neither a frame counter nor a timestamp. The stream
assigns block IDs, leaves `device_timestamp` at zero and `capture_timestamp`
at the epoch. After the first
frame, the counter can include discarded runs of incomplete data as well as
frames lost for lack of a buffer. A gap alone cannot identify its cause.

A failed trigger after the old data ends stops the camera and fails
`wait()`. A failed data transfer can be reported while capture continues
with a later frame. On close, keep buffers alive until pending transfers
have been cancelled. See [buffer lifetime](../architecture.md#own-the-buffers-through-close).
