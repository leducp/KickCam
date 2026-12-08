# Serve a camera over GigE Vision

`kickcam_bridge` lets a GigE Vision client control a local UVC, RealSense or
Player One source on Linux. It runs `gev::Serving` on one thread. For a local test, run
the bridge in one terminal and inspect it from another.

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
bridge detects at each open. For Player One, a port or serial in the spec
remains usable when the USB node changes.

Place global pacing and buffer options before the first `--camera`. Put
`--serial` and repeated `--set FEATURE=VALUE` options in the group they
belong to. Settings apply in order on every open. Use integers, floats,
booleans, enumeration entry names, strings or commands. Commands ignore the
value. For example, select `PixelFormat` before a `FrameSize` that depends
on it.

## What a client sees

To embed the bridge, pass a `gev::BridgeSource` (device, node map and stream
factory) and `gev::BridgeOptions` to `gev::Bridge::open`. The source must
outlive the bridge. Open reads the source XML and `PayloadSize`, opens its
stream and queues buffers. Supply a positive integer `PayloadSize` and an
`AcquisitionStart` command that writes a register.

The client reads a `Local:` URL from the first XML URL register. The served
XML starts at 0x00010000. It adds GigE transport features for control,
heartbeat, packet size, packet delay and stream destination. It replaces
`DeviceTLType`, `DeviceSerialNumber` and `DeviceUserID` with the served
identity. A conflicting added name makes open fail with `Errc::invalid_xml`
and a diagnostic in `Error::detail`. Source register access passes through
unchanged within the 64 KiB window from 0x10000000 to 0x1000FFFF.

A client can change the image format while stopped. On `AcquisitionStart` the
bridge reads `PayloadSize` again and reopens the source stream with larger
buffers if needed. If the source offers JPEG, the channel uses extended block
IDs. Compressed frames pass through without decoding. Releasing control or
letting the heartbeat expire stops acquisition and clears `TLParamsLocked`.

The served timestamp counter is the host's `steady_clock` at 1 GHz, which
`GevTimestampControlLatch` reads. Each leader carries the source frame's
`capture_timestamp`, or its `host_timestamp` when the capture time is unknown.
A source's own `device_timestamp` is not forwarded: its clock is not the one
the client can latch.

## Pace packets and retain buffers

Call `step()` when `readiness(bridge)` shows work. Each call handles up to
eight pending GVCP commands, sends due packets and takes at most one source
frame. It can spend time in source control transfers or sending the tail of
the previous frame.

| CLI option | Effect |
|---|---|
| `--pace-rate MBITS` | Mbit/s including Ethernet framing. Defaults to half the reported link speed. Zero or unknown speed with automatic pacing sends bursts. |
| `--max-packet-size N` | Caps packet size at the smaller of N and the interface MTU. N is 576 to 65535 and defaults to 65535. |
| `--priority P` | Sets Linux `SO_PRIORITY` on the stream socket, 0 to 15. Unset by default. |
| `--dscp D` | Marks stream packets with DSCP, 0 to 63. Default 0. |
| `--buffers N`, `--resend-frames K` | Default 4 source buffers plus 2 held for resend. `--buffers` must be at least 1 and the sum at most 31: the bridge holds one more for the frame it paces out. |
| `--stats` | Reports throughput, incomplete and unsent frames, source ID gaps and pacing overruns every second. |
| `--verbose` | Prints a timestamp for the open, the settings and each state change. |

In the library, `ServerOptions::pace_rate` is **bytes per second** and defaults
to zero. A client-set nonzero `GevSCPD` overrides rate pacing with a delay in
nanoseconds between packets. If a new frame arrives before the previous one
has gone out, the sender flushes the remaining packets at once. Frequent
overruns mean the configured pace cannot keep up. Socket priority and DSCP
let the host and network classify stream traffic.

Each frame held for resend keeps a source buffer. Set `--resend-frames 0` to
release that storage if no client requests resends. With a standalone
`gev::Server`, service `readiness(server.sender())` as well as the server's
own readiness. Keep sent storage untouched until `sender().reclaim()` returns
it, and drain `reclaim()` before each `send()`.

## Serve several sources from your loop

`gev::Serving::open(sources, options)` checks the configuration and returns
a `Serving` value. Device and socket I/O start in `step()`. Each
`gev::ServedSource` needs a spec, a local IPv4 address and a name. The port
defaults to 3956. Port 0 asks the OS for a free port. To supply an opening
yourself, set `source.open` and give the source a label in `source.spec`.
For a simulator the callback can return `AnyCamera::open(sensor)`.

Wait on `readiness(serving)`. When ready, call `serving.step()` and read
`serving.events()` before the next step replaces its contents. Each event
gives the source index, kind, detail and time. Only a poll failure makes
`Serving::step()` itself fail.

This function waits until a source is ready or the application deadline
arrives. The caller supplies `log_event`.

```cpp
kickcam::result<void> serve_once(kickcam::gev::Serving& serving,
                                 kickcam::steady_clock::time_point deadline)
{
    std::array const set{readiness(serving)};
    std::array<bool, 1> ready{};
    auto waited = kickcam::wait_any(set, ready, deadline);
    if (not waited or not ready[0])
    {
        return waited;
    }
    if (auto stepped = serving.step(); not stepped)
    {
        return stepped;
    }
    for (auto const& event : serving.events())
    {
        log_event(event);
    }
    return {};
}
```

Each source runs an `Acquisition` until it is configured, then a bridge on
its camera. Each ready source advances once per pass. It can take an opening
step, apply one setting through its request queue or service its bridge.
Device I/O runs on this same thread. A bridge step can use several transactions.
`camera(i)` becomes available as soon as the camera opens, including during
configuration. `bridge(i)` becomes available once the source is served.
Its counters restart on each open. A step that reports the source retrying,
stopped or refused drops its camera; the camera lives until the next step, so
destroy the requests you attached to it before calling `step()` again, and
before `close(i)`.

## Recover a missing source

A fatal `Bridge::step()` error ends that bridge. `Serving` reports a stopped
source and retries it after `ServingOptions::period` (one second by default,
must be positive).
The period also controls checks for replaced device nodes and pacing overruns.
Other sources keep their state. A reopened source receives its settings in
order and serves the same identity.

All sources share one loop, and each step makes one device call. A source that
answers busy never holds up the others, but a driver call that blocks does: on
a robot, a UVC wrist took 0.4 s to open and 1.9 s for a control write right
after a replug, long enough for the other wrist's client to lose its
heartbeat. To keep one USB camera's stall away from another, run one
single-source `Serving` per thread.

A refused setting, spec or node produces a `refused` event. Like any other
failure, the source opens again after the period. A busy queued write waits
for its retry time. To stop retrying, call `serving.close(i)`: the source is
never opened again. The CLI exits on a refusal during the source's initial
attempt and closes a source refused later.

On the client, a stream timeout can simply mean no frame is ready. If your
application decides from a failed heartbeat that the peer is gone, call
`gev::Device::abandon()` before stream close or device destruction. This
clears the local privilege flag without contacting the absent peer and avoids
waiting for its pending timeout during teardown. Once the source returns,
open a fresh camera at the same address, take control and restart capture.
