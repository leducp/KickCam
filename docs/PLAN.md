# KickCam plan

KickCam uses one feature model and one frame API across camera transports. The
v1 goal includes a bridge to stream a local camera to another board.

## Scope

### In v1

- GigE Vision discovery, control, receive and serving on Linux and macOS.
- Linux capture through V4L2 (UVC and Tegra), RealSense D455, Player One
  Saturn-C SQR, Touptek Altair 178C3 and USB3 Vision. USB3 Vision hardware
  validation is pending. UVC on macOS through AVFoundation is planned.
- A GigE Vision bridge for UVC, RealSense and Player One sources.
- GenApi feature lookup, access checks and register I/O. Unsupported node
  types fail at load. Chunk and event ports are recognised but unavailable.
- Caller-owned buffers with status, block ID and timestamps.
- CPU and optional Linux Vulkan colour conversion, CPU JPEG decoding, Bayer statistics,
  stepped exposure and white balance, and ColorChecker calibration.
- Device listing, feature dumps and a viewer. A headless capture and soak tool
  is planned.
- Loopback GigE tests and fake V4L2, RealSense and USB devices.
- A Python wheel exposing `__version__` and the ColorChecker fit. Discovery,
  feature access, NumPy capture and camera errors as Python exceptions are
  planned.

### After v1

1. GigE Vision multicast, PTP timestamps, action commands and faster socket paths.
2. Full GenApi, including caching, invalidators and polling.
3. Chunk data and events.
4. A GenTL consumer for CoaXPress and Camera Link frame grabbers.
5. More capture backends, including other MIPI camera stacks.

### Not planned

- A GenTL producer (`.cti`) for third-party software.
- Windows USB3 Vision support. A Windows GigE Vision backend remains a possible future port.
- A claim of GenICam compliance for the current subset.

## Architecture

```mermaid
flowchart TD
    app[Application] --> nm[GenApi node map]
    app --> stream[Stream]
    nm --> port[Device register port]
    port --> backends[Camera backends]
    stream --> backends
```

`BasicCamera<D>::opening` reads XML from an open device and builds the node map. GigE
Vision and USB3 Vision cameras supply XML. The other backends generate it
from their controls and modes. The application schedules capture, heartbeats
and processing. See [Architecture](architecture.md) for the layers.

### Errors

Public camera operations use `result<T>`, an alias for
`std::expected<T, Error>`. `Error::code` holds a KickCam or system error code.
`detail` can identify a refused feature write or the node that failed to
parse. Frame-path errors leave it empty. Violating a precondition such as
a fixed queue limit can assert.

### API sketch

| Operation | Public interface |
|---|---|
| Open by transport or borrow a simulator | `AnyCamera::open(spec, options)` or `AnyCamera::open(device, options)` |
| Finish opening | `Opening<AnyCamera>::step()` yields the camera once. Schedule another step on `Errc::again` or resume from `ready_at()` on `Errc::busy`. |
| Look up a feature | `camera.features().get<T>(name)` returns null for a missing name or type. |
| Start or stop | Call `camera.start(buffers)` or `camera.stop()` once, then `camera.step()` while it returns `Errc::again`. |
| Service a running camera | Wait on `readiness(camera)`, call `camera.step()`, drain `camera.stream()->wait(0ns)` and requeue each used buffer. |
| Monitor capture | `Stream::status()` reports capture mode, cumulative frame counts and GigE packet and socket buffer sizes. |

The typed backend APIs also support raw register access, XML loading and
direct stream control. See [Architecture](architecture.md).

## Dependencies

| Dependency | Used for |
|---|---|
| tinyxml2, zlib | XML parsing and extraction of the first file in a ZIP archive |
| GoogleTest and gmock | unit and integration tests |
| argparse | dump and viewer command lines |
| Dear ImGui, GLFW, OpenGL | viewer |
| libjpeg-turbo | optional CPU JPEG decoding in the library |
| Vulkan headers, glslang | optional Linux Vulkan backend |
| nanobind, scikit-build-core | Python wheel |

Conan supplies tinyxml2, zlib and the optional packages. The viewer can fetch
GLFW if the system lacks it. V4L2 and usbfs use Linux kernel interfaces.

## References

- [GigE Vision][a3-gige-vision] and USB3 Vision standards (A3).
- [GenCP, GenApi and SFNC standards][emva-genicam] (EMVA).
- aravis for camera behaviour and quirks. Its code is LGPL. KickCam is CeCILL-C.

## Phases

### 0. Skeleton (done)

C++23, Conan and CMake wrappers, a Conan package, a git-derived version header, Python wheel,
Linux and macOS CI tests, an aarch64 cross-build and the CeCILL-C license.

```
KickCam/
  include/kickcam/{genapi,gev,playerone,processing,realsense,touptek,u3v,uvc}
  src/{genapi,gev,playerone,processing,realsense,touptek,u3v,usb,uvc}
  tests/{unit,integration}
  tools/kickcam_dump.cc
  tools/common/       device lookup shared by the tools
  tools/viewer/
  examples/
  py_bindings/        nanobind module kickcam._native
  python/kickcam/     Python package
  docs/
```

### 1. GenApi subset (done)

- Scalar values, commands, enumerations, categories and ports.
- Integer, masked, float, string and raw registers, including `StructReg` and
  `StructEntry`. Addresses can depend on selectors.
- Integer and floating-point SwissKnives and converters. Formulas support
  arithmetic, bitwise operations, comparisons, conditionals and functions.
- Indirect values, bounds, increments, access conditions and `pValueCopy`.
  Checks bound formula nesting and reference depth and detect value cycles.
