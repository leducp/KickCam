# KickCam plan

KickCam is a C++23 library to configure cameras and stream frames into caller-owned buffers.
GigE Vision cameras supply their GenICam XML. The V4L2, RealSense and Player One backends
generate XML for their features.

The goal is one feature and buffer model across transports. The v1 plan includes USB3 Vision
and a bridge that serves a camera to another board. A GenTL consumer for frame grabbers is a
later goal.

## Scope

### In v1

- Implemented on Linux and macOS: GigE Vision discovery, GVCP control, GVSP receive, a GVCP
  server and a GVSP sender.
- Implemented on Linux: V4L2 capture, including UVC and Tegra, RealSense D455 sources and
  the Player One Saturn-C SQR.
- Planned on macOS: UVC capture through AVFoundation.
- USB3 Vision on Linux: the usbfs layer (phase A), control (phase B) and packed format
  processing (phase D) are merged. Streaming (phase C) is next, then hardware validation.
- Implemented bridge: `kickcam_bridge` serves cameras of any transport as GigE Vision devices,
  on top of `gev::Server` and `gev::Sender`.
- GenApi subset: feature lookup, access checks and register I/O. Unknown node types fail to
  load. Chunk and event ports are recognised and unavailable.
- Caller-owned buffers with per-frame status, block id, device and host timestamps.
- CPU processing: Bayer and YUV 4:2:2 to RGB8 or BGR8, plus Bayer statistics. The optional
  Linux Vulkan backend converts Bayer only, and always at proper quality.
- Tools: `kickcam_dump` lists devices and dumps features. `kickcam_viewer` displays a stream
  and counts frames and gaps in block ids. Planned: `kickcam_grab`, a headless tool that streams
  from one or several cameras and reports the frame rate, block-id gaps, frame statuses and
  errors, for benches and soak runs.
- Tests: a GigE Vision device on loopback, a fake V4L2 backend, RealSense extension unit and
  hardware monitor fakes, and a fake Player One USB device. The USB3 Vision fake is part of
  phases B and C.
- Python wheel: the nanobind module exposes only `__version__`. Planned: list devices, open
  one, read and write its features, grab frames into NumPy arrays, and raise camera errors as
  exceptions.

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
    app[Application] --> nm[genapi::NodeMap]
    app --> streams[kickcam::Stream]
    nm --> port[[genapi::Port]]
    port --> gev[gev::Device]
    port --> uvc[uvc::Device]
    port --> rs[realsense::Device]
    port --> po[playerone::Device]
    streams --> udp[UDP sockets]
    streams --> v4l2[Linux V4L2]
    streams --> usb[Linux usbfs]
    gev --> udp
    uvc --> v4l2
    rs --> v4l2
    po --> usb
```

- `kickcam::genapi` parses XML into a node map over an abstract `Port`. It has no transport
  dependency. Unit tests use synthetic XML and a memory port.
- `kickcam::gev` implements discovery, control, heartbeat and streaming over UDP. The loopback
  tests exercise the same socket code. The library also provides `gev::Server` and `gev::Sender`.
- `kickcam::uvc` maps V4L2 controls and formats to features. `kickcam::realsense` uses that
  capture path and adds D455 controls, calibration and metadata.
- `kickcam::playerone` maps the Saturn-C SQR's controls to virtual registers and streams over
  Linux usbfs.
- `kickcam::processing` converts Bayer, RGB, YUV 4:2:2 and JPEG frames to RGB8, BGR8 or Y'CbCr
  (4:2:2, or NV12 for video encoders; JPEG on the CPU with the `jpeg` option, Linux), and provides pixel format handling, statistics and `step`,
  one step of an exposure or white balance control at the caller's rate. `kickcam/Control.h`
  applies a step to `ExposureTime` and to `BalanceRatio` (or the vendor `RGain`, `GGain`,
  `BGain`). Applications can divide CPU conversion into row ranges. The optional Vulkan backend loads
  the Vulkan loader at run time. CI exercises it on Linux with lavapipe.

`DeviceInfo`, `Frame`, `Device` and `Stream` live in `kickcam`. Transport-specific addresses
belong to each discovery record. A device provides a register port and XML. Applications queue
buffers on a stream, wait for frames and close the stream. They drive acquisition and periodic
work, such as the GigE Vision heartbeat, from their own loop.

The camera classes use `BasicCamera` to open a device, read its XML and parse its features.
The `kickcam::camera` concept requires access to the device and node map. Applications can
also use the low layer directly.

### Errors

- Device I/O, streaming and feature access return `result<T>`, an alias for
  `std::expected<T, std::error_code>`. Camera conditions use the `kickcam` error category.
  Socket errors keep their system codes.
- XML parsing returns `result<NodeMap, std::string>`. Unsupported node diagnostics identify
  the node and construct. Camera open returns `result<BasicCamera, Error>` and puts the parser
  diagnostic in `Error::detail` with code `invalid_xml`.
- No exceptions. Misuse, such as queuing more buffers than a stream takes, asserts.
- A typed lookup with no matching name and type returns `nullptr`. Queuing buffers on an open
  stream before `AcquisitionStart` is normal. V4L2 and Player One keep buffers queued across
  stop and start.

### API sketch

```cpp
namespace kickcam
{
    class Device : public genapi::Port
    {
    public:
        virtual result<std::string> xml() = 0;
    };

