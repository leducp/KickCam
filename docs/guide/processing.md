# Processing frames

Capture returns the camera's pixel format. To get an image for display or an
encoder, pass a complete `Frame` to a `Selector`, `Demosaic` or
`VulkanDemosaic` in `kickcam::processing`.
Keep the source buffer until conversion finishes.

## Choose a backend

Create a `Selector` once with `Selector::create(backend, max_width, max_height)`.
Both dimensions must be positive. Use the largest width and height the
application accepts. Both `convert` overloads check the input format and
scale. A frame over either limit returns `Errc::out_of_range` before output
storage grows; a JPEG header is read only when decoding. The ceiling applies
to all backends, including passthrough.

| Choice | Conversion |
|---|---|
| `Backend::automatic` | Tries a Vulkan GPU, skipping CPU implementations such as lavapipe, and uses the CPU for good once Vulkan fails to open. Always routes JPEG to the CPU, and any frame the GPU returns `not_implemented` for, such as GBTF on a device short of shared memory. |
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

For converted pixels the span borrows selector storage until the next
conversion. Use one selector per thread. To supply your own output, pass a
writable span as the third argument. For RGB and Y'CbCr conversion, use
`image_bytes(settings.pixel_format, width, height)` to size it.

### Pass through matching pixels

The selector can pass through mono, Bayer, depth, RGB8, BGR8 and YUV 4:2:2.
Input and output must match in layout, sample depth, Bayer pattern and range.
For example, `YUV422_8` and `YCbCr422_8` share a layout and range.
Both mirror flags must be false. Except for YUV, black, black offsets, white,
gains, matrix, gamma and curve must have their defaults. YUV passes through at even width only.
`Settings::detail` does not affect passthrough.

With caller output, allow `line_bytes(format, width) * height` bytes. The
selector copies rows without padding. With borrowed output, a frame with no
row padding returns a view into the **input buffer**. Finish reading before
requeuing that buffer. Padded rows are copied into selector storage.

### Pin capture buffers

`selector.pin(buffer)` lets Vulkan import caller-allocated storage. Keep it
allocated until `selector.unpin(buffer)` or selector destruction. A device
without host memory import can use staging instead. Driver mappings cannot
be pinned. On the CPU, `pin` succeeds without doing anything.

A conversion that loses the Vulkan device returns `Errc::device_lost`. On
the next eligible frame the selector tries to reopen Vulkan and pin the
saved buffers again. A buffer the new device refuses uses staging and stays
pinned for a later reopen. In automatic mode a failed reopen switches
subsequent conversions to CPU.

### Convert without waiting

`selector.submit(frame, settings, out)` starts a conversion and
`selector.wait(timeout)` finishes it; `submit(frame, settings)` returns the
span the image will be in, as the borrowed `convert` does. One conversion is
in flight at a time. While Vulkan runs, `wait` returns `Errc::timeout`: keep
the frame buffer and `out` untouched and call it again, or poll with a zero
timeout. The CPU and passthrough convert in `submit`, and `wait` returns at
once. A device lost surfaces in `wait`, and the next `submit` reopens Vulkan.
Both `convert` overloads are `submit` then `wait` without a timeout.

### Zero copy

A Vulkan conversion copies the frame into staging memory unless its buffer
is pinned, and copies the image out of staging unless the output is pinned.
The borrowed output is selector storage, pinned when the selector opens the
device. A caller's `out` is written in place only when it lies inside a
span the caller pinned, at an even address. `Completion::source_pinned` and
`target_pinned`, from `wait`, tell whether a conversion ran without either
copy; on the CPU both are false.

One pinned span can cover many outputs, such as a shared memory pool with
one slot per frame: pin the whole pool once, not each slot. Whether a driver
imports a shared file mapping (`memfd_create` with `MAP_SHARED`) is the
driver's choice: `pin` returns its refusal, and conversions into the pool
then read back.

```cpp
// After the acquisition reaches State::streaming.
for (std::span<uint8_t> buffer : acquisition.buffers())
{
    check(selector.pin(buffer));
}
check(selector.pin(pool)); // every output slot

// Each frame:
check(selector.submit(*frame, settings, pool.subspan(slot_offset, slot_bytes)));
// ... other work, or poll with wait(0ns) ...
auto done = selector.wait(timeout);
if (done)
{
    acquisition.stream()->queue(frame->buffer);
}

// Before destroying the acquisition or unmapping the pool:
for (std::span<uint8_t> buffer : acquisition.buffers())
{
    selector.unpin(buffer);
}
selector.unpin(pool);
```

`acquisition.buffers()` is empty until the start step allocates the frame
buffers; they stay valid until the acquisition is destroyed. Unpin only
with no conversion in flight.

## Set colour and output format

By default, `Settings` produces RGB8 with a linear curve, Malvar-He-Cutler
interpolation and no mirroring. Black and white are fractions of full scale
(0 and 1 by default). `black_offsets` raise black for red, green and blue
samples apart, for a camera whose black is tinted; the range stays
`white - black`, so an offset only subtracts. Gains are in red, green, blue
order and default to one.
`gamma` raises the linear values to `1 / gamma` before the output curve: above
1 it lifts the mid-tones, below 1 it darkens them. It is rounded to steps of
`GAMMA_STEP` (0.05) within `GAMMA_MIN` and `GAMMA_MAX` (0.5 and 2); a value
outside returns `Errc::out_of_range`.

Both backends accept the four Bayer patterns in 8-, 10-, 12- and 16-bit
words, PFNC 10p and 12p, and legacy 12Packed. The 3 x 3 row-major colour
matrix mixes **linear RGB** after interpolation and before the output curve.
Its default is the identity. Use `Curve::srgb` when the consumer expects sRGB
codes. RGB8 and BGR8 inputs accept the same level, gain, matrix and curve
settings without interpolation.

### Choose detail against time

`Settings::detail` holds the knobs that trade detail for time:
`interpolation`, `false_colour` with `guided_window`, and
`fast_idct`.
`detail_of(Quality)` gives three presets, each an interpolation without a
false colour filter, which the caller adds where false colour or chroma noise
matters more than detail and time:

