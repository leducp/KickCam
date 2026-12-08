# Processing frames

Capture returns the camera's pixel format. To get an image for display or an
encoder, pass a complete `Frame` to a converter in `kickcam::processing`.
Keep the source buffer until conversion finishes.

## Choose a backend

Create a `Selector` once with `Selector::create(backend, max_width, max_height)`.
Supply positive dimensions for the largest frames you accept, such as the
camera's `WidthMax` and `HeightMax`: the backend is sized for them, and a larger
frame returns `out_of_range` before any allocation. Choose a backend for
conversion.

| Choice | Conversion |
|---|---|
| `Backend::automatic` | Tries a Vulkan GPU, skipping CPU implementations such as lavapipe, and uses the CPU for good once Vulkan fails to open. Always routes JPEG to the CPU. |
| `Backend::cpu` | Uses `Demosaic` for every supported input. |
| `Backend::vulkan` | Requires Vulkan, including for later calls, on any device. Creation returns `not_implemented` in a build without Vulkan or `not_available` without a suitable device. JPEG conversion is unsupported. |

`selector.name()` reports the selected backend. To borrow its output buffer:

```cpp
kickcam::processing::Settings settings;
settings.curve = kickcam::processing::Curve::srgb;
auto image = selector.convert(frame, settings);
if (image)
{
    display(*image, frame.width, frame.height);
}
```

Here `display` is the application's image consumer. The span is valid until
the selector's next call. For output you own, allocate
`image_bytes(settings.pixel_format, width, height)` bytes after checking its
result, then call `convert(frame, settings, out)`. The selector grows its
output storage up to the largest image. A JPEG header must match the frame size.
Use one selector per thread.

