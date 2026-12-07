# Tools

Build the command-line tools with the `tools` option (`scripts/configure.sh build --with=tools`),
and the viewer with the `viewer` option.

## kickcam_dump

Lists the GigE Vision cameras and, on Linux, the UVC sources and the Player One cameras, or reads
every feature of one.

```bash
kickcam_dump                                   # list the cameras on every interface, the UVC sources and the Player One cameras
kickcam_dump 169.254.181.223                   # dump a camera, by IP address
kickcam_dump 056150123004 --save-xml cam.xml   # by serial number, and save its XML
kickcam_dump /dev/video0                       # dump a UVC source, by video node
kickcam_dump "usb-0000:c6:00.0-2/Depth"        # by bus and source
kickcam_dump 4-1                               # dump a Player One camera, by USB port
```

A GigE Vision camera is chosen by IP address, MAC address, serial number or user-defined name. An IP
address the broadcast does not reach is asked directly. A UVC source is a video capture node: a
camera with several functions, such as a depth camera, lists one source per node, on the same bus. A
source is named after the product, then " - " and its USB interface's name when that differs. Its
XML is generated from the node's controls and formats. The sources of a RealSense D455 are named
Depth, Infrared and Color, and open through the realsense backend: every source adds the firmware
version, the depth and infrared sources the depth unit's exposure, emitter, laser power and
temperature features, and the depth source the Scan3d features of its calibration. When the
hardware monitor does not answer, one line names the features left out. A Player One
camera is chosen by USB device node, USB port or serial number. The dump walks the categories from `Root` and
prints each feature with its access mode (`RO`, `RW`, `WO`, `NA`, `NI`) and its value. It exits with
an error when any readable feature fails to read, which makes it a quick check of a new camera's
XML. Listing exits with an error when the discovery of a transport fails.

| Option | Meaning |
|---|---|
| `--timeout MS` | discovery timeout, 1000 ms by default |
| `--save-xml PATH` | write the camera's GenICam XML to a file, generated for a UVC source |

## kickcam_viewer

Streams a GigE Vision camera or, on Linux, a UVC source or a Player One camera into a window: the live image, the frame
rate, a count of frames per status, and the block ids the device sent that never arrived.

Without the device argument, the window opens on the Cameras list: the GigE Vision cameras, with
their serial number and IP address, and the UVC sources grouped by physical device, with their
video node, and the Player One cameras, with their USB port. Discover searches again; a click opens the camera. Close, above its controls, comes back
to the list. With the device argument, chosen like `kickcam_dump` does, the viewer opens that camera
directly, and exits when it cannot.

It starts and stops the acquisition, and sets these features when the camera has them, each drawn
by its type (a slider, a field, a checkbox or a list), in sections:

| Section | Features |
|---|---|
| Acquisition | `AcquisitionFrameRateEnable`, `AcquisitionFrameRate` |
| Image format | `PixelFormat`, `BinningHorizontal`, `BinningVertical` and their modes, `FrameSize` or else the resolution, `ReverseX`, `ReverseY` |
| Exposure | `ExposureAuto`, `ExposureTime` (in ms), `GainAuto`, `Gain`, `Gamma` |
| White balance | `BalanceWhiteAuto`, `BalanceRatio` for red, green and blue through `BalanceRatioSelector`, or else `RGain`, `GGain`, `BGain` |
| Display | the sRGB curve and the black level, the demosaic quality for Bayer, or the depth range |
| Stream | the stream packet size, for a GigE Vision camera |

A list offers only the entries the camera has available now: the frame sizes of a UVC source follow
its pixel format.

A UVC source offers its frame sizes as `FrameSize`; otherwise, the resolution list offers the full sensor (`WidthMax` by `HeightMax`) and the usual sizes that fit
it, each centred on the sensor with even `OffsetX` and `OffsetY`, so a Bayer pattern keeps the
phase the camera reports. The format and the resolution change the payload, so they are editable
only while the acquisition is stopped. Start reads `PayloadSize` again; when it changed, the viewer closes the
stream and opens a new one with buffers of the new size, since a stream keeps the buffers queued
on it. The device keeps the packet size negotiated before.

The `auto` box next to `ExposureTime` makes the viewer set the exposure itself: at most every
200 ms, it scales the exposure towards a mean sample value (luma for YUV; not for depth or JPEG) of
110/255 of full scale. It is an alternative to the camera's own `ExposureAuto`, which some cameras
accept without ever changing the exposure (the ChinaVision GE134GC does). An exposure longer than
the frame period lowers the frame rate.

