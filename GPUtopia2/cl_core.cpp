#include "cl_core.h"
#include "cl_handler.h" // readCLFragmentFromFile

struct color;

void clCore::setContext()
{
    cl_int perr = cl::Platform::get(&this->platform);
    std::cout << "Platform err: " << perr << "\n";
    std::cout << "Using platform: " << this->platform.getInfo<CL_PLATFORM_NAME>() << "\n";
    std::vector<cl::Device> all_devices;
    this->platform.getDevices(CL_DEVICE_TYPE_ALL, &all_devices);
    if (all_devices.empty()) {
        throw std::runtime_error("No OpenCL devices found.");
    }
    this->device = all_devices[0];
    std::cout << "Using device: " << this->device.getInfo<CL_DEVICE_NAME>() << "\n";
    const std::string exts = this->device.getInfo<CL_DEVICE_EXTENSIONS>();
    this->supportsInt64Atomics =
        (exts.find("cl_khr_int64_base_atomics") != std::string::npos);
    std::cout << "64-bit integer atomics: " << (this->supportsInt64Atomics ? "enabled" : "unavailable (using 32-bit fallback)") << "\n";
    cl_int err_context;
    cl::Context ctx(this->device, nullptr, nullptr, nullptr, &err_context);
    std::cout << "Context creation error code: " << err_context << "\n";
    if (err_context != CL_SUCCESS) {
        std::cerr << "Failed to create OpenCL context. Error code: " << err_context << std::endl;
    }
    this->context = ctx;
}

cl::CommandQueue clCore::makeQueue()
{
    // Query for the extension support first.
    if (this->device.getInfo<CL_DEVICE_EXTENSIONS>().find("cl_khr_priority_hints") != std::string::npos)
    {
        cl_queue_properties props[] = {
            CL_QUEUE_PROPERTIES, CL_QUEUE_PROFILING_ENABLE,
            CL_QUEUE_PRIORITY_KHR, CL_QUEUE_PRIORITY_LOW_KHR,
            0
        };
        // Create the command queue using the C API.
        cl_command_queue cq = clCreateCommandQueueWithProperties(context(), device(), props, &this->queueError);
        if (this->queueError == CL_SUCCESS)
            return cl::CommandQueue(cq); // takes ownership
        std::cerr << "clCreateCommandQueueWithProperties failed with error: " << this->queueError << "\n";
        // Fall back to a default queue.
    }
    cl::CommandQueue q(this->context, this->device, CL_QUEUE_PROFILING_ENABLE, &this->queueError);
    if (this->queueError != CL_SUCCESS)
        std::cout << "Failed to create command queue. Error code: " << this->queueError << std::endl;
    return q;
}

void clCore::setQueue()
{
    this->queue = makeQueue();
    this->secondQueue = makeQueue();
}

