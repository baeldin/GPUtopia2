#pragma once

#define CL_USE_DEPRECATED_OPENCL_2_2_APIS

#include <iostream>
#include <vector>
#include <string>
#include <map>
#include <unordered_map>
#include <typeinfo>
#include <chrono>
#ifdef __MINGW32__
// OpenCL 2.2's CL/cl2.hpp defines CL_HPP_DEFINE_STATIC_MEMBER_ as
// __attribute__((weak)) whenever !_MSC_VER, which causes multiple-definition
// linker errors on MinGW-w64 PE/COFF. Pre-include cl2.hpp's own headers so
// only its static-member attribute uses selectany (matching upstream CLHPP).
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
#include <cmath>
#include <stdexcept>

// Include settings and types from other parts of the project.
#include "cl_fractal.h"
#include "color.h"

constexpr int WG_SIZE = 256; // Workgroup size for 1D image kernel
constexpr int WG_X = 8;      // 2D workgroup dimensions for fractal kernel (64 work-items)
constexpr int WG_Y = 8;

// Enum for fractal kernel argument indices.
// Note: You may need to update other parts of the code if these indices are referenced.
enum class FractalKernelArg : int {
    IMAGE_SIZE = 0,
    COMPLEX_SUBPLANE = 1,
    ROTATION = 2,
    SAMPLING_INFO = 3,
    ITERATIONS = 4,
    BAILOUT = 5,
    GRADIENT_LENGTH = 6,
    GRADIENT_COLORS = 7,
    IMG_INT_RGBA = 8,
    FLAME_POINT_SELECTION = 9,
    FLAME_WARMUP = 10,
    FRACTAL_MODE = 11,
    BAND_INFO = 12,
    GRADIENT_SHIFT = 13,
    TRANSFER_FUNC = 14,
    INSIDE_SOLID_COLOR = 15,
    OUTSIDE_SOLID_COLOR = 16,
    COLOR_DENSITY = 17,
    MAPPING_SOLID_COLOR = 18,
    // Add any further indices here if needed.
};

template <typename T>
struct real2
{
    T x = 0.;
    T y = 0.;
    real2(T x_, T y_) : x(x_), y(y_) {};
};

struct err
{
    cl_int programError = CL_SUCCESS;
    cl_int compileError = CL_SUCCESS;
    cl_int kernelError = CL_SUCCESS;
    cl_int parseError = CL_SUCCESS; // set by the fragment parser
    cl_int sum() const { return programError + compileError + kernelError + parseError; }
    void reset() {
        programError = CL_SUCCESS;
        compileError = CL_SUCCESS;
        kernelError = CL_SUCCESS;
        parseError = CL_SUCCESS;
    }
};

class clKernelContainer
{
public:
    cl::Kernel kernel;
    cl_int argumentCount;
    cl::Program program;
    bool need = true;
    std::string fullCode;
    std::string buildLog;
    err errors;
    clKernelContainer() {}
    ~clKernelContainer() {}
};

// Per-layer kernel and buffer state (each layer gets its own)
struct clLayerState {
    clKernelContainer fractalKernel;
    clKernelContainer imgKernel;
    cl::Buffer gradientBuffer;
    std::vector<color> uploadedGradient;
    std::vector<color> uploadedGradientEnd;
    // Backing store kept alive for async enqueueWriteBuffer into gradientBuffer.
    std::vector<cl_float4> linearGradientStaging;
    cl::Buffer imgIntRGBABuffer;
    size_t accumBufferBytes = 0;
    cl::Buffer imgHalfBuffer;
    // Pinned host staging buffer (CL_MEM_ALLOC_HOST_PTR) kept mapped across
    // readbacks so GPU->CPU DMA avoids driver bounce copies and page faults.
    cl::Buffer pinnedReadbackBuffer;
    void* pinnedReadbackPtr = nullptr;
    // Signalled when queue 0 finishes clearing/uploading setup buffers so
    // secondQueue can wait for it without blocking the host.
    cl::Event setupDone;
    int currentRenderSize = 0;
    // Tile-rows (each WG_Y pixels tall) per fractal kernel band and samples per
    // full-image launch, adapted by the GPU worker to target ~30 ms per launch.
    int launchTileRows = 0;
    int autoSamplesPerRun = 1;
    // Matches whether the currently compiled fractalKernel uses 1D persistent
    // workgroup lane-refill dispatch (#define USE_LANE_REFILL).
    bool useLaneRefill = false;
    // Cached compile-time enum/mode specializations for the current fractalCode.
    std::string fractalCode;
    bool fractalUseDouble = false;
    std::string activeSpecFlags;
    std::unordered_map<std::string, clKernelContainer> specializedKernels;
};

// Build `-DSPEC_*=<value>` compiler flags for enum parameters and flame mode.
std::string buildSpecializationFlags(const clFractal& cf);

