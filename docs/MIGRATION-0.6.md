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

## Acquisition

### `Acquisition::buffers()` (*addition*)

Returns the stream's frame buffers, empty until the start step allocates them, then valid until the acquisition is
destroyed. Why: a caller can pin them in a `Selector` so Vulkan reads frames in place.
