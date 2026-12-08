# GigE Vision cameras

## Find a reachable camera

`gev::discover(1s)` broadcasts on active IPv4 interfaces that support broadcast,
excluding loopback. A reply can arrive from outside the host subnet. Control
still needs a route to the camera. For a link-local camera, for example, give
the camera-facing interface an address on 169.254.0.0/16. Allow UDP replies and,
on macOS, grant the application Local Network access.

For a known address, including loopback, use `gev::discover(endpoint, timeout)`.
The usual GVCP port is 3956. Open the `control` endpoint from the reply to retain
the interface on which it arrived.

## Open and configure

`gev::Device::open(found.control)` opens the device. Step
`gev::Camera::opening(std::move(device))` until it yields the camera: it reads
the XML one chunk per step, returning `Errc::again` in between, and sets the
register access rules for its schema version. Use `features().get<T>(name)` to
look up a node. Check for a null pointer, then check the result of the read or
write. A feature outside the `Root` category tree can still be found by name.

For raw XML, repeat `device.xml()` on `Errc::again`. Each call reads at most
one device chunk. The device tries the URL registers in order. `Local:` reads
camera memory, `File:` reads a host file and a
`.zip` name selects decompression. HTTP returns `Errc::not_implemented`. If you
parse the map yourself, call `set_schema_version(map.schema_version())` before
feature access. With schemas before 1.1, four-byte device registers use
big-endian register commands.

## Keep control while streaming

1. Call `device.take_control(false)` before writing registers or opening a
   stream. Pass `true` for exclusive access, which also restricts other readers.
2. Open `gev::Stream` on the device. Before acquisition, use
   `negotiate_packet_size(max)` to test what reaches this host. It returns
   `Errc::again` after each register access or test-packet check: call it again
   when its descriptor or timer is ready, using the same maximum. The route MTU
   is a useful upper bound. If even 576 bytes fails, the probe restores the
   previous size and returns `Errc::timeout`.
3. Queue buffers sized for `PayloadSize`, set `TLParamsLocked` if available and
   execute `AcquisitionStart`. Service both the stream and the device. A ready
   stream may have several frames. Check each status and requeue each used buffer.
4. Call `device.heartbeat()` when `readiness(device)` is due. The interval is
   one third of the heartbeat timeout. Other successful control traffic can put
   it off. A camera that hears nothing can drop control and stop streaming.
5. On normal shutdown execute `AcquisitionStop`, close the stream, clear the
   parameter lock and release control. Closing the channel alone leaves the
   acquisition command to the caller.

The library enables packet resend by default when the device supports it.
`StreamOptions::frame_timeout` defaults to 100 ms. A newer complete frame may
wait behind an older one during recovery. The [receiver example](../EXAMPLES.md)
uses different settings for measuring live traffic.

## Change features while streaming

A `kickcam::Request` belongs to the caller. Keep it alive while queued and
destroy it before its camera. Submitting the same request again changes its
value and absolute deadline in place. `camera.requests().step()` runs at
most one due request. That feature access can use several register reads
and writes.

For example, after checking that `ExposureTime` exists and is a float, keep
a request for it in your camera loop:

```cpp
kickcam::Request exposure{camera.requests(), exposure_node};
exposure.set(value_us, kickcam::steady_clock::now() + std::chrono::milliseconds{50});
```

Include `readiness(camera.requests())` alongside the stream and GigE device
in the wait set. When the queue is ready, step it and check
`exposure.status()`. A busy request stays queued until the device's
`ready_at()`, or for 10 ms by default when the device gives no time.
Expiry while queued gives `RequestStatus::timed_out`. On
`RequestStatus::failed`, log `exposure.error().message()`. Direct access
through `features()` bypasses the queue. `set_text()` takes the value as text for
any kind of feature, as `genapi::set_from_text()` does; text that does not
parse fails the request when it runs. `genapi::to_text()` reads a feature as
text.

## When the camera stops answering

Control requests default to 200 ms per answer and three retries. A pending
acknowledgement can extend the wait. The default `pending_limit` is 5 s. Under
control, ordinary commands also honour the device's pending timeout. A heartbeat can report `access_denied` if
control was lost. `has_control()` tracks the client's view of the privilege.

If your application decides the device is gone, call `device.abandon()` before
closing the stream or destroying the device. This clears local control so
teardown sends no more requests. Reconnect by opening a new device. See the
[bridge guide](bridge.md) for a client reconnecting to a served camera.
