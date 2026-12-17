# Tools

Build with `--with=tools` for `kickcam_dump`, `kickcam_receive` and the Linux bridge. Add
`--with=viewer` for the graphical tools, `kickcam_viewer` and its successor
`kickcam_ui`. The executables are in the build directory. See
[Building](BUILDING.md).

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

## kickcam_ui

```bash
build/kickcam_ui
build/kickcam_ui 169.254.181.223 --packet-size 8164
build/kickcam_ui /dev/video0 --backend cpu
```

The successor to `kickcam_viewer`, with the same arguments; `--backend` sets
the initial Bayer converter, which the Display page then switches. Without a
device, it opens the camera list. The toolbar shows the camera, Start and Stop,
Snapshot, the parameter file with its unsaved-changes mark, Save, Save as and Load, and the
Beginner and Expert switch. Expert mode opens the Advanced sections and shows
the GenICam name under each label. The status bar shows the stream health and
the last warning or error: click it to open the Log tab, which lists every message. The health reads Waiting for the
first frame after a start, No frame for N s once frames stop for longer than
two exposures or frame periods (at least a second; never with `TriggerMode`
On), Frame received, not shown when the display rejects it, and Camera lost
once the camera stops answering; the live view repeats it over the image.

Opening another camera keeps the current one until the new one opens: a failed
open leaves it as it was. Reopening the same camera, as Apply on the packet
size does, keeps the parameter file, its unsaved-changes mark and the refused
settings of a partial load; a failed reopen says so in the camera list, and
opening the camera again from it brings them back. With unsaved changes, opening another camera, closing
it, quitting or closing the window first asks to save them, discard them or
cancel. A new camera starts with neutral colour and no image.

The rail on the left holds four pages:

