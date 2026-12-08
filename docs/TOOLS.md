# Tools

Build `kickcam_dump` and, on Linux, `kickcam_bridge` with `scripts/configure.sh build --with=tools`.
Enable `viewer` for `kickcam_viewer`.

## kickcam_dump

Lists GigE Vision cameras and, on Linux, V4L2 sources, supported Player One and Touptek cameras
and USB3 Vision cameras.
Give it a device to read its features.

```bash
kickcam_dump                                   # list devices
kickcam_dump 169.254.181.223                   # dump a camera, by IP address
kickcam_dump 056150123004 --save-xml cam.xml   # by serial number, and save its XML
kickcam_dump /dev/video0                       # dump a V4L2 source, by video node
kickcam_dump "usb-0000:c6:00.0-2/Depth"        # by bus and source
kickcam_dump 4-1                               # dump a Player One or Touptek camera, by USB port
kickcam_dump 2676FA4E0001                      # dump a USB3 Vision camera, by GUID
```

Choose a GigE Vision camera by IP address, MAC address, serial number or user-defined name. An
IP address the broadcast does not find is queried directly. Choose a Player One Saturn-C SQR or
a Touptek camera (Altair 178C3) by USB device node, USB port or serial number, and a USB3 Vision
camera by USB device node, USB port, serial number or GUID.

Choose a V4L2 source by video node, or by bus and source name. V4L2 discovery lists capture
nodes: a camera with several functions, such as a depth camera, has one source per node on the
same bus. A UVC source is named after the product, then " - " and its USB interface's name when
that differs. Its XML is generated from the node's controls and formats. The RealSense backend names the D455
sources Depth, Infrared and Color. It adds firmware information and exposes the controls it finds,
including exposure, emitter mode, laser power and temperature. The depth source also exposes
Scan3d calibration features. If the hardware monitor query fails, the dump reports the omitted
firmware and Scan3d features.

The dump follows categories from `Root`. It prints the access mode (`RO`, `RW`, `WO`, `NA`, `NI`)
and reads values only for readable features. An access query or value read that fails gives a
nonzero exit status, which makes the dump a quick check of a new camera's XML. Listing exits
with an error when the GigE Vision, V4L2, RealSense, Player One, Touptek or USB3 Vision
discovery fails.

| Option | Meaning |
|---|---|
| `--timeout MS` | GigE Vision discovery timeout, 1000 ms by default |
| `--save-xml PATH` | write the device's XML before parsing it |

## kickcam_bridge

Linux only. Serves UVC, RealSense and Player One cameras as GigE Vision devices from one thread,
each on its own local IPv4 address: a GigE Vision client (`kickcam_dump`, `kickcam_viewer`, any
GenICam consumer) reads and writes the camera's features and streams its frames. MJPEG goes out as
GVSP JPEG blocks with extended IDs.

```bash
kickcam_bridge --stats \
  --camera /dev/video-wrist-left  --address 192.168.4.101 --name wrist-left \
    --set PixelFormat=JPEG --set FrameSize=Size1600x1200 --set AcquisitionFrameRate=60 \
  --camera /dev/video-wrist-right --address 192.168.4.102 --name wrist-right \
    --set PixelFormat=JPEG --set FrameSize=Size1600x1200 --set AcquisitionFrameRate=60
```

Options after `--camera` apply to that camera. Choose it as `kickcam_dump` does. `--address`
must be an IPv4 address of an up interface; add an alias per camera to serve several on one link.
`--name` is the user-defined name and, without `--serial`, the serial number: at most 16 ASCII
bytes each, unique. Two IDs that resolve to the same device node are refused. `--set` values apply
in order after every open of the camera; the tool then logs PixelFormat, Width, Height,
AcquisitionFrameRate and ExposureAuto. An invalid option, address or `--set` value at startup
exits with an error.

A camera missing at startup, or one that fails while served, is retried once per second while
the others keep streaming: the tool resolves its ID again, reopens it, applies the `--set` values
and serves it under the same address, name and serial. A `--set` value that fails then is logged
and the reopen retried. A client reconnects by IP address. The
tool also checks once per second that each served device node still exists, since a stopped
stream does not report an unplug. Each distinct failure is logged once. The tool exits on SIGINT
or SIGTERM.

Each frame kept for resend holds a buffer. When every receiver runs with packet resend off, pass
`--resend-frames 0`: the bridge keeps no history and saves K buffers per camera. Keep the default
when a receiver resends lost packets.

