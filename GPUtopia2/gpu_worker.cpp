#include "gpu_worker.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>

#include "log.h"

namespace
{
	using clock = std::chrono::steady_clock;

	// A whole-image kernel launch can run from fractions of a ms to multiple
	// seconds, and a render can only be cancelled between launches. We target
	// ~30 ms per launch in both directions:
	// - Slow kernels (>30 ms/sample): split each sample into golden-ratio
	//   row-strided bands interleaved across two queues so every band sees a
	//   representative mix of exterior and interior rows and hides tail latency.
	// - Fast kernels (<30 ms/sample): run the whole image in one launch and
	//   batch multiple samples per launch to amortize launch/sync overhead.
	constexpr double targetSliceSeconds = 0.03;
	// Periodically drain both overlapped band queues so the graphics ring
	// (OpenGL compositor + desktop) always gets a scheduling window well below
	// OS GPU-reset watchdogs (Linux amdgpu lockup_timeout and Windows WDDM TDR
	// both default to 2000 ms), especially when cl_khr_priority_hints is absent.
	constexpr double bandDrainIntervalSeconds = 0.15;
	constexpr int minBandPixels = 16 * WG_SIZE;
	constexpr int firstBandPixels = 128 * WG_SIZE;
	constexpr int maxAutoSamplesPerRun = 1024;

	// Coprime row stride near height / phi so any contiguous range of logical
	// rows spreads evenly across the full image height while remaining an exact
	// bijection on [0, height).
	int goldenRowStride(const int height)
	{
		if (height <= 2) return 1;
		int stride = std::clamp(static_cast<int>(std::lround(height * 0.6180339887498949)), 1, height - 1);
		for (int d = 0; d < height; ++d)
		{
			if (stride + d < height && std::gcd(stride + d, height) == 1)
				return stride + d;
			if (stride - d >= 1 && std::gcd(stride - d, height) == 1)
				return stride - d;
		}
		return 1;
	}

	// True GPU execution time from OpenCL event profiling, with host fallback.
	double eventGpuSeconds(const cl::Event& ev, const clock::time_point enqueueTime)
	{
		cl_ulong start = 0, end = 0;
		if (ev.getProfilingInfo(CL_PROFILING_COMMAND_START, &start) == CL_SUCCESS &&
			ev.getProfilingInfo(CL_PROFILING_COMMAND_END, &end) == CL_SUCCESS &&
			end > start)
		{
			return static_cast<double>(end - start) * 1e-9;
		}
		return std::chrono::duration<double>(clock::now() - enqueueTime).count();
	}

	int adaptBandRows(const int current, const int measuredRows, const double seconds,
		const int minRows, const int imageHeight)
	{
		const double wanted = measuredRows * targetSliceSeconds / std::max(seconds, 1e-5);
		const double next = std::clamp(wanted, current * 0.25, current * 4.0);
		return std::clamp(static_cast<int>(std::lround(next)), minRows, imageHeight);
	}

	int adaptSamplesPerRun(const int current, const int measuredSamples, const double seconds, const int minSamples)
	{
		const double wanted = measuredSamples * targetSliceSeconds / std::max(seconds, 1e-5);
		const int minNext = std::max(minSamples, current / 2);
		const int maxNext = std::min(maxAutoSamplesPerRun, std::max(current, measuredSamples) * 4);
		return std::clamp(static_cast<int>(std::lround(wanted)), minNext, std::max(minNext, maxNext));
	}
}

GpuWorker::GpuWorker()
	: thread([this](std::stop_token stop) { run(stop); })
{
}

GpuWorker::~GpuWorker()
{
	// Stop and join before the members the thread uses are destroyed. A job
	// that is already running finishes first.
	thread.request_stop();
	jobReady.notify_all();
	if (thread.joinable())
		thread.join();
}

void GpuWorker::submit(GpuJob job)
{
	{
		std::lock_guard lock(jobMutex);
		jobs.push_back(std::move(job));
	}
	jobReady.notify_one();
}

void GpuWorker::submitPriority(GpuJob job)
{
	job.isPriority = true;
	{
		std::lock_guard lock(jobMutex);
		auto it = jobs.begin();
		while (it != jobs.end() &&
			(it->kind == GpuJob::Kind::CompileImg ||
			 it->kind == GpuJob::Kind::CompileFractal ||
			 it->kind == GpuJob::Kind::Release))
		{
			++it;
		}
		jobs.insert(it, std::move(job));
		queuedPriorityJobs.fetch_add(1, std::memory_order_relaxed);
	}
	jobReady.notify_one();
}