- **Capture** writes the camera: exposure, white balance and image format.
  Exposure and white balance each have one owner: Off (or Manual), Camera
  (`ExposureAuto` or `BalanceWhiteAuto` Continuous) or KickCam, which runs the
  [library's steps](guide/processing.md#adjust-exposure-and-white-balance).
  Controls an owner drives are greyed, and their tooltip says why. KickCam
  white balance, once or continuous, measures what "Balance on" says: the grey
  areas of the whole image (large, medium or small areas), shades of grey
  (bright surfaces weigh most), grey edge (the edges), or an area picked on
  something white or grey (drag a box from the image while streaming; a click
  takes a 64-pixel square). Picking an area in Manual balances once on it. Under
  Balance once, the run reads Balancing, Balanced, or why it stopped: nothing
  to measure, no neutral estimate, or the step limit without settling. Overlay shows on the live
  view what each balance step measured: the grey areas, each zone's weight, or
  the area; it stays on the last step once balancing stops.
  Features the stream locks, such as the format, stay editable: a change stops
  the stream, applies, then starts it again while the status bar reads
  Applying; a refused write then says so beside "Stream restarted".
- **Colour** shows the colour calibration, compares it with the uncalibrated
  image (Calibrated, Split with a draggable line, Uncalibrated) and outlines
  the chart patches of the last calibration.
- **Display** changes this window only: mirroring, levels, gamma, the depth
  range and the Bayer conversion. Converter picks Auto (Vulkan when a device
  takes the frame, else the CPU), CPU or Vulkan; a switch rebuilds the
  converter while the camera streams. Vulkan is greyed with the reason when no
  device takes it, and an explicit choice that fails keeps the converter in use
  and shows the error. Demosaic choices the converter refuses for the current
  frame are greyed with its reason. False colour offers none, median and
  guided: directional takes the median only, Malvar per quad none, and the
  guided window is greyed unless the guided filter is on.
- **Stream** shows the rate of complete frames, the counters since the last
  reset with advice that fits the transport, for GigE Vision the packet size,
  and the conversion: its path, whether the frames are read and written in
  place, and the time per stage.

The centre tabs are the live view, the Features table, the colour calibration
and the Log. The live view zooms and pans as in `kickcam_viewer` and shows the
samples under the cursor and a histogram of the zoomed area, or of the whole
frame when fitted. The histogram draws luminance as bars, with red, green and
blue curves over it under RGB + luma for colour frames. It measures the raw
samples, or for JPEG and YUV the decoded image as shown (marked decoded,
subsampled to about a megapixel); none for depth. It scales to the highest bin
between the two ends: an end bin above the scale is capped with a red mark.
The header reads "clipped 0.04%" for any share of samples in the top bin, and
"no clipping" only when it holds none. The Log tab lists every message with a
level filter, Copy and Clear. The Features table lists every feature under `Root` once, under the
first category that lists it, filtered by name, by writable features or by
values changed since the last open, save or load. It follows the Capture
page's rules: a feature that shapes the payload or that the stream locks
restarts the stream, `AcquisitionStart`, `AcquisitionStop` and
`AcquisitionAbort` act as Start and Stop, and a feature KickCam auto drives is
greyed. Each read is a device round trip: values refresh on Refresh and after
a write, a start or a stop.

The colour calibration is a wizard whose steps follow the target: ColorChecker
Classic, Mini, Passport or a chart printed from the SVG the wizard saves.
It opens for Bayer frames only: before the first frame, start the stream.
Prepare the camera sets `Gamma`, `Contrast`, the camera's auto modes
(`ExposureAuto`, `GainAuto`, `BalanceWhiteAuto`) and `Sharpness` to neutral
values in one click, and closing the tab before a fit offers to restore them.
Exposure and Measure wait until every camera auto mode is off. Frame and light checks the chart live: found,
upright, its size, even light along the grey row and glare. A missing or turned
chart blocks the next step. Exposure meters the white patch, offers the
exposure time that brings it near code 230, then balances the camera's gains
on Neutral 5, or on the Passport's grey card. Measure averages 8 frames, which Cancel,
going back or closing the tab abandons, and fits the gains, matrix and black
offsets as
[Calibrate colour with a ColorChecker](guide/processing.md#calibrate-colour-with-a-colorchecker)
describes. Results grade the average CIE76 error: under 2 invisible, 2 to 5
good, 5 to 10 visible, over 10 poor. A swatch per patch shows the colour
before, the reference and the colour after, with its error.

Save and Load use the [parameter file](guide/any-camera.md#save-and-load-parameters)
format with the `KickCam.Gains`, `KickCam.Matrix` and `KickCam.BlackOffsets`
lines of `kickcam_viewer`, written even when neutral, so that loading the file
removes a later calibration; a file without them keeps the current colour.
Black offsets must stay below 0.25. The file defaults to the serial number,
else the model, then the source of a device with several, such as
`8123-Depth.txt`, in the working directory. Save writes a sibling file, then
replaces the previous one: a failed write leaves it whole. While the camera
streams, Save writes the parameters it locked as they were at Start. Load first
lists the values that differ from the camera, then stops a streaming camera,
loads and starts it again. When the camera refuses some settings, the toolbar
reads "partly loaded, 17 of 20" with the refused ones in its tooltip, and the
changes stay unsaved. Without kdialog or zenity on Linux, Save as, Load and
Snapshot to ask for a typed path.

Snapshot (F12, the File menu or the toolbar) writes the next frame shown to the
folder of the last snapshot, asking for it the first time; Snapshot to
(Shift+F12) asks again. It writes `<camera>-<frame ID>-raw.bin`, the frame bytes
as received, `-raw.txt`, `#` lines with the pixel format, width, height,
stride, frame ID and timestamps followed by the camera settings and colour
lines as Save writes them, so it loads as a parameter file, and
`-displayed.ppm`, the image as shown (binary PPM: no PNG writer in the
dependencies). The Log tab lists the paths. It needs a streaming camera, and a
stop before a frame shows cancels it.

Space starts and stops the stream, so keyboard navigation between controls is
off.