- `VirtualRegisters` builds XML from feature definitions and serves their registers.
  `VirtualDevice` adds a frame queue and busy or lost states for tests.
- Register reads go through the port. The parser ignores selected annotations,
  including `pInvalidator`. Chunk and event registers are unavailable.

### 2. GigE Vision control (done)

- Broadcast and unicast discovery, GVCP register and memory commands,
  retries, pending acknowledgements, control privilege and heartbeat.
- XML from the first working URL, including local device memory, host files
  and ZIP archives. HTTP is unsupported.
- Loopback tests inject failures. The dump reads features reachable from
  `Root`.

### 3. GigE Vision streaming (done)

- Channel 0, packet size negotiation, 16-bit and extended 64-bit block IDs,
  packet reordering and resend.
- JPEG send and receive with extended IDs. The receiver uses the JPEG header
  for dimensions and the end marker to exclude packet padding.
- Receive places UDP payloads into queued buffers without allocating.
  Loopback tests cover packet loss, reordering and duplicates.

### 4. V4L2 and other Linux cameras (implemented)

- V4L2 controls and modes generate the XML. Capture uses caller buffers or
  copies from driver mappings. Tegra has its own gain, exposure and Bayer
  mappings. MJPEG stays compressed.
- RealSense D455 sources add controls, calibration and metadata to V4L2.
- Player One Saturn-C SQR and Touptek Altair 178C3 stream Bayer over usbfs.
  Player One places the middle of the payload directly in caller storage.
  Touptek supports full and 2x2 binned capture and recovers after lost frames.
- UVC capture on macOS through AVFoundation is planned.

### 5. USB3 Vision control (done)

- Phase A added usbfs bulk transfers, endpoint halt clearing, interface claims
  and the shared memory budget. GenCP device errors share a status mapping.
- Phase B added USB3 Vision discovery, GenCP control and plain or zipped XML
  from the manifest. Tests use a fake USB device for pending replies, transfer
  limits and faults.

### 6. USB3 Vision streaming (in progress)

- Phase C implements channel 0. Open programs the stream interface registers
  for the payload, alignment and transfer budget. The stream places payload
  in queued buffers, checks leaders and trailers, and recovers inside `wait()`.
  The viewer can open the stream. Tests inject transfer faults.
- Phase D added PFNC packed mono (10p, 12p, 14p) and Bayer (10p, 12p).
  Legacy Bayer 12Packed uses a different bit order. The viewer unpacks mono
  for display. `processing::Selector` enforces per-axis size limits and
  supports pinned input and passthrough of matching formats.
- Phase E will validate alignment, rates, host stalls, unplug and DeviceReset
  on a Basler daA1920-160uc. Phase F covers events and chunks after v1.
  Consider stacked commands if setup needs them.

### 7. Bridge (implemented)

- `gev::Server` owns the bootstrap registers and forwards addresses from
  0xA000 to the caller's port. `gev::Sender` sends images and JPEG and holds
  buffers for packet resend.
- `gev::Bridge` serves source XML with GigE transport features. It grows
  buffers at acquisition start and stops and unlocks the source on loss of
  control. Packet pacing, socket priority and DSCP are configurable.
- `gev::Serving` drives up to ten sources on one thread, each an `Acquisition`
  then a bridge. It reapplies settings on reopen and reports progress and
  failures per source. The Linux
  `kickcam_bridge` uses its default one-second retry period. `gev_receive` measures several streams and optional
  decode time in one loop.

### 8. Bench validation (pending hardware)

- `kickcam_grab` (planned): a headless tool that streams from one or several cameras and
  reports the frame rate, block-id gaps, frame statuses and errors.
- Load the XML of every camera available and read its readable features without error.
- Run a long soak with `kickcam_grab` under steady load, with no lost frames.
- Unplug and replug while streaming: the stream reports the error, and reopening works.

## Roadmap after v1

### 9. GigE Vision beyond v1 (planned)

- ForceIP, multicast streams, PTP timestamps and action commands.
- Measure high packet rates before considering a faster socket path such as `TPACKET_V3` or AF_XDP.

### 10. Full GenApi (planned)

Extend node coverage and implement caching modes, invalidators and polling. Check the
implementation against a private collection of vendor XMLs.

### 11. Chunk data and events (planned)

Expose chunk and event data through the node map. Receive USB3 Vision events on the event
endpoint and GigE Vision events on the message channel.

### 12. GenTL consumer (planned)

Load a vendor's GenTL producer (`.cti`) to access interfaces, devices and data streams for
CoaXPress and Camera Link frame grabbers.

### 13. Beyond GenICam (partly implemented)

V4L2, Tegra, RealSense D455, Player One and Touptek use the common feature
and frame APIs. Candidates include other MIPI stacks such as libcamera or Argus.

## Risks

- **Stream sizing.** Wrong SIRM transfer sizes fail on some cameras and hosts only. Check them
  on Jetson hosts in phase E.
- **usbfs memory.** In-flight transfers of all processes share the kernel's `usbfs_memory_mb`
  budget, 16 MB by default. Several cameras with large frames exceed it: the host must raise
  it. A zero limit means unlimited.
- **Vendor XML licensing.** Keep vendor XMLs private. Use synthetic XMLs in repository tests.
- **GenApi coverage.** Add a test when a new camera needs an unsupported construct.
- **GigE Vision packet rates.** A 10 GigE camera with 1500-byte packets sends close to a million
  packets per second. Measure receive performance on the target host.
- **Cameras outside the host's subnet.** Broadcast discovery can find a camera before its IP is
  reachable for control. Give the host a suitable address. ForceIP is planned.

## Open questions

- Where the private collection of vendor XMLs lives.
