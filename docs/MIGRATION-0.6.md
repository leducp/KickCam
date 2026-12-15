# Migrating to 0.6

0.6 batches every API break since 0.5. Each section gives the old and new form, one line of why, and a before/after
where it helps. Sections marked *behaviour* change what a call does without changing its signature.

## Processing

### Presets: an interpolation each, `proper` becomes `balanced`, `best` is gone

`detail_of(Quality)` gives `fast` (bilinear, fast IDCT), `balanced` (Malvar-He-Cutler, the default, was `proper`) and
`high` (GBTF), none with a false colour filter. `high` no longer adds the guided filter, and `best` (MLRI and the guided
filter) is removed: with GBTF and MLRI on sRGB-encoded samples, MLRI scores about the same as GBTF at about eight times
its time. Why: the filter is the caller's choice, and a preset named best should be one. `Interpolation::mlri` stays.

```cpp
// 0.5
settings.detail = detail_of(Quality::proper);
settings.detail = detail_of(Quality::high);
settings.detail = detail_of(Quality::best);

// 0.6
settings.detail = detail_of(Quality::balanced);
settings.detail = {.interpolation = Interpolation::gbtf, .false_colour = FalseColour::guided};
settings.detail = {.interpolation = Interpolation::mlri, .false_colour = FalseColour::guided};
```

### `Selector::name()` drops ", zero-copy output" (*behaviour*)

`name()` returns "CPU" or "Vulkan, <device>" only. Why: the suffix said the selector's own storage was pinned, but
`convert(frame, settings, out)` still read the image back into `out` unless `out` lay in a pinned span. Check
`Completion::source_pinned` and `target_pinned` from `Selector::wait` instead.

### `Selector::submit` and `Selector::wait` (*addition*)

`submit(frame, settings, out)` and `submit(frame, settings)` start a conversion; `wait(timeout)` returns a `Completion`,
or `Errc::timeout` while Vulkan runs. Both `convert` overloads are now `submit` then `wait`. Why: a caller converting
several cameras no longer blocks on each GPU round trip.

```cpp
// 0.5
check(selector.convert(frame, settings, out));

// 0.6
check(selector.submit(frame, settings, out));
// ... other work ...
auto done = selector.wait(timeout); // Errc::timeout: call again later
```

### Vulkan GBTF in fp16, statistically equivalent (*behaviour*)

`Interpolation::gbtf`, as in `Quality::high`, runs on Vulkan in fp16 and no longer gives the CPU's codes, but
statistically equivalent output (`Settings.h`). Without fp16 arithmetic or relative subgroup shuffles the device returns
`not_implemented` for it, which `Backend::automatic` converts on the CPU; without a median filter it no longer
needs 256 invocations per workgroup or 14 KB of shared memory. Why: GBTF takes 0.37 ms instead of 0.74 ms per 1632 x
1264 frame on Thor, GBTF with the guided filter 0.73 ms instead of 1.29 ms with the filter's walker, at the same CPSNR
within 0.01 dB.

### GBTF and MLRI interpolate sRGB-encoded samples (*behaviour*)

`Interpolation::gbtf` and `Interpolation::mlri`, as in `Quality::high`, interpolate sRGB-encoded
samples and decode them to linear values after the false colour filter, before the matrix and the curve, on the CPU and
on Vulkan. Their output changes and no setting restores the old one. Why: across a saturated colour and its shades,
linear colour differences jump where encoded ones barely change. RGB8 CPSNR on Kodak and McMaster: GBTF 34.02 -> 40.44
and 30.35 -> 34.04 dB, GBTF + guided 34.49 -> 39.82 and 30.40 -> 33.83, MLRI + guided 35.17 -> 39.66 and
31.54 -> 34.13; false colour on the robot chart's stars drops by a third. See the processing guide.

### `Detail::guided_window` (*addition*)

`GuidedWindow::three` makes `FalseColour::guided` fit 3 x 3 windows instead of 5 x 5 (`GuidedWindow::five`, the
default, so presets and outputs do not change). CPU and Vulkan give the same codes. Why: 10 to 17% less GPU time for the
filter, between one median pass and the 5 x 5 filter in false colour and chroma noise; see the processing guide.

