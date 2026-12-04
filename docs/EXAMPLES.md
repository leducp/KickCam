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

```bash
build/examples/gev_list
build/examples/gev_camera 169.254.181.223
```
