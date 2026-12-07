# Examples

The examples show the general flow of an application, with nothing hidden: each one is a single
file in `examples/`. Build them with the `examples` option, and `tools` for the `kickcam_dump`
command below:

```bash
scripts/configure.sh build --with=examples --with=tools
scripts/setup_build.sh build
cmake --build build
```

The programs land in `build/examples/`.

| Example | Shows |
|---|---|
| `gev_list` | broadcast discovery of GigE Vision cameras |
| `gev_camera <IP address>` | opening a camera, reading its features, keeping control with the application's own loop |
| `gev_server [IP address] [port]` | a software GigE Vision camera: serving its XML and registers, streaming frames from the application's own loop |
| `uvc_camera <video node> [pixel format]` | on Linux, opening a UVC source, setting its pixel format, grabbing ten frames into the application's buffers |

```bash
build/examples/gev_list
build/examples/gev_camera 169.254.181.223
build/examples/uvc_camera /dev/video0 YUV422_8
```

`uvc_camera` keeps the source's pixel format when none is given. The format is an entry of the
source's `PixelFormat`, named as PFNC names it, such as `Mono8`, `YUV422_8` or `Coord3D_C16`;
MJPEG is the custom `JPEG` value. The example prints each frame's block id, size, payload bytes
and status.

`gev_server` reports the IP address it is given (127.0.0.1 by default) and listens on every
interface, on GVCP port 3956 by default. It streams a 640 x 480 Mono8 gradient at about 30 frames
per second once an application has opened the stream channel and executed `AcquisitionStart`:

```bash
build/examples/gev_server &
build/kickcam_dump 127.0.0.1
```
