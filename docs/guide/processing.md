# Processing frames

Capture returns the camera's pixel format. To get an image for display or an
encoder, pass a complete `Frame` to a converter in `kickcam::processing`.
Keep the source buffer until conversion finishes.

## Choose a backend

Create a `Selector` once with `Selector::create(backend, max_width, max_height)`.
Supply positive dimensions for the frames you expect. Choose a backend for conversion.

| Choice | Conversion |
|---|---|
| `Backend::automatic` | Tries Vulkan at creation and uses CPU if it cannot open Vulkan. Always routes JPEG to the CPU. |
| `Backend::cpu` | Uses `Demosaic` for every supported input. |
| `Backend::vulkan` | Requires Vulkan, including for later calls. Creation returns `not_implemented` in a build without Vulkan or `not_available` without a suitable device. JPEG conversion is unsupported. |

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
result, then call `convert(frame, settings, out)`. The selector can grow its
storage and rebuild its backend for larger frames. Use one selector per thread.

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
cells. White balance excludes cells that are too dark or saturated.

- **Exposure.** `mean_level(stats)` gives mean luminance as a fraction of the
  range. Use the desired level divided by the measured level as the correction
  for `kickcam::step_feature(features, "ExposureTime", correction, policy)`.
  An infinite correction on a black frame raises exposure by a bounded step.
- **White balance.** `grey_world(stats)` gives red and blue gains relative to
  green. For software balance, use the gains in `Settings`. For a frame the
  camera has already balanced, pass the corrections to
  `kickcam::step_white_balance`. It writes `BalanceRatio` through
  `BalanceRatioSelector`, or uses the vendor features `RGain`, `GGain` and
  `BGain` when the selector is absent.

Check each measurement's result before applying it. `processing::Step` sets
the rate, maximum factor and tolerance for one update. `processing::step()`
computes a bounded value without camera I/O. The feature helpers apply a step
to writable features. Your application chooses the target and when to run
the next update.