Stream packets are paced to half the link speed of the served interface, from
`/sys/class/net/<interface>/speed`, so other traffic on the link waits behind at most one camera
packet; an interface that reports no speed (loopback, wifi) gets bursts. The tool logs the rate in
use. A client that sets GevSCPD gets that delay between packets instead. A frame that comes before
the previous one is out sends the rest of the previous one at once: `--stats` counts these
overruns.

| Option | Meaning |
|---|---|
| `--max-packet-size N` | cap on the stream packet size, 576..65535; the interface MTU otherwise |
| `--buffers N` | buffers queued on each source stream, 4 by default |
| `--resend-frames K` | frames kept for packet resend, 2 by default; N + K in 1..32 |
| `--priority P` | SO_PRIORITY of the stream packets, 0..15 (above 6 needs CAP_NET_ADMIN); unset by default |
| `--dscp D` | DSCP of the stream packets, 0..63; 0 by default |
| `--pace-rate MBITS` | pace of the stream packets in Mbit/s, Ethernet framing included; 0 for bursts; half the link speed by default |
| `--stats` | print frames/s, MB/s and drops per camera every second |

Pacing needs a rate above the camera's: when frames arrive before the previous one is paced out, each new frame
sends the rest of the previous one at once, and the tool logs it once per camera.

## USB3 Vision access

KickCam reaches USB3 Vision cameras through the USB device node, without a kernel driver. This udev
rule gives the logged-in user access to every USB3 Vision camera, whatever its vendor, and to no
webcam: it matches the USB3 Vision control interface (class EF, subclass 05, protocol 00).

```
# /etc/udev/rules.d/70-kickcam-u3v.rules
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ENV{ID_USB_INTERFACES}=="*:ef0500:*", TAG+="uaccess"
```

On a host without a login session, replace `TAG+="uaccess"` with `GROUP="plugdev", MODE="0660"`.
A camera that another process holds is listed but cannot be opened. Event notification is not
supported: the camera's events stay disabled.

## Touptek access

KickCam reaches Touptek cameras through the USB device node, without a kernel driver. Their vendor
id, 16d0, is shared with other makers: this udev rule gives the logged-in user access to the
Altair 178C3 only.

```
# /etc/udev/rules.d/70-kickcam-touptek.rules
SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="16d0", ATTR{idProduct}=="0d80", TAG+="uaccess"
```

On a host without a login session, replace `TAG+="uaccess"` with `GROUP="plugdev", MODE="0660"`.
The camera streams raw Bayer, 8 or 16 bits (14-bit samples), at full resolution or binned 2x2.
`AcquisitionStart` blocks for about 0.4 s and `AcquisitionStop` for 0.1 s: the camera wants pauses
between their requests. A full frame streams at 373 MB/s: the in-flight transfers default to two
frames, at most half of `usbfs_memory_mb`.

## kickcam_viewer

Streams one camera into a window. It shows the frame rate, counts by frame status and the number
of block ids skipped between successive frames.

Without a device argument, the Cameras list shows GigE Vision cameras with their serial number
and IP address. On Linux it also shows V4L2 sources grouped by device, with their video nodes,
and Player One, Touptek and USB3 Vision cameras with their USB ports. Discover searches again.
Select a camera to open it and use Close to return to the list. A device argument selects a camera
as in `kickcam_dump`.

Start and Stop control acquisition. The viewer shows these controls when available:

| Section | Features |
|---|---|
| Acquisition | `AcquisitionFrameRateEnable`, `AcquisitionFrameRate` |
| Image format | `PixelFormat`, horizontal and vertical binning and their modes, `FrameSize` or resolution, `ReverseX`, `ReverseY` |
| Exposure | `ExposureAuto`, `ExposureTime` (in ms), `GainAuto`, `Gain`, `Gamma` |
| White balance | `BalanceWhiteAuto`, colour ratios through `BalanceRatioSelector`, or `RGain`, `GGain`, `BGain` |
| Display | sRGB curve, black level, Bayer demosaic quality or depth range |
| Stream | GigE Vision stream packet size |

