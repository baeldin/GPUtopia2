# GPUtopia2

## Setup

The project uses vcpkg manifest to install package dependencies during build.  
Make sure to run `vcpkg integrate install` and `vcpkg x-update-baseline` before build. Note that you may have to use the full path to your vcpkg executable.

## Desktop entry (Linux)

A Linux executable carries no icon of its own; panels, menus and file managers take it from a `.desktop` launcher. To get a launcher for your build, with the app icon, run from the build directory:

```
cmake --build . --target desktop-entry
```

It installs `gputopia2.desktop` and the icon under `~/.local/share` (or `$XDG_DATA_HOME`). `--target remove-desktop-entry` removes them again.

## Tests

`tests/scheduler_test.cpp` drives the layer scheduler, the GPU worker and the change events headlessly (no window) through a series of edits. It needs an OpenCL device and is skipped without one. From the build directory:

```
cmake --build .
ctest --output-on-failure
```

The CL fragments are copied into the build directory when CMake configures, so after editing a `.cl` file, re-run `cmake .` before testing.
