# GPUtopia2

## Setup

The project uses vcpkg manifest to install package dependencies during build.  
Make sure to run `vcpkg integrate install` and `vcpkg x-update-baseline` before build. Note that you may have to use the full path to your vcpkg executable.

## Tests

`tests/scheduler_test.cpp` drives the layer scheduler, the GPU worker and the change events headlessly (no window) through a series of edits. It needs an OpenCL device and is skipped without one. From the build directory:

```
cmake --build .
ctest --output-on-failure
```

The CL fragments are copied into the build directory when CMake configures, so after editing a `.cl` file, re-run `cmake .` before testing.