std::string buildSpecializationFlags(const clFractal& cf)
{
    std::string flags;
    flags += " -DSPEC_FRACTAL_MODE=" + std::to_string(cf.mode);
    flags += " -DSPEC_FLAME_POINT_SELECTION=" + std::to_string(cf.flamePointSelection);
    flags += " -DSPEC_INSIDE_TRANSFER=" + std::to_string(sanitizeColorTransferFunction(cf.insideTransferFunction));
    flags += " -DSPEC_OUTSIDE_TRANSFER=" + std::to_string(sanitizeColorTransferFunction(cf.outsideTransferFunction));
    if (cf.calcPurpose != 0)
        flags += " -DSPEC_CALC_PURPOSE=" + std::to_string(cf.calcPurpose);
    auto addEnums = [&](const char* prefix, const parameterMapEnum& m) {
        for (const auto& [name, entry] : m)
        {
            flags += " -DSPEC_";
            flags += prefix;
            flags += name;
            flags += "=";
            flags += std::to_string(entry.first.value);
        }
    };
    auto addBools = [&](const char* prefix, const parameterMapBool& m) {
        for (const auto& [name, entry] : m)
        {
            flags += " -DSPEC_";
            flags += prefix;
            flags += name;
            flags += "=";
            flags += (entry.first ? "1" : "0");
        }
    };
    auto addFuncs = [&](const char* prefix, const parameterMapFunc& m) {
        for (const auto& [name, entry] : m)
        {
            flags += " -DSPEC_";
            flags += prefix;
            flags += name;
            flags += "=";
            flags += std::to_string(fragment::sanitizeBuiltinFunction(entry.value));
        }
    };
    // Specialize complex parameters when imag == 0: exact small integers 0..4
    // let cpow() collapse to pure multiplication (no transcendental/FP64 bloat),
    // and any real-only value drops the general complex-exponent branch.
    // Non-real values share the unspecialized generic kernel so slider drags
    // do not thrash the specialization cache.
    auto addComplexSpecs = [&](const char* prefix, const parameterMapComplex& m) {
        for (const auto& [name, entry] : m)
        {
            const Complex<double>& v = entry.first;
            if (v.y != 0.0)
                continue;
            if (v.x >= 0.0 && v.x <= 4.0 && std::floor(v.x) == v.x)
            {
                flags += " -DSPEC_";
                flags += prefix;
                flags += name;
                flags += "_INT=";
                flags += std::to_string(static_cast<int>(v.x));
            }
            else
            {
                flags += " -DSPEC_";
                flags += prefix;
                flags += name;
                flags += "_REAL";
            }
        }
    };
    addEnums("fPar_", cf.params.fractalParameterMaps.enumParameters);
    addEnums("ciPar_", cf.params.insideColoringParameterMaps.enumParameters);
    addEnums("coPar_", cf.params.outsideColoringParameterMaps.enumParameters);
    addBools("fPar_", cf.params.fractalParameterMaps.boolParameters);
    addBools("ciPar_", cf.params.insideColoringParameterMaps.boolParameters);
    addBools("coPar_", cf.params.outsideColoringParameterMaps.boolParameters);
    addFuncs("fPar_", cf.params.fractalParameterMaps.funcParameters);
    addFuncs("ciPar_", cf.params.insideColoringParameterMaps.funcParameters);
    addFuncs("coPar_", cf.params.outsideColoringParameterMaps.funcParameters);
    addComplexSpecs("fPar_", cf.params.fractalParameterMaps.complexParameters);
    addComplexSpecs("ciPar_", cf.params.insideColoringParameterMaps.complexParameters);
    addComplexSpecs("coPar_", cf.params.outsideColoringParameterMaps.complexParameters);
    for (size_t i = 0; i < cf.mappings.size(); ++i)
    {
        if (!cf.mappings[i].enabled)
            continue;
        const std::string prefix = "m" + std::to_string(i) + "Par_";
        addEnums(prefix.c_str(), cf.mappings[i].params.enumParameters);
        addBools(prefix.c_str(), cf.mappings[i].params.boolParameters);
        addFuncs(prefix.c_str(), cf.mappings[i].params.funcParameters);
        addComplexSpecs(prefix.c_str(), cf.mappings[i].params.complexParameters);
    }
    return flags;
}

cl_int clCore::compileNewKernel(clKernelContainer& kc, const std::string& fullCLcode,
    const std::string kernelFunctionName, const bool useDouble, const std::string& extraFlags)
{
    std::vector<std::string> programStrings{ fullCLcode };
    kc.program = cl::Program(this->context, programStrings, &kc.errors.programError);
    // Single-precision constants prevent unsuffixed float literals in fragments
    // from silently promoting expressions to slow FP64 in float mode.
    // Avoid -cl-finite-math-only (and thus -cl-fast-relaxed-math) because
    // diverging orbits can produce Inf/NaN before bailout.
    std::string buildOpts = useDouble
        ? "-cl-std=CL1.2 -cl-unsafe-math-optimizations -cl-denorms-are-zero"
        : "-cl-std=CL1.2 -cl-unsafe-math-optimizations -cl-denorms-are-zero -cl-single-precision-constant";
    if (this->supportsInt64Atomics)
        buildOpts += " -DFLAME_ACCUM_UINT64";
    buildOpts += extraFlags;
    kc.errors.compileError = kc.program.build({ this->device }, buildOpts.c_str());
    if (kc.errors.compileError != CL_SUCCESS) {
        kc.program.getBuildInfo(this->device, CL_PROGRAM_BUILD_LOG, &kc.buildLog);
        return kc.errors.compileError;
    }
    kc.kernel = cl::Kernel(kc.program, kernelFunctionName.c_str(), &kc.errors.kernelError);
    if (kc.errors.kernelError != CL_SUCCESS) {
        std::cerr << "Failed to create kernel. Error code: " << kc.errors.kernelError << std::endl;
        return kc.errors.kernelError;
    }
    else {
        std::cout << kernelFunctionName << " created successfully.\n";
    }
    kc.argumentCount = 0;
    kc.need = false;
    return CL_SUCCESS;
}

