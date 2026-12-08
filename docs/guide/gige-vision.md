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

For raw XML call `xml()` on the device until it stops returning `Errc::again`:
each call reads one chunk. The device tries both URL registers in order. `Local:` reads camera memory, `File:` reads a host file and a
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
   when `readiness(stream)` is due. The interface MTU is a useful upper bound.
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

`camera.requests()` is a queue of feature accesses that the caller's loop runs, one per `step()`.
A `kickcam::Request` belongs to the caller, usually one member per controlled feature. Submitting
a request that is still queued replaces its value, so the camera never lags behind by more than one
value. A device that answers busy keeps the request queued until it can accept it again. Each
request has a deadline; past it, it ends as `timed_out`. `step()` never sleeps, but it waits for the
register reads and writes of the one request it runs.

```cpp
kickcam::Request exposure{camera.requests(), *camera.features().get<genapi::Float>("ExposureTime")};
kickcam::Request width{camera.requests(), *camera.features().get<genapi::Integer>("Width")};

exposure.set(value_us, steady_clock::now() + 50ms);   // a double: a Float feature
width.set<int64_t>(640, steady_clock::now() + 50ms);   // a literal names its type: int64_t, double or bool

std::array const set{readiness(*stream), readiness(camera.device()), readiness(camera.requests())};
// after wait_any: step() the requests when they are ready, then check exposure.status()
```

Use `features()` directly for setup before streaming, and requests after: direct access does not
wait for the queue. Destroy requests before the camera.

## When the camera stops answering

Control requests default to 200 ms per answer and three retries. A pending
acknowledgement can extend the wait. Under control, ordinary commands also
honour the device's pending timeout. A heartbeat can report `access_denied` if
control was lost. `has_control()` tracks the client's view of the privilege.

If your application decides the device is gone, call `device.abandon()` before
closing the stream or destroying the device. This clears local control so
teardown sends no more requests. Reconnect by opening a new device. See the
[bridge guide](bridge.md) for a client reconnecting to a served camera.
