# Touptek Altair 178C3

The Linux usbfs backend supports the Altair 178C3 (IMX178). Use
`touptek::discover()` and pass the result's USB device node (`id`) to
`touptek::Device::open`. It resets the camera and returns an `Opening`. The
camera needs a 0.1 s pause before it answers. Call `step()` once `ready_at()`
has passed (`readiness(opening)` suits `wait_any`). It returns `Errc::busy`
until then, and then the device. Pass the device to `touptek::Camera::parse`.
A USB port ID is stable across replugs. Discovery can read the serial number
when the device is free.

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
acquisition. Open `touptek::Stream`, queue buffers sized for `PayloadSize`,
then execute `AcquisitionStart`. The stream takes up to 32 buffers and keeps
them across stop and start. Its default transfer budget targets two frames,
capped at half the host's usbfs limit when set.

Start and stop send USB requests up to the first required pause and return.
Drive the remaining steps by calling `wait()` when `readiness(stream)` is
due. Start needs about 0.26 s of pauses and waits for old data to go quiet
for 20 ms. Stop needs a 0.1 s pause. A due request can still block on USB I/O.

In software trigger mode, `TriggerSoftware` returns `Errc::busy` until the
start sequence finishes. Keep servicing the stream before retrying. In
`SingleFrame` mode, acquisition ends after the frame arrives or is lost.

## Interpret gaps

The camera supplies neither a frame counter nor a timestamp. The stream
assigns block IDs and leaves `device_timestamp` at zero. After the first
frame, the counter can include discarded runs of incomplete data as well as
frames lost for lack of a buffer. A gap alone cannot identify its cause.

A failed request during deferred start or stop ends the sequence and fails
`wait()`. A failed data transfer can be reported while capture continues
with a later frame. On close, keep buffers alive until pending transfers
have been cancelled. See [buffer lifetime](../architecture.md#own-the-buffers-through-close).
