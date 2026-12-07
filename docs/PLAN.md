# KickCam plan

KickCam is a lean C++ library to configure and stream from GenICam cameras. It reads the camera's
GenICam XML to find its features, like aravis does, but with no glib and frames written straight
into buffers the caller owns.

The goal is every camera behind one model: the GenICam transports (GigE Vision, USB3 Vision, and
the frame grabber standards CoaXPress and Camera Link through GenTL), and the cameras outside
GenICam, starting with UVC. We get there one transport at a time. The first milestone, v1, is GigE
Vision, UVC and USB3 Vision with a GenApi subset, plus a bridge that serves any of them to another
board. Transports land in the order the hardware allows: GigE Vision and UVC cameras are on the
bench today.

KickCam is a camera framework of its own. One of its users is sentry's camera HAL, to replace
`AravisCamera` on marvin_f90c (Hikrobot MV-CB060 ego camera, two MV-CB013 wrist cameras, on a
Jetson).

## Scope

### In v1

- GigE Vision devices: discovery, control (GVCP), streaming (GVSP).
- UVC cameras: V4L2 on Linux, AVFoundation on macOS, behind a generated SFNC XML.
- USB3 Vision devices: discovery, control (GenCP), streaming.
- A bridge: `kickcam_bridge` serves a camera of any transport as a GigE Vision device, so a board
  can consume a camera plugged into another one.
- A GenApi subset: enough node types to read and write any standard feature on the cameras we
  run. An XML that uses a node type outside the subset fails to load, with the node type and name
  in the error.
- Caller-owned frame buffers, per-frame status, block id, device timestamp, host timestamp.
- Frame processing: Bayer to RGB8 and statistics on the CPU, and the same conversion on a Vulkan
  compute shader (Linux, work in progress), byte for byte the CPU's.
- Two command-line tools: `kickcam_dump` (list devices, dump features) and `kickcam_grab`
  (stream, report fps, drops and errors).
- A fake device per transport for tests, with fault injection: GigE Vision on loopback UDP, USB3
  Vision below the `Transport` interface, UVC as a table of controls.
- A Python wheel (nanobind), built with uv locally and cibuildwheel in CI. Its API (list devices,
  read features, grab into numpy) is scoped after phase 3.
- Linux (x86_64, aarch64) and macOS.

### After v1

In this order (see Roadmap after v1):

1. GigE Vision beyond v1: multicast, PTP timestamps, action commands, faster socket paths.
2. Full GenApi: caching, invalidators, polling, every node type.
3. Chunk data and events, on every transport.
4. A GenTL consumer, for CoaXPress and Camera Link cameras behind a frame grabber.
5. More backends beyond GenICam: MIPI cameras (V4L2, libcamera or Argus), RealSense.

### Not planned

- A GenTL producer (a `.cti` that exposes KickCam to third-party software).
- Windows for USB3 Vision: libusb needs the WinUSB driver bound to each camera by hand. GigE
  Vision only needs sockets, so Windows can come with it.
- Claiming GenICam compliance before full GenApi. The name GenICam is an EMVA trademark; until
  then the README says "reads GenICam XML", nothing more.

## Architecture

```mermaid
flowchart TD
    app[sentry HAL: KickCamCamera] --> nm[genapi::NodeMap]
    app --> gst[gev::Stream]
    app --> ust[u3v::Stream]
    app --> vst[uvc::Stream]
    nm -->|read/write at address| port[[Port interface]]
    port -.implemented by.-> gctl[gev::Device: GVCP control]
    port -.implemented by.-> uctl[u3v::Device: GenCP control]
    port -.implemented by.-> vport[uvc::Device: virtual registers over controls]
    port -.implemented by.-> mock[test MemoryPort]
    vport --> v4l2[V4L2 or AVFoundation]
    vst --> v4l2
    gctl --> udp[UDP sockets]
    gst --> udp
    udp -.loopback.-> gfake[test FakeDevice]
    uctl --> tr[[u3v::Transport interface]]
    ust --> tr
    tr -.implemented by.-> usb[libusb transport]
    tr -.implemented by.-> ufake[test FakeDevice]
```

