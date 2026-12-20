#include "layer_scheduler.h"

#include <algorithm>
#include <iostream>

#include "compositor.h"
#include "element_browser.h"
#include "layer_manager.h"
#include "log.h"
#include "param_explorer.h"

namespace scheduler
{
	void requestCompile(AppState& app, FractalLayer& L)
	{
		L.restartRender();
		L.compileSeq++;
		L.compilesInFlight++;
		L.jobsInFlight++;
		L.fractalKernelReady = false;
		L.fractalBuild = {};
		GpuJob job;
		job.kind = GpuJob::Kind::CompileFractal;
		job.layer = L.id;
		job.compileSeq = L.compileSeq;
		job.code = L.cf.fullCLcode;
		job.specFlags = buildSpecializationFlags(L.cf);
		job.useDouble = L.cf.useDouble;
		logErr(LogLevel::Trace) << "[LAYERS] " << L.name << ": compiling fractal kernel\n";
		app.gpu.submit(std::move(job));
	}

	void requestImgCompile(AppState& app, FractalLayer& L)
	{
		L.imgKernelRequested = true;
		L.imgKernelReady = false;
		L.imgBuild = {};
		L.jobsInFlight++;
		GpuJob job;
		job.kind = GpuJob::Kind::CompileImg;
		job.layer = L.id;
		logErr(LogLevel::Trace) << "[LAYERS] " << L.name << ": compiling imgKernel\n";
		app.gpu.submit(std::move(job));
	}

	void releaseLayer(AppState& app, FractalLayer& L)
	{
		L.generation->fetch_add(1, std::memory_order_relaxed);
		GpuJob job;
		job.kind = GpuJob::Kind::Release;
		job.layer = L.id;
		app.gpu.submit(std::move(job));
	}

	void releaseAllLayers(AppState& app)
	{
		if (app.paramExplorer.open || !app.paramExplorer.hasReleasedGpu)
			paramExplorer::close(app);
		if (app.elementBrowser.open || !app.elementBrowser.hasReleasedGpu)
			elementBrowser::close(app);
		for (auto& lp : app.layers)
		{
			if (lp)
				releaseLayer(app, *lp);
		}
	}

	namespace
	{
		// A render job ends at the first sample boundary after this long, with
		// an image, even if it has not reached the next preview point. Keeps
		// the image refreshing at high sample counts, where the preview points
		// are far apart, and lets a pending tonemap in within about this time.
		constexpr double maxRenderJobSeconds = 1.0;
		// After the initial 1-sample preview, keep accumulating for at least
		// this long before stopping at a doubling checkpoint, so fast fractals
		// do not stall on VSync round-trips at 2, 4, 8, ... samples.
		constexpr double minPreviewJobSeconds = 0.05;

		void submitRender(AppState& app, FractalLayer& L)
		{
			clFractalImage& img = L.cf.image;
			// A new generation renders what cf holds right now; later jobs of
			// the same generation keep accumulating into the same buffers.
			if (img.current_sample_count == 0 || !L.renderSnapshot)
				L.renderSnapshot = std::make_shared<const clFractal>(L.cf);
			GpuJob job;
			job.kind = GpuJob::Kind::Render;
			job.layer = L.id;
			job.token = L.generation;
			job.generation = L.generation->load(std::memory_order_relaxed);
			job.fractal = L.renderSnapshot;
			job.sampleStart = img.current_sample_count;
			if (img.current_sample_count == 0)
			{
				// Always return the first sample right away for an instant preview.
				job.sampleEnd = std::min(img.next_update_sample_count, img.target_sample_count);
			}
			else
			{
				job.sampleEnd = img.target_sample_count;
				job.nextPreviewSample = std::min(img.next_update_sample_count, img.target_sample_count);
				job.minPreviewSeconds = minPreviewJobSeconds;
			}
			job.samplesPerRun = L.cf.samples_per_kernel_run;
			job.maxSeconds = maxRenderJobSeconds;
			job.frs = L.cf.frs;
			L.tonemapPending = false; // the render tonemaps with the current settings
			L.jobsInFlight++;
			if (img.current_sample_count == 0)
				L.renderTimer.start(img.target_sample_count);
			else
				L.renderTimer.resume();
			logErr(LogLevel::Trace) << "[LAYERS] " << L.name << ": render samples "
				<< job.sampleStart << " to " << job.sampleEnd << "\n";
			app.gpu.submit(std::move(job));
		}

		void submitTonemap(AppState& app, FractalLayer& L)
		{
			GpuJob job;
			job.kind = GpuJob::Kind::Tonemap;
			job.layer = L.id;
			job.token = L.generation;
			job.generation = L.generation->load(std::memory_order_relaxed);
			job.fractal = L.renderSnapshot;
			job.sampleStart = L.cf.image.current_sample_count;
			job.frs = L.cf.frs;
			L.tonemapPending = false;
			L.jobsInFlight++;
			L.renderTimer.pause();
			logErr(LogLevel::Trace) << "[LAYERS] " << L.name << ": tonemap\n";
			app.gpu.submit(std::move(job));
		}

