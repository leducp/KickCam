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

### `directional` output changes (*behaviour*)

`Interpolation::directional` interpolates sRGB-encoded samples (square roots with a colour matrix), bounds green at red
and blue pixels by its four neighbours with the lower bound relaxed by the diagonals, and breaks gradient ties by colour
difference. Its output changes and no setting restores the old one. Why: Kodak CPSNR 36.18 -> 38.08 dB, McMaster
31.89 -> 32.84, the marks near a Siemens star's centre are gone, and thin dark lines keep their green. Per 1632 x 1264
frame on Thor (12p to 4:2:2, sRGB and matrix) it takes 64.5 us instead of 58.5.

`FalseColour::median` with `directional`, refused in 0.6, now adds a vertical median of the quad chroma: about a fifth
less false colour at the star centre for 0.1 to 0.2 dB of CPSNR and 73.2 us per frame on Thor. `FalseColour::guided`
is still refused, and `malvar_quad` still takes no false colour filter.