One library, `kickcam`, in five parts:

- `kickcam::genapi` (`include/kickcam/genapi`, `src/genapi`): XML to node map over an abstract
  `Port`. No transport code. Tested with a memory port against XML files.
- `kickcam::gev` (`include/kickcam/gev`, `src/gev`): GigE Vision over plain UDP sockets.
  Discovery, GVCP control (implements `Port`), the control privilege and its heartbeat, the XML
  from the URL register, streaming. Its fake device is a real UDP peer on loopback, so the tests
  run the same socket code as a camera does.
- `kickcam::u3v` (`include/kickcam/u3v`, `src/u3v`): discovery, GenCP control (implements
  `Port`), the XML from the device manifest, streaming. It talks to USB through a small
  `Transport` interface, so the fake device plugs in below it.
- `kickcam::uvc` (`include/kickcam/uvc`, `src/uvc`): UVC cameras through V4L2 on Linux and
  AVFoundation on macOS. It generates an XML with SFNC names from the controls the camera
  reports, and implements a virtual `Port` whose registers map to those controls.
- `kickcam::processing` (`include/kickcam/processing`, `src/processing`): pixel formats and CPU
  conversions of frames: Bayer to RGB8 with colour correction, and statistics for white balance
  and exposure. No transport code. Calls take a range of rows, so the caller spreads a frame over
  its own threads. `VulkanDemosaic` (build option `vulkan`, Linux) runs the same conversion as a
  compute shader behind the same `Converter` interface; the loader is opened at run time, and CI
  runs its tests on lavapipe.

The bridge is a GigE Vision device built on `gev`: a GVCP server whose registers lead to any
camera's `Port`, and a GVSP sender fed by that camera's `Stream`.

`genapi` never includes from a transport.

Rules that keep GigE Vision and GenTL from forcing a rewrite:

- `Frame`, `DeviceInfo` and the buffer model live in `kickcam::`, not in a transport. Every
  transport fills the same `Frame` and takes the same caller-owned buffers. Addresses that only
  one transport has (a MAC and an IP address, a USB path) sit next to `DeviceInfo`, in the
  transport's own discovery record.
- Every transport's `Device` is a `kickcam::Device`: a `genapi::Port` with its `xml()`. Every
  transport's `Stream` is a `kickcam::Stream`: queue a buffer, wait for a frame, close. A consumer
  that needs nothing transport-specific, such as the bridge, takes these.
- Two layers per transport. The low layer keeps every step explicit and reusable (`gev::Device`,
  `genapi::NodeMap`, `gev::Stream`). `kickcam::BasicCamera` writes the usual sequence once for
  every transport: open, read the XML, parse it, wire the two. `gev::Camera`, then `uvc::Camera`
  and `u3v::Camera`, name it over their `Device`. The C++ concept
  `kickcam::camera` (lower case, as the standard names its concepts, so it never collides with a
  transport's `Camera`) states what every `Camera` offers, and grows as the cameras do.
- The library starts no thread: periodic duties such as the GigE Vision heartbeat are calls the
  caller makes from its own loop. Examples and the documentation show that loop.
- `genapi` reads and writes only through `Port`. Every node read goes through one path, so the
  cache that full GenApi needs (GigE register access costs a network round trip) has one place
  to go.
- The XML location is parsed from the GenICam URL form (`Local:<file>;<address>;<length>`),
  which U3V manifests and GigE Vision URL registers share.

### Errors

- Everything that can fail returns `result<T>` (`std::expected<T, std::error_code>`): device I/O,
  feature access, streaming, decoding what the device sends. `std::optional` is only for a value
  absent by nature, never for a failure.
- Camera conditions live in the KickCam error category (`kickcam::Errc`): feature access
  (`not_implemented`, `not_available`, `locked`, `not_readable`, `not_writable`, `out_of_range`,
  `invalid_value`, `division_by_zero`), the device's answers (`timeout`, `invalid_parameter`,
  `invalid_address`, `write_protect`, `bad_alignment`, `access_denied`, `busy`, `device_error`,
  `protocol_error`, `device_lost`) and the XML (`invalid_url`, `invalid_archive`, `invalid_xml`).
  Socket and file errors keep their system error code.
