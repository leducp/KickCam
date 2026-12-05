# Tools

Build the command-line tools with the `tools` option (`scripts/configure.sh build --with=tools`),
and the viewer with the `viewer` option.

## kickcam_dump

Lists the GigE Vision cameras and, on Linux, the UVC sources, or reads every feature of one.

```bash
kickcam_dump                                   # list the cameras on every interface, and the UVC sources
kickcam_dump 169.254.181.223                   # dump a camera, by IP address
kickcam_dump 056150123004 --save-xml cam.xml   # by serial number, and save its XML
kickcam_dump /dev/video0                       # dump a UVC source, by video node
kickcam_dump "usb-0000:c6:00.0-2/Intel(R) RealSense(TM) Depth Camera 455 - Depth"   # by bus and source
```

A GigE Vision camera is chosen by IP address, MAC address, serial number or user-defined name. An IP
address the broadcast does not reach is asked directly. A UVC source is a video capture node: a
camera with several functions, such as a depth camera, lists one source per node, on the same bus. A
source is named after the product, then " - " and its USB interface's name when that differs. Its
XML is generated from the node's controls and formats. The dump walks the categories from `Root` and
prints each feature with its access mode (`RO`, `RW`, `WO`, `NA`, `NI`) and its value. It exits with
an error when any readable feature fails to read, which makes it a quick check of a new camera's
XML.

| Option | Meaning |
|---|---|
| `--timeout MS` | discovery timeout, 1000 ms by default |
| `--save-xml PATH` | write the camera's GenICam XML to a file, generated for a UVC source |

## kickcam_viewer

Streams a GigE Vision camera into a window: the live image, the frame rate, a count of frames per
status, and the block ids the device sent that never arrived. It starts and stops the acquisition,
and sets these features when the camera has them, each drawn by its type (a slider, a field, a
checkbox or a list), in sections:

| Section | Features |
|---|---|
| Acquisition | `AcquisitionFrameRate` |
| Image format | `PixelFormat`, `BinningHorizontal`, `BinningVertical` and their modes, the resolution, `ReverseX`, `ReverseY` |
| Exposure | `ExposureTime` (in ms), `Gain` |
| White balance | `BalanceRatio` for red, green and blue through `BalanceRatioSelector`, or else `RGain`, `GGain`, `BGain` |
| Stream | the stream packet size |

The resolution list offers the full sensor (`WidthMax` by `HeightMax`) and the usual sizes that fit
it, each centred on the sensor with even `OffsetX` and `OffsetY`, so a Bayer pattern keeps the
phase the camera reports. The format and the resolution change the payload, so they are editable
only while the acquisition is stopped. Start reads `PayloadSize` again; when it changed, the viewer closes the
stream and opens a new one with buffers of the new size, since a stream keeps the buffers queued
on it. The device keeps the packet size negotiated before.

The `auto` box next to `ExposureTime` makes the viewer set the exposure itself: at most every
200 ms, it scales the exposure towards a mean sample value of 110/255 of full scale. It does not
use the camera's own `ExposureAuto`, which some cameras accept without ever changing the exposure
(the ChinaVision GE134GC does). An exposure longer than the frame period lowers the frame rate.

The white balance sets the red and blue ratios (or `RGain` and `BGain`), green staying the
reference. "Balance once" equalises red, green and blue over a 64x64 reference patch, centred until
you click a neutral area of the image, then leaves the gains alone. The "continuous" box instead
balances the whole image every 500 ms (grey world), which fails when one colour fills the frame.
Each step is the square root of the wanted ratio, within [0.8, 1.25]: the GE134GC's colour gains act
about quadratically, and a full step oscillates.
Both loops work on samples normalized to full scale, so they behave the same in every format.

```bash
kickcam_viewer                                      # the first camera found
kickcam_viewer 169.254.181.223                      # chosen like kickcam_dump does
kickcam_viewer 169.254.181.223 --packet-size 8164   # largest stream packet size to try
```

The stream packet size is the largest that reaches the host, up to the interface MTU or
`--packet-size`. The packet size field changes it while the viewer runs: Apply stops the
acquisition, negotiates the new size and starts again. Some cameras stream slower with the largest
packets: the GE134GC reaches 91 fps with 8164-byte packets but falls to 57 fps from 8192 bytes.

It shows Mono8, RGB8, BGR8 and the four Bayer patterns in 8 bits, 12 bits (in 16-bit words) and
GigE Vision's 12Packed (two pixels in three bytes, unpacked on the CPU). The raw frame goes to the
GPU as a one-channel texture (RGB as an RGB texture), and a fragment shader renders it in colour:
Bayer frames are demosaiced with Malvar, He and Cutler's gradient-corrected linear interpolation
(2004), a 5x5 filter per pixel. Deeper formats cost bandwidth: at 1280x1024, GigE carries about
91 fps in 8 bits, 60 fps in 12Packed and 45 fps in 12 bits.

It runs everything from its GUI loop, with no thread: each frame of the window keeps control of the
camera with `heartbeat()`, then takes the camera frames finished since the last one with
`Stream::wait(0ns)`, which never blocks, and shows the latest. Feature values are read when the
viewer starts, after a change, and when the acquisition starts or stops, since each read is a round
trip to the camera.

The `viewer` option takes Dear ImGui from Conan, and GLFW from the system or, when it is not
installed, from its git repository (CMake FetchContent). It needs OpenGL 3: a 3.0 context on Linux,
whose entry points the system's libGL or libOpenGL exports, and a 3.2 core profile on macOS.
