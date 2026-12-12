# Migrating to 0.6

0.6 batches every API break since 0.5. Each section gives the old and new form, one line of why, and a before/after
where it helps. Sections marked *behaviour* change what a call does without changing its signature.

## Processing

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

### `Detail::guided_window` (*addition*)

`GuidedWindow::three` makes `FalseColour::guided` fit 3 x 3 windows instead of 5 x 5 (`GuidedWindow::five`, the
default, so presets and outputs do not change). CPU and Vulkan give the same codes. Why: about 30% less GPU time for the
filter, between one median pass and the 5 x 5 filter in false colour and chroma noise; see the processing guide.

```cpp
settings.detail = kickcam::processing::detail_of(kickcam::processing::Quality::high);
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

### `Settings::black_offsets` (*addition*)

Raise black for red, green and blue samples apart; the range stays `white - black`. Both backends give the same codes.
Why: a camera that adds a tinted offset, such as the GE134GC's contrast stage, leaves blacks tinted that a matrix cannot
neutralise.

### `ColorFit::black_offsets` and crushed patches (*behaviour*)

`fit()` also returns black offsets: the share of the grey row's offset at black, among none to all in quarters, that
gives the lowest colour error; copy them into `Settings::black_offsets` with the gains and matrix. `measure()` flags a
patch with a channel at or below `CRUSHED` (1) as it flags one at or past `CLIPPED`. Why: on the GE134GC the camera's
contrast stage adds a tinted offset, and higher contrast crushes dark channels that skewed the fit.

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

### `gev::Bridge::Counters::source_gaps` -> `source_dropped` and `source_missed`

The source stream's `frames_dropped` and `frames_missed`, summed across the stream reopens of one bridge, replace the
bridge's own block-id gap count. Why: one count per cause, from the stream that sees it.

## GenApi

### Integers and floats from either type (*behaviour*)

`Request::set(double)` sets an Integer feature with a whole value, `Request::set(int64_t)` a Float one, and
`value_float()` reads an Integer's value after `get()`. `set_text("12.0")` sets an Integer. A value that is not whole
fails with `Errc::out_of_range`; nothing rounds. The new `genapi::set_number()` writes either type from a `double`. Why:
`Gain` is an Integer on some cameras and a Float on others.

## Camera control

### Damped auto exposure and white balance (*behaviour*)

`processing::Damping` halves a control's step when its correction changes direction and doubles it back while the
direction holds. `AutoExposure::damping` and `AutoWhiteBalance::damping` keep its state, which `step_exposure` and
`step_white_balance` apply. `step_exposure` also reads each write back: a value the camera kept counts as at its limit
and the other control moves, and it returns true only when a value changed. Why: on the GE134GC, a camera gamma
doubled the response and the white balance swung forever, and a gain floor the XML does not declare stalled the
exposure.

## Parameters

### `Setting` moves to `kickcam/Parameters.h`, with parameter files (*addition*)

`Setting` is now declared in `kickcam/Parameters.h`, which `Acquisition.h` includes. `read_parameters()` and
`write_parameters()` save and restore a camera's image and acquisition parameters; `format_settings()`,
`parse_settings()` and `setting_of()` read and write `FEATURE=VALUE` text. Why: one syntax for a parameter file,
`Acquisition` settings and the tools' arguments.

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