- The frame path never allocates, the error path included.
- Parsing the XML returns `result<NodeMap, std::string>`. The message names the node and
  the construct that failed, since no caller branches on it: the fix is in KickCam. A call that
  parses on the caller's behalf, such as `gev::Camera::open`, returns `kickcam::Error`: the code,
  `invalid_xml` here, and that message as its detail.
- Misuse (a node used as the wrong type, a buffer queued on a stopped stream) is a broken
  contract: it asserts, it does not return an error.
- The Python binding turns errors into exceptions.

### API sketch

```cpp
namespace kickcam
{
    class Device : public genapi::Port
    {
    public:
        virtual result<std::string> xml() = 0;
    };

    class Stream
    {
    public:
        virtual void queue(std::span<uint8_t> buffer) = 0;        // caller-owned, comes back in a Frame
        virtual result<Frame> wait(nanoseconds timeout) = 0;      // frames in the order the device sent them
        virtual result<void> close() = 0;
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

    result<std::vector<Discovered>> discover(milliseconds timeout);   // broadcast, every interface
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

    class Server                                                  // the bridge's GigE Vision device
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
        template<typename T = Node> T* get(std::string_view name) const;   // Integer, Float, ...; nullptr if absent
    };
}
```

`Frame` holds the buffer span, the valid size, a status (complete, missing packets, too large,
aborted), the block id, the pixel format (PFNC, named in `kickcam/PixelFormat.h`), size, offsets and
padding from the leader, the device timestamp in ns (0 without a timestamp counter), and the host
time, on the steady clock, when the stream finished the frame.

## Dependencies

| Dependency | Why | License |
|---|---|---|
| libusb-1.0 | USB access on Linux and macOS | LGPL-2.1, linked dynamically, in the wheels too (auditwheel and delocate bundle the shared library, which users can replace) |
| tinyxml2 | XML parsing, as in KickCAT | zlib |
| zlib | inflate the zipped XML; a short single-entry zip reader sits on top | zlib |
| AVFoundation | UVC cameras on macOS | Apple system framework |
| GoogleTest | unit tests | BSD-3 |
| nanobind, scikit-build-core | Python wheel | BSD-3, Apache-2.0 |

The C++ dependencies come from conan-center.

## References

- GigE Vision and USB3 Vision standards (A3, free after registration).
- GenCP, GenApi and SFNC standards (EMVA, free download).
- aravis sources, to understand behaviour and known camera quirks. Read only: aravis is LGPL,
  KickCam is CeCILL-C, so no code is copied.

## Phases

Each phase ends with its tests green in CI. Phases 2 to 7 have no fixed order: each starts when its
hardware is at hand. Streaming follows control within a transport, and the bridge needs GigE Vision
streaming.

### 0. Skeleton (done)

C++23. Build and tooling copied from kickmsg: `scripts/configure.sh` and `scripts/setup_build.sh`
(Conan + CMake), the Conan recipe in `conan/all`, the version header generated from git, the
Python wheel (scikit-build-core, nanobind, uv), CI on `master` (Linux and macOS tests, aarch64
cross-build, `conan create`, wheels, PyPI release on tag), CeCILL-C license, `AGENTS.md`,
`uncrustify.cfg`.

