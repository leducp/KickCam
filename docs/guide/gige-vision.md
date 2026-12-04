# GigE Vision cameras

This page walks through using a GigE Vision camera with KickCam: the network, finding the camera,
opening it, reading and writing its features, and keeping control of it.

## Network

A camera answers GVCP commands on UDP port 3956. Before anything else, it needs an IPv4 address
that the host can reach:

- **Camera in the host's subnet:** nothing to do.
- **Camera on a link-local address** (169.254.x.x) while the host interface has another address:
  discovery still finds it, since the camera answers by broadcast, but it cannot answer anything
  else. Give the host interface a link-local address too, for example
  `ip addr add 169.254.1.1/16 dev <interface>`, or the equivalent NetworkManager setting.
- **Camera behind a router:** broadcasts do not cross routers. Ask its address directly with
  `gev::discover(endpoint, timeout)`.

A firewall must let the camera's UDP answers back in. On macOS, the application needs the Local
Network permission (System Settings, Privacy & Security, Local Network): without it, every send
to the camera's network fails with "No route to host".

## Finding cameras

```cpp
auto devices = gev::discover(1s);      // broadcast on every IPv4 interface that is up
```

Each `gev::Discovered` holds a transport-neutral `DeviceInfo` (vendor, model, serial, version,
user-defined name), the camera's MAC address, netmask and gateway, and `control`: the endpoint to
open, with the host interface the answer arrived on. Cameras may wait up to one second before
answering, so a shorter timeout can miss some.

## Opening a camera

`gev::Camera::open` does the usual sequence in one call:

```cpp
auto camera = gev::Camera::open(device.control);
genapi::NodeMap& features = camera->features();
gev::Device& control = camera->device();
```

It fails with a `kickcam::Error`: a `code`, and a `detail` that names the node and construct when
the XML does not parse (`Errc::invalid_xml`).

The same steps with the low layer, when an application needs one of them on its own (the XML
text):

```cpp
auto device = gev::Device::open(device.control);              // GVCP control channel
auto xml = (*device)->xml();                                    // from the camera's URL registers
auto map = genapi::NodeMap::parse(*xml, **device);              // names the node and construct on failure
(*device)->set_schema_version(map->schema_version());           // before the first feature access
```

`set_schema_version` matters for cameras whose XML uses the GenICam schema 1.0: their 4-byte
registers are big-endian values read and written with READREG and WRITEREG, where schema 1.1
registers move as stored bytes (READMEM and WRITEMEM). `gev::Camera::open` does it for you.

## Features

Features are found by name and by type in the node map:

```cpp
auto* width = features.get<genapi::Integer>("Width");     // nullptr when no Integer has that name
auto value = width->get();                                 // kickcam::result<int64_t>
auto done = width->set(640);                               // checks min, max and increment first
auto format = features.get<genapi::Enumeration>("PixelFormat")->get();   // the entry's name
```

The interfaces are `Integer`, `Float`, `Boolean`, `Enumeration`, `String`, `Command`, `Register`
and `Category`. `access()` tells whether a feature is implemented, available, readable or writable
right now. The `Root` category lists every feature, which is how `kickcam_dump` walks them.

## Control and heartbeat

Reading is open to any application. Writing features needs control of the camera:

```cpp
auto& device = camera->device();
device.take_control(false);          // true: exclusive, other applications cannot even read
while (running)
{
    device.heartbeat();               // keeps control
    // the application's work
}
device.release_control();             // also done when the device is destroyed
```

The camera drops control when it hears nothing for its heartbeat timeout (`GevHeartbeatTimeout`,
3 s by default) and stops streaming. KickCam starts no thread to prevent that: the application
calls `heartbeat()` at least every third of that timeout. Calling it more often costs nothing, as
it sends a command only after that long without one. It fails with `Errc::access_denied` once
control is lost, and `has_control()` turns false.

## Errors

Every device call returns `kickcam::result<T>`, an alias of `std::expected<T, std::error_code>`.
Conditions specific to cameras are in the `kickcam` error category (`kickcam::Errc`):

| Error | Meaning |
|---|---|
| `timeout` | no answer from the device, after the configured retries |
| `access_denied` | another application holds control, or control was lost |
| `busy`, `invalid_address`, `write_protect`, `bad_alignment`, `invalid_parameter`, `device_error` | statuses the device answered with |
| `protocol_error` | an answer that does not match the request |
| `invalid_url`, `invalid_archive`, `invalid_xml` | the camera's XML cannot be located, unzipped or parsed |
| `not_implemented` | a feature, URL scheme or device KickCam does not support yet |
| `not_readable`, `not_writable`, `not_available`, `locked`, `out_of_range`, `invalid_value` | a feature access that its node rejects |

Socket failures keep their system error code. The control channel waits 200 ms for each answer
and retries 3 times; `gev::ControlOptions` changes both.

## Further reading

The GigE Vision standard is available from [A3][a3-gige-vision], the GenICam standards from the
[EMVA][emva-genicam].
