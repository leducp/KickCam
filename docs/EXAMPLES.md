# Examples

Enable `examples` to build the programs in `build/examples/`. Enable `tools` too
for the dump command below.

```bash
scripts/configure.sh build --with=examples --with=tools
scripts/setup_build.sh build
cmake --build build
```

| Program | What to look for in its source |
|---|---|
| `camera SPEC [Feature=value...]` | Any camera from open to ten frames with `Acquisition` and one `wait_any` loop in `examples/camera.cc` |
| `gev_list` | Broadcast discovery and camera identity in `examples/gev/list.cc` |
| `gev_server [IP] [PORT]` | A `VirtualDevice` served over GigE Vision by `gev::Serving` in `examples/gev/server.cc` |

To measure streams, use [`kickcam_receive`](TOOLS.md#kickcam_receive).

## Capture from any camera

```bash
build/examples/camera uvc:/dev/video0 PixelFormat=YCbCr601_422_8
build/examples/camera touptek:4-1 ExposureTime=5000
```

The spec is what `AnyCamera::open` takes. The settings are written in order
before the start, as `genapi::set_from_text` reads them. The example prints the
format, the capture mode, then for each frame the frame ID, dimensions, byte
count and status, and queues the buffer again. It waits up to 5 s for each frame.

## Try a software camera

Run the server in one terminal and the client commands in another. By default the
server uses 127.0.0.1 and UDP port 3956. It sends a 640 x 480 Mono8 gradient
while the client acquires.

```bash
build/examples/gev_server
```

```bash
build/kickcam_dump 127.0.0.1
build/examples/camera gev:127.0.0.1
```

A server started as `build/examples/gev_server 127.0.0.1 4000` is named with
its port: `build/examples/camera gev:127.0.0.1:4000`.
