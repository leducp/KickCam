# Change a GPU kernel without losing speed

The Vulkan demosaic kernels are tuned to the cycle on one target. A change that
looks harmless can add a register, cut occupancy by a fifth and cost 20 % of the
frame, or write an intermediate buffer whose cache write-back costs more than
the kernel itself. This page is the procedure that any change to
`src/processing/*.comp`, to the dispatch geometry or to the buffers a pipeline
touches follows before it is merged. It applies to every pipeline, including
those a change does not mean to touch.

The reference case is Jetson AGX Thor (T5000, MAXN, 1575 MHz, 20 SMs), 1632 x
1264 BayerRG12p to `YCbCr601_422_8`, written into an NvBufSurface. Other
targets follow the same steps with their own numbers.

## Know the floor

Before optimising, compute what the frame cannot go below and keep that number
in view:

- **Bytes.** The 12p frame is 3.09 MB and the 4:2:2 image 4.13 MB: 7.22 MB, or
  26.5 us at Thor's 273 GB/s. A dispatch costs about 2.7 us more even when it
  is empty. A copy written for the access pattern alone (12p in, 4:2:2 grey
  out, into an NvBufSurface) finishes 31.4 us after its dispatch starts.
  `copy_only(true)` runs the generic pipeline's load and store without the
  interpolation; it measures that pipeline's memory cost, not the floor, and
  at about 160 us it is far above it.
- **Write-back.** Thor's L2 cache is write-back: after a submission's last
  dispatch the driver writes every dirty byte back to memory, serially, at
  about 4 us per MB. An NvBufSurface's stores bypass L2 and are not part of it;
  every intermediate buffer is. A 4 MB intermediate costs about 16 us after
  the kernels finish, which no timestamp inside the dispatch shows.
- **Instructions.** A memory-bound kernel hides only part of its arithmetic:
  on Thor about 14 SASS instructions per pixel already add 2 us to the copy,
  22 add 6 us, 38 add 14 us. Count instructions per pixel, not per thread.

A change is judged against these floors as well as against the previous
version: one that is 5 % faster but still three times the floor deserves a
different algorithm, not a merge.

## Measure

Measure on the target itself, never on a desktop GPU or a software device.

1. Set the board to its production mode and fix the clocks
   (`sudo nvpmodel -m 0`, `sudo jetson_clocks`). EMC and GPU frequency
   scaling otherwise move results by more than the effect being measured.
2. Run one GPU process at a time. Serialise every GPU job on the machine,
   benchmarks and tests alike, behind one lock, for example
   `flock /tmp/kickcam-gpu.lock kickcam_benchmark_vulkan ...`.
3. Build the base (the merge target) and the change in two build trees on the
   same machine, and measure them back to back in the same session.
4. Run each benchmark at least three times and compare the median of the run
   medians. Each run takes its own median over at least 50 frames.
5. Look at every run, not only the medians. Timings on Thor are often
   bimodal: two runs of the same binary can sit 2 to 3 % apart, and a change
   of a specialization constant alone can move a kernel from one mode to the
   other. If runs disagree, run more of them; do not average the two modes.

The measurements, by what they answer:

| Command | Answers |
|---|---|
| `kickcam_benchmark_vulkan dispatch [runs] 12p 422` | GPU time of every pipeline, device timestamps |
| `kickcam_benchmark_vulkan dma-buf [runs] poll` | from `submit` until `wait` returns, into a pinned buffer and an NvBufSurface |
| `kickcam_benchmark_vulkan end-to-end [runs] poll` | the host steps around the shader, staged and pinned |
| `kickcam_benchmark_vulkan stages [runs]` | time per shader stage, from probes |
| `kickcam_benchmark_vulkan registers` | the driver's statistics per pipeline: registers, shared and local memory, binary size |

The end-to-end time into an NvBufSurface is the number that matters for the
product: it includes the write-back that dispatch timestamps leave out.
Dispatch times explain it. Report both. The NvBufSurface column needs
`nvbufsurface.h` at configure time (see [Processing](guide/processing.md)).