void clCore::releaseLayerBuffers(clLayerState& ls) const
{
    if (ls.pinnedReadbackPtr && ls.pinnedReadbackBuffer())
    {
        this->queue.enqueueUnmapMemObject(ls.pinnedReadbackBuffer, ls.pinnedReadbackPtr);
        this->queue.finish();
        ls.pinnedReadbackPtr = nullptr;
    }
    ls.pinnedReadbackBuffer = cl::Buffer();
    ls.imgHalfBuffer = cl::Buffer();
    ls.imgIntRGBABuffer = cl::Buffer();
    ls.accumBufferBytes = 0;
    ls.currentRenderSize = 0;
}

void clCore::setDefaultFractalArguments(clLayerState& ls, const clFractal& cf)
{
    const int pixelCount = cf.image.size.x * cf.image.size.y;
    cl_int err;
    const size_t accumElemSize = (cf.mode >= 1 && this->supportsInt64Atomics)
        ? sizeof(cl_ulong)
        : sizeof(cl_uint);
    const size_t accumBytes = 4 * accumElemSize * static_cast<size_t>(pixelCount);
    // (Re)allocate the per-pixel buffers only when the image size or
    // accumulation element width changed; the accumulation buffer is cleared
    // on the device for every new render.
    if (pixelCount != ls.currentRenderSize)
    {
        releaseLayerBuffers(ls);
        ls.currentRenderSize = pixelCount;
        ls.imgIntRGBABuffer = cl::Buffer(this->context, CL_MEM_READ_WRITE, accumBytes, nullptr, &err);
        ls.accumBufferBytes = accumBytes;
        checkError(err, "Creating accumulation buffer", cf.verbosity);
        const size_t halfBytes = sizeof(HalfColor) * static_cast<size_t>(pixelCount);
        ls.imgHalfBuffer = cl::Buffer(this->context, CL_MEM_WRITE_ONLY, halfBytes, nullptr, &err);
        checkError(err, "Creating image buffer", cf.verbosity);
        ls.pinnedReadbackBuffer = cl::Buffer(this->context, CL_MEM_READ_WRITE | CL_MEM_ALLOC_HOST_PTR, halfBytes, nullptr, &err);
        checkError(err, "Creating pinned readback buffer", cf.verbosity);
        if (err == CL_SUCCESS)
        {
            ls.pinnedReadbackPtr = this->queue.enqueueMapBuffer(
                ls.pinnedReadbackBuffer, CL_TRUE, CL_MAP_READ | CL_MAP_WRITE, 0, halfBytes, nullptr, nullptr, &err);
            if (err != CL_SUCCESS) ls.pinnedReadbackPtr = nullptr;
        }
    }
    else if (accumBytes != ls.accumBufferBytes)
    {
        ls.imgIntRGBABuffer = cl::Buffer(this->context, CL_MEM_READ_WRITE, accumBytes, nullptr, &err);
        ls.accumBufferBytes = accumBytes;
        checkError(err, "Resizing accumulation buffer", cf.verbosity);
    }
    err = this->queue.enqueueFillBuffer(ls.imgIntRGBABuffer, cl_uint(0), 0, accumBytes);
    checkError(err, "Clearing accumulation buffer", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::IMAGE_SIZE), cf.image.size, "image_size", cf.verbosity);
    if (cf.useDouble)
    {
        const cl_double4 complexSubplane = { cf.image.center.x, cf.image.center.y, cf.image.span.x, cf.image.span.y };
        err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::COMPLEX_SUBPLANE), complexSubplane, "complex_subplane", cf.verbosity);
        const cl_double2 rot = { cf.image.rotation().x, cf.image.rotation().y };
        err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::ROTATION), rot, "rotation", cf.verbosity);
    }
    else
    {
        const cl_float4 complexSubplane = { static_cast<float>(cf.image.center.x), static_cast<float>(cf.image.center.y), static_cast<float>(cf.image.span.x), static_cast<float>(cf.image.span.y) };
        err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::COMPLEX_SUBPLANE), complexSubplane, "complex_subplane", cf.verbosity);
        const cl_float2 rot = { static_cast<float>(cf.image.rotation().x), static_cast<float>(cf.image.rotation().y) };
        err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::ROTATION), rot, "rotation", cf.verbosity);
    }
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::ITERATIONS), cf.maxIter, "iterations", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::BAILOUT), cf.bailout, "bailout", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::GRADIENT_LENGTH), cf.gradient.fineLength, "gradient_length", cf.verbosity);
    // Reuse the device gradient buffer and only upload when the gradient changes.
    // Pre-convert from sRGB to premultiplied linear light in [0, 1] on the host
    // so getColor() avoids per-lookup pow() calls on the GPU (flame mode scales
    // to 65536x/256x fixed-point inside toColor4(), while escape-time
    // accumulates full-precision floats). Each segment stores its start (i+)
    // and end ((i+1)-) color as an adjacent pair so coincident nodes produce an
    // exact step discontinuity without any blend bleed.
    if (!ls.gradientBuffer() ||
        ls.uploadedGradient != cf.gradient.fineColors ||
        ls.uploadedGradientEnd != cf.gradient.fineColorsEnd)
    {
        const size_t nColors = static_cast<size_t>(cf.gradient.fineLength);
        const bool hasEnd = (cf.gradient.fineColorsEnd.size() == nColors);
        ls.linearGradientStaging.resize(2 * nColors);
        for (size_t i = 0; i < nColors; ++i)
        {
            const color& c0 = cf.gradient.fineColors[i];
            const color& c1 = hasEnd ? cf.gradient.fineColorsEnd[i] : cf.gradient.fineColors[(i + 1) % nColors];
            const float a0 = clamp(c0.a);
            const float a1 = clamp(c1.a);
            // Premultiply linear RGB by alpha so anti-aliased multi-sample averages
            // (escape time) and alpha-weighted hit averages (flame) never bleed
            // transparent sample colors or divide RGB by small alpha.
            ls.linearGradientStaging[2 * i] = {
                sRGBtoLinear(c0.r) * a0,
                sRGBtoLinear(c0.g) * a0,
                sRGBtoLinear(c0.b) * a0,
                a0
            };
            ls.linearGradientStaging[2 * i + 1] = {
                sRGBtoLinear(c1.r) * a1,
                sRGBtoLinear(c1.g) * a1,
                sRGBtoLinear(c1.b) * a1,
                a1
            };
        }
        const size_t bytes = sizeof(cl_float4) * 2 * nColors;
        if (!ls.gradientBuffer() || ls.uploadedGradient.size() != nColors)
        {
            ls.gradientBuffer = cl::Buffer(this->context, CL_MEM_READ_ONLY, bytes, nullptr, &err);
            checkError(err, "Creating gradient buffer", cf.verbosity);
        }
        err = this->queue.enqueueWriteBuffer(ls.gradientBuffer, CL_FALSE, 0, bytes, ls.linearGradientStaging.data());
        checkError(err, "Uploading gradient buffer", cf.verbosity);
        ls.uploadedGradient = cf.gradient.fineColors;
        ls.uploadedGradientEnd = cf.gradient.fineColorsEnd;
    }
    setReusedBufferArgument(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::GRADIENT_COLORS), ls.gradientBuffer, "gradient_colors", cf.verbosity);
    setReusedBufferArgument(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::IMG_INT_RGBA), ls.imgIntRGBABuffer, "img", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::FLAME_POINT_SELECTION), cf.flamePointSelection, "flamePointSelection", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::FLAME_WARMUP), cf.flameWarmup, "flameWarmup", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::FRACTAL_MODE), cf.mode, "fractal mode", cf.verbosity);
    const int numTileRows = (cf.image.size.y + WG_Y - 1) / WG_Y;
    const cl_int3 defaultBand = { 0, numTileRows, 1 };
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::BAND_INFO), defaultBand, "band_info", cf.verbosity);
    const cl_float2 gradientShift = {
        Gradient::wrapShift(cf.gradient.shift + cf.insideGradientShift),
        Gradient::wrapShift(cf.gradient.shift + cf.outsideGradientShift)
    };
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::GRADIENT_SHIFT), gradientShift, "gradient_shift", cf.verbosity);
    const cl_int2 transferFunc = {
        static_cast<cl_int>(sanitizeColorTransferFunction(cf.insideTransferFunction)),
        static_cast<cl_int>(sanitizeColorTransferFunction(cf.outsideTransferFunction))
    };
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::TRANSFER_FUNC), transferFunc, "transfer_func", cf.verbosity);
    auto toPremulLinear = [](const color& c) -> cl_float4 {
        const float a = clamp(c.a);
        return {
            sRGBtoLinear(c.r) * a,
            sRGBtoLinear(c.g) * a,
            sRGBtoLinear(c.b) * a,
            a
        };
    };
    const cl_float4 insideSolidColor = toPremulLinear(cf.insideSolidColor);
    const cl_float4 outsideSolidColor = toPremulLinear(cf.outsideSolidColor);
    const cl_float4 mappingSolidColor = toPremulLinear(cf.mappingSolidColor);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::INSIDE_SOLID_COLOR), insideSolidColor, "inside_solid_color", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::OUTSIDE_SOLID_COLOR), outsideSolidColor, "outside_solid_color", cf.verbosity);
    const cl_float2 colorDensity = {
        sanitizeColorDensity(cf.insideColorDensity),
        sanitizeColorDensity(cf.outsideColorDensity)
    };
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::COLOR_DENSITY), colorDensity, "color_density", cf.verbosity);
    err = setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::MAPPING_SOLID_COLOR), mappingSolidColor, "mapping_solid_color", cf.verbosity);
    ls.fractalKernel.argumentCount = 19;
    // the image kernel reads and writes the same buffers
    setReusedBufferArgument(ls.imgKernel.kernel, 0, ls.imgIntRGBABuffer, "intImgBuffer", cf.verbosity);
    setReusedBufferArgument(ls.imgKernel.kernel, 2, ls.imgHalfBuffer, "imgHalfColorValues", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 8, ls.currentRenderSize, "pixel count", cf.verbosity);
    // Record completion of the async fill/upload on queue 0 so secondQueue can
    // wait for it without blocking the host.
    this->queue.enqueueMarkerWithWaitList(nullptr, &ls.setupDone);
}

