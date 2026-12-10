# Player One Saturn-C SQR

On Linux, `discover()` lists supported cameras under `playerone:` specs.
Start it through [`AnyCamera`](any-camera.md). For direct control,
`playerone::Device::open(node)` opens the USB device node and powers the
sensor up: its opening returns `Errc::again` during the 5 ms wake delay, then
yields the device. Step `playerone::Camera::opening(std::move(device))` to
build the feature map, and open the typed stream with
`playerone::Stream::open(device)`. The location is the USB port, stable across
replugs. Discovery can lack a serial while another process holds the camera.

## Configure the sensor

The Saturn-C SQR offers `BayerRG8` and `BayerRG16`. Set the crop, binning
and `SensorMode` (`Normal` or `LowNoise`) before acquisition.
These settings take effect at start. During capture you can adjust `Gain`,
`BlackLevel`, `BalanceRatio` for the colour selected by
`BalanceRatioSelector`, and `ExposureTime` below 2 s: the frame period
follows within a few frames. An exposure of 2 s or more is set before
acquisition: while acquiring, `ExposureTime` has a maximum just below 2 s,
and a long exposure locks it.

The stream takes up to 32 buffers. An undersized buffer returns unused with
`FrameStatus::too_large`. The camera supplies no timestamp, so
`device_timestamp` is zero and `capture_timestamp` is the epoch.

## Service the exposure timer

`AcquisitionStart` wakes the sensor and returns `Errc::busy`. Execute it
again from the device's `ready_at()`, about 30 ms later, to start the frames;
`AnyCamera`, `Acquisition` and the `Requests` queue do so. A failed request
fails it and stops the camera. Until then, `wait()` returns `Errc::timeout` at
once.

For exposures of 2 s or more, the stream times the exposure in `wait()`:
call `wait(0ns)` when `readiness(stream)` is due. Servicing the timer late
lengthens the exposure. Each long exposure, and each recovery from a
malformed frame, starts the camera again from `wait()` 30 ms after it stops.

A due control transfer runs before the frame deadline check. Even a zero
timeout can therefore spend time in USB I/O. An unanswered control transfer
times out after 500 ms. A request that fails in `wait()` is reported there
and runs again once `readiness(stream)` is due.

`StreamOptions::in_flight` sets the transfer budget in bytes. Zero targets two
frames, capped at half the host's usbfs limit when set. Buffers stay queued
across a stop and start. On close, follow the [USB buffer lifetime
rules](../architecture.md#own-the-buffers-through-close).
