// Headless GPU benchmark runner for GPUtopia2 .clf fractal cases.
//
// Loads one or more .clf files via stackFile::fromJson, builds and compiles
// their OpenCL kernels, and renders them through GpuWorker using the same
// scheduling parameters as the interactive app (or in single-batch mode).
// Outputs structured JSON (via --json-out) and human-readable progress to stderr.
//
// Exits with 77 when OpenCL cannot be initialised (matching scheduler_test).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

#include "cl_core.h"
#include "cl_fractal.h"
#include "color.h"
#include "gpu_worker.h"
#include "json.hpp"
#include "log.h"
#include "stack_file.h"

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace
{
#ifndef CL_DEVICE_BOARD_NAME_AMD
constexpr cl_device_info kClDeviceBoardNameAmd = 0x4038;
#else
constexpr cl_device_info kClDeviceBoardNameAmd = CL_DEVICE_BOARD_NAME_AMD;
#endif

	std::string trimString(std::string s)
	{
		while (!s.empty() && (s.back() == '\0' || s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
			s.pop_back();
		size_t start = 0;
		while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n'))
			++start;
		return s.substr(start);
	}

	fs::path executableDir()
	{
#if defined(_WIN32)
		wchar_t exePath[32768];
		DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(sizeof(exePath) / sizeof(exePath[0])));
		if (len > 0 && len < sizeof(exePath) / sizeof(exePath[0]))
			return fs::path(exePath).parent_path();
#elif defined(__linux__)
		char exePath[4096];
		ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
		if (len > 0)
		{
			exePath[len] = '\0';
			return fs::path(exePath).parent_path();
		}
#endif
		return fs::current_path();
	}

	const char* modeName(const int mode)
	{
		switch (mode)
		{
		case 0: return "Escape Time";
		case 1: return "Flame";
		case 2: return "Flame (Gaussian)";
		default: return "Unknown";
		}
	}

	std::string fragmentBaseName(const std::string& p)
	{
		const size_t slash = p.find_last_of("/\\");
		return (slash == std::string::npos) ? p : p.substr(slash + 1);
	}

	// Query OpenCL platform/device metadata matching clCore::setContext().
	json queryOpenCLInfo()
	{
		cl::Platform platform;
		const cl_int perr = cl::Platform::get(&platform);
		if (perr != CL_SUCCESS)
			throw std::runtime_error("cl::Platform::get failed with code " + std::to_string(perr));

		std::vector<cl::Device> allDevices;
		platform.getDevices(CL_DEVICE_TYPE_ALL, &allDevices);
		if (allDevices.empty())
			throw std::runtime_error("No OpenCL devices found.");

		const cl::Device& dev = allDevices[0];

		auto getStr = [&](cl_device_info param) -> std::string {
			std::string out;
			if (dev.getInfo(param, &out) == CL_SUCCESS)
				return trimString(out);
			return {};
		};

		std::string boardName;
		{
			size_t sz = 0;
			if (clGetDeviceInfo(dev(), kClDeviceBoardNameAmd, 0, nullptr, &sz) == CL_SUCCESS && sz > 0)
			{
				std::string buf(sz, '\0');
				if (clGetDeviceInfo(dev(), kClDeviceBoardNameAmd, sz, buf.data(), nullptr) == CL_SUCCESS)
					boardName = trimString(buf);
			}
		}

		cl_uint computeUnits = 0;
		cl_uint maxClockMhz = 0;
		cl_ulong globalMemBytes = 0;
		size_t maxWorkGroupSize = 0;
		dev.getInfo(CL_DEVICE_MAX_COMPUTE_UNITS, &computeUnits);
		dev.getInfo(CL_DEVICE_MAX_CLOCK_FREQUENCY, &maxClockMhz);
		dev.getInfo(CL_DEVICE_GLOBAL_MEM_SIZE, &globalMemBytes);
		dev.getInfo(CL_DEVICE_MAX_WORK_GROUP_SIZE, &maxWorkGroupSize);

		const std::string exts = getStr(CL_DEVICE_EXTENSIONS);

		json info;
		info["platform_name"] = trimString(platform.getInfo<CL_PLATFORM_NAME>());
		info["platform_vendor"] = trimString(platform.getInfo<CL_PLATFORM_VENDOR>());
		info["platform_version"] = trimString(platform.getInfo<CL_PLATFORM_VERSION>());
		info["device_name"] = getStr(CL_DEVICE_NAME);
		info["device_board_name"] = boardName;
		info["device_vendor"] = getStr(CL_DEVICE_VENDOR);
		info["driver_version"] = getStr(CL_DRIVER_VERSION);
		info["device_version"] = getStr(CL_DEVICE_VERSION);
		info["opencl_c_version"] = getStr(CL_DEVICE_OPENCL_C_VERSION);
		info["compute_units"] = computeUnits;
		info["max_clock_mhz"] = maxClockMhz;
		info["global_mem_bytes"] = static_cast<uint64_t>(globalMemBytes);
		info["max_work_group_size"] = static_cast<uint64_t>(maxWorkGroupSize);
		info["fp64_supported"] = (exts.find("cl_khr_fp64") != std::string::npos);
		info["priority_hints_supported"] = (exts.find("cl_khr_priority_hints") != std::string::npos);
		return info;
	}

	GpuResult waitOneResult(GpuWorker& gpu)
	{
		while (true)
		{
			auto results = gpu.takeResults();
			if (!results.empty())
				return std::move(results.front());
			std::this_thread::sleep_for(std::chrono::microseconds(100));
		}
	}

	struct ImageStats
	{
		double meanLuma = 0.0;
		uint64_t nonFinitePixels = 0;
	};

	ImageStats computeImageStats(const std::vector<HalfColor>& img)
	{
		ImageStats st;
		if (img.empty())
			return st;
		double sum = 0.0;
		uint64_t valid = 0;
		for (const HalfColor& hc : img)
		{
			const color c = halfToColor(hc);
			if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) || !std::isfinite(c.a))
			{
				st.nonFinitePixels++;
			}
			else
			{
				sum += (static_cast<double>(c.r) + static_cast<double>(c.g) + static_cast<double>(c.b)) / 3.0;
				valid++;
			}
		}
		if (valid > 0)
			st.meanLuma = sum / static_cast<double>(valid);
		return st;
	}

	struct RunMeasurement
	{
		double renderSeconds = 0.0;
		double kernelSeconds = 0.0;
		double overheadSeconds = 0.0;
		double firstSampleMs = 0.0;
		bool hasFirstSample = false;
		int previewCount = 0;
		int batchCount = 0;
		uint32_t samplesDone = 0;
		ImageStats imageStats;
	};

	RunMeasurement renderLayerOnce(GpuWorker& gpu, const uint64_t layerId,
		const std::shared_ptr<const clFractal>& cfPtr, const bool batchMode)
	{
		// Mirrors layer_scheduler.cpp constants for scheduler mode.
		constexpr double maxRenderJobSeconds = 1.0;
		constexpr double minPreviewJobSeconds = 0.05;

		const clFractal& cf = *cfPtr;
		const uint32_t target = cf.image.target_sample_count;
		auto token = std::make_shared<std::atomic<uint64_t>>(1);

		RunMeasurement m;
		uint32_t current = 0;
		uint32_t nextUpdate = 1;
		const auto renderStart = Clock::now();
		std::vector<HalfColor> lastImage;

		while (current < target)
		{
			GpuJob job;
			job.kind = GpuJob::Kind::Render;
			job.layer = layerId;
			job.token = token;
			job.generation = 1;
			job.fractal = cfPtr;
			job.sampleStart = current;
			job.samplesPerRun = cf.samples_per_kernel_run;
			job.frs = cf.frs;

			if (batchMode)
			{
				job.sampleEnd = target;
				job.nextPreviewSample = 0;
				job.minPreviewSeconds = 0.0;
				job.maxSeconds = 0.0;
			}
			else if (current == 0)
			{
				job.sampleEnd = std::min(nextUpdate, target);
				job.maxSeconds = maxRenderJobSeconds;
			}
			else
			{
				job.sampleEnd = target;
				job.nextPreviewSample = std::min(nextUpdate, target);
				job.minPreviewSeconds = minPreviewJobSeconds;
				job.maxSeconds = maxRenderJobSeconds;
			}

			gpu.submit(std::move(job));
			GpuResult r = waitOneResult(gpu);
			const auto now = Clock::now();

			if (r.cancelled)
				throw std::runtime_error("Render job unexpectedly cancelled");

			if (!batchMode && current == 0)
			{
				m.firstSampleMs = std::chrono::duration<double, std::milli>(now - renderStart).count();
				m.hasFirstSample = true;
			}

			for (const float t : r.timings)
				m.kernelSeconds += static_cast<double>(t);
			m.batchCount += static_cast<int>(r.timings.size());
			m.previewCount++;
			current = r.samplesDone;

			if (!lastImage.empty())
				gpu.recycleImage(std::move(lastImage));
			lastImage = std::move(r.image);

			while (nextUpdate <= current && nextUpdate < target)
				nextUpdate = std::min(nextUpdate * 2, target);
			if (current == 0)
				break; // safety against zero progress
		}

		const auto renderEnd = Clock::now();
		m.renderSeconds = std::chrono::duration<double>(renderEnd - renderStart).count();
		m.overheadSeconds = std::max(0.0, m.renderSeconds - m.kernelSeconds);
		m.samplesDone = current;
		m.imageStats = computeImageStats(lastImage);
		if (!lastImage.empty())
			gpu.recycleImage(std::move(lastImage));
		return m;
	}

	double medianOf(std::vector<double> vals)
	{
		if (vals.empty()) return 0.0;
		std::sort(vals.begin(), vals.end());
		const size_t n = vals.size();
		if (n % 2 == 1)
			return vals[n / 2];
		return 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
	}

	double meanOf(const std::vector<double>& vals)
	{
		if (vals.empty()) return 0.0;
		return std::accumulate(vals.begin(), vals.end(), 0.0) / static_cast<double>(vals.size());
	}

	void printUsage(const char* prog)
	{
		std::fprintf(stderr,
			"Usage: %s [options] [case1.clf ...]\n"
			"Options:\n"
			"  --dir <path>          Load all *.clf files in <path> (sorted)\n"
			"  --runs <N>            Measured render runs per case (default: 1)\n"
			"  --warmup-runs <N>     Untimed warmup runs per case (default: 0)\n"
			"  --no-device-warmup    Skip initial GPU device warmup\n"
			"  --mode <scheduler|batch>  Render dispatch mode (default: scheduler)\n"
			"  --asset-dir <path>    Directory containing clFragments/ (default: executable dir)\n"
			"  --json-out <path>     Write structured JSON report to <path> ('-' for stdout)\n"
			"  --device-info         Print OpenCL device info JSON and exit\n"
			"  -h, --help            Show this help\n",
			prog);
	}
}