void clCore::setFractalParameterArgs(clLayerState& ls, const clFractal& cf)
{
    int ac = ls.fractalKernel.argumentCount;
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.fractalParameterMaps.integerParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.insideColoringParameterMaps.integerParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.outsideColoringParameterMaps.integerParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.fractalParameterMaps.boolParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.insideColoringParameterMaps.boolParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.outsideColoringParameterMaps.boolParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.fractalParameterMaps.colorParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.insideColoringParameterMaps.colorParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.outsideColoringParameterMaps.colorParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.fractalParameterMaps.enumParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.insideColoringParameterMaps.enumParameters, ac, cf.verbosity);
    setMapOfArgs(ls.fractalKernel.kernel, cf.params.outsideColoringParameterMaps.enumParameters, ac, cf.verbosity);
    for (const MappingSlot& m : cf.mappings)
    {
        if (!m.enabled) continue;
        setMapOfArgs(ls.fractalKernel.kernel, m.params.integerParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, m.params.boolParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, m.params.colorParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, m.params.enumParameters, ac, cf.verbosity);
    }
    if (cf.useDouble)
    {
        setMapOfArgs(ls.fractalKernel.kernel, cf.params.fractalParameterMaps.realParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, cf.params.fractalParameterMaps.complexParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, cf.params.outsideColoringParameterMaps.realParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, cf.params.outsideColoringParameterMaps.complexParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, cf.params.insideColoringParameterMaps.realParameters, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, cf.params.insideColoringParameterMaps.complexParameters, ac, cf.verbosity);
        for (const MappingSlot& m : cf.mappings)
        {
            if (!m.enabled) continue;
            setMapOfArgs(ls.fractalKernel.kernel, m.params.realParameters, ac, cf.verbosity);
            setMapOfArgs(ls.fractalKernel.kernel, m.params.complexParameters, ac, cf.verbosity);
        }
    }
    else
    {
        parameterMapFloat floatArgumentMapF = argumentMapFloatCast(cf.params.fractalParameterMaps.realParameters);
        parameterMapComplexFloat complexFloatArgumentMapF = argumentMapFloatCast(cf.params.fractalParameterMaps.complexParameters);
        parameterMapFloat floatArgumentMapCO = argumentMapFloatCast(cf.params.outsideColoringParameterMaps.realParameters);
        parameterMapComplexFloat complexFloatArgumentMapCO = argumentMapFloatCast(cf.params.outsideColoringParameterMaps.complexParameters);
        parameterMapFloat floatArgumentMapCI = argumentMapFloatCast(cf.params.insideColoringParameterMaps.realParameters);
        parameterMapComplexFloat complexFloatArgumentMapCI = argumentMapFloatCast(cf.params.insideColoringParameterMaps.complexParameters);
        setMapOfArgs(ls.fractalKernel.kernel, floatArgumentMapF, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, complexFloatArgumentMapF, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, floatArgumentMapCO, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, complexFloatArgumentMapCO, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, floatArgumentMapCI, ac, cf.verbosity);
        setMapOfArgs(ls.fractalKernel.kernel, complexFloatArgumentMapCI, ac, cf.verbosity);
        for (const MappingSlot& m : cf.mappings)
        {
            if (!m.enabled) continue;
            parameterMapFloat floatArgumentMapM = argumentMapFloatCast(m.params.realParameters);
            parameterMapComplexFloat complexFloatArgumentMapM = argumentMapFloatCast(m.params.complexParameters);
            setMapOfArgs(ls.fractalKernel.kernel, floatArgumentMapM, ac, cf.verbosity);
            setMapOfArgs(ls.fractalKernel.kernel, complexFloatArgumentMapM, ac, cf.verbosity);
        }
    }
}

