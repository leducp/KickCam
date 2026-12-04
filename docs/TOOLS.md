# Tools

Build the tools with the `tools` option (`scripts/configure.sh build --with=tools`).

## kickcam_dump

Lists the GigE Vision cameras, or reads every feature of one.

```bash
kickcam_dump                                   # list the cameras on every interface
kickcam_dump 169.254.181.223                   # dump a camera, by IP address
kickcam_dump 056150123004 --save-xml cam.xml   # by serial number, and save its XML
```

A camera is chosen by IP address, MAC address, serial number or user-defined name. An IP address
the broadcast does not reach is asked directly. The dump walks the categories from `Root` and
prints each feature with its access mode (`RO`, `RW`, `WO`, `NA`, `NI`) and its value. It exits
with an error when any readable feature fails to read, which makes it a quick check of a new
camera's XML.

| Option | Meaning |
|---|---|
| `--timeout MS` | discovery timeout, 1000 ms by default |
| `--save-xml PATH` | write the camera's GenICam XML to a file |
