# RealSense D455

On Linux, `discover()` lists D455 sources under `realsense:` specs. Each
names a `Depth`, `Infrared` or `Color` source. The location groups sources on
the same camera. Start a source through [`AnyCamera`](any-camera.md); specs
also accept names such as `usb-0000:c6:00.0-2/Depth`. For direct control, open
the video node, the spec's part after the colon, with
`realsense::Device::open(node)` and step its opening until it yields the
device. It returns `Errc::again` while the depth unit or hardware monitor is
busy; a D455 monitor command takes about 60 ms. Then step
`realsense::Camera::opening(std::move(device))` to build the feature map, and
open the typed stream with `realsense::Stream::open(device)`.

## Controls and depth units

The backend uses [V4L2 capture](uvc.md) and adds controls reported by the depth
extension unit. Depth and infrared share those hardware controls. Manual
exposure can be locked while auto exposure is active. Laser power can be
locked while the emitter is off. Check access before writing.

The hardware monitor supplies firmware and calibration at open. If that query
fails for a reason other than busy, the source can still open. Check
`device().monitor_status()` to explain missing `DeviceFirmwareVersion` or depth
`Scan3d` features.

For a depth frame (`Coord3D_C16`), zero means no measurement. To get metres
from a valid sample, multiply by `Calibration::depth_units`. The depth node
map also exposes a scale in millimetres per count. `device().calibration()`
reads the tables again. It returns rectified depth intrinsics, stereo baseline
in metres and the depth-to-colour transform. To get intrinsics for the colour
source's frame sizes, call it on that source. A depth `AcquisitionStart` reads
the depth tables again. From a busy return until it completes, either holds the
hardware monitor, shared with the camera's other sources and librealsense;
`AcquisitionStop` or closing the stream releases it.

## Pair metadata with frames

After a successful `wait()`, call `stream.metadata(frame.block_id)` on the
`realsense::Stream`; through `AnyCamera`, cast `camera.stream()` to it. It remembers the last eight frames that had metadata.
Read each field only when its section's flag bit is set.

Matched metadata sets `device_timestamp` to its PTS, the device clock shared
by the D455's sources. Without metadata `device_timestamp` is zero.
`capture_timestamp` and `capture_event` come from the video node as for UVC.
`Metadata::system_timestamp` stays in the metadata. A missing entry gives
`Errc::not_available`. If the metadata node fails, `metadata()` reports its error. The video stream can continue.