void clCore::compileFractalKernel(clLayerState& ls, const std::string& fullCLcode,
    const bool useDouble, const std::string& specFlags)
{
    ls.useLaneRefill = (fullCLcode.find("#define USE_LANE_REFILL") != std::string::npos);
    ls.fractalCode = fullCLcode;
    ls.fractalUseDouble = useDouble;
    ls.specializedKernels.clear();
    ls.activeSpecFlags = specFlags;
    if (this->compileNewKernel(ls.fractalKernel, fullCLcode, "computeLoop", useDouble, specFlags) == CL_SUCCESS)
        ls.specializedKernels[specFlags] = ls.fractalKernel;
}

bool clCore::ensureSpecializedKernel(clLayerState& ls, const clFractal& cf)
{
    const std::string specFlags = buildSpecializationFlags(cf);
    if (specFlags == ls.activeSpecFlags)
        return true;
    auto it = ls.specializedKernels.find(specFlags);
    if (it != ls.specializedKernels.end())
    {
        ls.fractalKernel = it->second;
        ls.activeSpecFlags = specFlags;
        return true;
    }
    if (ls.fractalCode.empty())
        return false;
    constexpr size_t maxCachedSpecializations = 32;
    if (ls.specializedKernels.size() >= maxCachedSpecializations)
        ls.specializedKernels.clear();
    clKernelContainer kc;
    if (this->compileNewKernel(kc, ls.fractalCode, "computeLoop", ls.fractalUseDouble, specFlags) != CL_SUCCESS)
        return false;
    ls.specializedKernels[specFlags] = kc;
    ls.fractalKernel = kc;
    ls.activeSpecFlags = specFlags;
    return true;
}

