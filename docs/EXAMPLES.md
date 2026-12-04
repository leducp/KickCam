# Examples

The examples show the general flow of an application, with nothing hidden: each one is a single
file in `examples/`. Build them with the `examples` option:

```bash
scripts/configure.sh build --with=examples
scripts/setup_build.sh build
cmake --build build
```

The programs land in `build/examples/`.

| Example | Shows |
|---|---|
| `gev_list` | finding the GigE Vision cameras on every network interface |
| `gev_camera <IP address>` | opening a camera, reading its features, keeping control with the application's own loop |
| `gev_server [IP address] [port]` | a software GigE Vision camera: serving its XML and registers, streaming frames from the application's own loop |

```bash
build/examples/gev_list
build/examples/gev_camera 169.254.181.223
```

`gev_server` reports the IP address it is given (127.0.0.1 by default) and listens on every
interface, on GVCP port 3956 by default. It streams a 640 x 480 Mono8 gradient at about 30 frames
per second once an application has opened the stream channel and executed `AcquisitionStart`:

```bash
build/examples/gev_server &
build/kickcam_dump 127.0.0.1
```