A difference under 1 % is noise. A slowdown of any pipeline beyond that,
touched or not, blocks the change until it is explained and either fixed or
accepted by the reviewer with the reason written in the pull request.

## Read the compiler output

Timing says that something changed; the compiler output says why. Check it for
every pipeline the change compiles, before timing.

### Registers and occupancy

On Thor each of the SM's four partitions has 16384 registers and holds at most
12 warps. Registers are allocated in steps of 8 per thread, so a partition holds
`min(12, floor(16384 / (32 x registers rounded up to 8)))` warps:

| Registers per thread | Warps per SM |
|---|---|
| up to 40 | 48 (full) |
| 41 to 48 | 40 |
| 49 to 56 | 36 |
| 57 to 64 | 32 |

Keep every kernel at 40 registers or fewer, at 32 or fewer where its loop
allows it. A kernel above 40 has to show, measured, that the lost occupancy
costs less than what the extra registers save.

The count the driver reports is a budget, not a need. For a workgroup size it
first tries the budget of full occupancy; if its schedule does not fit, it
drops one occupancy step and fills that budget, so a kernel that needed 41
registers comes back at 48. A workgroup size also caps occupancy on its own:
the SM holds whole workgroups, so 13-warp workgroups stop at 39 warps per SM
whatever the registers. Pick workgroup sizes that divide 48 warps.

No spills: the local memory size must stay 0, and the SASS must contain no
`LDL` or `STL`.

### Shared memory

Vulkan grants at most 49152 bytes of shared memory per workgroup on Thor, and
the driver may give a compute dispatch only 48 KiB per SM in total. Keep the
shared memory of the workgroups resident on one SM under 48 KiB: three
16-warp workgroups of the directional walker use 3 x 13568 bytes. Using more
needs a measurement showing that occupancy holds.

### The SASS

`kickcam_benchmark_vulkan registers` gives the counts; the instructions need
the SASS. On NVIDIA drivers that offer `VK_KHR_pipeline_binary`, create the
pipeline, then get its binary with `vkCreatePipelineBinariesKHR` and
`vkGetPipelineBinaryDataKHR`. With driver 595 the data is a 4-byte
little-endian size followed by a zstd frame of that size; inside, an `NVuc`
container lists entries of three 32-bit words (1, size, offset from the
container start), and the entry whose size equals the pipeline's
`Binary Size` statistic is the machine code. `nvdisasm -b SM110` prints it.
This layout is not documented by NVIDIA; check it again after a driver update.

In the listing, find the main loop (the longest backward branch) and record:

- its instruction count per pixel, or per step of a walker;
- its loads and stores: count, width and pattern. Stores should be
  `STG.E.128` from all 32 lanes, 512 contiguous bytes per warp store; at least
  whole 32-byte sectors, since into an NvBufSurface a partly written sector
  costs a whole one, 2 to 4 times the time;
- the arithmetic by pipe: on the FMA pipe `FFMA`, `HFMA2`, `HADD2`, `HMUL2`,
  `IMAD` (including `IMAD.MOV` copies); on the ALU pipe `LOP3`, `PRMT`, `SHF`,
  `HMNMX2`, `ISETP`. Each pipe issues one warp instruction every 2 cycles per
  partition: the pipe with the most issue cycles bounds the loop;
- fp16 work: packed instructions (`HFMA2`, `HADD2`, `HMUL2`, `HMNMX2`) carry two
  values each, and fp16 is only worth it packed. A loop full of `PRMT` is
  moving halves between registers instead of computing; a value alone in a
  half register costs a full instruction for half the work;
- constants rebuilt in the loop and conversions (`F2F`, `I2F`, `F2I`) that a
  different formulation removes.

Compare these against the base, pipeline by pipeline. An instruction added to
the main loop of a memory-bound kernel is not free: see the floor above.

## Profile where the time goes

