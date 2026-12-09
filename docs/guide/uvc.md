# UVC and Jetson VI cameras

On Linux, `discover()` lists single-planar V4L2 capture nodes in node order
under `uvc:` specs. It skips metadata nodes and nodes it cannot open. One
physical camera can have several sources on the same bus. Choose the node for
the image you want. `find()` also accepts `bus/source` and the USB port.

## Capture from a node

Start through [`AnyCamera`](any-camera.md) with a `uvc:` spec, such as
`uvc:/dev/video0` or its stable `/dev/v4l/` link. For direct control, open
`uvc::Device::open(node)`, step `uvc::Camera::opening(std::move(device))` once
and open the typed stream with `uvc::Stream::open(device)`. The opening parses
in-memory XML built from the node's controls, pixel formats, sizes and frame
intervals.

Select `PixelFormat` first, then an available `FrameSize` and frame rate.
Read `PayloadSize` after these choices. MJPEG uses the custom format `JPEG`.
Capture returns the compressed payload. Format features lock while acquiring.
Requeue the same buffers so the driver can reuse its mappings. Queued buffers
survive `AcquisitionStop` and a new start. A successful `close()` releases
them. If the driver refuses to stop, keep the buffers until close succeeds or
the device closes.

There is one stream per open device and space for 32 queued buffers. When the
driver accepts user pointers, capture goes directly into caller memory. An
undersized buffer comes back unused. When user pointers are unsupported, the
backend copies from driver-mapped buffers and can return a truncated payload.
Drivers can require aligned user pointers: `tegra-video` on Jetson Thor
refuses buffers not aligned to 64 bytes. `Acquisition` and the bridge allocate
page-aligned `kickcam::FrameBuffer`s; use it for the buffers you queue
yourself. A driver that refuses the first buffer queued also switches the
stream to copy. A buffer
the driver refuses after accepting one fails the next `wait()`, and the
`wait()` after returns it unused with `FrameStatus::aborted`.
Check `FrameStatus::too_large` in either case. `stream.status().capture_mode`
reports `CaptureMode::zero_copy` for user pointers and `CaptureMode::copy`
for driver mappings. Only copy mode counts frames discarded for lack of a
caller buffer. In zero-copy mode the driver can drop frames unseen. A gap
in block IDs can reveal these drops. See the [camera
example](../EXAMPLES.md#capture-from-any-camera).

The driver's monotonic timestamp becomes `capture_timestamp`, on the
`steady_clock` of `host_timestamp`. `capture_event` tells whether it marks the
start of exposure, as uvcvideo reports, or the end of the frame. A driver
without a monotonic timestamp leaves `capture_timestamp` at the epoch and
`capture_event` unknown. UVC devices have no clock of their own here:
`device_timestamp` is zero.

## Jetson VI and Tegra

Open a Jetson VI sensor through the same video-node API. KickCam recognises
the `tegra-video` driver. It maps NVIDIA's 64-bit exposure control to
`ExposureTime` in microseconds and its gain control to `Gain`.

The VI stores 10- and 12-bit Bayer samples in the high bits of 16-bit words.
KickCam reports the matching 16-bit Bayer pattern, for example `BayerRG16`.
Use the format in the frame when converting it. On Jetson Thor the driver's
timestamp uses the system counter. The capture path moves it to the host's
monotonic time base before it becomes `capture_timestamp`. The driver reports
no timestamp source, but on L4T R39.2 its timestamp is the VI's start of frame,
one sensor readout before the dequeue: `capture_event` is `start_of_frame`.

The sensor ignores gain, exposure, frame rate and its other controls until it
streams, while the driver still reports the write as done. KickCam holds such a
write made before the first frame since `AcquisitionStart` and reads it back as
written. When `wait()` returns that frame, the stream sends the held writes to
the driver, so they apply from a later frame. If the driver refuses one, the
next `wait()` returns the error. Writes after the first frame go to the driver
at once. KickCam does not hold the sensor mode, the HDR switch or the VI controls.

The driver's limits are not always safe: on Jetson Thor (L4T R39.2) an og02c GMSL
sensor at its maximum exposure (12413 us at 60 fps) with gain 104 tore frames,
dropped buffers and then delivered nothing until the `og02c_gmsl` module was
reloaded. Keep the exposure clear of the frame period.
