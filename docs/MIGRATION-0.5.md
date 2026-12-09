# Migrating to 0.5

0.5 batches every API break since 0.4. Each section gives the old and new form, one line of why, and a before/after
where it helps. Sections marked *behaviour* change what a call does without changing its signature.

## Processing

### `Detail::false_colour_passes` becomes `Detail::false_colour` and `Detail::median_passes`

`Detail::false_colour` chooses the false colour filter: `FalseColour::none` (the default), `FalseColour::median` or
`FalseColour::guided`. `Detail::median_passes` (1 to `MAX_MEDIAN_PASSES`, 3, default 1) counts the median passes and
applies to `FalseColour::median` only, where 0 or more than 3 passes return `Errc::out_of_range`.
`MAX_FALSE_COLOUR_PASSES` becomes `MAX_MEDIAN_PASSES`. Why: the guided filter has no pass count,
and one field now picks the filter.

```cpp
// 0.4
settings.detail.false_colour_passes = 2;

// 0.5
settings.detail.false_colour = kickcam::processing::FalseColour::median;
settings.detail.median_passes = 2;
```

### `Quality::high` and `Quality::best` run the guided filter (*behaviour*)

`detail_of(Quality::high)` and `detail_of(Quality::best)` now set `false_colour = FalseColour::guided`; `fast` and
`proper` are unchanged. Why: it removes most of the false colour GBTF and MLRI leave, for about 0.7 ms more on Thor at
1632 x 1264. To keep the 0.4 output, set `false_colour = FalseColour::none` after the preset.

### Vulkan GPU time per stage (*addition*)

`Completion::greens` gives the GPU time of mlri's first dispatch, part of `Completion::dispatch`.
`VulkanDemosaic::enable_probes()` switches to pipelines that record each workgroup's subgroup clock ticks per `Stage`,
read with `probes()`; `kickcam_benchmark_vulkan stages` prints the median per stage. Why: to see where GPU time goes, on
the robot too.

### Guided false colour filter (*addition*)

`FalseColour::guided` fits R-G and B-G as a linear function of green in every 5 x 5 window (He, Sun and Tang's guided
filter) and averages the windows' fits weighted by 1 / (var(R-G or B-G) + eps). Against one median pass it leaves less
false colour and about half the chroma noise, and keeps colour edges and thin coloured lines; CPU and Vulkan give the
same codes. See the processing guide for numbers and costs. Why: the median fades coloured detail narrower than two
pixels and leaves chroma noise.