std::vector<GpuResult> GpuWorker::takeResults()
{
	std::lock_guard lock(resultMutex);
	std::vector<GpuResult> out;
	out.swap(results);
	return out;
}

bool GpuWorker::hasPendingResults() const
{
	std::lock_guard lock(resultMutex);
	return !results.empty();
}

void GpuWorker::setResultCallback(std::function<void()> cb)
{
	std::lock_guard lock(resultMutex);
	onResultReady = std::move(cb);
}

void GpuWorker::recycleImage(std::vector<HalfColor>&& buf)
{
	if (buf.capacity() == 0) return;
	std::lock_guard lock(poolMutex);
	if (imagePool.size() < 4)
		imagePool.push_back(std::move(buf));
}

std::vector<HalfColor> GpuWorker::acquireImageBuffer(const size_t pixels)
{
	std::lock_guard lock(poolMutex);
	// Prefer a buffer whose capacity already fits `pixels` so resize() never reallocates.
	for (size_t i = 0; i < imagePool.size(); ++i)
	{
		if (imagePool[i].capacity() >= pixels)
		{
			std::vector<HalfColor> out = std::move(imagePool[i]);
			imagePool.erase(imagePool.begin() + static_cast<ptrdiff_t>(i));
			return out;
		}
	}
	if (!imagePool.empty())
	{
		std::vector<HalfColor> out = std::move(imagePool.back());
		imagePool.pop_back();
		return out;
	}
	return {};
}

void GpuWorker::run(std::stop_token stop)
{
	while (true)
	{
		GpuJob job;
		{
			std::unique_lock lock(jobMutex);
			if (!jobReady.wait(lock, stop, [this] { return !jobs.empty(); }))
			{
				for (auto& [id, ls] : layers)
					core.releaseLayerBuffers(ls);
				layers.clear();
				return; // stop requested
			}
			job = std::move(jobs.front());
			jobs.pop_front();
			if (job.isPriority)
				queuedPriorityJobs.fetch_sub(1, std::memory_order_relaxed);
		}
		GpuResult result;
		result.kind = job.kind;
		result.layer = job.layer;
		result.generation = job.generation;
		result.compileSeq = job.compileSeq;
		execute(job, result);
		std::function<void()> wake;
		{
			std::lock_guard lock(resultMutex);
			results.push_back(std::move(result));
			wake = onResultReady;
		}
		if (wake)
			wake();
	}
}

