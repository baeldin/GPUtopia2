#include "gpu_worker.h"

#include <algorithm>
#include <chrono>

#include "log.h"

namespace
{
	using clock = std::chrono::steady_clock;

	// A whole-image kernel launch can run for seconds, and a render can only
	// be cancelled between launches. Each sample is therefore computed in
	// bands of pixels, sized so that one band takes about this long.
	//
	// Bands alternate between two queues with at most two in flight: the end
	// of every launch leaves most of the GPU idle while its last work-groups
	// finish, and the second queue fills that gap. With one queue, 30 ms bands
	// cost about a quarter of the throughput; with two, none (measured at 4K).
	constexpr double targetBandSeconds = 0.03;
	// Bounds for the band, in pixels: enough work-items to keep the GPU busy,
	// and a multiple of the work-group size.
	constexpr int minBandPixels = 32 * WG_SIZE;
	constexpr int firstBandPixels = 128 * WG_SIZE;

	// The next band size: scaled towards the target time, by at most a factor
	// of two per band so that a single slow or fast band cannot swing it.
	int adaptBandPixels(const int current, const int measuredPixels, const double seconds, const int imagePixels)
	{
		const double wanted = measuredPixels * targetBandSeconds / std::max(seconds, 1e-5);
		const double next = std::clamp(wanted, current * 0.5, current * 2.0);
		const int maxPixels = (imagePixels + WG_SIZE - 1) / WG_SIZE * WG_SIZE;
		return std::clamp(static_cast<int>(next) / WG_SIZE * WG_SIZE, minBandPixels, std::max(minBandPixels, maxPixels));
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

std::vector<GpuResult> GpuWorker::takeResults()
{
	std::lock_guard lock(resultMutex);
	std::vector<GpuResult> out;
	out.swap(results);
	return out;
}

void GpuWorker::run(std::stop_token stop)
{
	while (true)
	{
		GpuJob job;
		{
			std::unique_lock lock(jobMutex);
			if (!jobReady.wait(lock, stop, [this] { return !jobs.empty(); }))
				return; // stop requested
			job = std::move(jobs.front());
			jobs.pop_front();
		}
		GpuResult result;
		result.kind = job.kind;
		result.layer = job.layer;
		result.generation = job.generation;
		result.compileSeq = job.compileSeq;
		execute(job, result);
		std::lock_guard lock(resultMutex);
		results.push_back(std::move(result));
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
		clLayerState& ls = layers[job.layer];
		ls.fractalKernel.errors.reset();
		ls.fractalKernel.buildLog.clear();
		core.compileFractalKernel(ls, job.code, job.useDouble);
		result.build = { ls.fractalKernel.errors, ls.fractalKernel.buildLog };
		break;
	}
	case GpuJob::Kind::Render:
	{
		if (cancelled()) { result.cancelled = true; break; }
		clLayerState& ls = layers[job.layer];
		const clFractal& cf = *job.fractal;
		if (job.sampleStart == 0)
		{
			core.setDefaultFractalArguments(ls, cf);
			core.setFractalParameterArgs(ls, cf);
			// the cost per pixel may have changed completely: measure again
			ls.launchPixels = firstBandPixels;
		}
		if (ls.launchPixels <= 0) ls.launchPixels = firstBandPixels;
		const int imagePixels = ls.currentRenderSize;
		const uint32_t target = cf.image.target_sample_count;
		uint32_t current = job.sampleStart;
		const auto jobStart = clock::now();
		while (current < job.sampleEnd)
		{
			// Hand back what there is once the time is up, so the UI gets an
			// image, and a chance to send other work, regularly. Always at a
			// sample boundary: a half-done sample would show as a band.
			if (current > job.sampleStart && job.maxSeconds > 0. &&
				std::chrono::duration<double>(clock::now() - jobStart).count() >= job.maxSeconds)
				break;
			if (cancelled()) { result.cancelled = true; break; }
			const cl_int3 sampling_info = {
				static_cast<cl_int>(current),
				static_cast<cl_int>(std::min<uint32_t>(current + std::max(job.samplesPerRun, 1), target)),
				static_cast<cl_int>(target)
			};
			core.setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::SAMPLING_INFO), sampling_info, "sampling_info", cf.verbosity);
			const auto sampleStart = clock::now();
			auto lastDone = sampleStart;
			cl::Event pending[2];
			int pendingPixels[2] = { 0, 0 };
			int band = 0;
			for (int first = 0; first < imagePixels; band++)
			{
				if (cancelled()) { result.cancelled = true; break; }
				// Before reusing a queue, wait for the band it still runs. In
				// steady state the time between two such waits is how long one
				// band takes, which sets the size of the next.
				const int slot = band % 2;
				if (pending[slot]())
				{
					pending[slot].wait();
					const auto now = clock::now();
					const double seconds = std::chrono::duration<double>(now - lastDone).count();
					lastDone = now;
					if (band >= 3) // the first bands still overlap with the start-up
						ls.launchPixels = adaptBandPixels(ls.launchPixels, pendingPixels[slot], seconds, imagePixels);
				}
				const int count = std::min(ls.launchPixels, imagePixels - first);
				core.enqueueFractalBand(ls, first, count, slot, pending[slot]);
				pendingPixels[slot] = count;
				first += count;
			}
			// both queues idle before the arguments change or the buffers are read
			core.finishQueues();
			if (result.cancelled) break;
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
		layers.erase(job.layer);
		break;
	}
}

void GpuWorker::tonemap(clLayerState& ls, const clFractal& cf, const flameRenderSettings& frs,
	const uint32_t samples, std::vector<color>& image)
{
	core.setImgKernelArguments(ls, cf, frs, samples);
	core.runImgKernel(ls, cf.vomit);
	core.getImg(ls, image);
	// The screen applies the sRGB curve to whatever value it is handed, so
	// the light a pixel emits is sRGBtoLinear(value), whichever tone curve
	// produced it (escape time or flame). The compositor blends that light;
	// decoding here keeps the per-pixel work off the UI thread.
	for (color& p : image)
		p = fastSRGBtoLinear(p);
}