void clCore::enqueueFractalBand(clLayerState& ls, const int firstTileRow, const int tileRowCount,
    const int tileRowStride, const int imageWidth, const int batchSamples, const int queueIndex,
    cl::Event& done, const cl::Event* waitEvent) const
{
    const cl_int3 bandInfo = { firstTileRow, tileRowCount, tileRowStride };
    cl_int err = ls.fractalKernel.kernel.setArg(static_cast<int>(FractalKernelArg::BAND_INFO), bandInfo);
    if (err != CL_SUCCESS)
        std::cerr << "Failed to set band_info argument. Error code: " << err << std::endl;
    const cl::CommandQueue& q = queueIndex == 0 ? this->queue : this->secondQueue;
    std::vector<cl::Event> waitList;
    if (waitEvent && (*waitEvent)())
        waitList.push_back(*waitEvent);
    if (ls.useLaneRefill)
    {
        constexpr uint64_t wgSize = static_cast<uint64_t>(WG_X * WG_Y);
        constexpr uint64_t targetWorkPerGroup = 512;
        constexpr uint64_t maxGroups = 1024;
        const uint64_t totalWork = static_cast<uint64_t>(tileRowCount) * WG_Y * imageWidth * std::max(batchSamples, 1);
        const uint64_t numGroups = std::clamp<uint64_t>((totalWork + targetWorkPerGroup - 1) / targetWorkPerGroup, 1, maxGroups);
        err = q.enqueueNDRangeKernel(ls.fractalKernel.kernel, cl::NullRange,
            cl::NDRange(numGroups * wgSize), cl::NDRange(wgSize),
            waitList.empty() ? nullptr : &waitList, &done);
    }
    else
    {
        const cl_int globalX = (imageWidth + WG_X - 1) / WG_X * WG_X;
        const cl_int globalY = tileRowCount * WG_Y;
        err = q.enqueueNDRangeKernel(ls.fractalKernel.kernel, cl::NullRange,
            cl::NDRange(globalX, globalY), cl::NDRange(WG_X, WG_Y),
            waitList.empty() ? nullptr : &waitList, &done);
    }
    if (err != CL_SUCCESS)
        std::cerr << "Failed to enqueue kernel. Error code: " << err << std::endl;
    q.flush();
}

