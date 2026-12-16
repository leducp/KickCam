# Migrating to 0.7

0.7 batches every API break since 0.6. Each section gives the old and new form, one line of why, and a before/after
where it helps. Sections marked *behaviour* change what a call does without changing its signature.

## Processing

### GBTF green bounded (*behaviour*)

`Interpolation::gbtf` and `Interpolation::mlri`, as in `Quality::high`, keep green at red and blue pixels within the
range of the four neighbour greens widened by half of it, lowered where the pixel's two diagonal pairs of the other
colour differ. Their output changes on the CPU and on Vulkan, and no setting restores the old one. Why: across thin
saturated lines the estimate undershot and drew dark dots: on McMaster 5, pixels over 40 luma codes darker than the
reference drop from 0.13% to 0.05%. 4:2:2 CPSNR: McMaster 33.57 -> 33.90 dB, Kodak 39.77 -> 39.73. GBTF takes about 2%
more GPU time per 1632 x 1264 frame on a Radeon 890M (0.377 -> 0.385 ms, dispatch, median, 12p to 4:2:2).

### `Interpolation::bilinear` removed

Use `Interpolation::malvar`. On Vulkan, bilinear already ran Malvar-He-Cutler, so GPU output does not change. On the
CPU, `Quality::fast` now interpolates with Malvar-He-Cutler, about 20% slower than bilinear was. The `Interpolation`
enum values shift down by one: code that stores or casts them as integers breaks.

### Median runs one pass

`Detail::median_passes` and `MAX_MEDIAN_PASSES` are gone: `FalseColour::median` runs one pass. Two or three passes cost
more than the guided filter for less. For stronger filtering use `FalseColour::guided`.