		FractalLayer* findLayer(AppState& app, const uint64_t id)
		{
			for (auto& lp : app.layers)
				if (lp->id == id) return lp.get();
			return nullptr;
		}
	}

	bool applyResult(AppState& app, GpuResult& r)
	{
		if (app.paramExplorer.previewLayerId != 0 && r.layer == app.paramExplorer.previewLayerId)
		{
			paramExplorer::applyGpuResult(app, r);
			return true;
		}
		if (app.elementBrowser.previewLayerId != 0 && r.layer == app.elementBrowser.previewLayerId)
		{
			elementBrowser::applyGpuResult(app, r);
			return true;
		}
		FractalLayer* lp = findLayer(app, r.layer);
		if (!lp) return false; // belongs to another document or a removed layer
		FractalLayer& L = *lp;
		L.jobsInFlight--;
		switch (r.kind)
		{
		case GpuJob::Kind::CompileImg:
			L.imgBuild = std::move(r.build);
			L.imgKernelReady = L.imgBuild.ok();
			break;
		case GpuJob::Kind::CompileFractal:
			L.compilesInFlight--;
			if (r.compileSeq != L.compileSeq) break; // superseded by a later build
			L.fractalBuild = std::move(r.build);
			L.fractalKernelReady = L.fractalBuild.ok();
			logErr(LogLevel::Trace) << "[LAYERS] " << L.name << ": fractal kernel "
				<< (L.fractalKernelReady ? "compiled" : "failed to compile") << "\n";
			break;
		case GpuJob::Kind::Render:
		case GpuJob::Kind::Tonemap:
		{
			if (r.cancelled || r.generation != L.generation->load(std::memory_order_relaxed))
			{
				app.gpu.recycleImage(std::move(r.image));
				break; // rendered a state the layer has since left
			}
			if (r.kind == GpuJob::Kind::Render)
			{
				clFractalImage& img = L.cf.image;
				L.cf.timings.insert(L.cf.timings.end(), r.timings.begin(), r.timings.end());
				img.current_sample_count = r.samplesDone;
				while (img.next_update_sample_count <= img.current_sample_count)
					img.next_update_sample_count *= 2;
				if (img.next_update_sample_count > img.target_sample_count)
					img.next_update_sample_count = img.target_sample_count;
				L.cf.status.done = img.current_sample_count >= img.target_sample_count;
				L.renderTimer.onSamplesCompleted(img.current_sample_count, img.target_sample_count);
			}
			logErr(LogLevel::Trace) << "[LAYERS] " << L.name << ": image ready, samples="
				<< r.samplesDone << "\n";
			compositor::storeLayerImage(L, std::move(r.image), app.gpu);
			app.compositeDirty = true;
			break;
		}
		case GpuJob::Kind::Release:
			break;
		}
		return true;
	}

	void schedulePending(AppState& app, const bool runParamExplorer, const bool pauseRenders)
	{
		if (runParamExplorer)
		{
			paramExplorer::stepPreview(app);
			elementBrowser::stepPreview(app);
		}

		const bool paused = pauseRenders ||
			(runParamExplorer && paramExplorer::isPreviewRendering(app.paramExplorer));

		for (auto& lp : app.layers) {
			FractalLayer& li = *lp;
			// Inserted this frame by addLayer/duplicateLayer: no CL code and no
			// kernels yet, layers::beginFrame() builds them on the next frame.
			if (li.needsStartup) continue;
			if (!layers::isEffectivelyVisible(app, li))
			{
				if (li.jobsInFlight == 0)
					li.renderTimer.pause();
				continue;
			}
			if (li.jobsInFlight > 0)
				continue;
			if (paused || !li.fractalKernelReady || !li.imgKernelReady || li.hasError())
			{
				li.renderTimer.pause();
				continue;
			}
			const clFractalImage& img = li.cf.image;
			// A pending tonemap goes first: it only re-uses the samples that
			// are there, and continuing the render would delay it by a job.
			if (li.tonemapPending && img.current_sample_count > 0)
				submitTonemap(app, li);
			else if (img.current_sample_count < img.target_sample_count)
				submitRender(app, li);
		}
	}

	void showCompileModal(AppState& app)
	{
		FractalLayer& L = app.active();
		if (L.compiling())
		{
			ImGui::OpenPopup("Compiling");
		}
		// Begin the modal popup. This will block interaction with the rest of the UI.
		if (ImGui::BeginPopupModal("Compiling", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::Text("Compiling kernel... please wait.");
			ImGui::Text("This operation may take a few seconds.");
			if (!L.compiling())
			{
				logOut(LogLevel::Trace) << "Demanding kernel run\n";
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
	}

	int step(AppState& app)
	{
		std::vector<GpuResult> finished = app.gpu.takeResults();
		const int consumed = static_cast<int>(finished.size());
		for (GpuResult& r : finished)
		{
			if (!applyResult(app, r))
				app.gpu.recycleImage(std::move(r.image));
		}

		schedulePending(app, true, false);
		return consumed;
	}
}