void clCore::finishQueues() const
{
    this->queue.finish();
    this->secondQueue.finish();
}

void clCore::compileImgKernel(clLayerState& ls)
{
    const std::string img_processing_kernel = readCLFragmentFromFile("clFragments/imgKernel.cl");
    this->compileNewKernel(ls.imgKernel, img_processing_kernel, "imgProcessing");
}

void clCore::setImgKernelArguments(clLayerState& ls, const clFractal& cf, const flameRenderSettings& frs, const uint32_t samples)
{
    cl_int err;
    const uint32_t densityScale = std::max<uint32_t>(samples, 1u);
    const cl_int3 sampling_info = { static_cast<cl_int>(samples), static_cast<cl_int>(samples), cf.image.target_sample_count };
    err = setKernelArg(ls.imgKernel.kernel, 1, densityScale, "flame density scale", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 3, sampling_info, "sampling info", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 4, cf.mode, "image processing mode (escape time/flame)", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 5, frs.brightness, "flame render brightness", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 6, frs.gamma, "flame render gamma", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 7, frs.vibrancy, "flame render vibrancy", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 9, frs.gammaThreshold, "flame render gamma threshold", cf.verbosity);
    err = setKernelArg(ls.imgKernel.kernel, 10, frs.highlightPower, "flame render highlight power", cf.verbosity);
    ls.imgKernel.argumentCount = 11;
}

void clCore::runImgKernel(clLayerState& ls) const
{
    cl_int local_size = WG_SIZE;
    cl_int global_size = static_cast<cl_int>(std::ceil(ls.currentRenderSize / static_cast<float>(local_size)) * local_size);
    cl_int err = CL_SUCCESS;
    cl::NDRange global_range(global_size);
    cl::NDRange local_range(local_size);
    err = this->queue.enqueueNDRangeKernel(ls.imgKernel.kernel, cl::NullRange, global_range, local_range);
    if (err != CL_SUCCESS) {
        std::cerr << "Failed to enqueue image kernel. Error code: " << err << std::endl;
    }
}

void clCore::getImg(clLayerState& ls, std::vector<HalfColor>& img) const
{
    const size_t n = static_cast<size_t>(ls.currentRenderSize);
    const size_t bytes = sizeof(HalfColor) * n;
    img.resize(n);
    if (ls.pinnedReadbackPtr)
    {
        queue.enqueueReadBuffer(ls.imgHalfBuffer, CL_TRUE, 0, bytes, ls.pinnedReadbackPtr);
        std::memcpy(img.data(), ls.pinnedReadbackPtr, bytes);
    }
    else
    {
        queue.enqueueReadBuffer(ls.imgHalfBuffer, CL_TRUE, 0, bytes, img.data());
    }
}