class clCore
{
public:
    // shared GPU infrastructure
    cl::Platform platform;
    cl::Device device;
    cl::Context context;
    cl::CommandQueue queue;
    // A second queue for fractal kernel bands: alternating the bands between
    // two queues lets one band start while the previous one is finishing.
    cl::CommandQueue secondQueue;
    cl_int queueError = CL_SUCCESS;
    bool supportsInt64Atomics = false;

    clCore()
    {
        setContext();
        setQueue();
    }
    void setContext();
    void setQueue();
    cl::CommandQueue makeQueue();
    // fractal kernel
    cl_int compileNewKernel(clKernelContainer& kc, const std::string& fullCLcode,
        const std::string kernelFunctionName, bool useDouble = false, const std::string& extraFlags = "");
    void compileFractalKernel(clLayerState& ls, const std::string& fullCLcode, bool useDouble = false,
        const std::string& specFlags = "");
    bool ensureSpecializedKernel(clLayerState& ls, const clFractal& cf);
    // image kernel
    void compileImgKernel(clLayerState& ls);

    
    // Error checking helper
    inline void checkError(cl_int err, const std::string& msg, int verbosity = 1) const {
        if (err != CL_SUCCESS)
            std::cerr << msg << " Error code: " << err << std::endl;
        else if (verbosity >= 1)
            std::cout << msg << " completed successfully.\n";
    }

    // Methods for setting arguments
    template <typename T>
    inline cl::Buffer setBufferKernelArg(cl::Kernel& currentKernel, int k, T* data, size_t size, cl_mem_flags mem_flag,
        const char* name, cl_int* err_out, const int verbosity = 99)
    {
        cl_int err = CL_SUCCESS;
        cl::Buffer buff(this->context, mem_flag, size, nullptr, &err);
        if (err != CL_SUCCESS)
            std::cerr << "Error " << err << " while creating buffer " << name << std::endl;
        else if (verbosity >= 1)
            std::cout << "Buffer " << name << " with type " << typeid(data).name() << " and size " << size << " created successfully.\n";

        err = this->queue.enqueueWriteBuffer(buff, CL_TRUE, 0, size, data, nullptr, nullptr);
        if (err != CL_SUCCESS)
            std::cerr << "Error " << err << " while enqueueing buffer " << name << std::endl;
        else if (verbosity >= 1)
            std::cout << "Buffer write for " << name << " with type " << typeid(data).name() << " and size " << size << " enqueued successfully.\n";

        err = currentKernel.setArg(k, buff);
        if (err != CL_SUCCESS)
            std::cerr << "Failed to set kernel argument. Error code: " << err << std::endl;
        else if (verbosity >= 1)
            std::cout << "Successfully set kernel argument " << name << " at index : " << k << " with buffer : " << &buff << std::endl;
        if (err_out) *err_out = err;
        return buff;
    }

    inline void setReusedBufferArgument(cl::Kernel& currentKernel, int k, cl::Buffer& buff, const char* name = "unnamed_reused_buffer_kernel_arg", const int verbosity = 99)
    {
        cl_int err = currentKernel.setArg(k, buff);
        if (err != CL_SUCCESS)
            std::cerr << "Failed to set reused buffer kernel argument. Error code: " << err << std::endl;
        else if (verbosity >= 1)
            std::cout << "Successfully set kernel argument " << name << " at index : " << k << " with buffer : " << &buff << std::endl;
    }

    template <typename T>
    inline cl_int setKernelArg(cl::Kernel& currentKernel, int arg_idx, T& arg, const char* name = "unnamed_kernel_arg", const int verbosity = 99)
    {
        cl_int err = currentKernel.setArg(arg_idx, arg);
        if (err == CL_SUCCESS && verbosity >= 1)
            std::cout << "Successfully set kernel argument " << name << " (" << typeid(arg).name() << ") at index " << arg_idx << "\n";
        else if (err != CL_SUCCESS)
            std::cerr << "Failed to set kernel argument " << name << " (" << typeid(arg).name() << ") at index " << arg_idx << " (error " << err << ")\n";
        return err;
    }

    template <typename T>
    inline void setMapOfArgs(cl::Kernel& currentKernel, const std::map<std::string, std::pair<Complex<T>, int>>& map, int argOffset, const int verbosity = 99)
    {
        cl_int err = CL_SUCCESS;
        for (auto const& [key, val] : map)
        {
            if (verbosity >= 1)
                std::cout << "Setting kernel argument " << key << " at position " << val.second << " with value " << val.first << std::endl;
            const uint32_t currentArgumentIndex = val.second + argOffset;
            const real2 value(val.first.x, val.first.y);
            err = setKernelArg(currentKernel, currentArgumentIndex, value, key.c_str(), verbosity);
            if (err != CL_SUCCESS)
            {
                std::cout << "Failed to add kernel argument " << key << " at position " << val.second << "!\n";
            }
        }
    }

