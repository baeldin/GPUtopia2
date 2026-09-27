#include "gpu_worker.h"

#include <algorithm>

#include "log.h"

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
		core.compileFractalKernel(ls, job.code);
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
		}
		const uint32_t target = cf.image.target_sample_count;
		uint32_t current = job.sampleStart;
		while (current < job.sampleEnd)
		{
			if (cancelled()) { result.cancelled = true; break; }
			const cl_int3 sampling_info = {
				static_cast<cl_int>(current),
				static_cast<cl_int>(std::min<uint32_t>(current + std::max(job.samplesPerRun, 1), target)),
				static_cast<cl_int>(target)
			};
			core.setKernelArg(ls.fractalKernel.kernel, static_cast<int>(FractalKernelArg::SAMPLING_INFO), sampling_info, "sampling_info", cf.verbosity);
			result.timings.push_back(core.runFractalKernel(ls));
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
}
