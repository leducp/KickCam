# Migrating to 0.4

0.4 batches every API break since 0.3. Each section gives the old and new form, one line of why, and a before/after
where it helps. Sections marked *behaviour* change what a call does without changing its signature.

## Streams and GigE Vision

### `gev::Stream::close()` during a packet size negotiation (*behaviour*)

A `close()` while `negotiate_packet_size()` is under way first writes the device's previous packet size back and
returns `Errc::again`; the next call writes SCP 0. `AnyCamera::stop()` and destruction do both. Why: the device kept
the last probe size, often too large for the path, for every later stream.

### `gev::Server::poll()` handles at most 8 commands past its deadline (*behaviour*)

A past deadline, `time_point::min()` included, handles up to 8 queued commands instead of every one; readiness stays
due while commands remain. Why: a steady GVCP flow kept the call from returning.

### V4L2: a buffer refused after one was accepted (*behaviour*)

In zero-copy mode, a buffer the driver refuses after it accepted an earlier one no longer blocks the buffers queued
after it: the next `wait()` fails once with the driver's error, the following one returns the buffer with
`FrameStatus::aborted`, and capture goes on. Why: the refused buffer stalled capture with nothing to wake the caller.

## GenApi

### A float written into an integer rounds to nearest (*behaviour*)

A `Float` or `Converter` whose `pValue` is an integer node now writes the nearest integer instead of truncating toward
zero: a `FormulaTo` of `FROM * 1000` with 1.001 writes 1001, not 1000. Reads still truncate. Why: formula results land
a hair below the raw value they mean.

## Processing

### `step_exposure` steps a gain in dB as a linear factor (*behaviour*)

`step_exposure` converts a `Gain` whose unit is `dB` to `10^(dB / 20)` before `AutoExposure::next` and back before the
write. `next` takes a linear gain: convert a gain in dB yourself. Only a gain minimum of zero or below still snaps a
gain in the lowest `step.tolerance` share of its range to the minimum. Why: a gain in dB stepped by multiplication
oscillated without settling and never reached a negative minimum.