```cpp
settings.detail = kickcam::processing::detail_of(kickcam::processing::Quality::high);
settings.detail.false_colour = kickcam::processing::FalseColour::guided;
settings.detail.guided_window = kickcam::processing::GuidedWindow::three;
```

### Vulkan filter time, pipeline statistics and memory floor (*addition*)

`Completion::filter` gives the GPU time of the false colour filter's own dispatch after gbtf or mlri, part of
`Completion::dispatch`. `VulkanDemosaic::statistics()` returns each pipeline's statistics as the driver reports them
(registers, occupancy; VK_KHR_pipeline_executable_properties), printed by `kickcam_benchmark_vulkan registers`.
`VulkanDemosaic::copy_only(true)` makes Bayer conversions only load and write the samples, the floor that
`kickcam_benchmark_vulkan dispatch` prints last. Why: to tell register-bound pipelines from memory-bound ones, on the
robot too.

### `Settings::gamma` and `AutoTone` (*addition*)

`Settings::gamma` raises linear values to `1 / gamma` before the curve, on a 0.05 grid from 0.5 to 2; both backends
give the same codes. `AutoTone::next` derives black, white and gamma from frame statistics, within limits. Why: a
display that adapts to dark and bright scenes without touching the camera.

### Stricter frame and region checks (*behaviour*)

`image_format()` returns `Errc::out_of_range` for a `frame.size` above `frame.buffer.size()`, `crop()` for an empty
region or one starting at or past the image's right or bottom edge, and `image_bytes()` for a size that overflows
`size_t`. `Selector::wait()` drops the Vulkan context after any error but a timeout, not only `device_lost`: the next
submit opens it again. Why: these cases read past the buffer, sampled a pixel outside the request, or left a failed
context holding pinned buffers.

### `Settings::black_offsets` (*addition*)

Raise black for red, green and blue samples apart; the range stays `white - black`. Both backends give the same codes.
Why: a camera that adds a tinted offset, such as the GE134GC's contrast stage, leaves blacks tinted that a matrix cannot
neutralise.

### `ColorFit::black_offsets` and crushed patches (*behaviour*)

`fit()` also returns black offsets: the share of the grey row's offset at black, among none to all in quarters, that
gives the lowest colour error; copy them into `Settings::black_offsets` with the gains and matrix. `measure()` flags a
patch with a channel at or below `CRUSHED` (1) as it flags one at or past `CLIPPED`. Why: on the GE134GC the camera's
contrast stage adds a tinted offset, and higher contrast crushes dark channels that skewed the fit.

### `ZONES` 8 -> 16, `GreyZones::grid` and `grey_map()` (*behaviour*)

`Statistics` holds 16 x 16 zones. `grey_world(stats, gains, zones)` judges areas of `zones.grid` x `zones.grid`
(8 by default, the former zones), and `grey_map()` returns them. Why: the grey area size becomes a choice, and the
areas used can be shown. Code that indexes `Statistics::sums` or `cells` by position uses `ZONES` for the row length.

### `VulkanDemosaic` writes a dma-buf (*addition*)

`VulkanDemosaic::pin(int dma_buf)` imports a Linux dma-buf, and `submit(frame, settings, DmaBufImage{fd, offset,
pitch})` writes the image into it in place, rows `pitch` bytes apart. 4:2:0 output returns `Errc::not_implemented`.
Why: an NvBufSurface on Jetson goes to NVENC or another consumer without a copy, and Thor's GPU writes it past its L2
cache, which saves the write-back after the shader: 12 to 17 us per 1632 x 1264 4:2:2 frame without intermediate
buffers. See the processing guide.

```cpp
NvBufSurfaceParams const& plane = surface->surfaceList[0];
int const fd = static_cast<int>(plane.bufferDesc);
check(demosaic.pin(fd)); // once
check(demosaic.submit(frame, settings, {fd, plane.planeParams.offset[0], plane.planeParams.pitch[0]}));
```

Each `submit` releases the image's rows to `VK_QUEUE_FAMILY_FOREIGN_EXT`: once `wait` succeeds they are complete for the
next engine, which acquires them on its side, such as `NvBufSurfaceSyncForCpu` before CPU reads.

### `Interpolation::directional` (*addition*)

