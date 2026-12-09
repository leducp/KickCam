# GigE Vision cameras

Start a GigE Vision camera through [`AnyCamera`](any-camera.md) with a `gev:`
spec. For direct control, open `gev::Device::open(found.control)`, step
`gev::Camera::opening(std::move(device))` and open the typed stream with
`gev::Stream::open(device)`. This page covers what is specific to GigE Vision.

## Find a reachable camera

`gev::discover(1s)` broadcasts on active IPv4 interfaces that support broadcast,
excluding loopback. A reply can arrive from outside the host subnet. Control
still needs a route to the camera. For a link-local camera, for example, give
the camera-facing interface an address on 169.254.0.0/16, or name the
interface in the spec: `gev:169.254.181.223%eth1`. Allow UDP replies and, on
macOS, grant the application Local Network access.

For a known address, including loopback, use `gev::discover(endpoint, timeout)`.
The usual GVCP port is 3956. Broadcast discovery only reaches that port: name a
device on another port with its port, `gev:127.0.0.1:4000`, which
`gev::to_endpoint` reads as `<IPv4>[:<port>][%<interface>]`. Open the `control` endpoint from the reply to retain
the interface on which it arrived.

## XML and register access

The camera opening reads the XML one chunk per step, returning `Errc::again`
in between, and sets the register access rules for its schema version. The
device tries the URL registers in order. `Local:` reads camera memory, `File:`
reads a host file and a `.zip` name selects decompression. HTTP returns
`Errc::not_implemented`. If you parse the map yourself from `device.xml()`, call
`set_schema_version(map.schema_version())` before feature access. With schemas
before 1.1, four-byte device registers use big-endian register commands. A
feature outside the `Root` category tree can still be found by name.

## Control, packet size and heartbeat

`AnyCamera` takes nonexclusive control at open and does the rest at start and
stop. With a typed device:

- Call `device.take_control(false)` before writing registers or opening a
  stream. Pass `true` for exclusive access, which also restricts other readers.
- Before acquisition, `stream.negotiate_packet_size(max)` tests what reaches
  this host. It returns `Errc::again` after each register access or test-packet
  check: call it again when its descriptor or timer is ready, with the same
  maximum. The route MTU is a useful upper bound. If even 576 bytes fails, the
  probe restores the previous size and returns `Errc::timeout`. Negotiate
  before setting `TLParamsLocked`.
- Call `device.heartbeat()` when `readiness(device)` is due. The interval is
  one third of the heartbeat timeout. Other successful control traffic can put
  it off. A camera that hears nothing can drop control and stop streaming.
- Closing the stream alone leaves `AcquisitionStop`, the parameter unlock and
  the control release to the caller.

The library enables packet resend by default when the device supports it.
`StreamOptions::frame_timeout` defaults to 100 ms. A newer complete frame may
wait behind an older one during recovery. [`kickcam_receive`](../TOOLS.md#kickcam_receive)
uses different settings for measuring live traffic.

## When the camera stops answering

Control requests default to 200 ms per answer and three retries. A pending
acknowledgement can extend the wait. The default `pending_limit` is 5 s. Under
control, ordinary commands also honour the device's pending timeout. A
heartbeat can report `access_denied` if control was lost. `has_control()`
tracks the client's view of the privilege. If your application decides the
device is gone, [abandon it](any-camera.md#abandon-a-lost-device) before teardown. See
the [bridge guide](bridge.md) for a client reconnecting to a served camera.
