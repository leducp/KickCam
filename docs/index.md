# KickCam

KickCam is a C++23 library to configure cameras and capture their frames into
buffers you own. All backends share one GenICam feature model and one frame
API. GigE Vision runs on Linux and macOS. Linux also supports USB3 Vision, V4L2
cameras (including Jetson VI), RealSense D455, Player One Saturn-C SQR,
Touptek Altair 178C3 and virtual devices fed by your code.

Open any camera by spec, such as `gev:192.168.4.101` or `uvc:/dev/video4`,
with `AnyCamera::open`, or let `Acquisition` take it from open through settings
to frames in one stepped object. Your event loop drives every camera: the
[scheduling rule](architecture.md#drive-capture-from-your-event-loop) says
how much a call does and when to call again.

- [Build KickCam](BUILDING.md), then list your cameras with
  [`kickcam_dump`](TOOLS.md#kickcam_dump).
- [Open any camera by spec](guide/any-camera.md): discovery, start, requests
  and `Acquisition`.
- [Examples](EXAMPLES.md): any camera from open to ten frames in one loop.
- [Architecture](architecture.md): layers, ownership, the event loop and errors.
- [Processing](guide/processing.md): Bayer, YUV and JPEG to RGB or Y'CbCr.
- [Fake camera](guide/fake.md): test patterns or recorded images behind
  `fake:`, for tests and benchmarks without hardware.
- [Change a GPU kernel](PERFORMANCE.md): measuring and checking a shader change
  before it is merged.
- [Migrating to 0.3](MIGRATION-0.3.md): every API change since 0.2.
- [Migrating to 0.4](MIGRATION-0.4.md): every API change since 0.3.
- [Migrating to 0.5](MIGRATION-0.5.md): every API change since 0.4.
- [Migrating to 0.6](MIGRATION-0.6.md): every API change since 0.5.
- [Migrating to 0.7](MIGRATION-0.7.md): every API change since 0.6.
- [Migrating to 0.8](MIGRATION-0.8.md): every API change since 0.7.
- The [roadmap](PLAN.md) tracks hardware validation and planned features.
