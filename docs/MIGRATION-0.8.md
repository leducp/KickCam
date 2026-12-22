# Migrating to 0.8

Each section gives the old and new form and one line of why. Sections marked *behaviour* change what a call does without
changing its signature.

## Tools

### `kickcam_viewer` removed

Use `kickcam_ui`: it takes the same arguments and reads the parameter files `kickcam_viewer` saved. The `viewer` build
option (`--with=viewer`, Conan `viewer`, CMake `BUILD_VIEWER`) keeps its name and now builds `kickcam_ui` only. Why:
`kickcam_ui` replaces it.
