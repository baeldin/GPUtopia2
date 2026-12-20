#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "cl_core.h"
#include "color.h"

// Result of building one kernel, as the UI shows it in the error log.
struct KernelBuildStatus
{
	err errors;
	std::string buildLog;
	bool ok() const { return errors.sum() == 0; }
};

// One piece of GPU work for one layer. The UI thread fills it in and hands it
// to GpuWorker::submit(); after that only the worker touches it.
struct GpuJob
{
	enum class Kind
	{
		CompileImg,     // build the tonemapping kernel
		CompileFractal, // build the fractal kernel from `code`
		Render,         // accumulate samples from sampleStart towards sampleEnd, then tonemap and read back
		Tonemap,        // re-run the tonemapping kernel on what is accumulated, and read back
		Release         // drop the layer's kernels and buffers
	};
	Kind kind = Kind::Render;
	uint64_t layer = 0;

	// Render and Tonemap only run while `generation` still matches the layer's
	// token; the UI bumps the token to cancel queued and running work.
	std::shared_ptr<const std::atomic<uint64_t>> token;
	uint64_t generation = 0;

	// CompileFractal: sequence number, so the UI can tell the latest build apart
	uint64_t compileSeq = 0;
	std::string code;
	std::string specFlags;
	bool useDouble = false;

	// Render / Tonemap: the fractal as it was when this generation started
	std::shared_ptr<const clFractal> fractal;
	// If non-zero on a Render job, borrow the compiled fractal and image
	// programs from this layer instead of compiling a separate copy, while
	// keeping per-pixel buffers isolated under `layer`.
	uint64_t kernelSourceLayer = 0;
	uint32_t sampleStart = 0;       // Render: samples already accumulated; 0 starts from scratch
	uint32_t sampleEnd = 0;         // Render: stop once this many samples are accumulated
	uint32_t nextPreviewSample = 0; // Render: doubling preview target; return early once reached and minPreviewSeconds elapsed
	double minPreviewSeconds = 0.;  // Render: minimum job time before stopping at nextPreviewSample
	double maxSeconds = 0.;         // Render: also stop after the first sample batch that ends past this (0: no limit)
	int samplesPerRun = 1;          // Render: minimum samples per kernel launch (auto-adapted upward when fast)
	flameRenderSettings frs;        // tonemapping settings to use
	bool isPriority = false;        // set by submitPriority(); non-priority renders yield to queued priority jobs
};

// What came of a job. Every submitted job produces exactly one result.
struct GpuResult
{
	GpuJob::Kind kind = GpuJob::Kind::Render;
	uint64_t layer = 0;
	uint64_t generation = 0;
	uint64_t compileSeq = 0;
	bool cancelled = false;
	KernelBuildStatus build;   // CompileImg / CompileFractal
	uint32_t samplesDone = 0;  // Render / Tonemap
	std::vector<float> timings;    // Render: seconds per sample batch, all of its bands
	std::vector<HalfColor> image;  // Render / Tonemap: tonemapped linear RGBA16F image, empty if cancelled
};

// The only thread that talks to OpenCL. It owns the context, the queue and
// every layer's kernels and buffers, and runs jobs one at a time in the order
// they were submitted.
class GpuWorker
{
public:
	GpuWorker();
	~GpuWorker();
	GpuWorker(const GpuWorker&) = delete;
	GpuWorker& operator=(const GpuWorker&) = delete;

	void submit(GpuJob job);
	// Queue ahead of pending Render/Tonemap jobs (never ahead of Compile/Release)
	// so interactive previews respond without waiting behind background refinement.
	void submitPriority(GpuJob job);
	// Results finished since the last call, oldest first.
	std::vector<GpuResult> takeResults();
	// True when at least one finished result is waiting to be consumed.
	bool hasPendingResults() const;
	// Optional callback invoked on the worker thread whenever a result is
	// queued (e.g. glfwPostEmptyEvent to wake an event-driven UI loop).
	void setResultCallback(std::function<void()> cb);
	// Return a previously delivered image buffer to avoid page-faulting fresh
	// heap allocations on every preview update.
	void recycleImage(std::vector<HalfColor>&& buf);

private:
	void run(std::stop_token stop);
	void execute(const GpuJob& job, GpuResult& result);
	void tonemap(clLayerState& ls, const clFractal& cf, const flameRenderSettings& frs,
		uint32_t samples, std::vector<HalfColor>& image);
	std::vector<HalfColor> acquireImageBuffer(size_t pixels);

	clCore core;
	std::unordered_map<uint64_t, clLayerState> layers; // worker thread only

	std::mutex jobMutex;
	std::condition_variable_any jobReady;
	std::deque<GpuJob> jobs;
	std::atomic<int> queuedPriorityJobs{ 0 };

	mutable std::mutex resultMutex;
	std::vector<GpuResult> results;
	std::function<void()> onResultReady;

	std::mutex poolMutex;
	std::vector<std::vector<HalfColor>> imagePool;

	std::jthread thread; // last: started after, and joined before, everything above
};