int main(int argc, char** argv)
{
	g_logLevel = LogLevel::Error;

	std::vector<fs::path> clfFiles;
	std::vector<fs::path> scanDirs;
	fs::path assetDir;
	std::string jsonOutPath;
	int runs = 1;
	int warmupRuns = 0;
	bool deviceWarmup = true;
	bool batchMode = false;
	bool deviceInfoOnly = false;

	for (int i = 1; i < argc; ++i)
	{
		const std::string arg = argv[i];
		auto needVal = [&](const char* flag) -> std::string {
			if (i + 1 >= argc)
			{
				std::fprintf(stderr, "Missing value for %s\n", flag);
				std::exit(2);
			}
			return argv[++i];
		};

		if (arg == "-h" || arg == "--help")
		{
			printUsage(argv[0]);
			return 0;
		}
		else if (arg == "--dir")
			scanDirs.push_back(fs::absolute(needVal("--dir")));
		else if (arg == "--runs")
			runs = std::max(1, std::stoi(needVal("--runs")));
		else if (arg == "--warmup-runs")
			warmupRuns = std::max(0, std::stoi(needVal("--warmup-runs")));
		else if (arg == "--no-device-warmup")
			deviceWarmup = false;
		else if (arg == "--mode")
		{
			const std::string m = needVal("--mode");
			if (m == "scheduler") batchMode = false;
			else if (m == "batch") batchMode = true;
			else
			{
				std::fprintf(stderr, "Invalid --mode '%s' (expected 'scheduler' or 'batch')\n", m.c_str());
				return 2;
			}
		}
		else if (arg == "--asset-dir")
			assetDir = fs::absolute(needVal("--asset-dir"));
		else if (arg == "--json-out")
		{
			const std::string p = needVal("--json-out");
			jsonOutPath = (p == "-") ? p : fs::absolute(p).string();
		}
		else if (arg == "--device-info")
			deviceInfoOnly = true;
		else if (!arg.empty() && arg[0] == '-')
		{
			std::fprintf(stderr, "Unknown option: %s\n", arg.c_str());
			printUsage(argv[0]);
			return 2;
		}
		else
		{
			clfFiles.push_back(fs::absolute(arg));
		}
	}

	for (const fs::path& dir : scanDirs)
	{
		if (!fs::exists(dir) || !fs::is_directory(dir))
		{
			std::fprintf(stderr, "Directory not found: %s\n", dir.string().c_str());
			return 2;
		}
		std::vector<fs::path> found;
		for (const auto& entry : fs::directory_iterator(dir))
		{
			if (entry.is_regular_file() && entry.path().extension() == ".clf")
				found.push_back(entry.path());
		}
		std::sort(found.begin(), found.end());
		clfFiles.insert(clfFiles.end(), found.begin(), found.end());
	}

	if (assetDir.empty())
		assetDir = executableDir();

	// Query OpenCL device metadata first; exit 77 if no usable device exists.
	json openclInfo;
	try
	{
		openclInfo = queryOpenCLInfo();
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "SKIP: no usable OpenCL device (%s)\n", e.what());
		return 77;
	}

	if (deviceInfoOnly)
	{
		const std::string text = openclInfo.dump(2) + "\n";
		if (jsonOutPath.empty() || jsonOutPath == "-")
			std::fwrite(text.data(), 1, text.size(), stdout);
		else
		{
			std::ofstream out(jsonOutPath);
			out << text;
		}
		return 0;
	}

	if (clfFiles.empty())
	{
		std::fprintf(stderr, "No .clf benchmark cases specified.\n");
		printUsage(argv[0]);
		return 2;
	}

	// Switch to assetDir so relative clFragments/ lookups work like in main.cpp.
	try
	{
		fs::current_path(assetDir);
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "Failed to change directory to asset dir '%s': %s\n",
			assetDir.string().c_str(), e.what());
		return 1;
	}

	// Redirect std::cout during GPU worker calls because clCore logs to stdout.
	std::ofstream nullStream;
	std::streambuf* origCout = std::cout.rdbuf();
	std::ostringstream clLogSink;
	std::cout.rdbuf(clLogSink.rdbuf());

	std::unique_ptr<GpuWorker> gpuOwner;
	try
	{
		gpuOwner = std::make_unique<GpuWorker>();
	}
	catch (const std::exception& e)
	{
		std::cout.rdbuf(origCout);
		std::fprintf(stderr, "SKIP: failed to initialize GpuWorker (%s)\n", e.what());
		return 77;
	}
	GpuWorker& gpu = *gpuOwner;

	// Optional brief device warmup so the first benchmark case does not pay
	// one-time GPU power-state ramp or OpenCL runtime initialization latency.
	if (deviceWarmup)
	{
		const uint64_t warmupLayer = 1;
		{
			GpuJob imgJob;
			imgJob.kind = GpuJob::Kind::CompileImg;
			imgJob.layer = warmupLayer;
			gpu.submit(std::move(imgJob));
			GpuResult r = waitOneResult(gpu);
			if (!r.build.ok())
			{
				std::cout.rdbuf(origCout);
				std::fprintf(stderr, "Failed to compile imgKernel during warmup:\n%s\n", r.build.buildLog.c_str());
				return 1;
			}
		}
		clFractal warm;
		warm.image.size = clSize(640, 360);
		warm.image.targetQuality = 3;
		warm.image.updateComplexSubplane();
		warm.image.resetStatus();
		if (warm.makeCLCode(NEW_FILES))
		{
			GpuJob compJob;
			compJob.kind = GpuJob::Kind::CompileFractal;
			compJob.layer = warmupLayer;
			compJob.compileSeq = 1;
			compJob.code = warm.fullCLcode;
			compJob.specFlags = buildSpecializationFlags(warm);
			compJob.useDouble = warm.useDouble;
			gpu.submit(std::move(compJob));
			GpuResult cr = waitOneResult(gpu);
			if (cr.build.ok())
			{
				auto warmPtr = std::make_shared<const clFractal>(warm);
				(void)renderLayerOnce(gpu, warmupLayer, warmPtr, true);
			}
		}
		GpuJob relJob;
		relJob.kind = GpuJob::Kind::Release;
		relJob.layer = warmupLayer;
		gpu.submit(std::move(relJob));
		(void)waitOneResult(gpu);
	}

	json report;
	report["mode"] = batchMode ? "batch" : "scheduler";
	report["runs_per_case"] = runs;
	report["warmup_runs_per_case"] = warmupRuns;
	report["device_warmup"] = deviceWarmup;
	report["opencl"] = openclInfo;
	report["cases"] = json::array();

	uint64_t nextLayerId = 100;
	int failedCases = 0;

	std::fprintf(stderr, "Running %zu benchmark case(s) on %s (%s) [mode=%s, runs=%d]\n",
		clfFiles.size(),
		openclInfo["device_board_name"].get<std::string>().empty()
			? openclInfo["device_name"].get<std::string>().c_str()
			: openclInfo["device_board_name"].get<std::string>().c_str(),
		openclInfo["device_name"].get<std::string>().c_str(),
		batchMode ? "batch" : "scheduler",
		runs);

	for (const fs::path& clfPath : clfFiles)
	{
		const std::string caseName = clfPath.stem().string();
		json caseObj;
		caseObj["name"] = caseName;
		caseObj["file"] = clfPath.filename().string();
		caseObj["path"] = clfPath.string();
		caseObj["ok"] = false;

		try
		{
			std::ifstream in(clfPath);
			if (!in)
				throw std::runtime_error("Unable to open file");
			json j;
			in >> j;

			StackSnapshot stack = stackFile::fromJson(j, caseName);

			// Collect visible layers (respecting group visibility if groups exist).
			std::vector<clFractal> visibleLayers;
			for (const LayerSnapshot& ls : stack.layers)
			{
				bool vis = ls.visible;
				if (vis && ls.groupId != 0)
				{
					for (const GroupSnapshot& gs : stack.groups)
						if (gs.id == ls.groupId && !gs.visible) vis = false;
				}
				if (!vis) continue;
				clFractal cf(*ls.fractal);
				cf.image.updateComplexSubplane();
				cf.image.resetStatus();
				visibleLayers.push_back(std::move(cf));
			}

			if (visibleLayers.empty())
				throw std::runtime_error("No visible layers in .clf file");

			// Prepare & compile every visible layer.
			struct CompiledLayer
			{
				uint64_t layerId = 0;
				std::shared_ptr<const clFractal> cf;
				double makeCodeMs = 0.0;
				double compileImgMs = 0.0;
				double compileFractalMs = 0.0;
				bool useLaneRefill = false;
			};
			std::vector<CompiledLayer> compiled;
			compiled.reserve(visibleLayers.size());

			double totalMakeCodeMs = 0.0;
			double totalCompileImgMs = 0.0;
			double totalCompileFractalMs = 0.0;

			for (clFractal& cf : visibleLayers)
			{
				CompiledLayer cl;
				cl.layerId = nextLayerId++;

				const auto tCode0 = Clock::now();
				const bool codeOk = cf.makeCLCode(SAME_FILES);
				const auto tCode1 = Clock::now();
				cl.makeCodeMs = std::chrono::duration<double, std::milli>(tCode1 - tCode0).count();
				if (!codeOk)
				{
					std::string errMsg = "makeCLCode failed";
					if (!cf.status.fractalFragmentMessage.empty())
						errMsg += " (formula: " + cf.status.fractalFragmentMessage + ")";
					if (!cf.status.insideColoringFragmentMessage.empty())
						errMsg += " (inside: " + cf.status.insideColoringFragmentMessage + ")";
					if (!cf.status.outsideColoringFragmentMessage.empty())
						errMsg += " (outside: " + cf.status.outsideColoringFragmentMessage + ")";
					throw std::runtime_error(errMsg);
				}

				cl.useLaneRefill = (cf.fullCLcode.find("#define USE_LANE_REFILL") != std::string::npos);

				// Compile imgKernel for this layer.
				{
					const auto t0 = Clock::now();
					GpuJob imgJob;
					imgJob.kind = GpuJob::Kind::CompileImg;
					imgJob.layer = cl.layerId;
					gpu.submit(std::move(imgJob));
					GpuResult r = waitOneResult(gpu);
					const auto t1 = Clock::now();
					cl.compileImgMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
					if (!r.build.ok())
						throw std::runtime_error("CompileImg failed: " + r.build.buildLog);
				}

				// Compile fractalKernel with specialization flags.
				{
					const auto t0 = Clock::now();
					GpuJob compJob;
					compJob.kind = GpuJob::Kind::CompileFractal;
					compJob.layer = cl.layerId;
					compJob.compileSeq = 1;
					compJob.code = cf.fullCLcode;
					compJob.specFlags = buildSpecializationFlags(cf);
					compJob.useDouble = cf.useDouble;
					gpu.submit(std::move(compJob));
					GpuResult r = waitOneResult(gpu);
					const auto t1 = Clock::now();
					cl.compileFractalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
					if (!r.build.ok())
						throw std::runtime_error("CompileFractal failed: " + r.build.buildLog);
				}

				totalMakeCodeMs += cl.makeCodeMs;
				totalCompileImgMs += cl.compileImgMs;
				totalCompileFractalMs += cl.compileFractalMs;
				cl.cf = std::make_shared<const clFractal>(cf);
				compiled.push_back(std::move(cl));
			}

			// Primary layer metadata (for summary tables).
			const clFractal& primary = *compiled[0].cf;
			caseObj["layer_count"] = static_cast<int>(compiled.size());
			caseObj["width"] = primary.image.size.x;
			caseObj["height"] = primary.image.size.y;
			caseObj["mode"] = primary.mode;
			caseObj["mode_name"] = modeName(primary.mode);
			caseObj["precision"] = primary.useDouble ? "fp64" : "fp32";
			caseObj["use_double"] = primary.useDouble;
			caseObj["use_lane_refill"] = compiled[0].useLaneRefill;
			caseObj["max_iter"] = primary.maxIter;
			caseObj["bailout"] = primary.bailout;
			caseObj["target_quality"] = primary.image.targetQuality;
			caseObj["target_samples"] = primary.image.target_sample_count;
			caseObj["formula"] = fragmentBaseName(primary.fractalCLFragmentFile);
			caseObj["outside_coloring"] = fragmentBaseName(primary.outsideColoringCLFragmentFile);
			caseObj["inside_coloring"] = fragmentBaseName(primary.insideColoringCLFragmentFile);
			caseObj["make_code_ms"] = totalMakeCodeMs;
			caseObj["compile_img_ms"] = totalCompileImgMs;
			caseObj["compile_ms"] = totalCompileFractalMs;

			// Optional per-case warmup runs.
			for (int w = 0; w < warmupRuns; ++w)
			{
				for (const CompiledLayer& cl : compiled)
					(void)renderLayerOnce(gpu, cl.layerId, cl.cf, batchMode);
			}

			// Measured runs.
			std::vector<double> renderSecList;
			std::vector<double> kernelSecList;
			std::vector<double> overheadSecList;
			std::vector<double> firstSampleMsList;
			json runsJson = json::array();
			uint64_t totalNonFinite = 0;
			double lastMeanLuma = 0.0;
			int lastPreviewCount = 0;
			int lastBatchCount = 0;

			for (int runIdx = 0; runIdx < runs; ++runIdx)
			{
				double runRenderSec = 0.0;
				double runKernelSec = 0.0;
				double runOverheadSec = 0.0;
				double runFirstSampleMs = 0.0;
				bool hasFirst = false;
				int runPreviews = 0;
				int runBatches = 0;
				uint64_t runNonFinite = 0;
				double runMeanLuma = 0.0;

				for (const CompiledLayer& cl : compiled)
				{
					RunMeasurement m = renderLayerOnce(gpu, cl.layerId, cl.cf, batchMode);
					runRenderSec += m.renderSeconds;
					runKernelSec += m.kernelSeconds;
					runOverheadSec += m.overheadSeconds;
					if (m.hasFirstSample)
					{
						runFirstSampleMs += m.firstSampleMs;
						hasFirst = true;
					}
					runPreviews += m.previewCount;
					runBatches += m.batchCount;
					runNonFinite += m.imageStats.nonFinitePixels;
					runMeanLuma = m.imageStats.meanLuma;
				}

				renderSecList.push_back(runRenderSec);
				kernelSecList.push_back(runKernelSec);
				overheadSecList.push_back(runOverheadSec);
				if (hasFirst)
					firstSampleMsList.push_back(runFirstSampleMs);

				totalNonFinite += runNonFinite;
				lastMeanLuma = runMeanLuma;
				lastPreviewCount = runPreviews;
				lastBatchCount = runBatches;

				json rj;
				rj["run"] = runIdx + 1;
				rj["render_s"] = runRenderSec;
				rj["kernel_s"] = runKernelSec;
				rj["overhead_s"] = runOverheadSec;
				if (hasFirst)
					rj["first_sample_ms"] = runFirstSampleMs;
				rj["preview_count"] = runPreviews;
				rj["batch_count"] = runBatches;
				rj["mean_luma"] = runMeanLuma;
				rj["non_finite_pixels"] = runNonFinite;
				runsJson.push_back(std::move(rj));
			}

			// Release per-case GPU buffers cleanly.
			for (const CompiledLayer& cl : compiled)
			{
				GpuJob relJob;
				relJob.kind = GpuJob::Kind::Release;
				relJob.layer = cl.layerId;
				gpu.submit(std::move(relJob));
				(void)waitOneResult(gpu);
			}

			const double medRender = medianOf(renderSecList);
			const double minRender = *std::min_element(renderSecList.begin(), renderSecList.end());
			const double maxRender = *std::max_element(renderSecList.begin(), renderSecList.end());
			const double meanRender = meanOf(renderSecList);
			const double medKernel = medianOf(kernelSecList);
			const double medOverhead = medianOf(overheadSecList);
			const double medFirstMs = firstSampleMsList.empty() ? 0.0 : medianOf(firstSampleMsList);

			const uint64_t totalSamples = [&]() {
				uint64_t s = 0;
				for (const CompiledLayer& cl : compiled)
					s += cl.cf->image.target_sample_count;
				return s;
			}();
			const uint64_t pixels = static_cast<uint64_t>(primary.image.size.x) * static_cast<uint64_t>(primary.image.size.y);
			const double msPerSample = (totalSamples > 0) ? (medRender * 1000.0 / static_cast<double>(totalSamples)) : 0.0;
			const double samplesPerSec = (medRender > 0.0) ? (static_cast<double>(totalSamples) / medRender) : 0.0;
			const double mpixSamplesPerSec = (medRender > 0.0)
				? (static_cast<double>(pixels) * static_cast<double>(totalSamples) / (medRender * 1e6))
				: 0.0;

			caseObj["ok"] = true;
			caseObj["render_s_median"] = medRender;
			caseObj["render_s_min"] = minRender;
			caseObj["render_s_max"] = maxRender;
			caseObj["render_s_mean"] = meanRender;
			caseObj["kernel_s_median"] = medKernel;
			caseObj["overhead_s_median"] = medOverhead;
			if (!firstSampleMsList.empty())
				caseObj["first_sample_ms_median"] = medFirstMs;
			caseObj["ms_per_sample"] = msPerSample;
			caseObj["samples_per_sec"] = samplesPerSec;
			caseObj["mpix_samples_per_sec"] = mpixSamplesPerSec;
			caseObj["preview_count"] = lastPreviewCount;
			caseObj["batch_count"] = lastBatchCount;
			caseObj["mean_luma"] = lastMeanLuma;
			caseObj["non_finite_pixels"] = totalNonFinite;
			caseObj["runs"] = std::move(runsJson);

			std::fprintf(stderr,
				"  %-20s %4dx%-4d %-16s %4s iter=%-4d Q%-2d (%4u smp) | "
				"compile %6.1f ms | 1st %6.1f ms | render %7.3f s (kernel %7.3f s) | %7.2f ms/smp | luma=%.4f\n",
				caseName.c_str(),
				primary.image.size.x, primary.image.size.y,
				modeName(primary.mode),
				primary.useDouble ? "fp64" : "fp32",
				primary.maxIter,
				primary.image.targetQuality,
				primary.image.target_sample_count,
				totalCompileFractalMs,
				medFirstMs,
				medRender,
				medKernel,
				msPerSample,
				lastMeanLuma);
		}
		catch (const std::exception& e)
		{
			failedCases++;
			caseObj["error"] = e.what();
			std::fprintf(stderr, "  %-20s FAILED: %s\n", caseName.c_str(), e.what());
		}

		report["cases"].push_back(std::move(caseObj));
	}

	// Shut down worker cleanly before restoring stdout.
	gpuOwner.reset();
	std::cout.rdbuf(origCout);

	report["failed_cases"] = failedCases;

	if (!jsonOutPath.empty())
	{
		const std::string text = report.dump(2) + "\n";
		if (jsonOutPath == "-")
		{
			std::fwrite(text.data(), 1, text.size(), stdout);
		}
		else
		{
			fs::path outP(jsonOutPath);
			if (outP.has_parent_path())
				fs::create_directories(outP.parent_path());
			std::ofstream out(outP);
			if (!out)
			{
				std::fprintf(stderr, "Failed to write JSON output to %s\n", jsonOutPath.c_str());
				return 1;
			}
			out << text;
		}
	}

	return failedCases == 0 ? 0 : 1;
}
