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
| `gev_list` | Broadcast discovery and camera identity in `examples/gev/list.cc` |
| `gev_camera IP` | Feature lookup, control and heartbeat in `examples/gev/camera.cc` |
| `gev_server [IP] [PORT]` | A software camera with its own XML and registers in `examples/gev/server.cc` |
| `gev_receive [options] IP...` | One thread driving up to eight cameras in `examples/gev/receive.cc` |
| `uvc_camera NODE [FORMAT]` | A ten-frame capture loop on Linux in `examples/uvc/camera.cc` |

## Try a software camera

Run the server in one terminal and the client commands in another. By default the
server uses 127.0.0.1 and UDP port 3956. It sends a 640 x 480 Mono8 gradient
once the client opens the channel and starts acquisition.

```bash
build/examples/gev_server
```

```bash
build/kickcam_dump 127.0.0.1
build/examples/gev_camera 127.0.0.1
```

## Measure a stream

The receiver opens each address with `AnyCamera::open`. Use a source with
`PayloadSize` and acquisition commands, such as a [bridged camera](guide/bridge.md).
A writable `TLParamsLocked` is used when present.

```bash
build/examples/gev_receive --decode --seconds 10 192.168.4.101
```

Each second the receiver reports throughput, incomplete frames and skipped
block IDs. It also reads the negotiated packet size and socket receive buffer
from `Stream::status()`. It negotiates the packet size up to the interface MTU or the supplied
cap (`--packet-size`). Its frame timeout defaults to 16 ms. Use
`--frame-timeout MS` to change it and `--resend` to request missing packets.

`--decode` times CPU conversion to `YCbCr422_8`. JPEG needs the `jpeg` build
option. `--exposure-writes N` measures control latency during capture by
alternating exposure values. The client must hold control to write them.

## Capture from a video node

```bash
build/examples/uvc_camera /dev/video0 YCbCr601_422_8
```

Choose an entry from the node's `PixelFormat` enumeration. Omit the argument
to keep the current format. The example prints the capture mode, then for each
frame the frame ID, dimensions, byte count and status, and queues the buffer
again.
