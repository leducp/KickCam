# Fake camera

The fake camera renders its own frames: test patterns, or the images of a
directory. It opens like any camera, on Linux and macOS, for tests,
benchmarks and tools without hardware.

```cpp
auto opening = kickcam::AnyCamera::open("fake:");          // test patterns
auto playback = kickcam::AnyCamera::open("fake:/data/set"); // the images in /data/set
```

The tools take the same specs:

```bash
build/kickcam_viewer fake:
build/kickcam_dump fake:
build/kickcam_receive fake:/data/set --seconds 10
```

`discover()` leaves the fake camera out, so it never shows in a user's camera
list. `fake_camera(directory)` in `kickcam/Discovery.h` returns its
`Discovered` entry for a tool that offers it, as kickcam_viewer's camera list
does; `find("fake:...")` returns the same entry.

## Frames

No thread renders ahead. While acquiring with a free buffer, a frame is due
every period of `AcquisitionFrameRate`, and the stream's readiness says when.
`wait(timeout)` renders it into the oldest queued buffer once due, sleeping
for it when it falls within the timeout, and returns `Errc::timeout` at once
otherwise. A caller late by more periods than it has free buffers loses the
older frames: they count in `frames_dropped` and leave gaps in the block IDs.

The capture timestamp is when the frame was due, so consecutive frames are
exactly one period apart. The device timestamp counts from the acquisition
start. Rendering allocates nothing; a buffer short of `PayloadSize` gets the
whole lines that fit, marked `FrameStatus::too_large`. A 1632 x 1264 frame
takes about 2 ms in BayerRG8 (5 ms with noise) and 14 ms in YCbCr on one
desktop core.

## Features

| Feature | Range | Default |
|---|---|---|
| `Width`, `Height` | 16 to 4096 by 4, 16 to 3072 by 2; locked while acquiring | 1632 x 1264 |
| `PixelFormat` | Bayer RG, GR, GB, BG at 8, 10, 12, 16, 10p, 12p and 12Packed; Mono8, 10, 12, 16, 10p, 12p, 14p; RGB8; YCbCr601_422_8; locked while acquiring | BayerRG8 |
| `TestPattern` | `Off`, `ColorBar`, `GreyHorizontalRamp`, `ColorChecker`, `SiemensStar`, `ZonePlate` | `Off` |
| `AcquisitionFrameRate` | 1 to 1000 Hz | 30 |
| `ExposureTime` | 10 to 1000000 us | 10000 |
| `Gain` | 0 to 48 dB | 0 |
| `BlackLevel` | 0 to 25 % of full scale | 0 |
| `FakeCastRed`, `FakeCastGreen`, `FakeCastBlue` | 0.05 to 4 | 1 |
| `FakeNoise` | shot noise of a 10000-electron well, 3 electrons of read noise | false |
| `FakeNoiseSeed` | 0 to 2147483647, restarts the noise at each start | 1 |

`TestPattern` `Off` plays the directory's images, or shows the ColorChecker
without a directory. `PayloadSize`, `WidthMax`, `HeightMax`, `SensorWidth`,
`SensorHeight`, `DeviceVendorName` (KickCam) and `DeviceModelName`
(Fake camera) are read-only. The `Fake` features are in the Custom namespace.

Each scene is linear RGB with white at 1. A pixel's level, as a fraction of
full scale, is `black + scene * cast * ExposureTime / 10000 us * gain`: white
reaches full scale at the defaults. With noise, the scene times cast and
exposure is a charge in electrons that gets its shot and read noise before
the gain. The level is clipped to [0, 1] and rounded to the format's samples.
Bayer formats keep the channel of each site, mono takes the BT.709 luminance,
RGB8 keeps the three channels: all are linear. YCbCr601_422_8 carries
sRGB-encoded BT.601 limited range, the two pixels of a pair sharing chroma.

## Ground truth

`kickcam/fake/Scene.h` gives what the camera renders.
`fake::render(pattern, width, height, scene)` fills linear RGB for a size,
`fake::checker_corners(width, height)` the ColorChecker's corner patches for
`processing::measure`, and `srgb_to_linear` and `linear_to_srgb` the curve
the camera uses. Without noise, a 16-bit Bayer frame at the defaults is
exactly the mosaic of `round(scene * 65535)`; the packed formats unpack to
the samples of their unpacked forms (`processing::pack` is the inverse of
`unpack`).

```cpp
std::vector<float> scene(std::size_t{width} * height * 3);
kickcam::fake::render(kickcam::fake::Pattern::color_checker, width, height, scene);
```

The ColorChecker patches are `processing::CHECKER_SRGB`, the Siemens star has
36 spoke pairs, the zone plate reaches 0.5 cycles per pixel at the edge of the
inscribed circle, the colour bars stand at 0.75 and the ramp rises from 0 to 1.

## Play back a directory

`fake:<directory>` loads every `.ppm` and `.pgm` file of the directory at
open, then plays them in name order, looping, at `AcquisitionFrameRate`. A
dropped frame skips its image. Keep a dataset to what fits in memory. All
files must be of one kind and one size:

- **PPM (P6), 8 or 16 bits**: RGB images, sRGB-encoded unless the header
  carries a `# linear` comment. They go through exposure, gain, cast, black
  level and noise, then the chosen `PixelFormat`, as a pattern does.
  `Width` and `Height` are the image's, rounded down to multiples of 4 and 2
  (the right and bottom edges are cut), at least 16 x 16.
- **PGM (P5), 8 or 16 bits**: raw frames recorded from a camera, with the
  PFNC value in a comment such as `# pfnc 0x01100011` (BayerRG12). Only mono
  and Bayer formats. The file holds one unpacked sample per pixel, as the
  camera sent it, with a maxval up to the format's largest sample (4095 for
  12 bits); the camera packs the 10p, 12p, 14p and 12Packed forms. The frames
  play back as recorded: `PixelFormat` is fixed to theirs, and exposure, gain,
  cast, black level and noise apply to the test patterns only.

Open fails with `Errc::device_lost` for a path that is not a directory and
`Errc::invalid_parameter` otherwise, the detail naming the file and problem:
`/data/set/b.pgm: 16 x 4, /data/set/a.pgm is 16 x 2`.

Convert images with ImageMagick, which writes an sRGB PPM for the `.ppm`
extension:

```bash
magick photo.png -depth 16 photo.ppm
```