Timing says how long and the SASS says what runs; a GPU trace says why: how
often the schedulers issue, how busy each pipe is, why warps stall, and how
much of DRAM's bandwidth the kernel uses over time.
[Hodr Profiler](https://github.com/alelievr/Hodr-Profiler) collects and reads
NVIDIA Nsight Graphics GPU Trace captures: per-dispatch statistics, warp stall
and pipe breakdowns, hot source lines and metric time series. On a Jetson it
captures over SSH with the target's own Nsight Graphics
(`tools/remote-collect/remote_collect.py --trigger submit`, since KickCam
presents no frames), under the same GPU lock as the benchmarks. Compile the
shader with debug information (`glslangValidator -gVS`) to map SASS back to
GLSL lines; the SASS and the register count stay the same.

Read a trace in this order:

- **Issue rate** in the steady part of the dispatch. Near 85 % or more, the
  kernel is bound by its instruction count: remove instructions.
- **Pipes.** The busiest pipe (FMA, ALU) against its peak says which
  instructions to remove first.
- **Stalls.** Long scoreboard means warps wait on memory: keep more loads in
  flight. Not selected and math throttle mean the pipes are full: fewer
  instructions.
- **DRAM reads and writes** over time, in percent of peak. A memory-bound
  kernel should stay near peak from its first microseconds to its last; a
  slow ramp or a long tail is time to recover from the dispatch geometry.

A trace does not replace the benchmark. The profiler's build of a pipeline
can get fewer warps per SM than the real one (32 or 40 instead of 48 on
Thor), so its times read high and its tails look longer. Judge time with
`kickcam_benchmark_vulkan` and use the trace to explain it. On Thor the
metric set has no L1, register or shared memory allocation counters, and no
GPC clock: stalls are counted in warps, not cycles.

## Write memory in the cheapest way

- Write the output once, in its final format, from the kernel that computes
  it. Each intermediate buffer pays its writes, its reads and, on Thor, about
  4 us per MB of write-back.
- Store whole sectors: one 32-bit store per pair of 4:2:2 pixels, never two
  16-bit ones; 128-bit stores per lane where the layout allows.
- Load whole rows in order and keep enough in flight: on Thor at least about
  1.3 MB of loads outstanding across the GPU before the copy reaches DRAM
  bandwidth. Interleave the warps over the image (warp `w` takes chunks `w`,
  `w + warps`, ...) rather than giving each a contiguous band.
- Re-read halos from L2 only where the alternative costs more: on Thor a
  re-read halo costs about 2 us at 1632 x 1264.

## Re-tune after every change

Tuned values are tuned for one instruction count. The walkers split each
column of the image into bands of three lengths (`DIRECTIONAL_TIERS` and
`MALVAR_TIERS` in `VulkanDemosaic.cc`) so that warps finish together, and
those lengths are only right for the loop they were swept with. After any
change to a kernel's loop, sweep its tuned constants again on the target
(every split the specialization constants allow, three runs each), keep the
fastest, and commit the new values with the change. A specialization
constant also flips the bimodal timing described above: compare the best
split of the change against the best split of the base.

## Check the image

Speed is measured on images that are right:

- **CPU and Vulkan.** Output that the CPU path also produces stays within the
  tolerance in `Settings.h`, which the unit tests check: per image, at least
  90 % of channel values identical, mean difference at most 0.25 codes, at most
  0.25 % of pixels more than 4 codes apart, none more than 64.
- **The same algorithm.** A change meant to keep the output keeps it bit for
  bit: compare checksums of the output of the base and the change on the same
  input.
- **A new or changed algorithm.** Compare it with the previous one on a
  reference set with ground truth (Kodak and McMaster, sampled to a Bayer
  mosaic from linear 12-bit images): CPSNR, PSNR of Y', Cb and Cr. Look at the
  worst images, not only the means, and at a resolution chart under the real
  camera for colour aliasing. Report losses as well as gains.

## What the pull request reports

- The base commit and the target: board, power mode, driver, size, formats.
- For every pipeline, before and after: dispatch time, and end-to-end time
  into a pinned buffer and into an NvBufSurface. Unchanged pipelines are
  listed as unchanged, with their numbers.
- For every pipeline the change compiles: registers, shared memory, spills,
  and the main loop's instruction count, loads and stores per step.
- Tuned constants swept again, with the split that won.
- The image checks above and their results.