`Interpolation::directional` converts BayerRG12p or BayerBG12p straight to `YCbCr601_422_8` in one Vulkan pass,
with black, black offsets, white, gains, the matrix and the sRGB curve at gamma 1; other settings, and the CPU backend,
return `Errc::not_implemented`. Why: a 1632 x 1264 frame for an encoder in 49 us of GPU time on Thor instead of
Malvar-He-Cutler's 225, with a higher PSNR. See the processing guide.

```cpp
settings.detail.interpolation = kickcam::processing::Interpolation::directional;
settings.pixel_format = kickcam::pfnc::YCbCr601_422_8;
settings.curve = kickcam::processing::Curve::srgb;
```

### `Interpolation::malvar_quad` (*addition*)

`Interpolation::malvar_quad` converts as `directional` does, under the same constraints, with Malvar-He-Cutler's
green and red and blue once per 2 x 2 quad. Why: 35 us of GPU time on Thor for a 1632 x 1264 frame, for more false
colour than `directional`. See the processing guide.

### `shades_of_grey()`, `grey_edge()` and their sums (*addition*)

`Statistics::powers` and `Statistics::edges` hold, per zone, the sums `shades_of_grey()` and `grey_edge()` balance.
Why: two white balance estimates that a large area of one colour fools less than `grey_world()`.

### `processing::pack()` (*addition*)

`pack(depth, samples, count, line)` encodes a line of samples, the inverse of `unpack()`, for every depth including
the packed ones. Why: the fake camera writes 10p, 12p, 14p and 12Packed frames with it.

## Streams

### `StreamStatus::frames_incomplete` -> one count per `FrameStatus`

`frames_missing_packets`, `frames_too_large` and `frames_aborted` replace `frames_incomplete`, which was their sum.
`frames_missed` counts gaps in the device's frame numbering. The architecture guide lists which backend fills which
counter. Why: a caller can tell packet loss from small buffers, and loss before the host from loss in it.

```cpp
uint64_t const incomplete = status.frames_incomplete;                                                    // 0.5
uint64_t const incomplete = status.frames_missing_packets + status.frames_too_large + status.frames_aborted; // 0.6
```

### `check()`, `newest()` and `Stream::lost()` (*addition*)

`check(before, now, StreamLimits)` judges the stream between two status snapshots: shares of incomplete, missed and
dropped frames, and a minimum frame count for a stall. `newest(stream, max_frames)` drains and returns the newest
complete frame, requeueing the others. `lost()` tells that a `wait()` returned `Errc::device_lost`. Why: every
application that shows the latest frame wrote the drain and the gap count itself.

### `VIRTUAL_QUEUE_MAX` -> `MAX_QUEUED_BUFFERS`; more buffers fail the start (*behaviour*)

`MAX_QUEUED_BUFFERS` in `kickcam/Stream.h` (32) replaces `VIRTUAL_QUEUE_MAX` and is the limit of every backend.
`AnyCamera::start()` with more buffers fails at its step with `Errc::out_of_range`, and `Acquisition::open()` refuses
`AcquisitionOptions::buffers` above it. Why: the fixed-slot USB and V4L2 streams asserted, or overran their slots in a
release build, on the 33rd buffer.

### `gev::Stream::close()` once it succeeded does nothing (*behaviour*)

`close()` wrote SCP 0 on each call; it now writes it until a write succeeds, and destruction retries a failed one. Why:
closing an old stream again cleared the port of a stream opened since on the same device.

### `gev::Bridge::Counters::source_gaps` -> `source_dropped` and `source_missed`

The source stream's `frames_dropped` and `frames_missed`, summed across the stream reopens of one bridge, replace the
bridge's own block-id gap count. Why: one count per cause, from the stream that sees it.

## GenApi

### Integers and floats from either type (*behaviour*)

`Request::set(double)` sets an Integer feature with a whole value, `Request::set(int64_t)` a Float one, and
`value_float()` reads an Integer's value after `get()`. `set_text("12.0")` sets an Integer. A value that is not whole
fails with `Errc::out_of_range`; nothing rounds. The new `genapi::set_number()` writes either type from a `double`. Why:
`Gain` is an Integer on some cameras and a Float on others.

