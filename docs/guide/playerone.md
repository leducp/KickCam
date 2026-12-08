# Player One Saturn-C SQR

`playerone::discover()` lists supported cameras in USB port order on Linux.
`playerone::Device::open(found.id)` opens the USB device node and powers the
sensor up. The device opening's `step()` returns `Errc::again` during the
5 ms wake delay. Resume from `ready_at()` to finish setup and get the
device. Then step `playerone::Camera::opening(std::move(device))` to build
the feature map. The `bus` field identifies the port across replugs.
Discovery can lack a serial while another process holds the camera.

## Configure the sensor

The Saturn-C SQR offers `BayerRG8` and `BayerRG16`. Set the crop, binning,
exposure and `SensorMode` (`Normal` or `LowNoise`) before acquisition.
These settings take effect at start. During capture you can adjust `Gain`, `BlackLevel` and
`BalanceRatio` for the colour selected by `BalanceRatioSelector`.

Read `PayloadSize`, open `playerone::Stream` on the device and queue buffers
before `AcquisitionStart`. Up to 32 can be queued. An undersized buffer
returns unused with `FrameStatus::too_large`. The camera supplies no timestamp,
so `device_timestamp` is zero and `capture_timestamp` is the epoch.

## Service the exposure timer

Start wakes the sensor. It takes another request about 30 ms later to arm it.
Call `wait(0ns)` when `readiness(stream)` is due, even before the first frame.
Until the camera is armed, `wait()` returns `Errc::timeout` at once.
For exposures of 2 s or more, the stream also times the exposure in `wait()`.
Servicing the timer late lengthens the exposure.

A due control transfer runs before the frame deadline check. Even a zero
timeout can therefore spend time in USB I/O. An unanswered control transfer
has a 500 ms timeout and one retry. A failed deferred start request is
reported by `wait()` and retried on the next call.

`StreamOptions::in_flight` sets the transfer budget in bytes. Zero targets two
frames, capped at half the host's usbfs limit when set. Buffers stay queued
across a stop and start. On close, follow the [USB buffer lifetime
rules](../architecture.md#own-the-buffers-through-close).