```
KickCam/
  include/kickcam/{genapi, gev, u3v, uvc}
  src/{genapi, gev, u3v, uvc}
  tests/unit
  tools/{kickcam_dump, kickcam_grab, kickcam_bridge}
  py_bindings/        nanobind module kickcam._native
  python/kickcam/     pure-Python package
  docs/
```

### 1. GenApi subset (done)

Four stacked branches. Until the last one lands, an XML that uses a later construct fails to
parse, with the node and the construct named.

1. `genapi-nodes`: the static library, the error category, `Port`, `NodeMap::parse`, and every
   node that needs no formula.
2. `genapi-formula`: the formula evaluator, on its own.
3. `genapi-swissknife`: `SwissKnife`, `IntSwissKnife`, `Converter`, `IntConverter`, and the
   `IntSwissKnife` inside register addresses.
4. `genapi-selectors`: `pIndex` on registers, indexed values (`pIndex` with `ValueIndexed`),
   `pValueCopy`, `StructReg`, and an XML whose references form a cycle fails to load.

Content:

- `Port` interface: `read(address, span)`, `write(address, span)`.
- Node types:
  - Values: `Integer`, `Float`, `Boolean`, `Command`, `String`, `Enumeration` and `EnumEntry`.
  - Registers: `IntReg`, `MaskedIntReg`, `FloatReg`, `StringReg`, `Register`, `StructReg` and `StructEntry`,
    with `Endianess`, `Sign`, `pAddress` and `pIndex`.
  - Computed: `Converter`, `IntConverter`, `SwissKnife`, `IntSwissKnife`.
  - Navigation: `Category`, `Port`.
- Indirections: `pValue`, `pMin`, `pMax`, `pInc`, `pIsAvailable`, `pIsImplemented`, `pIsLocked`.
  `pSelected` only links a selector to the features it selects, so it is read and ignored.
- Formula evaluator for SwissKnife and Converter: integer and float arithmetic, bitwise and logic
  operators, comparisons, the `?:` operator, the standard functions (`ABS`, `SQRT`, `TRUNC`, ...),
  `PI` and `E`.
- No cache: every read goes to the port. Feature access happens at setup, not per frame.
- Tests: formula evaluator on its own; node maps from small synthetic XMLs over a mock port,
  one per node type and indirection.

### 2. GigE Vision control (1-2 weeks)

Three stacked branches:

1. `gev-control`: discovery, GVCP, the control privilege and its heartbeat, the fake device.
2. `gev-xml`: the XML from the URL register, unzipped.
3. `kickcam-dump`: `kickcam_dump` lists the cameras and reads every feature of one.

Content:

- `DeviceInfo` in `kickcam::` (vendor, model, serial, version, user name). The GigE Vision
  discovery record adds the MAC address, the IP configuration and the control endpoint.
- Discovery: a broadcast on every IPv4 interface, and a unicast request to a known address. The
  device may answer by broadcast, so a camera whose address lies outside the host's subnet is
  still found.
- GVCP: `READREG` / `WRITEREG` / `READMEM` / `WRITEMEM` with request ids, retries, `PENDING_ACK`,
  answers with a stale request id dropped, device status codes in the KickCam error category.
  Implements `Port`.
- Control privilege (CCP, exclusive or not) and the heartbeat that keeps it.
- XML from the first URL register, then the second: `Local:` on the device, zipped or not, and
  `File:` on the host. `http:` when a camera needs it.
- `FakeDevice` on loopback UDP: bootstrap registers, CCP and heartbeat expiry, a zipped XML.
  Fault injection: lost commands and answers, duplicated answers, `PENDING_ACK`, wrong request
  ids, delays, error statuses.
- `kickcam_dump` works on the real camera.

### 3. GigE Vision streaming (1-2 weeks)

- Stream channel setup: destination, packet size and the packet size test for jumbo frames.
- GVSP: leader, payload and trailer packets, 16-bit and extended 64-bit block ids, out-of-order
  packets, packet resend requests.