    struct Readiness { std::span<pollfd const> fds; steady_clock::time_point due; };
    result<void> wait_any(std::span<Readiness const> set, std::span<bool> ready, steady_clock::time_point deadline);

    class Stream
    {
    public:
        virtual void queue(std::span<uint8_t> buffer) = 0;        // caller-owned, comes back in a Frame
        virtual result<Frame> wait(nanoseconds timeout) = 0;      // frames in the order the device sent them
        virtual result<void> close() = 0;
        friend Readiness readiness(Stream const& stream);         // found by ADL, as for gev::Device and gev::Server
    };

    template<std::derived_from<Device> D>
    class BasicCamera                                             // the low layer's usual sequence, written once
    {
    public:
        static result<BasicCamera, Error> open(auto&&... args);   // D::open(args...), read the XML, parse it
        static result<BasicCamera, Error> parse(std::unique_ptr<D> device, std::string const& xml);
        D& device();
        genapi::NodeMap& features();
    };
}

namespace kickcam::gev
{
    struct Discovered { DeviceInfo info; MacAddress mac; Endpoint control; Ipv4 netmask; Ipv4 gateway; };

    result<std::vector<Discovered>> discover(milliseconds timeout);   // broadcast discovery
    result<Discovered> discover(Endpoint device, milliseconds timeout);

    class Device : public kickcam::Device                         // READREG / WRITEREG / READMEM / WRITEMEM
    {
    public:
        static result<std::unique_ptr<Device>> open(Endpoint endpoint, ControlOptions options = {});
        virtual result<void> take_control(bool exclusive) = 0;
        virtual result<void> release_control() = 0;
        virtual result<void> heartbeat() = 0;                  // called from the caller's loop
        virtual bool has_control() const = 0;
    };

    using Camera = BasicCamera<Device>;                           // open(endpoint, options), then the XML's schema

    class Stream : public kickcam::Stream                         // stream channel 0
    {
    public:
        static result<std::unique_ptr<Stream>> open(Device& device, StreamOptions options = {});   // device under control
        virtual result<uint16_t> negotiate_packet_size(uint16_t max) = 0;    // test packets, before acquisition
        virtual StreamStatistics statistics() const = 0;
    };

    class Server                                                  // software GigE Vision device
    {
    public:
        static result<std::unique_ptr<Server>> open(ServerOptions options, genapi::Port& device_space);
        virtual result<void> poll(steady_clock::time_point deadline) = 0;     // called from the caller's loop
        virtual Sender& sender() = 0;                             // GVSP, with PACKETRESEND from a history
    };
}

namespace kickcam
{
    result<std::string> read_xml(genapi::Port& port, std::string_view url);   // Local:, File:, unzipped
}

