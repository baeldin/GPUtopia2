#pragma once
#include <string>
#ifdef __MINGW32__
#include <CL/opencl.h>
#include <array>
#include <cstring>
#include <exception>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#define weak selectany
#include <CL/cl2.hpp>
#undef weak
#else
#include <CL/cl2.hpp>
#endif

struct DeviceInfo {
    cl::Platform platform;
    cl::Device device;
    std::string name;
    bool enabled = false;
};
