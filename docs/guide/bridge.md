# Serve a camera over GigE Vision

`kickcam_bridge` lets a GigE Vision client control a local UVC, RealSense or
Player One source on Linux. It is a thin command line over `gev::Serving`. For a local test, start the bridge in one terminal
and inspect it from another:

```bash
build/kickcam_bridge --stats --camera /dev/video0 --address 127.0.0.1 --name wrist
```

```bash
build/kickcam_dump 127.0.0.1
build/examples/gev_receive --seconds 10 127.0.0.1
```

For remote clients, use an IPv4 address assigned to an active interface on the
serving host. Repeat the `--camera ID --address IP --name NAME` group to serve
up to ten sources on one thread. Each needs its own local address, name and
serial. The serial defaults to the name. Both allow up to 16 printable ASCII
bytes. The ID is a camera spec, as `AnyCamera::open` takes it
(`uvc:/dev/video4`, `playerone:4-1`), or a device path: a video node, a udev
link such as `/dev/v4l/by-id/...`, or a Player One USB node, whose backend the
bridge detects at each open. Prefer a udev link if you expect replugs: a
replugged Player One gets a new USB node.

Place global pacing and buffer options before the first `--camera`. Put
`--serial` and repeated `--set FEATURE=VALUE` options in the group they
belong to. Settings apply in order on every open. For example, select
`PixelFormat` before a `FrameSize` that depends on it. `--verbose` prints a
timestamp for each open step and setting.

## What a client sees

To embed the bridge, pass a `gev::BridgeSource` (device, node map and stream
factory) and `gev::BridgeOptions` to `gev::Bridge::open`. The source must
outlive the bridge. Open reads the source XML and `PayloadSize`, opens its
stream and queues buffers.

The client reads a `Local:` URL from the first XML URL register. The served
XML starts at 0x00010000. It adds GigE transport features for control,
heartbeat, packet size, packet delay and stream destination. It replaces
`DeviceTLType`, `DeviceSerialNumber` and `DeviceUserID` with the served
identity. A conflicting added name makes open fail with `Errc::invalid_xml`
and a diagnostic in `Error::detail`. Source register addresses starting at
0x10000000 pass through unchanged.

A client can change the image format while stopped. On `AcquisitionStart` the
bridge reads `PayloadSize` again and reopens the source stream with larger
buffers if needed. If the source offers JPEG, the channel uses extended block
IDs. Compressed frames pass through without decoding. Releasing control or
letting the heartbeat expire stops acquisition and clears `TLParamsLocked`.

## Pace packets and retain buffers

Call `step()` when `readiness(bridge)` shows work. Each call handles up to
eight pending GVCP commands, sends due packets and takes at most one source
frame. It can spend time in source control transfers or sending the tail of
the previous frame.

| CLI option | Effect |
|---|---|
| `--pace-rate MBITS` | Mbit/s including Ethernet framing. Defaults to half the reported link speed. Zero or unknown speed with automatic pacing sends bursts. |
| `--max-packet-size N` | Caps packet size at the smaller of N and the interface MTU. N is 576 to 65535. |
| `--priority P` | Sets Linux `SO_PRIORITY` on the stream socket, 0 to 15. Unset by default. |
| `--dscp D` | Marks stream packets with DSCP, 0 to 63. Default 0. |
| `--buffers N`, `--resend-frames K` | Default 4 source buffers plus 2 held for resend. `--buffers` must be at least 1 and the sum at most 31: the bridge holds one more for the frame it paces out. |
| `--stats` | Reports throughput, incomplete and unsent frames, source ID gaps and pacing overruns every second. |
| `--verbose` | Prints a timestamp for each open step, setting and state change. |

In the library, `ServerOptions::pace_rate` is **bytes per second** and defaults
to zero. A client-set nonzero `GevSCPD` overrides rate pacing with a delay in
nanoseconds between packets. If a new frame arrives before the previous one
has gone out, the sender flushes the remaining packets at once. Frequent
overruns mean the configured pace cannot keep up. Socket priority and DSCP
let the host and network classify stream traffic.

Each frame held for resend keeps a source buffer. Set `--resend-frames 0` to
release that storage if no client requests resends. With a standalone
`gev::Server`, service `readiness(server.sender())` as well as the server's
own readiness. Keep sent storage untouched until the sender returns it.

## Serve several sources from your loop

`gev::Serving` (`kickcam/gev/Serving.h`) runs what the CLI does for up to ten
sources on the caller's thread. `Serving::open(sources, options)` checks the
configuration and opens nothing. Each `gev::ServedSource` names a spec for
`AnyCamera::open`, or an `open` function returning an opening (a
`VirtualDevice` for a simulator), the local address and port, the identity and
the settings. Wait on `readiness(serving)` and call `step()`:

```cpp
auto serving = kickcam::gev::Serving::open(std::move(sources), options);
std::array<bool, 1> ready{};
while (running)
{
    std::array const set{readiness(*serving)};
    kickcam::wait_any(set, ready, deadline);
    serving->step();
    for (auto const& event : serving->events()) { /* log event.kind, event.detail, event.at */ }
}
```

Each step advances every ready source by one device transaction: an open step,
one setting through the camera's `Requests`, or one bridge step. A source that
opens slowly, answers busy or writes a slow setting never holds back the GVCP
answers and frames of the others, and each source is served as soon as its own
settings are written. `bridge(i)` gives a served source's counters and
`camera(i)` its features; both are null while it is not served.

## Recover a missing source

A fatal `step()` error, including `device_lost`, ends that bridge instance.
`Serving` checks device nodes and retries missing sources every
`ServingOptions::period` (one second by default) while continuing to serve the
others. It opens the camera at the ID again, applies the settings and serves
the same address, name and serial. A setting the camera rejects is a
configuration error (`ServingEvent::Kind::abandoned`): the CLI exits at
startup, and stops retrying that camera once serving. A busy, silent or lost
camera is retried.

On the client, a stream timeout can simply mean no frame is ready. If your
application decides from a failed heartbeat that the peer is gone, call
`gev::Device::abandon()` before stream close or device destruction. This
clears the local privilege flag without contacting the absent peer and avoids
waiting for its pending timeout during teardown. Once the source returns,
open a fresh camera at the same address, take control and restart capture.