namespace kickcam::genapi
{
    class NodeMap
    {
    public:
        static result<NodeMap, std::string> parse(std::string_view xml, Port& port);
        template<typename T = Node> T* get(std::string_view name) const;   // Integer, Float, ...; nullptr if name or type does not match
    };
}
```

`Frame` holds the queued span, payload size, status, block id, pixel format, dimensions, offsets
and padding. The device timestamp is in nanoseconds when available. Player One leaves it at zero.
The host timestamp uses the steady clock.

## Dependencies

| Dependency | Used for |
|---|---|
| tinyxml2, zlib | XML parsing and extraction of the first file in a ZIP archive |
| GoogleTest and gmock | unit and integration tests |
| argparse | dump and viewer command lines |
| Dear ImGui, GLFW, OpenGL | viewer |
| libjpeg-turbo | JPEG decoding in the Linux viewer |
| Vulkan headers, glslang | optional Linux Vulkan backend |
| nanobind, scikit-build-core | Python wheel |

The library links only tinyxml2 and zlib, both under the zlib license. Conan supplies them and
the optional test, tool and shader packages. The viewer fetches GLFW when the system lacks it.
V4L2 and usbfs use Linux kernel interfaces.

## References

- GigE Vision and USB3 Vision standards (A3).
- GenCP, GenApi and SFNC standards (EMVA).
- aravis for camera behaviour and quirks. Its code is LGPL. KickCam is CeCILL-C.

## Phases

### 0. Skeleton (done)

C++23, Conan and CMake wrappers, a Conan package, a git-derived version header, Python wheel,
Linux and macOS CI tests, an aarch64 cross-build and the CeCILL-C license.

```
KickCam/
  include/kickcam/{genapi,gev,playerone,processing,realsense,uvc}
  src/{genapi,gev,playerone,processing,realsense,usb,uvc}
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

- Values and navigation: integers, floats, booleans, commands, strings, enumerations,
  categories and ports.
- Registers: `IntReg`, `MaskedIntReg`, `FloatReg`, `StringReg`, `Register`, `StructReg`
  and `StructEntry`, with byte order, signedness and indexed addresses where applicable.
- Computed nodes: SwissKnives and converters, integer and floating point. Formulas support
  arithmetic, bitwise operations, comparisons, conditionals and functions.
- Indirection includes `pValue`, bounds and increments, selector indices and availability,
  implementation and lock conditions, indexed values and `pValueCopy`. The loader checks for
  cycles in value dependencies, and bounds formula nesting and the depth of a read's chain of
  references.
- Register-backed values use the port. Literals and in-memory values need no device read.
  Register values are uncached. The parser ignores selected annotations such as `ToolTip`,
  `pSelected` and `pInvalidator`. Registers on chunk- or event-bound ports are unavailable.

### 2. GigE Vision control (done)

- Broadcast discovery on non-loopback IPv4 interfaces that are up, running and broadcast-capable.
  Unicast discovery queries a known endpoint.
- GVCP register and memory commands, retries, pending acknowledgements, control privilege and
  heartbeat. The shared `gencp::status_error` maps device error statuses.
- XML from the first working URL register. `Local:` reads a file from device memory and `File:`
  reads a host file. A `.zip` suffix selects decompression. `http:` returns `not_implemented`.
  If both URLs fail, the device returns the first error.
- The loopback fake supports fault injection. Tests set up the XML bytes and URLs they need.
  `kickcam_dump` follows category links from `Root` and reads reachable, readable features.

### 3. GigE Vision streaming (done)

- Channel 0 setup, packet size negotiation, GVSP leader, payload and trailer parsing, 16-bit
  and extended 64-bit block ids, reordering and packet resend.
- JPEG payload (GigE Vision 2.2 section 25.7) both ways: the sender sends `JPEG` frames with
  extended ids and an EnumCS colour space from the component count; the receiver takes the
  geometry from the frame header and the size up to EOI when the last packet may be padded.
- The receiver polls a UDP socket and takes one datagram per `recvmsg`. It copies payload bytes
  into position in the queued buffer. Receive does not allocate. Queuing a larger buffer or
  growing the queue can allocate.
- Loopback tests inject packet loss, reordering and duplicates. The viewer reports frame rate,
  frame status and gaps in block ids.

### 4. V4L2 and other Linux cameras (implemented)

- V4L2 discovery lists capture nodes. Each source generates XML from its controls, formats and
  frame sizes. The Tegra path maps exposure, gain and high-aligned Bayer samples.