| Preset | Interpolation | JPEG inverse DCT |
|---|---|---|
| `Quality::fast` | Malvar-He-Cutler | fast |
| `Quality::balanced` (default) | Malvar-He-Cutler | accurate |
| `Quality::high` | GBTF | accurate |

```cpp
kickcam::processing::Settings settings;
settings.detail = kickcam::processing::detail_of(kickcam::processing::Quality::high);
settings.detail.false_colour = kickcam::processing::FalseColour::guided;
```

`Interpolation::malvar` is Malvar, He and Cutler's gradient-corrected linear
interpolation ([ICASSP 2004](#ref-malvar)). `Interpolation::gbtf` interpolates
green with Pekkucuksen and Altunbasak's gradient based threshold free method
([ICIP 2010](#ref-gbtf), [thesis, 2011](#ref-thesis)): colour
differences estimated from the four sides of each red or blue pixel, weighted
by their gradients, with no hard direction choice. Red and blue follow
Hamilton and Adams' colour differences along the row, the column or the
flatter diagonal ([US 5,629,734](#ref-hamilton)). Green at a red or blue
pixel stays within the range of the four greens around it, widened by half
that range, and further below where the pixel's two diagonal pairs differ, as
along a thin dark line: thin saturated lines keep no dark dots. On lenses
sharp at pixel level it removes the zipper and most
false colour that Malvar-He-Cutler leaves at black and white edges, at the
same sharpness. It takes four to five and a half times the time of Malvar-He-Cutler on
one CPU core, and 1.7 to 1.8 times on the GPU (see
[Measured costs](#measured-costs)). Vulkan computes it in fp16, within a
tolerance of the CPU's codes (see below). It needs fp16 arithmetic and
relative subgroup shuffles, and with a false colour filter 256 invocations
per workgroup and 14 KB of shared memory, else returns `not_implemented`.

`Interpolation::mlri` keeps the GBTF green and takes red and blue from Kiku,
Monno, Tanaka and Okutomi's minimized-Laplacian residual interpolation: in
every 5 x 5 window red or blue is fitted as a linear function of green, its
slope minimising the Laplacian of the residuals ([SPIE 9023, 2014](#ref-mlri)),
each pixel takes the mean of its windows' fits weighted by the inverse of
their mean squared residual ([IEEE TIP 25(3), 2016](#ref-ri)), and only the
residuals of the fits are interpolated. On saturated colour edges it roughly
halves the colour error of GBTF, and does slightly better on black and white
edges, at the same sharpness. Where green does not change across an edge, as
red against blue, it has little to follow. It suits coloured scenes, a single
camera or lower frame rates: on the GPU it takes about eight times the time
of GBTF, and about four times with the guided filter after both. Its CPU path
is for stills. Vulkan needs 26 KB of shared memory per workgroup for it, else
returns `not_implemented`; `Backend::automatic` then converts on the CPU.

GBTF and MLRI interpolate sRGB-encoded samples, decoded to linear values after
the false colour filter and before the matrix. Across a saturated colour and
its shades, linear colour differences jump where encoded ones barely change,
and interpolating linear values loses about 5 dB of CPSNR on Kodak and 3 dB on
McMaster, and leaves 1.5 times the false colour on the robot chart's stars.

`Interpolation::directional` converts straight to `YCbCr601_422_8` in
one Vulkan pass, in 16-bit floats, for a camera's frame on its way to an
encoder. Green comes from the horizontal and vertical colour difference
estimates of Hamilton and Adams ([US 5,629,734](#ref-hamilton)), each
smoothed [1 2 1] along its direction and weighted by the other direction's
squared gradient as GBTF weighs its four ([ICIP 2010](#ref-gbtf)), then
bounded by the four greens around, the lower bound relaxed along thin dark
diagonal lines; red and blue follow by colour differences. It interpolates
sRGB-encoded samples, as GBTF and MLRI do; with a matrix, their square roots,
about as good and far cheaper to decode before the matrix. Each 2 x 2 quad
gets one Cb and Cr, filtered along the row by a median of 3 and [1 2 1]. With
`FalseColour::median`, the quad's Cb and Cr first go through a median of 3
across quad rows: a sixth less false colour on the robot chart's stars and a
fifth less at a zone plate's centre, for 0.1 to 0.2 dB of CPSNR. On Thor its
dispatch takes 21% of the GPU time of Malvar-He-Cutler and 12% of that of
GBTF, 29% and 17% with a matrix; the chroma median adds 13% to it
([Measured costs](#measured-costs)).

`Interpolation::malvar_quad` is the faster of the two, with more false colour.
Green comes from Malvar, He and Cutler's filter
([ICASSP 2004](#ref-malvar)), clamped to the four greens around; red and blue
only once per 2 x 2 quad, as the quad's mean green plus bilinear colour
differences. Each pixel's luma is the curve of its own green, offset by the
quad's luma less the curve of the quad's mean green, and the quad's Cb and Cr
are filtered [1 2 1] along the row. Its curve is a quadratic in the square
root, within 3 codes of sRGB. On Thor its dispatch takes under three quarters
of the time of `directional`.

Both read BayerRG12p, BayerBG12p, BayerRG12, BayerBG12, BayerRG16 or
BayerBG16 only, with rows a multiple of 4 bytes apart, width a multiple of 8
and even height, and take black, black offsets, white,
gains and the matrix with the sRGB curve at gamma 1. Everything else returns
`Errc::not_implemented`: other formats or Bayer patterns, other outputs or
curves, a gamma, `reverse_x` or `reverse_y`, a false colour filter other than
`directional`'s median, a dma-buf
offset or pitch that is not a multiple of 16, and the CPU backend. They mix in
16-bit floats: a coefficient near `MAX_COEFFICIENT` rounds its products to
2^-8, so a channel such coefficients cancel to black can be a few codes off.
`malvar_quad` mixes the quad's colours and mean green; a pixel's mixed green is
the quad's plus its own green less the quad's mean, times the green row's sum,
as if the quad's linear colour differences held at every pixel. Samples less
black keep 11 significant bits in 16-bit floats at any depth: 12-bit samples
shifted left by 4 as BayerRG16 or BayerBG16, with black and white 16 times
larger in samples (white 65520 / 65535), give the same codes as 12p, and
16-bit words read a third more bytes than 12p. A gain above 1023 x (white -
black), black and white as fractions of full scale, returns
`Errc::out_of_range`, as does, for `malvar_quad`, a gain below 2^-20 x (white -
black), such as 0. The device
needs buffer device addresses, 16-bit float arithmetic, 16 and 64-bit
integers and subgroups of 32 invocations, required through
`VK_EXT_subgroup_size_control` on a device that varies the subgroup size.
`VK_NV_shader_sm_builtins`' number of multiprocessors sizes the dispatch; without
it the bands are sized for 16, and their timing is untuned. A frame that
is not 4-byte aligned, or an output that is not 16-byte aligned, is staged
instead of pinned. A frame of another size or Bayer pattern than the last of
its interpolation builds a new pipeline, which replaces the last one.

Quality (Kodak's 24 and McMaster's 18 images mosaicked from their linear
references to 12-bit RGGB, sRGB curve, CPSNR in dB without a 10-pixel border,
of RGB8 and of `YCbCr601_422_8` converted back to RGB, each pair's chroma for
both pixels; false colour on the robot chart's stars and markers, the mean
CIELAB chroma distance to each region's median over both heads, lower is
better):

| Detail | RGB8 Kodak | RGB8 McMaster | 4:2:2 Kodak | 4:2:2 McMaster | Chart stars / markers |
|---|---|---|---|---|---|
| Malvar-He-Cutler (`balanced`) | 31.59 | 30.25 | 32.47 | 30.90 | 13.74 / 10.18 |
| GBTF (`high`) | 40.39 | 34.43 | 39.73 | 33.90 | 3.86 / 5.18 |
| GBTF + guided | 39.76 | 34.10 | 39.22 | 33.54 | 2.35 / 4.14 |
| MLRI + guided | 39.60 | 34.35 | 39.13 | 33.75 | 2.64 / 4.17 |
| `directional` | | | 38.08 | 32.84 | 3.45 / 4.33 |
| `directional` + median | | | 37.97 | 32.63 | 2.89 / 3.85 |
| `malvar_quad` | | | 34.58 | 31.49 | |

The guided filter costs about 0.5 dB of CPSNR on these noiseless sets and
removes a third of the false colour on the chart's stars. `directional` and
`malvar_quad` give 4:2:2 only (Vulkan on a Radeon 890M, McMaster cropped to
496 x 500 for their width multiple of 8).

`false_colour` filters R-G and B-G after any interpolation, before the matrix:
on linear values, sRGB-encoded ones after GBTF and MLRI. `FalseColour::median`
replaces them by their 3 x 3 median, Freeman's median filter on colour
differences ([US 4,663,655](#ref-freeman), [US 4,724,395](#ref-freeman-median)),
also known as dcraw's median filter. It removes
most zipper and false colour at black and white edges without softening them,
and also fades coloured detail narrower than about two pixels. It adds about
80% to the GPU time of Malvar-He-Cutler and a third to its time on one CPU
core. After GBTF or MLRI the filter runs in a dispatch of its own: it adds 40
to 60% to GBTF on the GPU and 5% on one CPU core, and under 4% to MLRI on the
GPU.

`FalseColour::guided` is He, Sun and Tang's guided filter
([ECCV 2010](#ref-guided), [TPAMI 2013](#ref-guided-tpami)) with
green as the guide: in every 5 x 5 window R-G and B-G are fitted as a linear
function of green, and each pixel takes the mean of its windows' fits weighted
by 1 / (var(R-G or B-G) + eps), so that windows a colour edge crosses count
little. This weighting is KickCam's own: He et al. average the fits uniformly.
It removes the colour that follows green's edges, which is what
interpolation leaves, and roughly halves chroma noise, at the same sharpness;
uniform areas keep their exact colour. On the robot chart and a synthetic
colour chart it beats one median pass on every measure:

No filter / one median pass / guided:

| Interpolation | False colour on stars | Chroma noise | dE colour on colour | dE 1-2 px lines |
|---|---|---|---|---|
| Malvar-He-Cutler | 13.9 / 9.0 / 5.1 | 3.40 / 2.52 / 1.35 | 12.0 / 9.9 / 9.4 | 23.4 / 28.7 / 25.4 |
| GBTF | 5.4 / 4.9 / 3.7 | 1.75 / 1.45 / 1.04 | 8.4 / 8.4 / 6.2 | 23.1 / 31.1 / 23.5 |
| MLRI | 4.9 / 4.5 / 3.6 | 1.68 / 1.39 / 1.03 | 2.0 / 1.8 / 1.7 | 14.8 / 22.3 / 16.4 |

Against no filter it only loses a little on coloured lines one or two pixels
wide. It about doubles the time of GBTF on one CPU core and on Thor, and
multiplies it by 2.6 on a Radeon 890M. It multiplies the GPU time of
Malvar-He-Cutler by 2.7 on Thor and 4.1 on the Radeon 890M, and adds 7% and
20% to that of MLRI. An AVX2 build runs the CPU filter about three times
faster. Where Vulkan offers fp16 and relative subgroup shuffles, as GBTF needs,
the filter runs as a column walker in a dispatch of its own after every
interpolation.

`Detail::guided_window = GuidedWindow::three` fits 3 x 3 windows instead of
5 x 5 (the default), with the same eps and weighting, for less GPU time and
less filtering. GBTF with the filter takes 9% less GPU time on Thor and 6%
less on a Radeon 890M, Malvar-He-Cutler with the filter 12% and 7% less; on
one CPU core the filter takes about 23% less. In the study that chose the guided
filter (GBTF on the robot chart, a prototype with eps from the noise model),
3 x 3 windows sit between one median pass and 5 x 5 windows:

| GBTF and | False colour on stars | Chroma noise | dE 1-2 px lines |
|---|---|---|---|
| no filter | 5.37 | 1.75 | 23.1 |
| one median pass | 4.87 | 1.45 | 31.1 |
| guided, 3 x 3 | 4.40 | 1.33 | 22.3 |
| guided, 5 x 5 | 3.65 | 1.03 | 22.5 |

Malvar-He-Cutler, GBTF and MLRI assume samples straight from the sensor.
Some cameras output a Bayer mosaic rebuilt from their own processed colour
image: their colour matrix then mixes channels between pixels, and those
three interpolations turn it into a grid of isolated dots.
The GE134GC does so with the matrix of its `ColorTemperatureIndex` presets:
`Custom` leaves the channels apart, which cuts the dots about twenty-fold, and
with `Gamma`, `Contrast` and `Saturation` at 100 its samples stay linear.
Correct colour with KickCam's white balance and `Settings::matrix` instead.

Both backends give the same codes for every interpolation and filter they
run, but for GBTF,
which Vulkan computes in fp16: the two are statistically equivalent, with the
same CPSNR within 0.01 dB over the Kodak and McMaster sets, most bytes equal
and a few pixels apart. Changing gains, matrix, gamma or curve between frames
rebuilds no buffer and pipeline.

| Output | Layout |
|---|---|
| RGB8 or BGR8 | Three bytes per pixel in the requested channel order |
| Y'CbCr 4:2:2 | Y0 Cb Y1 Cr, two bytes per pixel, even width |
| NV12 | One luma plane followed by interleaved Cb Cr pairs, even width and height |

Use `pfnc::YCbCr422_8` or `pfnc::YCbCr420_8_YY_CbCr_Semiplanar` for full
range with BT.601 weights. The corresponding `YCbCr601` and `YCbCr709`
outputs use limited range with their respective weights. `reverse_x` and
`reverse_y` flip the output. Non-JPEG conversion requires even width. Bayer interpolation
needs at least 4 x 3 pixels. Packed inputs must meet their packing alignment,
including on passthrough.

### Check settings before submitting

`admits(pixel_format, width, height, settings)` on a `Selector`,
`VulkanDemosaic` or `Demosaic` returns the error a conversion of a frame of
that format and size would return, without a frame: unsupported formats,
sizes or settings, and what the device lacks. A UI can disable the settings
it refuses and show `Error::message()`, which names the failed constraint of
`directional` and `malvar_quad`, instead of repeating these rules. A
`Selector` answers for the backend in use.

```cpp
Settings trial = settings;
trial.detail.interpolation = Interpolation::directional;
if (auto admitted = selector.admits(pfnc::BayerRG12p, 1632, 1264, trial); not admitted)
{
    disable(directional_button, admitted.error().message());
}
```

## YUV and JPEG input

Both CPU and Vulkan convert YUYV and UYVY. The input PFNC code determines
the range. `YUV422_8`, `YUV422_8_UYVY` and `YCbCr422_8` use full range,
`YCbCr601_422_8` and `YCbCr601_422_8_CbYCrY` limited range. A UVC camera's
YUYV and UYVY come as the latter two. YUV and JPEG already contain encoded colour,
so their conversion skips black level, gains, matrix and transfer curve.

JPEG decoding needs the `jpeg` build option and libjpeg-turbo. Without
it, decoding returns `Errc::not_implemented`. The decoder accepts MJPEG frames
with missing Huffman tables. It processes a whole frame and can allocate
during decode. For odd-sized JPEG images, request RGB8 or BGR8.

A 4:2:2 or 4:2:0 JPEG decoded to Y'CbCr of the same subsampling reads the
decoder's planes directly, without an intermediate 4:4:4 line, unless the
output is BT.709 or mirrored horizontally, or vertically for 4:2:0.
`Detail::fast_idct` selects libjpeg-turbo's fast inverse DCT.

### Decode JPEG at a smaller size

`Settings::scale` decodes a JPEG frame at `Scale::half`, `Scale::quarter` or
`Scale::eighth` of its size with libjpeg-turbo's scaled inverse DCT, which
skips the work a full decode followed by a resize would spend on the
discarded detail. The output is `scaled(frame.width, settings.scale)` x
`scaled(frame.height, settings.scale)`. libjpeg-turbo rounds up: a frame 1281
pixels wide gives 641 at half scale. Size caller output with
`image_bytes(settings.pixel_format, scaled(width, scale), scaled(height, scale))`.

```cpp
kickcam::processing::Settings settings;
settings.scale = kickcam::processing::Scale::half; // 1280 x 1024 MJPEG to 640 x 512
settings.pixel_format = kickcam::pfnc::YCbCr422_8;
auto image = selector.convert(frame, settings);
```

Y'CbCr 4:2:2 needs an even scaled width and NV12 an even scaled width and
height. Otherwise conversion returns `Errc::out_of_range`: request RGB8 or
BGR8 for such sizes. The planes path above still applies. The selector's
`max_width` and `max_height` bound the scaled size, so a selector created for
640 x 512 takes a 1280 x 1024 frame at half scale. A scaled decode applies
`fast_idct` only to blocks it still decodes at 8 x 8, such as 4:2:0 chroma at
half scale.

A scale other than `Scale::one` returns `Errc::not_implemented` for input
other than JPEG, on Vulkan, for lossless JPEG and for a value outside the
enumeration. KickCam does not bin or resize other inputs.

On a synthetic 1280 x 1024 4:2:2 frame, half scale took about 60% of the
time of a full decode, and an eighth under 40%. Entropy decoding does not
shrink with the scale, so frames with more detail save less: about 70% at
half scale for a noisy frame three times larger.

## Schedule CPU or GPU work directly

- **CPU.** `Demosaic(max_width)` owns scratch rows for one thread.
  `convert(frame, settings, out)` keeps its plan until the settings or the
  sample depth change. To split rows, build a `Plan` once. Share this read-only plan
  across workers. Give each worker its own `Demosaic` and a disjoint row range
  `[first, last)` in the same full output image. For NV12 both boundaries
  must be even. JPEG requires the whole image.
- **Vulkan.** `VulkanDemosaic::create(max_width, max_height)` sizes staging
  memory. Use `submit()`, do other work, then call `wait(timeout)`. There is
  one conversion in flight. On timeout, keep the input and output untouched
  and wait again. `convert()` does both steps and waits for completion.
  `pin()` can avoid staging copies on devices that import host memory. Keep
  pinned storage allocated until unpin or destruction. `wait()` returns the
  GPU time from device timestamps (`Completion::dispatch`, mlri's green pass
  in `greens`, the false colour filter's own dispatch after gbtf or mlri in
  `filter`). For debugging, `enable_probes()` times each shader stage per
  workgroup, but for GBTF's interpolation; `kickcam_benchmark_vulkan stages`
  prints the breakdown.
  `statistics()` returns the driver's statistics per pipeline, such as
  registers and occupancy (`kickcam_benchmark_vulkan registers`), where the
  driver offers VK_KHR_pipeline_executable_properties. `copy_only(true)`
  runs a kernel that only loads the samples and writes them as grey: the
  memory floor, which `kickcam_benchmark_vulkan dispatch` prints last.
  `kickcam_benchmark_vulkan end-to-end [runs] [poll]` times the host steps
  around the shader, with staged or pinned buffers. Pinning both buffers
  removes the copies; the driver's submit and the device's round trip
  remain. A blocking `wait()` lets the core idle, and waking it adds to the
  latency; polling with a zero timeout avoids that and keeps a core busy.

### Write an NvBufSurface or another dma-buf

`VulkanDemosaic` can write its image into a Linux dma-buf in place, at the
buffer's own row pitch: on Jetson an NvBufSurface that then goes to NVENC,
VIC or CUDA without a copy. `pin(fd)` imports the dma-buf once; keep the
descriptor open until `unpin(fd)` or destruction, since `submit` finds the
buffer by its number. `submit(frame, settings, DmaBufImage{fd, offset,
pitch})` then writes the rows `pitch` bytes apart from `offset`, both
multiples of 4. RGB8, BGR8 and Y'CbCr 4:2:2 go into one plane; 4:2:0 returns
`Errc::not_implemented`. Once `wait` succeeds the image is in memory and
`Completion::target_pinned` is true. KickCam does not link NVIDIA's
libraries: the caller allocates the surface. `Selector` does not take
dma-bufs: use `VulkanDemosaic` directly, and after `Errc::device_lost`
create it again and pin the descriptor again.

Synchronisation ends at `wait`. Vulkan leaves memory that a queue wrote
undefined to any other engine until the queue releases it, so each `submit`
into a dma-buf records the release half of a queue family ownership
transfer: the image's rows, from `offset` to the end of the last row, go to
`VK_QUEUE_FAMILY_FOREIGN_EXT`, or to `VK_QUEUE_FAMILY_EXTERNAL` where the
driver lacks VK_EXT_queue_family_foreign. Once `wait` succeeds the release
has completed and the image is complete in memory for VIC, NVENC, CUDA or the
CPU. The consumer does its half: another Vulkan device acquires the same
range from the foreign queue family, and CPU reads through `NvBufSurfaceMap`
follow `NvBufSurfaceSyncForCpu`. KickCam calls no `NvBufSurfaceSync`
function. On Thor the release costs nothing measurable: it takes the place
of the host barrier that pinned targets need. The caller makes sure no
consumer still reads the surface before submitting the next frame into it;
that `submit` overwrites the rows without acquiring them back.

```cpp
NvBufSurfaceCreateParams params{};
params.width = 1632;
params.height = 1264;
params.colorFormat = NVBUF_COLOR_FORMAT_YUYV;
params.layout = NVBUF_LAYOUT_PITCH;
params.memType = NVBUF_MEM_SURFACE_ARRAY;
NvBufSurface* surface = nullptr;
NvBufSurfaceCreate(&surface, 1, &params);
NvBufSurfaceParams const& plane = surface->surfaceList[0];
int const fd = static_cast<int>(plane.bufferDesc);
check(demosaic.pin(fd));

settings.pixel_format = kickcam::pfnc::YCbCr601_422_8;
check(demosaic.submit(frame, settings, {fd, plane.planeParams.offset[0], plane.planeParams.pitch[0]}));
auto done = demosaic.wait(timeout);
// ... hand the surface to the encoder, then before NvBufSurfaceDestroy:
demosaic.unpin(fd);
```

Thor's GPU L2 cache is write-back: the driver writes every byte a
submission dirtied back to memory after its last dispatch, serially, so the
frame ends later the more bytes it wrote. An NvBufSurface's GPU writes bypass
the L2 cache and stream to memory during the dispatch instead (SURFACE_ARRAY,
CUDA_PINNED and CUDA_DEVICE surfaces alike; a dma-buf Vulkan exported is
cached like any other memory). Each store then goes to memory on its own and a
partly written 32-byte sector costs a whole one, so the shader stores each
pair of 4:2:2 pixels as one 32-bit word and each warp store covers whole
sectors. Intermediate buffers, the green and colour differences of gbtf and
mlri with a false colour filter, still pay the write-back.

Without intermediates the surface saves most of the write-back after the last
dispatch. With them, as with a false colour filter after GBTF or MLRI, the
write-back of their 8 MB stays and the frame ends slightly later than into a
pinned buffer; [Measured costs](#measured-costs) gives the times on Thor. The
dma-buf test and the benchmark's surface column build where CMake finds
`nvbufsurface.h` (`nvidia-l4t-jetson-multimedia-api`, or set
`NVBUFSURFACE_INCLUDE_DIR`).

## Adjust exposure and white balance

For a complete raw Bayer frame, start with `Statistics stats{}` and call
`accumulate(frame, black, white, 0, frame.height, stats)`. It samples Bayer
cells across a 16 x 16 grid of zones. The exposure measurement includes all sampled
cells in a 64-bin luminance histogram. White balance excludes cells that are
too dark or saturated. Mono, RGB, BGR and YUV frames fill only the
histogram, one pixel in eight along each axis, so they support exposure but
not white balance. To measure part of the image, such as a neutral patch,
accumulate `crop(frame, region)`: a view of the region aligned to Bayer cells
and packing groups.

- **Exposure.** `mean_level(stats, highlights)` gives mean luminance as a
  fraction of the range, leaving out the brightest `highlights` share of the
  cells (0 by default; 0.02 keeps a lamp in view from darkening the scene).
- **White balance.** `grey_world(stats)` gives red and blue gains relative to
  green over all zones. `grey_world(stats, gains, zones)` prefers the areas
  that look grey once `gains` apply: both `|log(red / green)|` and
  `|log(blue / green)|` below `zones.tint` (0.3). Areas merge zones into a
  `zones.grid` x `zones.grid` grid (8 by default; 4 asks for large, even grey
  areas, 16 lets small grey objects count). When fewer than `zones.share`
  (10%) of the areas with red and blue look grey, it uses all zones. It
  returns the factors by which to multiply `gains`. `grey_map(stats, gains,
  zones)` returns those areas, one bit per zone, to show them.
  `shades_of_grey(stats, gains)` balances the 6-norm of each channel instead
  of the mean, which weighs bright surfaces most, and `grey_edge(stats, gains)`
  the gradients between neighbouring cells, which weighs large areas of one
  colour little. Both use the same kept cells, and their sums per zone
  (`stats.powers`, `stats.edges`) show where the estimate comes from.

`processing::Step` sets the rate, maximum factor and tolerance for one
update. `processing::step()` computes a bounded value without camera I/O.
`kickcam::step_feature(features, name, correction, policy)` applies a step to
a writable feature.

### Run the steps every frame

Keep an `AutoExposure` and an `AutoWhiteBalance` across frames. Call
`settling.measure_frame()` once per frame on each active controller. A false
result means skip that controller for this frame. Applying a change calls
`settling.start()`, which skips the next `settling.frames` frames (four by
default); the camera helpers below call it on a write.

| Default | Exposure | White balance |
|---|---:|---:|
| `step.rate` | 1 | 0.5 |
| `step.max_factor` | 4 | 1.25 |
| `step.tolerance` | 0.05 | 0.02 |

The rates assume a level proportional to exposure and gain, and a colour
balance that follows the square of the colour gains, as on the GE134GC. A
camera that applies a gamma makes the response steeper: a full step
overshoots and the value swings around the target. `processing::Damping`
halves a control's rate each time its correction changes direction, down to
1/16, and doubles it back while the direction holds. `AutoExposure::damping`
and the three `AutoWhiteBalance::damping` entries hold that state; the camera
helpers apply them. For a measurement you take in linear terms, set the
camera's gamma to 1 if it has one: the steps then match the model and settle
fastest.

**Exposure.** Pass the measured level and current, minimum and maximum
`Exposure{time, gain}` values to `next(level, current, min, max)`. The
default target is 0.18 on a linear scale. To brighten, it increases time
until within tolerance of the time ceiling, then increases gain. To darken,
it lowers gain to its minimum before shortening exposure. Gain is treated
as a linear factor: pass a gain in dB as `10^(dB / 20)`. With a minimum of
zero or below, a gain stepping into the lowest `step.tolerance` share of its
range drops to the minimum.

To apply this to the camera, call
`kickcam::step_exposure(features, automatic, level, ceiling)`. The time and
gain ceilings use the camera's feature units, each lowered to the greatest
increment at or below it. A `Gain` whose unit is `dB` steps as a linear
factor. Within tolerance the helper skips all reads.
Otherwise it reads the limits, holds read-only features fixed and snaps
writes to the feature increments. A rise from zero that snaps back to zero
takes one increment. Each write is read back. A camera can keep its value
for a write within the bounds it declares, as the GE134GC does for `Gain`
below 2.5: that control then counts as at its limit, and the other moves in
the same call. Only a change starts the settling. If `Gain` is missing, the
helper adjusts time alone. A missing `ExposureTime` returns
`Errc::not_available` on lookup. A successful result is true if a value
changed.

A camera can also accept a value it does not apply. In its `High`
`AcquisitionFrameRate` mode, the GE134GC exposes at most about 90 ms although
it reads back up to 300 ms; `Low` and `Mid` apply the full range. Pass the
limit as the time ceiling when you know it.

**White balance.** `grey_world(stats, gains, balance.zones)` returns three
correction factors. For a frame the camera already balanced, pass gains of
one and apply the factors with
`kickcam::step_white_balance(features, balance, factors)`. It visits red,
green and blue in order, selecting `BalanceRatio` through
`BalanceRatioSelector`, or using `RGain`, `GGain` and `BGain` if there is no
selector. It skips channels within tolerance, starts the settling on a write
and returns true if a gain changed. For software balance, pass the gains
still to be applied to the raw frame, all above zero (`Errc::out_of_range`
otherwise), update each with
`processing::step(gain, factor, min, max, balance.step)` and call
`balance.settling.start()` if one changed.

Both controllers keep their damping between calls, and the camera's
response is rarely linear, so where they end depends on where they started.
For a repeatable one-shot balance, write the same starting gains, clear
`balance.damping`, start the settling, then step until a call returns false.
Clear the damping, too, when a controller resumes after a pause.

**Display levels.** `AutoTone::next(stats, tone)` returns black and white
points and a gamma for `Settings`, measured with
`accumulate(frame, 0.0f, 1.0f, ...)` on the frame before any of them apply.
Black and white leave `clip` (0.2%) of the samples beyond each end, black at
most `black_max` (0.1) and white at least `white_min` (0.5), so a dark frame
is not stretched into noise. The gamma brings the log average between them
to `mid` (0.18 linear, mid-grey once encoded with `Curve::srgb`), but only
lifts: it stays at 1 or more, since a bright area such as a white card would
otherwise darken the subject. Each call moves the
`smoothing` share (a quarter) of the way from the current tone, which keeps
the image from flickering. The camera is unchanged, so no settling applies.

## Calibrate colour with a ColorChecker

`ColorChecker.h` fits the gains and the colour matrix from a frame of a
24-patch ColorChecker. Develop the frames to RGB8 or BGR8 with the settings
to correct, with the identity matrix and usually `Curve::srgb`.

1. **Frame the chart.** Hold it upright and flat, facing the camera, dark skin
   at the top left. Each sample box spans half the distance between patch
   centres. Let the chart fill enough of the frame to average many pixels. Light
   it with one even source, without glare or shadow. Lower the exposure
   until the white patch stays below code 250.
2. **Measure.** Give the centres of dark skin, bluish green, black and
   white, in that order, as `Corners`. `find_corners(frame)` finds them on
   a chart facing the camera, upright, upside down or on its side and
   tilted a little, with white as the brightest corner. If detection returns
   `Errc::not_available`, give the corners by hand. A short payload returns
   `Errc::out_of_range`. `patch_centres(corners)`
   gives all 24 centres. Accumulate several frames with unchanged settings
   and corners in the same `Patches` object. A channel at or above 250 in
   any sampled pixel excludes its patch, and so does a channel at or below
   1: the camera crushed it to black. Empty patches and patches with a
   zero channel mean are also excluded.
3. **Fit.** `fit(patches, settings)` balances white on the grey row, then
   fits each matrix row by least squares on linear values, each row summing
   to one so that grey stays grey. Green gain stays fixed. With three greys or
   more, the line through the greys gives each colour's value at black: what
   the camera adds, through glare or its own contrast stage. A matrix cannot
   subtract it, so the fit tries removing none, a quarter, half, three
   quarters or all of it with `black_offsets`, and keeps the share with the
   lowest colour error. Copy `gains`, `matrix` and `black_offsets` into
   `Settings`. `before` and `after` give the CIE76 mean and max over the
   patches used, after balancing, before and after the matrix. `patches`
   gives each patch used in both states, in linear sRGB scaled to the
   references, with its error.

```cpp
kickcam::processing::Patches patches;
for (kickcam::Frame const& frame : developed_frames)
{
    if (auto done = kickcam::processing::measure(frame, corners, patches); not done)
    {
        return std::unexpected(done.error());
    }
}
auto fitted = kickcam::processing::fit(patches, settings);
if (fitted)
{
    settings.gains = fitted->gains;
    settings.matrix = fitted->matrix;
}
```

`fit` returns `Errc::invalid_parameter` for a nonidentity input matrix or a
gamma other than 1. It
returns `Errc::not_available` if fewer than two greys or fewer than twelve
patches in total are usable. A gain or coefficient beyond the settings
bounds returns `Errc::out_of_range`. The Python module offers the same steps on a
`(height, width, 3)` RGB8 array: `kickcam.find_corners(image)`,
`kickcam.measure(image, corners, patches)` and
`kickcam.fit(patches, gains, curve)`.

## Measured costs

The guide states costs relative to each other. The times below depend on
the machine, the driver and the code; each row gives the commit it was
measured at.

GPU time per frame, BayerRG12p to `YCbCr601_422_8`, sRGB and a matrix,
microseconds; Thor at MAXN, the Radeon 890M under RADV:

| Pipeline | Size | Thor | Radeon 890M | Commit |
|---|---|---|---|---|
| Malvar-He-Cutler | 1632 x 1264 | 225 | 215 | dc77c7b |
| Malvar-He-Cutler + median | 1632 x 1264 | 404 | 384 | dc77c7b |
| Malvar-He-Cutler + guided | 1632 x 1264 | 597 | 885 | dc77c7b |
| Malvar-He-Cutler + guided, 3 x 3 | 1632 x 1264 | 523 | 824 | dc77c7b |
| GBTF | 1632 x 1264 | 380 | 385 | 907a9b6 |
| GBTF + median | 1632 x 1264 | 544 | 626 | dc77c7b |
| GBTF + guided | 1632 x 1264 | 729 | 987 | 907a9b6 |
| GBTF + guided, 3 x 3 | 1632 x 1264 | 671 | 930 | dc77c7b |
| MLRI | 1632 x 1264 | 3034 | 2965 | dc77c7b |
| MLRI + median | 1632 x 1264 | 3043 | 3071 | dc77c7b |
| MLRI + guided | 1632 x 1264 | 3240 | 3556 | dc77c7b |
| `copy_only(true)` | 1632 x 1264 | 158 | 129 | dc77c7b |
| `directional`, without the matrix | 816 x 632 | 20 | | df8e9b1 |
| `directional`, without the matrix | 1632 x 1264 | 50 | | 6a83996 |
| `directional`, with the matrix | 1632 x 1264 | 59 | | 6a83996 |
| `directional`, without the matrix | 1920 x 1080 | 63 | | df8e9b1 |
| `directional`, without the matrix | 3008 x 3008 | 188 | | df8e9b1 |
| `directional`, without the matrix | 1632 x 1264 | 47 | | 1228743 |
| `directional`, with the matrix | 1632 x 1264 | 65 | | 1228743 |
| `directional` + median, without the matrix | 1632 x 1264 | 53 | | 1228743 |
| `directional` + median, with the matrix | 1632 x 1264 | 73 | | 1228743 |
| `directional`, without the matrix | 3008 x 3008 | 180 | | 1228743 |
| `directional`, with the matrix | 3008 x 3008 | 257 | | 1228743 |
| `directional` + median, without the matrix | 3008 x 3008 | 190 | | 1228743 |
| `directional` + median, with the matrix | 3008 x 3008 | 282 | | 1228743 |
| `malvar_quad`, without the matrix | 816 x 632 | 16 | | 1f6200d |
| `malvar_quad`, without the matrix | 1632 x 1264 | 34 | | 6a83996 |
| `malvar_quad`, with the matrix | 1632 x 1264 | 42 | | 6a83996 |
| `malvar_quad`, without the matrix | 1920 x 1080 | 44 | | 1f6200d |
| `malvar_quad`, without the matrix | 3008 x 3008 | 132 | | 1f6200d |

The dc77c7b rows are from `kickcam_benchmark_vulkan dispatch 50 12p 422` on
an idle Thor: device timestamps, the median over 3 runs of each run's median
over 50 frames. The 6a83996 rows are the GPU time of the dma-buf runs below.
The 1228743 rows time the 4:2:2 kernel alone between device timestamps, from
and into pinned buffers, on an idle Thor: the median over 3 runs of 5-run
medians over 25 frames.

Thor, 1632 x 1264 BayerRG12p to `YCbCr601_422_8`, sRGB and a matrix, pinned
frame, from `submit` until a polling `wait` returns, microseconds:

| Pipeline | Into a pinned buffer | Into an NvBufSurface | Commit |
|---|---|---|---|
| Malvar-He-Cutler | 264 | | 6a83996 |
| GBTF | 419 | | 6a83996 |
| GBTF + guided | 796 | | 6a83996 |
| MLRI + guided | 3292 | | 6a83996 |
| `directional`, without the matrix | 95 | | 6a83996 |
| `malvar_quad`, without the matrix | 73 | | 6a83996 |
| `copy_only(true)` | 197 | | 6a83996 |
| Malvar-He-Cutler | 262 | 249 | a6dd28b |
| `directional`, without the matrix | 92 | 74 | df8e9b1 |
| `malvar_quad`, without the matrix | 73 | 60 | 1f6200d |
| `copy_only(true)` | 202 | 185 | a6dd28b |

`kickcam_benchmark_vulkan dma-buf`, MAXN. The 6a83996 rows are the median over
3 runs of 5-run medians, on a Thor without `nvbufsurface.h`, so without the
surface column; the older rows are the medians of `dma-buf 100 poll`, driver
595. A blocking `wait` added about 12 us (a6dd28b). At a6dd28b the L2 write-back
took about 4 us per MB: about 15 us for the 4.1 MB image into a pinned buffer,
under 2 us into an NvBufSurface. With a false colour filter after GBTF or
MLRI, the frame into an NvBufSurface ended 6 to 15 us later than into a pinned
buffer (2a758eb).

One x86-64 CPU core, 1632 x 1264:

| Pipeline | Output | Time | Commit |
|---|---|---|---|
| Malvar-He-Cutler | RGB8 | 9.9 ms | 6a83996 |
| Malvar-He-Cutler | Y'CbCr 4:2:2 | 14.7 ms | 6a83996 |
| Malvar-He-Cutler + median | RGB8 | 13.4 ms | 6a83996 |
| GBTF | RGB8 | 52.5 ms | 6a83996 |
| GBTF | Y'CbCr 4:2:2 | 57.4 ms | 6a83996 |
| GBTF + median | RGB8 | 54.9 ms | 6a83996 |
| GBTF + median | Y'CbCr 4:2:2 | 59.8 ms | 6a83996 |
| GBTF + guided | RGB8 | 99.0 ms | 6a83996 |
| GBTF + guided | Y'CbCr 4:2:2 | 104.1 ms | 6a83996 |
| MLRI | not recorded | about 250 ms | cef8961 |
| Guided filter alone | not recorded | about 31 ms | b675cf4 |
| Guided filter alone, 3 x 3 | not recorded | about 24 ms | b675cf4 |
| Guided filter alone, AVX2 build | not recorded | about a third of 30 ms | 4aa7647 |

The 6a83996 rows: BayerRG12 with sRGB, a matrix and gains, one thread pinned
with `taskset`, the median of 9 runs of 10 frames, on a machine at load
average 6 over 24 cores, so indicative only.

## References

1. <a id="ref-malvar"></a>H. S. Malvar, L.-W. He, R. Cutler, "High-quality
   linear interpolation for demosaicing of Bayer-patterned color images",
   Proc. IEEE International Conference on Acoustics, Speech, and Signal
   Processing (ICASSP), vol. 3, pp. III-485-III-488, 2004.
   doi:[10.1109/ICASSP.2004.1326587](https://doi.org/10.1109/ICASSP.2004.1326587)
2. <a id="ref-gbtf"></a>I. Pekkucuksen, Y. Altunbasak, "Gradient based
   threshold free color filter array interpolation", Proc. IEEE International
   Conference on Image Processing (ICIP), pp. 137-140, 2010.
   doi:[10.1109/ICIP.2010.5654327](https://doi.org/10.1109/ICIP.2010.5654327)
3. <a id="ref-thesis"></a>I. E. Pekkucuksen, "Edge directed resolution
   enhancement and demosaicing", PhD dissertation, Georgia Institute of
   Technology, 2011. [hdl:1853/42734](http://hdl.handle.net/1853/42734)
4. <a id="ref-hamilton"></a>J. F. Hamilton Jr., J. E. Adams Jr., "Adaptive
   color plan interpolation in single sensor color electronic camera",
   US Patent 5,629,734, Eastman Kodak Company, 1997.
5. <a id="ref-mlri"></a>D. Kiku, Y. Monno, M. Tanaka, M. Okutomi,
   "Minimized-Laplacian residual interpolation for color image demosaicking",
   Proc. SPIE 9023, Digital Photography X, 90230L, 2014.
   doi:[10.1117/12.2038425](https://doi.org/10.1117/12.2038425)
6. <a id="ref-ri"></a>D. Kiku, Y. Monno, M. Tanaka, M. Okutomi, "Beyond color
   difference: residual interpolation for color image demosaicking", IEEE
   Transactions on Image Processing, vol. 25, no. 3, pp. 1288-1300, 2016.
   doi:[10.1109/TIP.2016.2518082](https://doi.org/10.1109/TIP.2016.2518082)
7. <a id="ref-guided"></a>K. He, J. Sun, X. Tang, "Guided image filtering",
   Computer Vision - ECCV 2010, Lecture Notes in Computer Science, vol. 6311,
   pp. 1-14, Springer, 2010.
   doi:[10.1007/978-3-642-15549-9_1](https://doi.org/10.1007/978-3-642-15549-9_1)
8. <a id="ref-guided-tpami"></a>K. He, J. Sun, X. Tang, "Guided image
   filtering", IEEE Transactions on Pattern Analysis and Machine Intelligence,
   vol. 35, no. 6, pp. 1397-1409, 2013.
   doi:[10.1109/TPAMI.2012.213](https://doi.org/10.1109/TPAMI.2012.213)
9. <a id="ref-freeman"></a>W. T. Freeman, "Method and apparatus for
   reconstructing missing color samples", US Patent 4,663,655, Polaroid
   Corporation, 1987.
10. <a id="ref-freeman-median"></a>W. T. Freeman, "Median filter for
    reconstructing missing color samples", US Patent 4,724,395, Polaroid
    Corporation, 1988. A division of US 4,663,655.
