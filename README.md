# GPUtopia2

## Setup

The project uses vcpkg manifest to install package dependencies during build.  
Make sure to run `vcpkg integrate install` and `vcpkg x-update-baseline` before build. Note that you may have to use the full path to your vcpkg executable.

Without a build type, CMake builds `RelWithDebInfo` (optimised, with debug info). For an unoptimised debug build, configure with `-DCMAKE_BUILD_TYPE=Debug`. An existing build directory that was configured without a build type switches over on its next configure; if it still links `debug/lib/libOpenCL.a`, run `cmake -U OpenCL_LIBRARY .` once.

## Desktop entry (Linux)

A Linux executable carries no icon of its own; panels, menus and file managers take it from a `.desktop` launcher. To get a launcher for your build, with the app icon, run from the build directory:

```
cmake --build . --target desktop-entry
```

It installs `gputopia2.desktop` and the icon under `~/.local/share` (or `$XDG_DATA_HOME`). `--target remove-desktop-entry` removes them again.

## Tests

- `tests/scheduler_test.cpp` drives the layer scheduler, the GPU worker and the change events headlessly (no window) through a series of edits. It needs an OpenCL device and is skipped without one.
- `tests/compositor_test.cpp` checks the GPU layer compositor against a CPU reference for every blend mode, and the navigation drag previews against their pixel mappings. It needs an OpenGL context and is skipped without one.
- `tests/fragment_golden_test.cpp` runs the CL fragment parser on every fractal formula and coloring algorithm in `clFragments/` (plus a few variants) and compares the generated kernel source and parameters with `tests/golden/`. The goldens record what the parser does today, known bugs included, so a difference means the output changed, not necessarily that something broke. It needs no GPU and reads the fragments from the source tree.

From the build directory:

```
cmake --build .
ctest --output-on-failure
```

After an intended change to the parser or to a fragment, look at the differences (`ctest` puts the new output of failing cases in `golden-actual/` in the build directory), then accept them with `cmake --build . --target update-fragment-goldens` and commit the updated goldens along with the change.

The app and the scheduler test use the copy of the CL fragments in the build directory, which is made when CMake configures, so after editing a `.cl` file, re-run `cmake .` before running them.