The white balance sets the red and blue ratios (or `RGain` and `BGain`), green staying the
reference. "Balance once" equalises red, green and blue over a 64x64 reference patch, centred until
you click a neutral area of the image, then leaves the gains alone. The "continuous" box instead
balances the whole image every 500 ms (grey world), which fails when one colour fills the frame.
Each step is the square root of the wanted ratio, within [0.8, 1.25]: the GE134GC's colour gains act
about quadratically, and a full step oscillates.
Both loops work on samples normalized to full scale, so they behave the same in every format.

```bash
kickcam_viewer                                      # the list of cameras
kickcam_viewer 169.254.181.223                      # chosen like kickcam_dump does
kickcam_viewer /dev/video0                          # a UVC source
kickcam_viewer 4-1                                  # a Player One camera, by USB port
kickcam_viewer 169.254.181.223 --packet-size 8164   # largest stream packet size to try
kickcam_viewer 169.254.181.223 --backend cpu        # Bayer conversion on the CPU, even with Vulkan
```

The stream packet size is the largest that reaches the host, up to the interface MTU or
`--packet-size`. The packet size field changes it while the viewer runs: Apply stops the
acquisition, negotiates the new size and starts again. Some cameras stream slower with the largest
packets: the GE134GC reaches 91 fps with 8164-byte packets but falls to 57 fps from 8192 bytes.

It shows Mono8, 10, 12 and 16, RGB8, BGR8, the four Bayer patterns in 8, 10, 12 and 16 bits (above 8, in 16-bit
words), the PFNC packed Mono10p, Mono12p, Mono14p and Bayer 10p and 12p, GigE Vision's 12Packed (two pixels in
three bytes), YUV 4:2:2 as YUYV and UYVY, YCbCr422_8, 16-bit depth (`Coord3D_C16`) and JPEG. The raw frame goes to
the GPU as a one-channel texture (packed samples widened to 16 bits first, RGB as an RGB texture, YUV as a
two-channel one), and a fragment shader renders it in colour:

- Bayer frames are converted by `kickcam::processing`, with Vulkan when the viewer is built
  with it (`vulkan` option, Linux) and a device takes it, on the CPU otherwise; `--backend cpu|vulkan` forces one,
  and the viewer exits when Vulkan is asked for but unavailable. The demosaic quality is proper or fast (Vulkan
  always delivers proper). The RGB image goes to the window as a plain texture. Deeper formats cost bandwidth:
  at 1280x1024, GigE carries about 91 fps in 8 bits, 60 fps in 12Packed and 45 fps in 12 bits.
- YUV is converted with BT.601 weights, in limited range, what UVC cameras send unless they describe
  otherwise, but in full range for PFNC's YCbCr422_8. YUV and JPEG are already encoded for the screen: the sRGB
  curve does not apply.
- Depth is coloured from dark blue (near) to dark red (far) across the depth range, black where the
  camera measured none. The range is in the camera's units, in metres when the camera gives
  `Scan3dCoordinateScale`, plus `Scan3dCoordinateOffset` when it has one, in a metric `Scan3dDistanceUnit`
  (millimetres by default; `Pixel`, a disparity, is not). The viewer first selects `CoordinateC` with
  `Scan3dCoordinateSelector` when it is writable.
- MJPEG frames are decoded on the CPU by libjpeg-turbo, on Linux and in the viewer only: the library hands the
  JPEG over as it came. A frame without Huffman tables, as many MJPEG cameras send, takes the
  standard ones of the JPEG specification.

It runs everything from its GUI loop, with no thread: each frame of the window keeps control of a
GigE Vision camera with `heartbeat()`, then takes the camera frames finished since the last one with
`Stream::wait(0ns)`, which never blocks, and shows the latest. Discovery blocks the window for the
discovery timeout. Feature values are read when the viewer starts, after a change, and when the
acquisition starts or stops, since each read is a round trip to the camera.

The `viewer` option takes Dear ImGui and, on Linux, libjpeg-turbo from Conan, and GLFW from the system or, when it is not
installed, from its git repository (CMake FetchContent). It needs OpenGL 3: a 3.0 context on Linux,
whose entry points the system's libGL or libOpenGL exports, and a 3.2 core profile on macOS.