- `Frame` and the caller-owned buffers in `kickcam::`.
- Socket path: large receive buffers and `recvmmsg`.
- `FakeDevice` streams frames with packet loss, reordering and duplicates injected.
- `kickcam_grab` streams from one or several cameras and reports fps, drops and errors.

### 4. UVC cameras (2-3 weeks)

- Discovery: V4L2 capture devices (`VIDIOC_QUERYCAP`) on Linux, `AVCaptureDevice` on macOS.
  `DeviceInfo` from the device name, bus and serial when the camera reports one.
- Features: an SFNC XML generated from the controls, formats and frame sizes the camera reports
  (`ExposureTime`, `Gain`, `Width`, `Height`, `PixelFormat`, `AcquisitionFrameRate`, ...),
  served through a virtual `Port` whose registers map to those controls.
  `BalanceWhiteAuto` Off hands over to the custom `WhiteBalanceTemperature` or component
  controls: UVC has no colour ratio with a known unity, so no `BalanceRatio`.
- Streaming into the caller's buffers: V4L2 user-pointer buffers, `AVCaptureVideoDataOutput`.
  MJPEG passes through as a compressed pixel format.
- The common `kickcam::Device` and `kickcam::Stream` interfaces, extracted from GigE Vision and
  UVC.
- Tests: the XML generation and the virtual `Port` against a table of controls, without a camera.
- `kickcam_dump` and `kickcam_grab` work on a UVC webcam.

### 5. Fake device and U3V control (1 week)

- `Transport` interface: synchronous bulk out/in for control, asynchronous bulk in for the stream.
- `FakeDevice`: a register map, GenCP over the fake control endpoint, the manifest and a zipped
  XML. Fault injection: `PENDING_ACK`, wrong request id, short answers, timeouts.
- libusb transport: find U3V devices (interface class 0xEF, subclass 0x05; protocol 0 control,
  2 streaming), claim the interfaces, clear halts on open.
- GenCP: `READMEM` / `WRITEMEM` with request ids, `PENDING_ACK`, transfers split to the size
  limits read from SBRM.
- ABRM and SBRM: identity, serial, manifest table, timestamp increment.
- `kickcam_dump` works on the real cameras.

### 6. U3V streaming (1-2 weeks)

- Program SIRM from the payload size, leader and trailer sizes and the endpoint's max packet
  size: payload transfer size and count, final transfer 1 and 2.
- Keep the caller's buffers queued as libusb asynchronous transfers. Parse the leader (`U3VL`)
  and trailer (`U3VT`). Report a frame as incomplete or too large rather than dropping it
  silently.
- Recovery: resync on a leader or trailer out of order, clear halt after a stall, report an
  unplug as an error from `wait`.
- `FakeDevice` streams frames with injected faults: short transfer, missing trailer, oversized
  payload, stall.
- `kickcam_grab` streams from U3V cameras too.

### 7. Bridge (2-3 weeks)

- `kickcam_bridge` serves a camera of any transport as a GigE Vision device, for a consumer on
  another board. The consumer is any GigE Vision client: `gev`, aravis, a vendor viewer.
- GVCP server: discovery, bootstrap registers, CCP and heartbeat, the URL register serving the
  camera's XML. Other register reads and writes go to the camera's `Port`.
- The camera's XML is rewritten to move its registers into a window outside the GigE Vision
  bootstrap block. A GigE Vision camera passes through almost unchanged.
- GVSP sender: frames cut into packets straight from the frame buffer, packet resend. JPEG
  payloads pass through compressed.
- The GVCP server is library code. The fake GigE Vision device becomes that server over a memory
  register map, with its faults and counters driven through GVCP test registers in the
  device-specific space: tests then share no state with it, and it also runs as a standalone
  process.
- Tests: the bridge serving a fake device, consumed by `gev::Device` and `gev::Stream` over
  loopback.

### 8. Bench validation (1 week, overlaps phase 9)