A frame already in the requested output passes through: Bayer, mono, depth,
RGB8, BGR8 or YUV 4:2:2 whose output has the same layout, depth and range,
such as `YUV422_8` to `YCbCr422_8`. The selector copies it without row padding, or,
for an unpadded frame, returns the frame's own bytes from `convert(frame,
settings)`, valid while the frame buffer is. This takes no mirroring and, except
for YUV, default black, white, gains, matrix and curve; other settings convert
as usual. One selector thus serves a raw stream and a developed one.

To let Vulkan read frames in place, pin each capture buffer once after
allocating it, and unpin it before freeing it:

```cpp
for (std::vector<uint8_t>& buffer : buffers)
{
    if (auto pinned = selector.pin(buffer); not pinned)
    {
        log_staging(pinned.error()); // not_implemented: frames go through staging memory
    }
}
```

Here `log_staging` is the application's logger. On the CPU, `pin` does
nothing. After a lost Vulkan device, the reopened device pins the buffers
again.

## Set colour and output format

By default, `Settings` produces RGB8 with a linear curve, proper quality and
no mirroring. Black and white are fractions of full scale (0 and 1 by
default). Gains are in red, green, blue order and default to one.

Both backends accept the four Bayer patterns in 8-, 10-, 12- and 16-bit
words, PFNC 10p and 12p, and legacy 12Packed. For raw Bayer, `Quality::proper` uses Malvar-He-Cutler interpolation.
`Quality::fast` uses softer bilinear interpolation on the CPU. Vulkan always
uses proper quality. The 3 x 3 row-major colour matrix mixes **linear RGB**
after interpolation and before the output curve. Its default is the identity.
Use `Curve::srgb` when the consumer expects sRGB codes. RGB8 and BGR8 inputs
accept the same level, gain, matrix and curve settings without interpolation.

| Output | Layout |
|---|---|
| RGB8 or BGR8 | Three bytes per pixel in the requested channel order |
| Y'CbCr 4:2:2 | Y0 Cb Y1 Cr, two bytes per pixel, even width |
| NV12 | One luma plane followed by interleaved Cb Cr pairs, even width and height |

Use `pfnc::YCbCr422_8` or `pfnc::YCbCr420_8_YY_CbCr_Semiplanar` for full
range with BT.601 weights. The corresponding `YCbCr601` and `YCbCr709`
outputs use limited range with their respective weights. `reverse_x` and
`reverse_y` flip the output. Non-JPEG inputs require even width. Bayer needs at least 4 x 3 pixels
and a width compatible with the sample packing.

## YUV and JPEG input

Both CPU and Vulkan convert YUYV and UYVY. The input PFNC code determines
the range. `YUV422_8`, `YUV422_8_UYVY` and `YCbCr422_8` use full range,
`YCbCr601_422_8` and `YCbCr601_422_8_CbYCrY` limited range. A UVC camera's
YUYV and UYVY come as the latter two. YUV and JPEG already contain encoded colour,
so their conversion skips black level, gains, matrix and transfer curve.

JPEG decoding needs the Linux `jpeg` build option and libjpeg-turbo. Without
it, decoding returns `Errc::not_implemented`. The decoder accepts MJPEG frames
with missing Huffman tables. It processes a whole frame and can allocate
during decode. For odd-sized JPEG images, request RGB8 or BGR8.

A 4:2:2 or 4:2:0 JPEG decoded to Y'CbCr of the same subsampling reads the
decoder's planes directly, without an intermediate 4:4:4 line, unless the
output is mirrored horizontally, or vertically for 4:2:0. `Quality::fast`
selects libjpeg-turbo's fast inverse DCT.

## Schedule CPU or GPU work directly

- **CPU.** `Demosaic(max_width)` owns scratch rows for one thread. For a fixed
  sample depth and settings, build a `Plan` once. Share this read-only plan
  across workers. Give each worker its own converter and a disjoint row range
  `[first, last)` in the same full output image. For NV12 both boundaries
  must be even. JPEG requires the whole image.
- **Vulkan.** `VulkanDemosaic::create(max_width, max_height)` sizes staging
  memory. Use `submit()`, do other work, then call `wait(timeout)`. There is
  one conversion in flight. On timeout, keep the input and output untouched
  and wait again. `convert()` does both steps and waits for completion.
  `pin()` can avoid staging copies on devices that import host memory. Keep
  pinned storage allocated until unpin or converter destruction.

## Adjust exposure and white balance

For a complete raw Bayer frame, start with `Statistics stats{}` and call
`accumulate(frame, black, white, 0, frame.height, stats)`. It samples Bayer
cells across an 8 x 8 grid. The exposure measurement includes all sampled
cells in a 64-bin luminance histogram. White balance excludes cells that are
too dark or saturated.

- **Exposure.** `mean_level(stats, highlights)` gives mean luminance as a
  fraction of the range, leaving out the brightest `highlights` share of the
  cells (0 by default; 0.02 keeps a lamp in view from darkening the scene).
- **White balance.** `grey_world(stats)` gives red and blue gains relative to
  green over all zones. `grey_world(stats, gains, zones)` prefers the zones
  that look grey once `gains` apply: both `|log(red / green)|` and
  `|log(blue / green)|` below `zones.tint` (0.3). When fewer than
  `zones.share` (10%) of the zones with red and blue look grey, it uses all
  zones. It returns the factors by which to multiply `gains`.

`processing::Step` sets the rate, maximum factor and tolerance for one
update. `processing::step()` computes a bounded value without camera I/O.
`kickcam::step_feature(features, name, correction, policy)` applies a step to
a writable feature.

### Run the steps every frame

`Auto.h` holds two caller-driven objects. They have no thread and no clock:
your application decides when they run, for how many frames, the target and
the bounds. Call `measure_frame()` once per frame. It returns false for the
`settle_frames` frames after a change, while the camera applies it: skip
measuring those frames.

- **`AutoExposure`** takes the frame's level and returns the next
  `Exposure{time, gain}` from `update(level, current, min, max)`. Its
  `target` (default 0.18) is in the units of the level: `mean_level` on
  `Statistics` measures linear sensor values, where 0.18 is mid grey; a level
  measured on display-encoded values needs a higher target, about 0.43. It raises
  the time first and the gain once the time is at its maximum, and lowers the
  gain first and the time once the gain is at its minimum. Put your ceilings
  in `max`. It treats gain as a linear factor; a gain in dB still converges,
  more slowly. `kickcam::step_exposure(features, automatic, level, ceiling)`
  reads `ExposureTime` and `Gain`, bounds them by their limits and `ceiling`,
  and writes the change. A read-only or missing `Gain` stays fixed. Within
  the tolerance, it reads nothing.
- **`AutoWhiteBalance`** returns `grey_world(stats, gains, zones)` from
  `update(stats, gains)` and applies no change itself. Its `step` damps the
  update. For a frame the camera has already balanced, pass ones as gains and
  give the factors to `kickcam::step_white_balance(features, factors,
  automatic.step)`. It writes `BalanceRatio` through `BalanceRatioSelector`,
  or uses the vendor features `RGain`, `GGain` and `BGain` when the selector
  is absent. For software balance on raw statistics, pass the gains in
  `Settings` and update each with `step(gain, factor, min, max,
  automatic.step)`.

```cpp
kickcam::processing::AutoExposure exposure;
exposure.settle_frames = 3;
kickcam::processing::AutoWhiteBalance balance;

