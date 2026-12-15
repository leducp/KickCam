# Tools

Build with `--with=tools` for `kickcam_dump`, `kickcam_receive` and the Linux bridge. Add
`--with=viewer` for the graphical viewer. The executables are in the build
directory. See [Building](BUILDING.md).

## kickcam_dump

```bash
build/kickcam_dump
build/kickcam_dump 169.254.181.223 --save-xml cam.xml
build/kickcam_dump /dev/video0
```

With no argument, the dump lists cameras, one spec per line. To inspect one,
give a spec from the list or a bare identifier: a node or link, a USB port or
V4L2 bus, `bus/source` (such as `usb-0000:c6:00.0-2/Depth`), a serial number,
a user-defined name, an IP address with an optional `:<port>`, a MAC address
or a USB3 Vision GUID, or `fake:` for the [fake camera](guide/fake.md). The
[spec guide](guide/any-camera.md) has the identifiers of each transport and the
order `find()` tries them in. The viewer accepts the same identifiers.

`--timeout MS` sets the GigE discovery window (default 1000 ms).
`--save-xml PATH` saves the XML before parsing, so it can also help diagnose a
parse failure.

The dump follows categories from `Root`. It reads values marked `RO` or `RW`.
Other entries show their access mode. A failed discovery during listing, or a
failed access query or read during a dump, gives a nonzero exit status.

## kickcam_receive

```bash
build/kickcam_receive --decode --seconds 10 192.168.4.101
build/kickcam_receive uvc:/dev/video0 touptek:4-1
```

Streams up to eight cameras from one thread, each through an `Acquisition`.
It takes the identifiers the dump takes. Each second it reports throughput,
incomplete frames, and from `Stream::status()` the frames dropped and missed, the
packet size and the socket receive buffer.

- `--timeout MS` sets the GigE discovery window (default 1000 ms).
- `--packet-size N` caps GigE packet negotiation, the interface MTU by default.
  `--frame-timeout MS` (16 by default) and `--resend` set the GigE stream.
- `--decode` times CPU conversion to `YCbCr422_8`. JPEG needs the `jpeg` build
  option.
- `--exposure-writes N` disables `ExposureAuto` and times N `ExposureTime`
  writes during capture, alternating two values. Both are restored at exit.
- `--seconds S` stops after S seconds; otherwise it runs until interrupted.

## kickcam_bridge

On Linux, expose a local UVC, RealSense or Player One source at a local IPv4
address. The client can set features and stream frames over GigE Vision. See
the [bridge guide](guide/bridge.md) for multi-camera setup, pacing and reconnects.

## USB3 Vision access

Access depends on the permissions of the USB device node. See the [USB3 Vision
udev rule](guide/usb3-vision.md#usb-access).

## Touptek access

The Altair 178C3 shares its USB vendor ID with other devices. The
[Touptek guide](guide/touptek.md#usb-access) has a rule for this model.

## kickcam_viewer

```bash
build/kickcam_viewer
build/kickcam_viewer 169.254.181.223 --packet-size 8164
build/kickcam_viewer /dev/video0 --backend cpu
```

Select a camera and press Start. The window shows the latest complete frame,
frame rate, the stream counters and a warning when the last second lost
frames. The Display section sets black and white levels and a gamma, or
derives them from each frame with "auto levels", and mirrors the image for a
camera whose `ReverseX` or `ReverseY` does nothing. For Bayer cameras, "Calibrate
with a ColorChecker" finds a 24-patch chart framed whole over 8 frames,
outlines its patches, then fits the display's gains and colour matrix and
reports the colour error before and after; "Reset colour" returns to neutral.
See [Calibrate colour with a ColorChecker](guide/processing.md#calibrate-colour-with-a-colorchecker). In the live view, the mouse
wheel zooms around the cursor, a right
drag pans and a right double-click fits the image again. The Settings tab
lists every feature under the XML's `Root` category,
with a name filter. Each read is a device round trip: values refresh on
Refresh, after a write and after a start or stop. Save and Load write and read
a parameter file, named after the camera's serial number by default, in the
format of [parameter files](guide/any-camera.md#save-and-load-parameters).
While the camera streams, Save writes the parameters it locked as they were
at Start, and Load stops the acquisition, loads, then starts it again. "Save as..." and "Load..."
open the desktop's file dialog (on Linux, kdialog or zenity must be
installed); Save and Load use the path typed in the field. A colour calibration other than neutral is saved
with them as `KickCam.Gains` (red, green, blue) and `KickCam.Matrix` (nine
row-major coefficients): GenICam feature names hold no dot, so these lines
never reach the camera. Load applies them to the display. Discovery runs on the GUI
thread. Its GigE timeout defaults to 1000 ms (`--timeout MS`).

Stop acquisition before changing format or resolution. The available frame
sizes can change with the format. Start reads `PayloadSize` and fits the
buffers. Start and stop run across GUI frames through `AnyCamera::step()`. For
GigE, packet size negotiation tests what reaches this host up to the interface
MTU or the supplied cap. Apply on a new cap reopens the camera, and restarts it
if it was acquiring.

- For Bayer, the default backend tries Vulkan first and falls back to CPU at
  startup. `--backend cpu` or `--backend vulkan` forces the choice. JPEG
  display needs CPU JPEG decoding.
- For depth, black means no measurement. The range is in metres when scale and
  units are available, or in raw units otherwise.
- Controls named after camera features, such as `ExposureAuto` and
  `BalanceWhiteAuto`, run the camera's own algorithms. Controls labelled
  KickCam run in the viewer and write the camera's features.
- KickCam auto, next to `ExposureTime`, adjusts a writable `ExposureTime`,
  then `Gain` once the time is at its maximum, with the [library's
  steps](guide/processing.md#adjust-exposure-and-white-balance). Depth and
  JPEG do not provide a measurement for this control.
- For Bayer white balance, click a neutral patch and use KickCam balance once,
  or enable KickCam continuous, which prefers the zones that already look
  grey. Both write the red
  and blue gains (`BalanceRatio` or `RGain`/`BGain`) and are greyed out when
  the camera has no writable ones, as on a UVC camera with only a white balance
  temperature: use its `BalanceWhiteAuto` there.