- Capture uses user-pointer buffers or copies from driver MMAP buffers. MJPEG stays compressed.
  Tests exercise the controls and streaming without a camera.
- RealSense D455 depth, infrared and colour use V4L2. The backend adds device-specific controls,
  calibration and frame metadata. Player One Saturn-C SQR uses usbfs. Transfers fill the middle
  of the caller buffer directly and the stream copies the head and tail payload bytes into place.
- The Touptek Altair 178C3 (IMX178) uses usbfs: raw Bayer 8 and 16 bits, full or 2x2 binned, on
  virtual registers. The stream never cancels transfers while the camera sends, and re-plans them
  after a lost or stray frame. AcquisitionStart and AcquisitionStop send their first requests and
  return; `wait()` sends the rest after the pauses the camera wants, as their readiness falls due.
- Planned: UVC capture on macOS through AVFoundation.

### 5. USB3 Vision control (done)

- Phase A (merged): the Linux usbfs layer supports synchronous bulk transfers, endpoint halt
  clearing and multi-interface claims with cleanup on failure. `usbfs_limit()` reads the shared
  transfer memory budget. GenCP error codes 0x8001 through 0x8007 have a shared mapping.
- Phase B (merged): discovery of the USB3 Vision interfaces and GenCP control over usbfs. The
  device XML is read at the address and size in its GenCP manifest entry, plain or zipped. A fake
  USB device tests pending acknowledgements, transfer limits and faults. `kickcam_dump` lists and
  dumps USB3 Vision cameras.

### 6. USB3 Vision streaming (in progress)

- Phase C (implemented): `u3v::Stream` programs SIRM once at open from the required payload,
  leader and trailer sizes, the endpoint's maximum packet size and the in-flight budget (two
  frames by default, at most half of `usbfs_memory_mb`), and selects the standard payload mode.
  Payload transfers land in the caller's buffer; the leader, the trailer and a final transfer the
  buffer cannot hold use internal buffers. Leader and trailer checks give the frame fields and
  status. A stream out of step or stalled recovers inside `wait()`, and an unplug gives
  `device_lost`. A fake device streams blocks and injects faults. The viewer lists and streams
  USB3 Vision cameras.
- Phase D (merged): processing decodes PFNC Mono10p/12p/14p and the four Bayer patterns in
  10p and 12p, on the CPU and in the Vulkan shader. Legacy GigE Vision Bayer 12Packed keeps its
  own bit order. CPU conversion takes YUYV and UYVY in limited or full range; `YCbCr422_8` is
  full-range YUYV. The viewer widens packed mono samples before upload.
- Phase E (planned): validate control, streaming, formats and recovery on hardware (Basler
  daA1920-160uc): alignment, transfer sizes and rates, host stalls, unplug and DeviceReset.
  Phase F (after v1): events and chunks. Consider stacked commands if setup needs them.

### 7. Bridge (implemented)

- `gev::Server` handles GVCP discovery, bootstrap registers, control privilege and heartbeat.
  The caller supplies the XML URLs. The server forwards addresses at and above 0xA000 to the
  caller's port unchanged.
- `gev::Sender` sends image and JPEG frames and retains a configurable history for packet resend.
  The `gev_server` example serves its own XML and generated Mono8 frames. The fault-injection
  fake uses the server on a test-owned thread.
- `gev::Bridge` serves a UVC, RealSense or Player One camera behind one non-blocking `step()`:
  its XML with the GigE Vision transport features added (`gev::serve_xml`) at 0x0001_0000, its
  registers from 0x1000_0000 unchanged, its frames through the sender. It grows its buffers at
  AcquisitionStart when PayloadSize grew, and stops and unlocks the source when the client loses
  control.
- The sender sends a frame incrementally, paced at a byte rate (GevSCPD overrides it), with
  socket priority and DSCP on the stream socket.
- `kickcam_bridge` serves several cameras from one thread, each on its own address, and reopens
  a lost or missing camera once per second.
- The `gev_receive` example receives several cameras in one `wait_any` loop, with resend off by
  default, and times the JPEG decode.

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

V4L2, including Tegra, RealSense D455 and Player One Saturn-C SQR already use the common node
map and frame model. Future candidates include other MIPI camera stacks such as libcamera or
Argus.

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