- XML check: load the XML of every camera we have (Hikrobot MV-CB060 and MV-CB013, the GigE
  Vision camera on the bench, a UVC webcam, plus any other vendor at hand) and read every feature
  without error.
- marvin_f90c rig: ego at 3072x2048 and two wrists at 30 fps, running for 24 h, no lost frames
  under steady load.
- Unplug and replug while streaming: the stream reports the error, and reopening works.

### 9. sentry integration (1 week)

- `KickCamCamera` in sentry-core's camera HAL, replacing `AravisCamera` with the same config
  keys.
- Frames written directly into the outgoing buffers, which removes the `memcpy` in today's grab
  path.
- Once marvin_f90c runs on KickCam, delete `AravisCamera` and the aravis dependency.

Total: 11 to 16 weeks for one person.

## Roadmap after v1

Rough sizes, one person, to be refined when v1 is done.

### 10. GigE Vision beyond v1

- ForceIP, to move a camera into the host's subnet until its next power cycle.
- Multicast streams.
- `TPACKET_V3` or AF_XDP only if a 10 GigE camera needs it, reusing what KickCAT learned on raw
  sockets.
- PTP device timestamps and action commands, to trigger several cameras at the same instant.

### 11. Full GenApi (1-2 months)

- Every node type of the standard, caching modes, invalidators, polling, access modes.
- Checked against the private XML collection from every vendor we can get.
- From here the README may claim GenICam compliance.

### 12. Chunk data and events

- Chunk data parsed from the U3V trailer and the GVSP trailer, exposed through the node map like
  any feature.
- Events from the U3V event endpoint and the GigE Vision message channel.

### 13. GenTL consumer (2-3 weeks)

- Load a vendor's GenTL producer (`.cti`) and drive its interfaces, devices and data streams,
  for CoaXPress and Camera Link cameras behind a frame grabber.
- The producer supplies the `Port` and the stream, so `genapi` and `Frame` do not change.

### 14. Beyond GenICam

GenICam is the model every backend maps into, not one backend among others. Its standard feature
names (SFNC) already cover multi-source, 3D and depth cameras (GenDC), so one API (`NodeMap`,
`Stream`, `Frame`) serves every camera, with no lowest-common-denominator layer.

- A non-GenICam backend generates its XML with SFNC names, and implements a virtual `Port` whose
  registers map to its own controls, as the UVC module does in v1.
- Its stream fills the same `Frame` and takes the same caller-owned buffers.
- Next candidates: MIPI cameras (V4L2, libcamera or Argus), RealSense.

## Risks

- **Stream sizing.** Wrong SIRM transfer sizes fail on some cameras and hosts only. Check them on
  the Jetson early, in phase 6, not at the end.
- **usbfs memory.** Linux limits the memory of in-flight USB transfers (`usbfs_memory_mb`, 16 MB
  by default). Three cameras with four 6 MB buffers each go over it. The robot image must raise
  it; `kickcam_grab` prints a clear error when the limit is hit.
- **Vendor XML licensing.** Vendor XMLs may be copyrighted, so they stay out of this public repo.
  Tests use synthetic XMLs that reproduce the patterns found in real files. The full check against
  real XMLs runs locally or from a private location.
- **GenApi long tail.** A new camera may use a node type or construct outside the subset. The
  loader fails loudly, and the fix is to add that construct with a test. Full GenApi (phase 11)
  ends this risk only as far as the XML collection reaches.
- **GigE Vision packet rates.** A 10 GigE camera sends about a million packets per second. Plain
  sockets may not keep up on a Jetson; the socket path is measured first, in phase 3.
- **Cameras outside the host's subnet.** A camera that falls back to a link-local address answers
  discovery by broadcast, but sends unicast answers to a MAC it cannot resolve. Control then needs
  a link-local address on the host interface, or ForceIP (after v1).

## Open questions

- Where the private collection of vendor XMLs lives.