    inline void setMapOfArgs(cl::Kernel& currentKernel, const std::map<std::string, std::pair<bool, int>>& map, int argOffset, const int verbosity = 99)
    {
        cl_int err = CL_SUCCESS;
        for (auto const& [key, val] : map)
        {
            const cl_int intVal = val.first ? 1 : 0;
            if (verbosity >= 1)
                std::cout << "Setting kernel argument " << key << " at position " << val.second << " with value " << intVal << std::endl;
            const uint32_t currentArgumentIndex = val.second + argOffset;
            err = setKernelArg(currentKernel, currentArgumentIndex, intVal, key.c_str(), verbosity);
            if (err != CL_SUCCESS)
            {
                std::cout << "Failed to add kernel argument " << key << " at position " << val.second << "!\n";
            }
        }
    }

    inline void setMapOfArgs(cl::Kernel& currentKernel, const parameterMapColor& map, int argOffset, const int verbosity = 99)
    {
        cl_int err = CL_SUCCESS;
        for (auto const& [key, val] : map)
        {
            const cl_float4 colVal = clamp(val.first).to_cl_float4();
            if (verbosity >= 1)
                std::cout << "Setting kernel argument " << key << " at position " << val.second << " with value " << val.first << std::endl;
            const uint32_t currentArgumentIndex = val.second + argOffset;
            err = setKernelArg(currentKernel, currentArgumentIndex, colVal, key.c_str(), verbosity);
            if (err != CL_SUCCESS)
            {
                std::cout << "Failed to add kernel argument " << key << " at position " << val.second << "!\n";
            }
        }
    }

    inline void setMapOfArgs(cl::Kernel& currentKernel, const std::map<std::string, std::pair<enumParameter, int>>& map, int argOffset, const int verbosity = 99)
    {
        cl_int err = CL_SUCCESS;
        for (auto const& [key, val] : map)
        {
            if (verbosity >= 1)
                std::cout << "Setting kernel argument " << key << " at position " << val.second << " with value " << val.first.value << std::endl;
            const uint32_t currentArgumentIndex = val.second + argOffset;
            err = setKernelArg(currentKernel, currentArgumentIndex, val.first.value, key.c_str(), verbosity);
            if (err != CL_SUCCESS)
            {
                std::cout << "Failed to add kernel argument " << key << " at position " << val.second << "!\n";
            }
        }
    }
    template <typename T>
    inline void setMapOfArgs(cl::Kernel& currentKernel, const std::map<std::string, std::pair<T, int>>& map, int argOffset, const int verbosity = 99)
    {
        cl_int err = CL_SUCCESS;
        for (auto const& [key, val] : map)
        {
            if (verbosity >= 1)
                std::cout << "Setting kernel argument " << key << " at position " << val.second << " with value " << val.first << std::endl;
            const uint32_t currentArgumentIndex = val.second + argOffset;
            err = setKernelArg(currentKernel, currentArgumentIndex, val.first, key.c_str(), verbosity);
            if (err != CL_SUCCESS)
            {
                std::cout << "Failed to add kernel argument " << key << " at position " << val.second << "!\n";
            }
        }
    }

    // Setting fractal and image kernel arguments. setDefaultFractalArguments
    // also clears the accumulation buffer and binds both kernels to the
    // per-pixel buffers, so it starts a new render.
    void setFractalParameterArgs(clLayerState& ls, const clFractal& cf);
    void setImgKernelArguments(clLayerState& ls, const clFractal& cf, const flameRenderSettings& frs, uint32_t samples);
    void setDefaultFractalArguments(clLayerState& ls, const clFractal& cf);

    // Enqueue the fractal kernel for `tileRowCount` tile-rows (WG_Y rows each)
    // starting at logical tile-row `firstTileRow` (permuted by `tileRowStride`)
    // on queue 0 or 1; `done` signals completion. Uses 1D persistent workgroups
    // when ls.useLaneRefill is true, otherwise 2D WG_X x WG_Y workgroups.
    void enqueueFractalBand(clLayerState& ls, int firstTileRow, int tileRowCount, int tileRowStride,
        int imageWidth, int batchSamples, int queueIndex, cl::Event& done,
        const cl::Event* waitEvent = nullptr) const;
    // Wait until both queues are idle.
    void finishQueues() const;
    void runImgKernel(clLayerState& ls) const;

    // Unmap and release per-layer pinned readback buffers cleanly.
    void releaseLayerBuffers(clLayerState& ls) const;

    // Read linear RGBA16F image data from device via pinned staging buffer.
    void getImg(clLayerState& ls, std::vector<HalfColor>& img) const;
};

// cast parameter map of double to float
inline parameterMapFloat argumentMapFloatCast(const parameterMapReal& realParameters)
{
    parameterMapFloat ret;
    for (auto const& [key, val] : realParameters)
        ret[key] = std::make_pair((float)val.first, val.second);
    return ret;
}

// cast parameter map of Complex<double> to Complex<float>
inline parameterMapComplexFloat argumentMapFloatCast(const parameterMapComplex& complexParameters)
{
    parameterMapComplexFloat ret;
    for (auto const& [key, val] : complexParameters)
        ret[key] = std::make_pair(Complex<float>(val.first.x, val.first.y), val.second);
    return ret;
}