void GpuWorker::execute(const GpuJob& job, GpuResult& result)
{
	auto cancelled = [&job] {
		return job.token && job.token->load(std::memory_order_relaxed) != job.generation;
	};

	switch (job.kind)
	{
	case GpuJob::Kind::CompileImg:
	{
		clLayerState& ls = layers[job.layer];
		ls.imgKernel.errors.reset();
		ls.imgKernel.buildLog.clear();
		core.compileImgKernel(ls);
		result.build = { ls.imgKernel.errors, ls.imgKernel.buildLog };
		break;
	}
	case GpuJob::Kind::CompileFractal:
	{
		if (cancelled()) { result.cancelled = true; break; }
		clLayerState& ls = layers[job.layer];
		ls.fractalKernel.errors.reset();
		ls.fractalKernel.buildLog.clear();
		core.compileFractalKernel(ls, job.code, job.useDouble, job.specFlags);
		result.build = { ls.fractalKernel.errors, ls.fractalKernel.buildLog };
		break;
	}
	case GpuJob::Kind::Render:
	{
		if (cancelled()) { result.cancelled = true; break; }
		clLayerState& ls = layers[job.layer];
		const clFractal& cf = *job.fractal;
		if (job.kernelSourceLayer != 0)
		{
			auto srcIt = layers.find(job.kernelSourceLayer);
			if (srcIt == layers.end() ||
				!srcIt->second.fractalKernel.program() ||
				!srcIt->second.imgKernel.program())
			{
				result.cancelled = true;
				break;
			}
			clLayerState& src = srcIt->second;
			if (job.sampleStart == 0)
				core.ensureSpecializedKernel(src, cf);
			const bool programChanged =
				(ls.fractalKernel.program() != src.fractalKernel.program()) ||
				(ls.imgKernel.program() != src.imgKernel.program());
			if (programChanged)
			{
				// Mid-render continuation cannot switch programs safely because
				// accumulation buffers and args were set up for the previous one.
				if (job.sampleStart > 0)
				{
					result.cancelled = true;
					break;
				}
				cl_int kerr = CL_SUCCESS;
				cl::Kernel fk(src.fractalKernel.program, "computeLoop", &kerr);
				if (kerr != CL_SUCCESS) { result.cancelled = true; break; }
				cl::Kernel ik(src.imgKernel.program, "imgProcessing", &kerr);
				if (kerr != CL_SUCCESS) { result.cancelled = true; break; }
				ls.fractalKernel.program = src.fractalKernel.program;
				ls.fractalKernel.kernel = fk;
				ls.useLaneRefill = src.useLaneRefill;
				ls.fractalCode = src.fractalCode;
				ls.fractalUseDouble = src.fractalUseDouble;
				ls.activeSpecFlags = src.activeSpecFlags;
				ls.imgKernel.program = src.imgKernel.program;
				ls.imgKernel.kernel = ik;
			}
		}
		const int imageWidth = cf.image.size.x;
		const int imageHeight = cf.image.size.y;
		const int numTileRows = (imageHeight + WG_Y - 1) / WG_Y;
		const int tileRowPixels = imageWidth * WG_Y;
		const int minBandTileRows = std::clamp((minBandPixels + tileRowPixels - 1) / tileRowPixels, 1, numTileRows);
		const int firstBandTileRows = std::clamp((firstBandPixels + tileRowPixels - 1) / tileRowPixels, minBandTileRows, numTileRows);
		const int minSamples = std::max(job.samplesPerRun, 1);
		if (job.sampleStart == 0)
		{
			if (job.kernelSourceLayer == 0)
				core.ensureSpecializedKernel(ls, cf);
			core.setDefaultFractalArguments(ls, cf);
			core.setFractalParameterArgs(ls, cf);
			// the cost per pixel may have changed completely: measure again
			ls.launchTileRows = firstBandTileRows;
			ls.autoSamplesPerRun = minSamples;
		}
		if (ls.launchTileRows <= 0 || ls.launchTileRows > numTileRows) ls.launchTileRows = firstBandTileRows;
		if (ls.autoSamplesPerRun < minSamples) ls.autoSamplesPerRun = minSamples;
		const uint32_t target = cf.image.target_sample_count;
		const uint32_t jobEnd = std::min(job.sampleEnd, target);
		uint32_t current = job.sampleStart;
		const auto jobStart = clock::now();
		while (current < jobEnd)
		{
			// Hand back a preview once the time/preview budget is reached, so
			// the UI refreshes regularly without stalling fast fractals on every
			// VSync frame at small sample counts. Always at a sample boundary.
			if (current > job.sampleStart)
			{
				// Yield promptly to an interactive preview job waiting in the
				// queue, preserving all samples accumulated so far.
				if (!job.isPriority && queuedPriorityJobs.load(std::memory_order_relaxed) > 0)
					break;
				const double jobElapsed = std::chrono::duration<double>(clock::now() - jobStart).count();
				if (job.maxSeconds > 0. && jobElapsed >= job.maxSeconds)
					break;
				if (job.nextPreviewSample > 0 && current >= job.nextPreviewSample &&
					jobElapsed >= job.minPreviewSeconds)
					break;
			}
			if (cancelled()) { result.cancelled = true; break; }
			const uint32_t remaining = jobEnd - current;
			const int desiredSamples = (ls.launchTileRows >= numTileRows)
				? std::max(ls.autoSamplesPerRun, minSamples)
				: minSamples;
			const uint32_t batchSamples = std::min<uint32_t>(static_cast<uint32_t>(desiredSamples), remaining);
			const cl_int3 sampling_info = {
				static_cast<cl_int>(current),
				static_cast<cl_int>(current + batchSamples),
				static_cast<cl_int>(target)
			};
			core.setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::SAMPLING_INFO), sampling_info, "sampling_info", cf.verbosity);
			const auto sampleStart = clock::now();
			const int tileRowStride = (ls.launchTileRows >= numTileRows) ? 1 : goldenRowStride(numTileRows);
			cl::Event pending[2];
			int pendingTileRows[2] = { 0, 0 };
			clock::time_point enqueueTime[2];
			auto lastDrain = sampleStart;
			int band = 0;
			for (int firstTileRow = 0; firstTileRow < numTileRows; band++)
			{
				if (cancelled()) { result.cancelled = true; break; }
				// Before reusing a queue, wait for the band it still runs and
				// adapt band size from its true GPU execution time.
				const int slot = band % 2;
				if (pending[slot]())
				{
					pending[slot].wait();
					const double gpuSec = eventGpuSeconds(pending[slot], enqueueTime[slot]);
					ls.launchTileRows = adaptBandRows(ls.launchTileRows, pendingTileRows[slot], gpuSec, minBandTileRows, numTileRows);
					pending[slot] = cl::Event();
				}
				const int other = 1 - slot;
				if (pending[other]() &&
					std::chrono::duration<double>(clock::now() - lastDrain).count() >= bandDrainIntervalSeconds)
				{
					pending[other].wait();
					if (pendingTileRows[other] >= minBandTileRows)
					{
						const double gpuSec = eventGpuSeconds(pending[other], enqueueTime[other]);
						ls.launchTileRows = adaptBandRows(ls.launchTileRows, pendingTileRows[other], gpuSec, minBandTileRows, numTileRows);
					}
					pending[other] = cl::Event();
					lastDrain = clock::now();
					if (cancelled()) { result.cancelled = true; break; }
				}
				const int tileRows = std::min(ls.launchTileRows, numTileRows - firstTileRow);
				const cl::Event* waitEvent = (slot == 1 && ls.setupDone()) ? &ls.setupDone : nullptr;
				enqueueTime[slot] = clock::now();
				core.enqueueFractalBand(ls, firstTileRow, tileRows, tileRowStride, imageWidth,
					static_cast<int>(batchSamples), slot, pending[slot], waitEvent);
				if (waitEvent) ls.setupDone = cl::Event();
				pendingTileRows[slot] = tileRows;
				firstTileRow += tileRows;
			}
			if (result.cancelled)
			{
				for (int s = 0; s < 2; ++s)
					if (pending[s]()) pending[s].wait();
				ls.setupDone = cl::Event();
				break;
			}
			if (band == 1)
			{
				// Single full-image launch: wait only on slot 0 and adapt
				// autoSamplesPerRun (or fall back to banding if too slow).
				pending[0].wait();
				ls.setupDone = cl::Event();
				const double gpuSec = eventGpuSeconds(pending[0], enqueueTime[0]);
				if (gpuSec > targetSliceSeconds * 1.5 && static_cast<int>(batchSamples) <= minSamples)
				{
					ls.launchTileRows = adaptBandRows(numTileRows, numTileRows, gpuSec, minBandTileRows, numTileRows);
					ls.autoSamplesPerRun = minSamples;
				}
				else
				{
					ls.autoSamplesPerRun = adaptSamplesPerRun(ls.autoSamplesPerRun,
						static_cast<int>(batchSamples), gpuSec, minSamples);
				}
			}
			else
			{
				// Drain remaining in-flight bands oldest-first so both queues
				// are idle before arguments change or buffers are read.
				const int firstSlot = band % 2;
				for (int k = 0; k < 2; ++k)
				{
					const int slot = (firstSlot + k) % 2;
					if (!pending[slot]()) continue;
					pending[slot].wait();
					if (pendingTileRows[slot] >= minBandTileRows)
					{
						const double gpuSec = eventGpuSeconds(pending[slot], enqueueTime[slot]);
						ls.launchTileRows = adaptBandRows(ls.launchTileRows, pendingTileRows[slot], gpuSec, minBandTileRows, numTileRows);
					}
				}
				ls.setupDone = cl::Event();
			}
			result.timings.push_back(std::chrono::duration<float>(clock::now() - sampleStart).count());
			current = sampling_info.y;
		}
		result.samplesDone = current;
		if (!result.cancelled)
			tonemap(ls, cf, job.frs, current, result.image);
		break;
	}
	case GpuJob::Kind::Tonemap:
	{
		if (cancelled()) { result.cancelled = true; break; }
		clLayerState& ls = layers[job.layer];
		result.samplesDone = job.sampleStart;
		tonemap(ls, *job.fractal, job.frs, job.sampleStart, result.image);
		break;
	}
	case GpuJob::Kind::Release:
	{
		auto it = layers.find(job.layer);
		if (it != layers.end())
		{
			core.releaseLayerBuffers(it->second);
			layers.erase(it);
		}
		break;
	}
	}
}

void GpuWorker::tonemap(clLayerState& ls, const clFractal& cf, const flameRenderSettings& frs,
	const uint32_t samples, std::vector<HalfColor>& image)
{
	image = acquireImageBuffer(static_cast<size_t>(ls.currentRenderSize));
	core.setImgKernelArguments(ls, cf, frs, samples);
	core.runImgKernel(ls);
	core.getImg(ls, image);
}