Enumeration lists show available entries. On V4L2 sources the available frame sizes follow the
pixel format. Without a `FrameSize` feature, the viewer offers the maximum resolution and common
sizes that fit, each centred on the sensor with even `OffsetX` and `OffsetY`, so a Bayer pattern
keeps the phase the camera reports. Change the format or resolution while stopped. Start reads `PayloadSize` and reopens the stream if the
buffers need resizing.

The `auto` box next to `ExposureTime` lets the viewer adjust a writable exposure at most once
per 200 ms. It aims for a mean sample value of 110/255 of full scale, using luma for YUV.
Depth and JPEG frames supply no exposure measurement. It is an alternative to the camera's own
`ExposureAuto`, which some cameras accept without ever changing the exposure (the ChinaVision
GE134GC does). An exposure longer than the frame period lowers the frame rate.

The viewer's white balance uses Bayer samples and adjusts red and blue relative to green.
"Balance once" equalises red, green and blue over a 64x64 reference patch, centred until you
click a neutral area of the image, then leaves the gains alone. The continuous option balances
the whole image at most once per 500 ms (grey world), which fails when one colour fills the
frame. Each correction uses the square root of the measured ratio, limited to a factor between
0.8 and 1.25: the GE134GC's colour gains act about quadratically, and a full step oscillates.
Both loops are the library's `step_feature` and `step_white_balance` (`kickcam/Control.h`) with
these settings.

```bash
kickcam_viewer                                      # list cameras
kickcam_viewer 169.254.181.223                      # GigE Vision camera
kickcam_viewer /dev/video0                          # V4L2 source
kickcam_viewer 4-1                                  # Player One or Touptek camera
kickcam_viewer 169.254.181.223 --packet-size 8164   # largest stream packet size to try
kickcam_viewer 169.254.181.223 --backend cpu        # Bayer conversion on the CPU
```

For GigE Vision the viewer negotiates the largest packet size that reaches the host, up to
`--packet-size` when given, else up to the interface MTU when known. The packet size field's
Apply repeats the negotiation and restarts acquisition if it was running. Some cameras stream
slower with the largest packets: the GE134GC reaches 91 fps with 8164-byte packets but falls to
57 fps from 8192 bytes.

- The viewer displays Mono8/10/12/16, Mono10p/12p/14p, RGB8 and BGR8. It widens packed mono
  samples to 16 bits before uploading the texture.
- It demosaics all four Bayer patterns in 8, 10, 12 and 16 bits, PFNC 10p and 12p, and legacy
  GigE Vision 12Packed. The resulting RGB image goes to the window as a texture. CPU conversion
  offers fast and proper quality. The optional Linux Vulkan backend always uses proper quality.
  By default the viewer tries Vulkan and falls back to CPU at startup. `--backend cpu|vulkan`
  selects one. Requesting unavailable Vulkan fails at startup. Deeper formats cost bandwidth: at
  1280x1024, GigE carries about 91 fps in 8 bits, 60 fps in 12Packed and 45 fps in 12 bits.
- The display shader converts YUYV and UYVY with limited-range BT.601 weights. It uses full
  range for PFNC `YCbCr422_8`. The sRGB curve is disabled for YUV and JPEG.
- Depth (`Coord3D_C16`) runs from dark blue (near) to dark red (far) across the depth range,
  black where the camera measured none. The range is in metres when the camera gives
  `Scan3dCoordinateScale` and a metric `Scan3dDistanceUnit` (millimetres when absent), plus
  `Scan3dCoordinateOffset` when present, else in the camera's units. The viewer first selects
  `CoordinateC` with `Scan3dCoordinateSelector` when it is writable.
- MJPEG is decoded on the CPU by `kickcam::processing` with libjpeg-turbo (`jpeg` option, Linux),
  including frames without Huffman tables.
  Capture returns the compressed bytes.

The viewer starts no thread. Each pass of the GUI loop calls the GigE Vision heartbeat, polls
the stream with `wait(0ns)` and displays the latest complete frame taken. A Player One or Touptek
stream first runs the USB control transfers that are due, so its poll can block for their duration;
it also carries on their start and stop sequences.
Discovery blocks the window for the discovery timeout (`--timeout`, 1000 ms by default). The
viewer refreshes feature values on open, after edits and when acquisition starts or stops.

Conan supplies Dear ImGui, and libjpeg-turbo through the library's `jpeg` option (Linux). CMake looks for GLFW on the
system and fetches it if needed. The viewer requests an OpenGL 3.0 context on Linux and a 3.2
core profile on macOS.
