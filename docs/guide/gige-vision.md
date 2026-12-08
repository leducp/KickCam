# GigE Vision cameras

This page walks through using a GigE Vision camera with KickCam: the network, finding the camera,
opening it, reading and writing its features, and keeping control of it.

## Network

A camera answers GVCP discovery and control commands on UDP port 3956. Control needs a route
to the camera's IPv4 address.

- On a shared subnet, use broadcast discovery.
- A camera with a link-local address can answer discovery by broadcast even when the host is on
  another subnet. For control, give the host interface a reachable address, for example
  `ip addr add 169.254.1.1/16 dev <interface>` for a camera on 169.254.x.x, or the equivalent
  NetworkManager setting.
- For a camera behind a router, use unicast discovery with `gev::discover(endpoint, timeout)`.

Allow the camera's UDP answers through the firewall. On macOS, the application needs the Local
Network permission (System Settings, Privacy & Security, Local Network): without it, every send
to the camera's network fails with "No route to host".

## Finding cameras

```cpp
auto devices = gev::discover(1s);
```

Discovery broadcasts on non-loopback IPv4 interfaces that are up, running and broadcast-capable.
Each `gev::Discovered` holds a transport-neutral `DeviceInfo` (vendor, model, serial, version,
user-defined name), the camera's MAC address, netmask and gateway, and `control`: the endpoint to
open, with the host interface the answer arrived on. Cameras may wait up to one second before
answering, so a shorter timeout can miss some.

## Opening a camera

Given a discovery record `found`, `gev::Camera::open` opens the device and parses its XML.
The snippets below assume each operation succeeds and the named features are present.

```cpp
auto camera = gev::Camera::open(found.control);
genapi::NodeMap& features = camera->features();
gev::Device& control = camera->device();
```

On failure, the result holds a `kickcam::Error`. A parse error has code `Errc::invalid_xml`
and the parser diagnostic in `detail`. An unsupported node diagnostic names the node and construct.

Use the low layer to get the XML itself:

```cpp
auto device = gev::Device::open(found.control);
auto xml = (*device)->xml();
auto map = genapi::NodeMap::parse(*xml, **device);
(*device)->set_schema_version(map->schema_version());
```

The device tries the second URL if the first fails. `Local:` reads camera memory and `File:`
reads a host file. A `.zip` name selects decompression. An `http:` URL returns
`Errc::not_implemented`.

Four-byte bootstrap registers always use READREG and WRITEREG. Before schema 1.1,
four-byte device registers use those commands too, with big-endian values. Other accesses
use READMEM and WRITEMEM. On a device without WRITEMEM, writes use four-byte WRITEREG commands.
`gev::Camera::open` sets the schema version before feature access.

## Features

Look up features by name and type. Take control before writing a camera register.

```cpp
auto* width = features.get<genapi::Integer>("Width");     // nullptr when no Integer has that name
auto value = width->get();                                 // kickcam::result<int64_t>
auto done = width->set(640);                               // fails if outside the allowed range or off the increment grid
auto format = features.get<genapi::Enumeration>("PixelFormat")->get();   // the entry's name
```

The interfaces are `Integer`, `Float`, `Boolean`, `Enumeration`, `String`, `Request`, `Register`
and `Category`. `access()` tells whether a feature is implemented, available, readable or writable
right now. `kickcam_dump` follows category links from `Root` and reads the features it can reach
whose access mode allows it. A named node can exist outside that tree.

## Control and heartbeat

Writing device registers needs control. Other applications can read unless the controller has
exclusive access:

```cpp
auto& device = camera->device();
auto taken = device.take_control(false);   // true requests exclusive control
if (taken)
{
    while (running)
    {
        if (not device.heartbeat())
        {
            break;
        }
        // the application's work
    }
    auto released = device.release_control();   // also done when the device is destroyed
}
```

The camera drops control and stops streaming when the heartbeat timeout expires. Call
`heartbeat()` at least once per third of the camera's `GevHeartbeatTimeout` (3 s by default).
Calling it more often costs nothing: it reads the privilege register only once that interval
has elapsed since the device's last answer. When it detects lost control, it returns
`Errc::access_denied` and `has_control()` becomes false. The privilege register is device-wide,
so another application's non-exclusive takeover after a timeout can go undetected.

## Several objects in one thread