### Integer text is exact (*behaviour*)

`set_from_text()` on an Integer reads a decimal such as `12.0` or `1.5e3` digit by digit instead of through a `double`.
`9007199254740993.0` sets 9007199254740993, and a text with a fraction lost to rounding or outside the int64 range fails
with `Errc::out_of_range`. Why: the `double` rounded large values and brought `-9223372036854775809` back in range.

## Camera control

### Damped auto exposure and white balance (*behaviour*)

`processing::Damping` halves a control's step when its correction changes direction and doubles it back while the
direction holds. `AutoExposure::damping` and `AutoWhiteBalance::damping` keep its state, which `step_exposure` and
`step_white_balance` apply. `step_exposure` also reads each write back: a value the camera kept counts as at its limit
and the other control moves, and it returns true only when a value changed. Why: on the GE134GC, a camera gamma
doubled the response and the white balance swung forever, and a gain floor the XML does not declare stalled the
exposure.

### Balance gains keep `BalanceRatioSelector`; white balance reads back (*behaviour*)

`read_balance()`, `write_balance()` and `step_white_balance()` select each colour, then select the entry that was
selected before, also on failure; a failed restore is returned. They left the last colour selected. `step_white_balance()`
reads each write back like `step_exposure()`: it returns true, and starts the settling, only when a gain changed. Why: a
refresh moved the user's selector to Blue, and a camera that ignored a gain write used up the settling frames.

## Parameters

### `Setting` moves to `kickcam/Parameters.h`, with parameter files (*addition*)

`Setting` is now declared in `kickcam/Parameters.h`, which `Acquisition.h` includes. `read_parameters()` and
`write_parameters()` save and restore a camera's image and acquisition parameters; `format_settings()`,
`parse_settings()` and `setting_of()` read and write `FEATURE=VALUE` text. Why: one syntax for a parameter file,
`Acquisition` settings and the tools' arguments.

### `read_parameters()` returns a `ParameterSnapshot`

`read_parameters()` returned `std::vector<Setting>` and left out a feature whose access or value failed to read. It now
returns `ParameterSnapshot{settings, errors}`, with one error naming each such feature. Why: a read that timed out made
a partial snapshot look complete, and saving it replaced a good file.

```cpp
// before
std::vector<kickcam::Setting> settings = kickcam::read_parameters(features);

// after
kickcam::ParameterSnapshot parameters = kickcam::read_parameters(features);
if (not parameters.errors.empty())
{
    // partial: report parameters.errors instead of saving parameters.settings
}
```

### `write_parameters()` retries only dependency failures (*behaviour*)

A setting that fails with `out_of_range`, `invalid_value`, `not_writable`, `not_available` or `locked` waits for the
next pass as before. Any other failure, such as `timeout` or `busy`, is final. Why: a command whose acknowledgement
timed out after it took effect ran again in the next pass.

## Fake camera

### `fake:` specs, `fake_camera()` and `kickcam/fake/Scene.h` (*addition*)

`AnyCamera::open("fake:")` opens a camera rendering test patterns, `AnyCamera::open("fake:<directory>")` one playing
back the PPM or PGM images in it; `find()` takes both. `discover()` does not list it: `fake_camera(directory)` returns
its `Discovered` entry for a tool that offers it. `fake::render()` and `fake::checker_corners()` give the scenes it
renders. Why: tests, tools and benchmarks without hardware. See the [fake camera guide](guide/fake.md).

## Acquisition

### `Acquisition::State::stopped` (*behaviour*)

After `camera()->stop()`, `state()` returns `stopped` instead of `streaming`, until the camera starts again. Why:
`stream()` is `nullptr` from the stop on. The clean stop is `camera()->stop()`, steps until `step()` succeeds, then
destruction.

### A lost stream abandons the camera (*behaviour*)

Once the stream's `wait()` returned `Errc::device_lost`, the next `step()` fails with it and abandons the camera, as
destruction does. Why: teardown no longer waits on a device that is gone, without a call to `abandon()`.

### `Acquisition::buffers()` (*addition*)

Returns the stream's frame buffers, empty until the start step allocates them, then valid until the acquisition is
destroyed. Why: a caller can pin them in a `Selector` so Vulkan reads frames in place.