// For each frame:
bool const expose = exposure.measure_frame();
bool const correct = balance.measure_frame();
kickcam::processing::Statistics stats{};
if ((expose or correct) and kickcam::processing::accumulate(frame, black, white, 0, frame.height, stats))
{
    auto level = kickcam::processing::mean_level(stats, 0.02);
    if (expose and level)
    {
        auto written = kickcam::step_exposure(features, exposure, *level, {33000.0, 12.0});
    }
    if (correct)
    {
        auto factors = balance.update(stats, {1.0f, 1.0f, 1.0f});
        if (factors)
        {
            auto written = kickcam::step_white_balance(features, *factors, balance.step);
        }
    }
}
```

Check each result before applying it.

## Calibrate colour with a ColorChecker

`ColorChecker.h` fits the gains and the colour matrix from a frame of a
24-patch ColorChecker. Develop the frames to RGB8 or BGR8 with the settings
to correct, with the identity matrix and usually `Curve::srgb`.

1. **Frame the chart.** Hold it upright and flat, facing the camera, dark skin
   at the top left. Let it fill a good part of the view: each patch's box
   spans half the patch pitch, so larger patches average more pixels. Light
   it with one even source, without glare or shadow. Lower the exposure
   until the white patch stays below code 250.
2. **Measure.** Give the centres of dark skin, bluish green, black and
   white, in that order, as `Corners`. `find_corners(frame)` finds them on
   a chart facing the camera, upright, upside down or on its side and
   tilted a little, the white patch being the brightest corner. It returns `Errc::not_available` when it sees no
   6 x 4 lattice of uniform squares: then give the corners by hand.
   `patch_centres(corners)` shows where the patches land. Call `measure(frame, corners, patches)` on several
   frames to average their noise. A patch that clips in any frame is left
   out.
3. **Fit.** `fit(patches, settings)` balances white on the grey row, then
   fits each matrix row by least squares on linear values, each row summing
   to one so that grey stays grey. Copy `gains` and `matrix` into
   `Settings`. `before` and `after` give the CIE76 mean and max over the
   patches used.

```cpp
kickcam::processing::Patches patches;
for (kickcam::Frame const& frame : developed_frames)
{
    if (auto done = kickcam::processing::measure(frame, corners, patches); not done)
    {
        return done.error();
    }
}
auto fitted = kickcam::processing::fit(patches, settings);
if (fitted)
{
    settings.gains = fitted->gains;
    settings.matrix = fitted->matrix;
}
```

`fit` returns `Errc::not_available` with fewer than two grey patches or
twelve patches in all usable, and `Errc::out_of_range` when the fit needs a
gain or coefficient past the `Settings` bounds. Both usually mean uneven
light or clipping. The Python module offers the same steps on a
`(height, width, 3)` RGB8 array: `kickcam.find_corners(image)`,
`kickcam.measure(image, corners, patches)` and
`kickcam.fit(patches, gains, curve)`.