Streams, `gev::Device` and `gev::Server` tell through `readiness(object)`, found by
argument-dependent lookup, when they have work: file descriptors to poll and a due time.
`kickcam::wait_any()` takes the readiness of each and waits until one of them has work, then
marks each that has; the caller steps those: `wait(0ns)` until `Errc::timeout` for a stream,
`heartbeat()` for a device, `poll(steady_clock::now())` for a server, `step()` for a server's
sender. It takes up to 32
descriptors in all. A foreign descriptor or a timer of the caller's own goes in as a
`kickcam::Readiness` written by hand:

```cpp
std::array const set{readiness(*server), readiness(*stream)};
std::array<bool, 2> ready{};
auto waited = kickcam::wait_any(set, ready, steady_clock::now() + 100ms);
```

Readiness is queried again after every step. An event loop of the application's own polls the
same descriptors.

A `gev::Server`'s sender paces its packets: `send()` starts a frame with the packets due now and
`step()` sends the others as `readiness(server.sender())` falls due, GevSCPD apart or, while the
client leaves GevSCPD at 0, each one its bytes on the wire at `ServerOptions::pace_rate` (bytes/s)
after the previous one. `ServerOptions::priority`
(SO_PRIORITY, Linux) and `dscp` mark the stream packets, so a `prio` or `mqprio` qdisc can serve
real-time traffic on the same link first.

## Requests while streaming

`camera->requests()` is a per-camera queue of feature accesses, stepped from the same loop as the
stream. A `kickcam::Request` is caller-owned, typically one member per controlled feature, and is
destroyed before the camera. Submitting a request again while it waits updates it in place: it keeps
its place and takes the new value and deadline, so the camera never trails the caller by more than one
value per feature. `step()` runs at most one request, the head, and blocks for its register
transactions; it never sleeps. A device that answers `Errc::busy` keeps the request queued and holds
the ones behind it, until the device's `ready_at()` or, when the device gives none (GigE Vision BUSY),
the request's `retry_after()`. A request whose deadline comes while it waits ends as `timed_out`;
`Errc::device_lost` fails every queued request, and later submissions at once.

```cpp
kickcam::Request exposure{camera->requests(), *features.get<genapi::Float>("ExposureTime")};
kickcam::Request width{camera->requests(), *features.get<genapi::Integer>("Width")};

exposure.set(value_us, steady_clock::now() + 50ms);   // a double: Float; every frame if need be
width.set<int64_t>(640, steady_clock::now() + 50ms);   // a literal names its type: int64_t, double or bool

std::array const set{readiness(*stream), readiness(camera->device()), readiness(camera->requests())};
std::array<bool, 3> ready{};
auto waited = kickcam::wait_any(set, ready, steady_clock::now() + 100ms);
if (ready[0]) { /* frames: wait(0ns) until Errc::timeout */ }
if (ready[1]) { camera->device().heartbeat(); }
if (ready[2]) { camera->requests().step(); }
if (exposure.status() == kickcam::RequestStatus::failed or exposure.status() == kickcam::RequestStatus::timed_out)
{
    // the application's policy; exposure.error() says why it failed
}
```

`features()` stays direct and synchronous, and bypasses the queue. Use direct access for setup,
before streaming, and requests after; `requests().empty()` tells whether any is waiting.

## Errors

Device I/O returns `kickcam::result<T>`, an alias of `std::expected<T, std::error_code>`.
Conditions specific to cameras are in the `kickcam` error category (`kickcam::Errc`):

| Error | Meaning |
|---|---|
| `timeout` | no answer from the device, after the configured retries |
| `access_denied` | another application holds control, or control was lost |
| `busy`, `invalid_address`, `write_protect`, `bad_alignment`, `invalid_parameter`, `device_error` | statuses the device answered with |
| `protocol_error` | a malformed acknowledgement for the current request |
| `invalid_url`, `invalid_archive`, `invalid_xml` | malformed XML URL, invalid ZIP archive or XML parse failure |
| `not_implemented` | a feature, URL scheme or device KickCam does not support yet |
| `not_readable`, `not_writable`, `not_available`, `locked`, `out_of_range`, `invalid_value` | a feature access that its node rejects |

Socket failures keep their system error code. The default control timeout is 200 ms with up to
three retries. A pending acknowledgement can extend the deadline. `gev::ControlOptions` sets
the timeout and retry count.

## Further reading

The GigE Vision standard is available from [A3][a3-gige-vision], the GenICam standards from the
[EMVA][emva-genicam].
