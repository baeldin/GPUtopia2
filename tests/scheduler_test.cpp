// Headless test of the layer scheduler, the GPU worker and the change events.
//
// Drives AppState through the same per-frame calls as mainView::mainViewPort
// (beginFrame, applyChanges, step), without ImGui or OpenGL, and makes edits
// the way the UI does: change cf, then markChanged() on the layer. Needs an
// OpenCL device and must run where clFragments/ is (the build directory).
// Exits with 77 when OpenCL cannot be initialised, which ctest reports as
// skipped.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

#include "app_state.h"
#include "history.h"
#include "fileOperations.h"
#include "stack_file.h"
#include "layer_manager.h"
#include "layer_scheduler.h"
#include "layer_sync.h"
#include "log.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static void frame(AppState& app)
{
	layers::beginFrame(app);
	layerSync::applyChanges(app);
	scheduler::step(app);
	std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

static bool idle(AppState& app)
{
	for (auto& lp : app.layers)
	{
		const FractalLayer& L = *lp;
		if (L.needsStartup || L.jobsInFlight || L.compiling() || L.pendingChanges) return false;
		if (L.visible && !L.hasError() && !L.cf.status.done) return false;
	}
	return true;
}

static int runUntilIdle(AppState& app, int maxFrames = 20000)
{
	int n = 0;
	do { frame(app); n++; } while (!idle(app) && n < maxFrames);
	return n;
}

static double meanLuma(const std::vector<color>& img)
{
	double s = 0;
	for (auto& c : img) s += c.r + c.g + c.b;
	return img.empty() ? -1 : s / (3.0 * img.size());
}

static double meanAbsDiff(const std::vector<color>& a, const std::vector<color>& b)
{
	if (a.size() != b.size() || a.empty()) return 1e9;
	double s = 0;
	for (size_t i = 0; i < a.size(); i++) s += std::fabs(a[i].r - b[i].r) + std::fabs(a[i].g - b[i].g) + std::fabs(a[i].b - b[i].b);
	return s / (3.0 * a.size());
}

int main()
{
	g_logLevel = LogLevel::Warn;
	std::unique_ptr<AppState> appOwner;
	try {
		appOwner = std::make_unique<AppState>();
	}
	catch (const std::exception& e) {
		std::printf("SKIP: no usable OpenCL device (%s)\n", e.what());
		return 77;
	}
	AppState& app = *appOwner;
	auto L = [&]() -> FractalLayer& { return app.active(); };

	std::printf("A startup\n");
	int frames = runUntilIdle(app);
	std::printf("  frames=%d\n", frames);
	CHECK(app.layers.size() == 1);
	// Startup loads default.clf (kept named "Untitled" so Save As won't overwrite it).
	CHECK(L().cf.name == "Untitled");
	CHECK(!hasUnsavedChanges(app));
	CHECK(L().cf.image.center.x == -0.5 && L().cf.image.center.y == 0.0);
	CHECK(L().cf.image.zoom == 0.75);
	CHECK(L().cf.bailout == 128.f);
	CHECK(L().cf.maxIter == 500);
	CHECK(L().cf.insideTransferFunction == static_cast<int>(ColorTransferFunction::None));
	CHECK(L().cf.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));
	CHECK(L().cf.outsideColoringCLFragmentFile == "clFragments/coloringAlgorithms/smoothMandelbrot.cl");
	CHECK(L().cf.params.outsideColoringParameterMaps.realParameters.at("bailout").first == 128.0);
	// Fallback C++ defaults also match the updated default fractal parameters.
	{
		const clFractal fallbackDefault;
		CHECK(fallbackDefault.image.center.x == -0.5 && fallbackDefault.image.center.y == 0.0);
		CHECK(fallbackDefault.image.zoom == 0.75);
		CHECK(fallbackDefault.bailout == 128.f);
		CHECK(fallbackDefault.outsideColoringCLFragmentFile == "clFragments/coloringAlgorithms/smoothMandelbrot.cl");
	}
	// a second layer for the scenarios with linked navigation and removal
	layers::addLayer(app, 0);
	runUntilIdle(app);
	CHECK(app.layers.size() == 2);
	CHECK(hasUnsavedChanges(app));
	CHECK(&L() == app.layers[0].get());
	for (auto& lp : app.layers)
	{
		CHECK(lp->fractalKernelReady && lp->imgKernelReady && !lp->hasError());
		CHECK(lp->cf.image.current_sample_count == lp->cf.image.target_sample_count);
		CHECK(lp->layerImageHalf.size() == size_t(lp->cf.image.size.x * lp->cf.image.size.y));
	}
	const std::vector<color> startImg = L().layerImageToFloat();
	std::printf("  mean luma %.4f\n", meanLuma(startImg));
	CHECK(meanLuma(startImg) > 0.05);
	// one step for the first layer, one for adding the second
	const size_t hist0 = app.history.steps.size();
	CHECK(hist0 == 2);

	std::printf("B parameter change in the middle of a long render\n");
	L().cf.image.targetQuality = 9;
	L().markChanged(Change::Render);
	int f = 0;
	do { frame(app); f++; } while (!(L().cf.image.current_sample_count > 0 && L().cf.image.current_sample_count < L().cf.image.target_sample_count) && f < 20000);
	std::printf("  interrupted at %u / %u samples\n", L().cf.image.current_sample_count, L().cf.image.target_sample_count);
	L().cf.params.fractalParameterMaps.enumParameters["test"].first.value = 1; // z^3
	L().markChanged(Change::Render);
	runUntilIdle(app);
	CHECK(L().cf.status.done);
	CHECK(app.history.steps.size() == hist0 + 2);
	const std::vector<color> cubicImg = L().layerImageToFloat();
	CHECK(meanAbsDiff(cubicImg, startImg) > 0.01);
	L().cf.params.fractalParameterMaps.enumParameters["test"].first.value = 0;
	L().cf.image.targetQuality = 3;
	L().markChanged(Change::Render);
	runUntilIdle(app);
	const std::vector<color> floatImg = L().layerImageToFloat();
	std::printf("  back to z^2 at quality 3: diff to startup image %.5f\n", meanAbsDiff(floatImg, startImg));
	CHECK(meanAbsDiff(floatImg, startImg) < 1e-6);

	std::printf("C switch to double precision\n");
	L().cf.useDouble = true;
	L().markChanged(Change::Code);
	runUntilIdle(app);
	CHECK(L().fractalKernelReady && !L().hasError());
	CHECK(L().cf.fullCLcode.find("#define USE_DOUBLE") != std::string::npos);
	std::printf("  double vs float diff %.5f\n", meanAbsDiff(L().layerImageToFloat(), floatImg));
	CHECK(meanAbsDiff(L().layerImageToFloat(), floatImg) < 0.02);

	std::printf("D tonemap-only change\n");
	const size_t timingsBefore = L().cf.timings.size();
	CHECK(L().renderTimer.finished && L().renderTimer.finalSeconds > 0.0);
	const double finalTimeBefore = L().renderTimer.finalSeconds;
	app.compositeDirty = false;
	L().cf.frs.brightness = 7.f;
	L().markChanged(Change::Tonemap);
	runUntilIdle(app);
	for (int i = 0; i < 20 && !app.compositeDirty; i++) frame(app);
	CHECK(app.compositeDirty);                        // a new image arrived
	CHECK(L().cf.timings.size() == timingsBefore);    // without rendering again
	CHECK(L().renderTimer.finished && L().renderTimer.finalSeconds == finalTimeBefore);

	std::printf("E switch fractal fragment\n");
	L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/burningship.cl";
	L().markChanged(Change::Fragments);
	runUntilIdle(app);
	CHECK(L().cf.fractalCLFragmentFile == "clFragments/fractalFormulas/burningship.cl");
	CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
	const std::vector<color> shipImg = L().layerImageToFloat();
	CHECK(meanAbsDiff(shipImg, L().layerImageToFloat()) == 0 && meanAbsDiff(shipImg, floatImg) > 0.01);

	std::printf("F undo back to mandelbrot\n");
	undo(app);
	runUntilIdle(app);
	CHECK(L().cf.fractalCLFragmentFile == "clFragments/fractalFormulas/mandelbrot.cl");
	CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
	CHECK(meanAbsDiff(L().layerImageToFloat(), shipImg) > 0.01);

	std::printf("G linked navigation\n");
	FractalLayer& other = *app.layers[1];
	const double otherZoom = other.cf.image.zoom;
	L().cf.image.zoom *= 2.;
	L().markChanged(Change::Navigation);
	runUntilIdle(app);
	CHECK(std::fabs(other.cf.image.zoom - 2. * otherZoom) < 1e-12);
	CHECK(other.cf.status.done);

	std::printf("H rapid edits while rendering\n");
	L().cf.image.targetQuality = 8;
	L().markChanged(Change::Render);
	for (int i = 0; i < 60; i++) { L().cf.image.angle += 1.f; L().markChanged(Change::Navigation); frame(app); }
	runUntilIdle(app);
	CHECK(L().cf.status.done && other.cf.status.done);
	CHECK(L().cf.image.current_sample_count == L().cf.image.target_sample_count);

	std::printf("I image size that is not a multiple of 256\n");
	L().cf.image.size = clSize(333, 217);
	L().markChanged(Change::Size);
	runUntilIdle(app);
	for (auto& lp : app.layers)
	{
		CHECK(lp->layerImageHalf.size() == size_t(333 * 217));
		CHECK(lp->cf.status.done);
	}

	std::printf("J remove a layer while it renders\n");
	app.layers[1]->cf.image.targetQuality = 12;
	app.layers[1]->markChanged(Change::Render);
	for (int i = 0; i < 5; i++) frame(app);
	layers::requestRemoveLayer(app, 1);
	runUntilIdle(app);
	CHECK(app.layers.size() == 1);
	CHECK(L().cf.status.done);

	std::printf("K idle frames record nothing\n");
	{
		const size_t h = app.history.steps.size();
		for (int i = 0; i < 30; i++) frame(app);
		CHECK(app.history.steps.size() == h);
		CHECK(L().cf.status.done);
	}

	std::printf("L undo of a precision toggle rebuilds the kernel and keeps parameters\n");
	{
		L().cf.params.fractalParameterMaps.complexParameters["exponent"].first = Complex<double>(2.5, 0.);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		const bool wasDouble = L().cf.useDouble;
		L().cf.useDouble = !wasDouble;
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK((L().cf.fullCLcode.find("#define USE_DOUBLE") != std::string::npos) == !wasDouble);
		const uint64_t seqBefore = L().compileSeq;
		undo(app);
		runUntilIdle(app);
		CHECK(L().cf.useDouble == wasDouble);
		CHECK(L().compileSeq == seqBefore + 1);
		CHECK((L().cf.fullCLcode.find("#define USE_DOUBLE") != std::string::npos) == wasDouble);
		CHECK(L().cf.params.fractalParameterMaps.complexParameters["exponent"].first.x == 2.5);
		CHECK(L().fractalKernelReady && L().cf.status.done);
		// undoing a parameter change does not rebuild
		const uint64_t seq2 = L().compileSeq;
		undo(app);
		runUntilIdle(app);
		CHECK(L().compileSeq == seq2);
		CHECK(L().cf.params.fractalParameterMaps.complexParameters["exponent"].first.x == 2.);
		CHECK(!L().cf.fullCLcode.empty());
		CHECK(L().cf.status.done);
	}

	std::printf("M an edit after undo drops the redo steps\n");
	{
		L().cf.maxIter = 150; L().markChanged(Change::Render); runUntilIdle(app);
		L().cf.maxIter = 200; L().markChanged(Change::Render); runUntilIdle(app);
		undo(app); runUntilIdle(app);
		CHECK(L().cf.maxIter == 150);
		L().cf.maxIter = 300; L().markChanged(Change::Render); runUntilIdle(app);
		CHECK(app.history.index == (int)app.history.steps.size() - 1);
		CHECK(app.history.steps.back().layers[app.activeLayer].fractal->maxIter == 300);
		redo(app); runUntilIdle(app);
		CHECK(L().cf.maxIter == 300);
		undo(app); runUntilIdle(app);
		CHECK(L().cf.maxIter == 150);
	}

	std::printf("N duplicate keeps the parameters\n");
	{
		L().cf.params.fractalParameterMaps.enumParameters["test"].first.value = 1;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		const std::vector<color> src = L().layerImageToFloat();
		const size_t h = app.history.steps.size();
		const int copy = layers::duplicateLayer(app, app.activeLayer);
		runUntilIdle(app);
		FractalLayer& D = *app.layers[copy];
		CHECK(D.cf.params.fractalParameterMaps.enumParameters["test"].first.value == 1);
		CHECK(app.history.steps.size() == h + 1); // duplicating is one step
		CHECK(D.cf.status.done && D.fractalKernelReady);
		std::printf("  copy vs source diff %.6f\n", meanAbsDiff(D.layerImageToFloat(), src));
		CHECK(meanAbsDiff(D.layerImageToFloat(), src) < 1e-6);
	}

	std::printf("O flame coloring that leaves pixels empty\n");
	{
		// buddha.cl only plots orbit points; in flame mode the tonemapping
		// used to turn every pixel without a hit into NaN, which crashed the
		// compositor's table lookup. Use warmup > 0 so corners stay empty even
		// now that buddha.cl maps row 0 in-bounds.
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/buddha.cl";
		L().markChanged(Change::Fragments);
		L().cf.mode = 1;
		L().cf.flameWarmup = 10;
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && L().cf.status.done);
		size_t nan = 0, empty = 0;
		for (const color& c : L().layerImageToFloat())
		{
			if (c.r != c.r || c.g != c.g || c.b != c.b || c.a != c.a) nan++;
			if (c.a == 0.f) empty++;
		}
		std::printf("  %zu empty pixels, %zu NaN\n", empty, nan);
		CHECK(empty > 0);
		CHECK(nan == 0);
		// at high brightness the log-density scale takes the coverage far
		// above 1, which made the layer subtract the ones beneath it
		L().cf.frs.brightness = 400000.f;
		L().markChanged(Change::Tonemap);
		runUntilIdle(app);
		float maxAlpha = 0.f;
		for (const color& c : L().layerImageToFloat())
			maxAlpha = std::max(maxAlpha, c.a);
		std::printf("  largest coverage at brightness 400000: %.3f\n", maxAlpha);
		CHECK(maxAlpha <= 1.f);
		// Unclamped vibrancy, highlightPower regimes, and gammaThreshold must stay finite in [0, 1].
		const flameRenderSettings cases[] = {
			{ 4.f, 2.f, -1.f, 0.05f, -1.f },
			{ 4.f, 2.f,  2.5f, 0.05f,  2.f },
			{ 0.f, 2.f,  1.f,  0.f,    0.f },
		};
		for (const auto& frsCase : cases)
		{
			L().cf.frs = frsCase;
			L().markChanged(Change::Tonemap);
			runUntilIdle(app);
			for (const color& c : L().layerImageToFloat())
			{
				CHECK(c.r >= 0.f && c.r <= 1.f);
				CHECK(c.g >= 0.f && c.g <= 1.f);
				CHECK(c.b >= 0.f && c.b <= 1.f);
				CHECK(c.a >= 0.f && c.a <= 1.f);
			}
		}
		L().cf.frs = flameRenderSettings{};
		CHECK(transferLUTIndex(std::nanf("")) == 0);
		CHECK(transferLUTIndex(-1.f) == 0);
		CHECK(transferLUTIndex(INFINITY) == transferLUTSize - 1);
		L().cf.flameWarmup = 0;
	}

	std::printf("P tonemap change during a long render job\n");
	{
		// Jobs run to the next preview point (1, 2, 4, ... samples). A
		// brightness change used to wait for the running job and then for
		// the next one, minutes at high quality.
		for (auto& lp : app.layers) lp->visible = (lp.get() == &L());
		L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/gnarl_switch4scaleD.cl";
		L().markChanged(Change::Fragments);
		L().cf.mode = 0;
		L().markChanged(Change::Code);
		L().cf.image.size = clSize(1280, 720);
		L().markChanged(Change::Size);
		L().cf.maxIter = 200;
		L().cf.bailout = 4.f;
		L().cf.image.targetQuality = 14;
		L().markChanged(Change::Render);
		using clk = std::chrono::steady_clock;
		auto seconds = [](clk::time_point a) { return std::chrono::duration<double>(clk::now() - a).count(); };
		// images keep coming while the samples between preview points grow
		const auto t0 = clk::now();
		auto lastImage = t0;
		uint32_t lastCount = 0;
		double longestGap = 0.;
		while (L().cf.image.current_sample_count < 128 && seconds(t0) < 60)
		{
			frame(app);
			if (L().cf.image.current_sample_count != lastCount)
			{
				if (lastCount > 0) longestGap = std::max(longestGap, seconds(lastImage));
				lastCount = L().cf.image.current_sample_count;
				lastImage = clk::now();
			}
		}
		std::printf("  %.1f ms per sample, longest time between images %.1f s\n",
			L().cf.timings.empty() ? 0. : 1000. * L().cf.timings.back(), longestGap);
		CHECK(L().cf.image.current_sample_count >= 128);
		CHECK(longestGap < 2.5);
		// change the brightness in the middle of a job
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		L().cf.frs.brightness *= 0.5f;
		L().markChanged(Change::Tonemap);
		const auto edit = clk::now();
		do frame(app); while (L().tonemapPending && seconds(edit) < 30);
		app.compositeDirty = false;
		do frame(app); while (!app.compositeDirty && seconds(edit) < 30);
		std::printf("  new brightness shown after %.2f s\n", seconds(edit));
		CHECK(seconds(edit) < 3.);
	}

	std::printf("Q undo keeps a gradient with more than four nodes\n");
	{
		// Loading a gradient (undo, File > Open) used to leave nodeCount at
		// its default of 4, so only the first four nodes were used.
		std::vector<color> colors;
		for (const uint32_t c : { 16777197u, 13478226u, 0u, 591693u, 855453u, 5278714u, 12975604u })
			colors.push_back(color(c)); // 8-bit colours survive saving exactly
		L().cf.image.targetQuality = 3; // short renders; scenario P left 610 samples
		L().cf.gradient = Gradient(400, colors, { 0, 33, 122, 152, 199, 286, 376 });
		L().markChanged(Change::Render);
		runUntilIdle(app);
		const Gradient before = L().cf.gradient;
		L().cf.maxIter += 1;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		undo(app);
		runUntilIdle(app);
		const Gradient& after = L().cf.gradient;
		double largest = 0.;
		for (int i = 0; i < before.fineLength && i < after.fineLength; i++)
			largest = std::max({ largest, (double)std::fabs(before.fineColors[i].r - after.fineColors[i].r),
				(double)std::fabs(before.fineColors[i].g - after.fineColors[i].g),
				(double)std::fabs(before.fineColors[i].b - after.fineColors[i].b) });
		std::printf("  nodes after undo %d, largest colour difference %.4f\n", after.nodeCount, largest);
		CHECK(after.nodeCount == 7);
		CHECK(largest < 1e-6);
	}

	std::printf("R undo of a linked navigation moves every linked layer back\n");
	{
		CHECK(app.layers.size() >= 2);
		std::vector<double> zoom;
		for (auto& lp : app.layers)
		{
			lp->linkedNavigation = true;
			lp->visible = true; // scenario P hid all but the active layer
			lp->cf.image.targetQuality = 3;
			lp->markChanged(Change::Render);
			zoom.push_back(lp->cf.image.zoom);
		}
		runUntilIdle(app);
		auto zoomedBy = [&](double factor) {
			bool all = true;
			for (size_t i = 0; i < app.layers.size(); i++)
				all = all && std::fabs(app.layers[i]->cf.image.zoom - zoom[i] * factor) < 1e-9 * zoom[i];
			return all;
		};
		app.activeLayer = (int)app.layers.size() - 1;
		frame(app);
		L().cf.image.zoom *= 2.;
		L().markChanged(Change::Navigation);
		runUntilIdle(app);
		CHECK(zoomedBy(2.));
		undo(app);
		runUntilIdle(app);
		CHECK(zoomedBy(1.));
		redo(app);
		runUntilIdle(app);
		CHECK(zoomedBy(2.));
		undo(app);
		runUntilIdle(app);
		CHECK(zoomedBy(1.));
		for (auto& lp : app.layers)
			CHECK(lp->cf.status.done);
	}

	std::printf("S undo removes a duplicate, redo brings it back\n");
	{
		const size_t layerCount = app.layers.size();
		L().cf.bailout = 123.f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		const std::string sourceName = L().name;
		layers::duplicateLayer(app, app.activeLayer);
		runUntilIdle(app);
		CHECK(app.layers.size() == layerCount + 1);
		const std::string copyName = L().name;
		// an edit on the copy, then undo both steps
		L().cf.maxIter += 10;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		undo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == layerCount + 1);
		CHECK(L().name == copyName);
		CHECK(L().cf.bailout == 123.f);
		undo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == layerCount);
		CHECK(L().name == sourceName);
		CHECK(L().cf.bailout == 123.f);
		redo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == layerCount + 1);
		CHECK(L().name == copyName);
		CHECK(L().cf.bailout == 123.f);
		CHECK(L().fractalKernelReady && L().cf.status.done);
		redo(app);
		runUntilIdle(app);
		CHECK(L().cf.status.done);
	}

	std::printf("T undo brings a removed layer back\n");
	{
		const size_t layerCount = app.layers.size();
		const int removed = app.activeLayer;
		const std::string name = L().name;
		const int maxIter = L().cf.maxIter;
		layers::requestRemoveLayer(app, removed);
		runUntilIdle(app);
		CHECK(app.layers.size() == layerCount - 1);
		undo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == layerCount);
		CHECK(app.activeLayer == removed && L().name == name && L().cf.maxIter == maxIter);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
	}

	std::printf("U duplicate in the frame the source was changed\n");
	{
		const size_t h = app.history.index + 1; // T left a redo step, which this drops
		const double zoom = L().cf.image.zoom;
		L().cf.image.zoom *= 2.;
		L().markChanged(Change::Navigation);
		L().cf.bailout = 77.f;
		L().markChanged(Change::Render);
		layers::duplicateLayer(app, app.activeLayer);
		runUntilIdle(app);
		const FractalLayer& source = *app.layers[app.activeLayer - 1];
		CHECK(L().cf.image.zoom == 2. * zoom && source.cf.image.zoom == 2. * zoom);
		CHECK(L().cf.bailout == 77.f);
		CHECK(app.history.steps.size() == h + 2); // the change, then the duplicate
		undo(app);
		runUntilIdle(app);
		CHECK(L().cf.image.zoom == 2. * zoom && L().cf.bailout == 77.f);
	}

	std::printf("V loading a coloring keeps the other fragments' parameters\n");
	{
		// mandelbrot with smoothMandelbrot outside and distance_estimator inside;
		// both colorings have a real parameter `power` (default 2.0)
		L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/smoothMandelbrot.cl";
		L().cf.mode = 0;
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		auto& p = L().cf.params;
		p.fractalParameterMaps.complexParameters.at("exponent").first = Complex<double>(2.5, 0.3);
		p.outsideColoringParameterMaps.realParameters.at("power").first = 5.;
		L().cf.outsideColorDensity = 3.5f;
		L().markChanged(Change::Render);
		runUntilIdle(app);

		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/distance_estimator.cl";
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(p.fractalParameterMaps.complexParameters.at("exponent").first.y == 0.3);
		CHECK(p.outsideColoringParameterMaps.realParameters.at("power").first == 5.);
		CHECK(p.insideColoringParameterMaps.realParameters.at("power").first == 2.);
		CHECK(L().cf.outsideColorDensity == 3.5f);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		p.insideColoringParameterMaps.realParameters.at("power").first = 3.;
		L().cf.insideColorDensity = 2.25f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/distance_estimator.cl";
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(p.fractalParameterMaps.complexParameters.at("exponent").first.y == 0.3);
		CHECK(p.insideColoringParameterMaps.realParameters.at("power").first == 3.);
		CHECK(p.outsideColoringParameterMaps.realParameters.at("power").first == 2.);
		CHECK(L().cf.insideColorDensity == 2.25f);
		CHECK(L().cf.outsideColorDensity == 3.5f);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		// undo brings the previous coloring back with the value it had
		undo(app);
		runUntilIdle(app);
		CHECK(L().cf.outsideColoringCLFragmentFile == "clFragments/coloringAlgorithms/smoothMandelbrot.cl");
		CHECK(p.outsideColoringParameterMaps.realParameters.at("power").first == 5.);
		CHECK(p.insideColoringParameterMaps.realParameters.at("power").first == 3.);
		CHECK(L().cf.insideColorDensity == 2.25f);
		CHECK(L().cf.outsideColorDensity == 3.5f);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
	}

	std::printf("W saving and opening keep every layer\n");
	{
		while (app.layers.size() < 2)
		{
			layers::addLayer(app, app.activeLayer);
			runUntilIdle(app);
		}
		FractalLayer& back = *app.layers[0];
		FractalLayer& front = *app.layers[1];
		back.name = "back"; back.opacity = 0.4f; back.blend = BlendMode::Screen; back.visible = true;
		front.name = "front"; front.visible = false; front.linkedNavigation = false;
		front.cf.maxIter = 321;
		front.markChanged(Change::Render);
		app.activeLayer = 1;
		runUntilIdle(app);
		const size_t count = app.layers.size();
		auto fractals = [&]() {
			std::vector<std::string> v;
			for (auto& lp : app.layers) v.push_back(json(lp->cf.toExport()).dump());
			return v;
		};
		const std::vector<std::string> savedFractals = fractals();
		const std::string saved = stackFile::toJson(app).dump(4);

		// change the stack, then open what was saved
		layers::addLayer(app, 0);
		runUntilIdle(app);
		stackFile::requestReplace(app, stackFile::fromJson(json::parse(saved), "saved"));
		runUntilIdle(app);
		CHECK(app.layers.size() == count);
		CHECK(fractals() == savedFractals);
		CHECK(app.layers[0]->name == "back" && app.layers[0]->opacity == 0.4f && app.layers[0]->blend == BlendMode::Screen);
		CHECK(app.layers[1]->name == "front" && !app.layers[1]->visible && !app.layers[1]->linkedNavigation);
		CHECK(app.activeLayer == 1);
		CHECK(app.layers[0]->cf.status.done && !app.layers[0]->hasError());

		// opening is one undo step
		undo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == count + 1);
		redo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == count && fractals() == savedFractals);

		// a file from before layers were saved holds one fractal
		const std::string single = json(app.layers[1]->cf.toExport()).dump(4);
		stackFile::requestReplace(app, stackFile::fromJson(json::parse(single), "old"));
		runUntilIdle(app);
		CHECK(app.layers.size() == 1 && L().name == "old" && L().cf.maxIter == 321);
		CHECK(L().cf.status.done && !L().hasError());

		// importing adds the layers on top and selects the top one
		stackFile::requestImport(app, stackFile::fromJson(json::parse(saved), "saved"));
		runUntilIdle(app);
		CHECK(app.layers.size() == 1 + count);
		CHECK(app.activeLayer == (int)count && app.layers[1]->name == "back" && app.layers[2]->name == "front");
		CHECK(app.layers[1]->cf.status.done && !app.layers[1]->hasError());
		undo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == 1);

		// File > New: one default layer
		newCLF(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == 1 && L().cf.maxIter == clFractal().maxIter);
		CHECK(L().cf.status.done && !L().hasError());
		undo(app);
		runUntilIdle(app);
		CHECK(app.layers.size() == 1 && L().name == "old");
	}

	std::printf("X parameter explorer preview renders borrowed kernel without disturbing main layer\n");
	{
		newCLF(app);
		runUntilIdle(app);
		// mandelbrot.cl only uses @exponent when enum "test" == 2 (ExponentArgument).
		L().cf.params.fractalParameterMaps.enumParameters["test"].first.value = 2;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError());
		const std::vector<color> mainBefore = L().layerImageToFloat();
		const Complex<double> origExp = L().cf.params.fractalParameterMaps.complexParameters.at("exponent").first;

		const ParamRef expRef{ L().id, ParamSection::Formula, ParamKind::Complex, "exponent" };
		paramExplorer::open(app.paramExplorer, L(), expRef);
		app.paramExplorer.desiredPreviewSize = clSize(128, 72);

		auto runPreviewUntilDone = [&](int maxFrames = 5000) {
			for (int i = 0; i < maxFrames; ++i)
			{
				frame(app);
				if (app.paramExplorer.jobsInFlight == 0 &&
					app.paramExplorer.hasRenderedState &&
					app.paramExplorer.currentSamples >= app.paramExplorer.targetSamples &&
					!app.paramExplorer.imageHalf.empty())
					return true;
			}
			return false;
		};

		app.paramExplorer.hoveredValue = Complex<double>(2.0, 0.0);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		std::vector<color> prev2(app.paramExplorer.imageHalf.size());
		for (size_t i = 0; i < prev2.size(); ++i) prev2[i] = halfToColor(app.paramExplorer.imageHalf[i]);
		CHECK(prev2.size() == size_t(128 * 72));
		CHECK(meanLuma(prev2) > 0.05);

		app.paramExplorer.hoveredValue = Complex<double>(3.5, 0.4);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		std::vector<color> prev35(app.paramExplorer.imageHalf.size());
		for (size_t i = 0; i < prev35.size(); ++i) prev35[i] = halfToColor(app.paramExplorer.imageHalf[i]);
		CHECK(meanAbsDiff(prev2, prev35) > 0.01);

		// Also verify a 1D scalar parameter in Outside coloring.
		const ParamRef powerRef{ L().id, ParamSection::Outside, ParamKind::Real, "power" };
		paramExplorer::open(app.paramExplorer, L(), powerRef);
		app.paramExplorer.desiredPreviewSize = clSize(128, 72);
		app.paramExplorer.hoveredValue = Complex<double>(2.0, 0.0);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		std::vector<color> prevD1(app.paramExplorer.imageHalf.size());
		for (size_t i = 0; i < prevD1.size(); ++i) prevD1[i] = halfToColor(app.paramExplorer.imageHalf[i]);
		app.paramExplorer.hoveredValue = Complex<double>(8.0, 0.0);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		std::vector<color> prevD8(app.paramExplorer.imageHalf.size());
		for (size_t i = 0; i < prevD8.size(); ++i) prevD8[i] = halfToColor(app.paramExplorer.imageHalf[i]);
		CHECK(meanAbsDiff(prevD1, prevD8) > 0.01);

		// Also verify built-in Color Density in Outside coloring supports the explorer.
		const float origOutDens = L().cf.outsideColorDensity;
		const ParamRef outDensRef = paramExplorer::colorDensityRef(L().id, ParamSection::Outside);
		paramExplorer::open(app.paramExplorer, L(), outDensRef);
		app.paramExplorer.desiredPreviewSize = clSize(128, 72);
		app.paramExplorer.hoveredValue = Complex<double>(1.0, 0.0);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		std::vector<color> prevCD1(app.paramExplorer.imageHalf.size());
		for (size_t i = 0; i < prevCD1.size(); ++i) prevCD1[i] = halfToColor(app.paramExplorer.imageHalf[i]);
		app.paramExplorer.hoveredValue = Complex<double>(8.0, 0.0);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		std::vector<color> prevCD8(app.paramExplorer.imageHalf.size());
		for (size_t i = 0; i < prevCD8.size(); ++i) prevCD8[i] = halfToColor(app.paramExplorer.imageHalf[i]);
		CHECK(meanAbsDiff(prevCD1, prevCD8) > 0.01);
		CHECK(L().cf.outsideColorDensity == origOutDens);

		// Main layer parameter and rendered image must be untouched.
		CHECK(L().cf.params.fractalParameterMaps.complexParameters.at("exponent").first == origExp);
		CHECK(meanAbsDiff(L().layerImageToFloat(), mainBefore) < 1e-6);

		// Verify "Use main view" mode: hides small preview, skips redundant render when
		// hovered == current, and renders at main-view-derived size when hovered differs.
		app.paramExplorer.useMainView = true;
		paramExplorer::open(app.paramExplorer, L(), expRef);
		CHECK(app.paramExplorer.open && !app.paramExplorer.previewOpen);
		// No hover yet -> should not schedule preview work.
		for (int i = 0; i < 10; ++i) frame(app);
		CHECK(!app.paramExplorer.hasRenderedState && app.paramExplorer.jobsInFlight == 0);
		// Hovering a different value renders a preview without disturbing the main layer.
		app.paramExplorer.hoveredValue = Complex<double>(3.2, 0.25);
		app.paramExplorer.hasHoveredValue = true;
		CHECK(runPreviewUntilDone());
		CHECK(app.paramExplorer.hasPreviewTexParam);
		CHECK(app.paramExplorer.previewTexParamValue == Complex<double>(3.2, 0.25));
		CHECK(app.paramExplorer.imageHalfSize.x > 0 && app.paramExplorer.imageHalfSize.y > 0);
		CHECK(L().cf.params.fractalParameterMaps.complexParameters.at("exponent").first == origExp);
		CHECK(meanAbsDiff(L().layerImageToFloat(), mainBefore) < 1e-6);

		paramExplorer::close(app);
		runUntilIdle(app);
		CHECK(!app.paramExplorer.open && !app.paramExplorer.previewOpen);
		// Closing preserves the global Use main view toggle across fractals/sessions.
		CHECK(app.paramExplorer.useMainView);
		app.paramExplorer.useMainView = false;
	}

	std::printf("Y chained complex plane mappings compose in order, preserve params, undo, and serialize\n");
	{
		newCLF(app);
		runUntilIdle(app);
		CHECK(L().cf.mappings.empty());
		const std::vector<color> unmappedImg = L().layerImageToFloat();

		// Add power.cl mapping with default pow = (2, 0): image should distort noticeably.
		MappingSlot powSlot;
		powSlot.fragmentFile = "clFragments/mappings/power.cl";
		powSlot.enabled = true;
		L().cf.mappings.push_back(powSlot);
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		CHECK(L().cf.mappings[0].params.complexParameters.count("pow") == 1);
		const std::vector<color> pow2Img = L().layerImageToFloat();
		CHECK(meanAbsDiff(pow2Img, unmappedImg) > 0.02);

		// Setting pow = (1, 0) is the identity mapping and should match the unmapped image.
		L().cf.mappings[0].params.complexParameters["pow"].first = Complex<double>(1.0, 0.0);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(meanAbsDiff(L().layerImageToFloat(), unmappedImg) < 1e-6);

		// Restore pow = (2, 0) and append mandeljulia.cl mapping in sequence.
		L().cf.mappings[0].params.complexParameters["pow"].first = Complex<double>(2.0, 0.0);
		MappingSlot mjSlot;
		mjSlot.fragmentFile = "clFragments/mappings/mandeljulia.cl";
		mjSlot.enabled = true;
		L().cf.mappings.push_back(mjSlot);
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		// Slot 0 kept its edited pow while slot 1 got mandeljulia defaults.
		CHECK(L().cf.mappings[0].params.complexParameters.at("pow").first == Complex<double>(2.0, 0.0));
		CHECK(L().cf.mappings[1].params.integerParameters.at("iterations").first == 1);
		CHECK(L().cf.mappings[1].params.complexParameters.at("power").first == Complex<double>(2.0, 0.0));
		CHECK(L().cf.mappings[1].params.complexParameters.at("seed").first == Complex<double>(0.0, 0.0));
		const std::vector<color> powThenMandelImg = L().layerImageToFloat();
		CHECK(meanAbsDiff(powThenMandelImg, pow2Img) > 0.01);

		// Switch mandeljulia to Julia mode with custom power, seed, and iterations.
		L().cf.mappings[1].params.enumParameters["mode"].first.value = 1; // Julia
		L().cf.mappings[1].params.integerParameters["iterations"].first = 2;
		L().cf.mappings[1].params.complexParameters["power"].first = Complex<double>(2.0, 0.2);
		L().cf.mappings[1].params.complexParameters["seed"].first = Complex<double>(-0.4, 0.3);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		const std::vector<color> powThenJuliaImg = L().layerImageToFloat();
		CHECK(meanAbsDiff(powThenJuliaImg, powThenMandelImg) > 0.01);

		// Reorder: swap [power, mandeljulia] -> [mandeljulia, power]. Order must change the result
		// and preserve both slots' parameters.
		std::swap(L().cf.mappings[0], L().cf.mappings[1]);
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		CHECK(L().cf.mappings[0].params.complexParameters.at("seed").first == Complex<double>(-0.4, 0.3));
		CHECK(L().cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(2.0, 0.0));
		const std::vector<color> juliaThenPowImg = L().layerImageToFloat();
		CHECK(meanAbsDiff(juliaThenPowImg, powThenJuliaImg) > 0.01);

		// Duplicate power mapping so two copies of the same fragment run in one kernel without clashes.
		MappingSlot powCopy = L().cf.mappings[1];
		powCopy.params.complexParameters["pow"].first = Complex<double>(0.75, 0.1);
		L().cf.mappings.push_back(powCopy);
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		const std::vector<color> threeMappingsImg = L().layerImageToFloat();
		CHECK(meanAbsDiff(threeMappingsImg, juliaThenPowImg) > 0.005);

		// Disable all mappings -> renders identically to unmapped while preserving params.
		for (auto& m : L().cf.mappings) m.enabled = false;
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK(meanAbsDiff(L().layerImageToFloat(), unmappedImg) < 1e-6);
		CHECK(L().cf.mappings[0].params.complexParameters.at("seed").first == Complex<double>(-0.4, 0.3));

		// Undo re-enables the 3-mapping chain and restores the exact rendered image.
		undo(app);
		runUntilIdle(app);
		CHECK(L().cf.mappings.size() == 3 && L().cf.mappings[0].enabled && L().cf.mappings[2].enabled);
		CHECK(meanAbsDiff(L().layerImageToFloat(), threeMappingsImg) < 1e-6);

		// JSON roundtrip preserves the mapping chain and parameters; legacy JSON without mappings loads safely.
		const json saved = stackFile::toJson(app);
		const StackSnapshot loaded = stackFile::fromJson(saved, "roundtrip");
		CHECK(loaded.layers.size() == 1);
		CHECK(loaded.layers[0].fractal->mappings.size() == 3);
		CHECK(loaded.layers[0].fractal->mappings[0].fragmentFile == "clFragments/mappings/mandeljulia.cl");
		CHECK(loaded.layers[0].fractal->mappings[0].params.complexParameters.at("seed").first == Complex<double>(-0.4, 0.3));
		CHECK(loaded.layers[0].fractal->mappings[2].params.complexParameters.at("pow").first == Complex<double>(0.75, 0.1));

		json legacy = saved;
		legacy["layers"][0]["fractal"].erase("mappings");
		const StackSnapshot loadedLegacy = stackFile::fromJson(legacy, "legacy");
		CHECK(loadedLegacy.layers.size() == 1);
		CHECK(loadedLegacy.layers[0].fractal->mappings.empty());
	}

	std::printf("XII GPU gradient full cycle and sharp cut on coincident nodes\n");
	{
		newCLF(app);
		runUntilIdle(app);
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/by_z.x.cl";
		L().cf.maxIter = 0; // every pixel stays inside so by_z.x colors directly by z0.x
		L().cf.image.size = clSize(200, 16);
		L().cf.image.center = Complex<double>(0.5, 0.0);
		L().cf.image.zoom = 4.0; // span.x = 4 / zoom = 1.0 -> x in [0.0, 1.0]
		L().cf.image.updateComplexSubplane();
		L().cf.image.targetQuality = 2;
		L().cf.image.resetStatus();
		L().cf.gradient = Gradient(400,
			{ color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f), color(1.f, 1.f, 1.f) },
			{ 0, 100, 200, 300 });
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const int row = 8;
			const color c00 = img[row * 200 + 2];   // x ~= 0.01 (red)
			const color c25 = img[row * 200 + 50];  // x ~= 0.25 (green)
			const color c50 = img[row * 200 + 100]; // x ~= 0.50 (blue)
			const color c75 = img[row * 200 + 150]; // x ~= 0.75 (white - second half of gradient)
			CHECK(c00.r > 0.8f && c00.g < 0.1f && c00.b < 0.1f);
			CHECK(c25.g > 0.8f && c25.r < 0.1f && c25.b < 0.1f);
			CHECK(c50.b > 0.8f && c50.r < 0.1f && c50.g < 0.1f);
			CHECK(c75.r > 0.8f && c75.g > 0.8f && c75.b > 0.8f);
		}

		// Sharp cut at index 200 (x = 0.5): pure white on [0, 200), pure black on [200, 400).
		// Zoom so 1 gradient unit (1/400 = 0.0025) spans 50 pixels; a blurred cut would
		// create a 50-pixel gray ramp, whereas a sharp cut flips within ~1 AA pixel.
		L().cf.gradient = Gradient(400,
			{ color(0.f, 0.f, 0.f), color(1.f, 1.f, 1.f), color(1.f, 1.f, 1.f), color(0.f, 0.f, 0.f) },
			{ 0, 0, 200, 200 });
		L().cf.image.center = Complex<double>(0.5, 0.0);
		L().cf.image.zoom = 400.0; // span.x = 0.01 -> 200 px across [0.495, 0.505]
		L().cf.image.updateComplexSubplane();
		L().markChanged(Change::Render | Change::Navigation);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const int row = 8;
			const color leftNear  = img[row * 200 + 97];  // 3 px left of x=0.5 (x = 0.49985)
			const color rightNear = img[row * 200 + 102]; // 2 px right of x=0.5 (x = 0.50010)
			CHECK(leftNear.r > 0.95f && leftNear.g > 0.95f && leftNear.b > 0.95f);
			CHECK(rightNear.r < 0.05f && rightNear.g < 0.05f && rightNear.b < 0.05f);
		}

		// Gradient alpha channel on GPU: red with alpha 0.5 on [0, 200), sharp cut to alpha 0.0 on [200, 400).
		// Verify straight RGB is recovered without dark premultiply attenuation, and alpha cuts crisply.
		L().cf.gradient = Gradient(400,
			{ color(0.f, 0.f, 1.f, 0.f), color(1.f, 0.f, 0.f, 0.5f), color(1.f, 0.f, 0.f, 0.5f), color(0.f, 0.f, 1.f, 0.f) },
			{ 0, 0, 200, 200 });
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const int row = 8;
			const color leftNear  = img[row * 200 + 97];
			const color rightNear = img[row * 200 + 102];
			CHECK(leftNear.r > 0.95f && leftNear.g < 0.05f && leftNear.b < 0.05f);
			CHECK(std::fabs(leftNear.a - 0.5f) < 0.03f);
			CHECK(rightNear.a < 0.03f);
		}
		// Smooth dark ramp in escape-time mode (single sample): float4 accumulation
		// preserves full sub-LSB precision near black instead of 8-bit linear
		// quantization jumps (which previously stepped by up to +12.7 sRGB LSB).
		L().cf.gradient = Gradient(400,
			{ color(0.f, 0.f, 0.f), color(0.25f, 0.25f, 0.25f), color(0.25f, 0.25f, 0.25f), color(0.f, 0.f, 0.f) },
			{ 0, 200, 300, 399 });
		L().cf.image.center = Complex<double>(0.25, 0.0);
		L().cf.image.zoom = 8.0; // span.x = 0.5 -> x in [0.0, 0.5] across 200 px (gradient [0, 200])
		L().cf.image.targetQuality = 1; // 1 sample per pixel
		L().cf.image.updateComplexSubplane();
		L().markChanged(Change::Render | Change::Navigation);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const int row = 8;
			float maxStepSrgb255 = 0.f;
			float prevSrgb = linearToSRGB(img[row * 200 + 2].r) * 255.f;
			for (int x = 3; x < 195; ++x)
			{
				const float curSrgb = linearToSRGB(img[row * 200 + x].r) * 255.f;
				maxStepSrgb255 = std::max(maxStepSrgb255, std::fabs(curSrgb - prevSrgb));
				prevSrgb = curSrgb;
			}
			std::printf("  dark ramp (0..64/255 over 200 px, 1 spp): max sRGB step = %.3f LSB\n", maxStepSrgb255);
			CHECK(prevSrgb > 50.f);
			CHECK(maxStepSrgb255 < 1.0f);
		}

		// Verify diag_AA.cl + diag_AA_col.cl compiles and renders white background + red dots.
		L().cf.fractalCLFragmentFile = "clFragments/diag_AA.cl";
		L().cf.insideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
		L().cf.outsideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
		L().cf.image.size = clSize(64, 64);
		L().cf.image.center = Complex<double>(0.0, 0.0);
		L().cf.image.zoom = 2.0;
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			int whitePx = 0, redPx = 0;
			for (const color& c : img)
			{
				if (c.r > 0.9f && c.g > 0.9f && c.b > 0.9f) whitePx++;
				else if (c.r > 0.4f && c.g < 0.05f && c.b < 0.05f) redPx++;
			}
			std::printf("  diag_AA_col: white=%d, red=%d\n", whitePx, redPx);
			CHECK(whitePx > 0 && redPx > 0);
		}
	}

	std::printf("XIII GPU independent gradient shift (layer, inside, outside)\n");
	{
		newCLF(app);
		runUntilIdle(app);
		// Mandelbrot with both inside (origin) and outside (right edge, x ~= 1.5) pixels.
		// Using debug_gradient.cl (colors by z0.x) for both inside and outside gives
		// predictable color indices: origin (inside) -> idx = 0.0, x = 1.0 (outside) -> idx = 0.0!
		L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/debug_gradient.cl";
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/debug_gradient.cl";
		L().cf.maxIter = 30;
		L().cf.bailout = 4.f;
		L().cf.image.size = clSize(64, 32);
		L().cf.image.center = Complex<double>(0.5, 0.0);
		L().cf.image.zoom = 2.0; // span.x = 2.0 -> x in [-0.5, 1.5]
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().cf.image.resetStatus();
		// Sharp 4-band gradient: [0,100)=red, [100,200)=green, [200,300)=blue, [300,400)=white
		L().cf.gradient = Gradient(400,
			{ color(1.f, 1.f, 1.f), color(1.f, 0.f, 0.f),
			  color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f),
			  color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f),
			  color(0.f, 0.f, 1.f), color(1.f, 1.f, 1.f) },
			{ 0, 0, 100, 100, 200, 200, 300, 300 });
		L().cf.gradient.setShift(0.f);
		L().cf.insideGradientShift = 0.f;
		L().cf.outsideGradientShift = 0.f;
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		// Pixel at row 16, col 16: x = 0.0 (inside Mandelbrot);
		// col 17 -> x = 0.03125 (inside, idx ~ 0.03 -> red band [0, 0.25)).
		// col 49 -> x = 1.03125 (outside Mandelbrot, frac(idx) ~ 0.03 -> red band [0, 0.25)).
		const int row = 16;
		const int insideIdx = row * 64 + 17;
		const int outsideIdx = row * 64 + 49;
		auto isRed   = [](const color& c) { return c.r > 0.8f && c.g < 0.1f && c.b < 0.1f; };
		auto isGreen = [](const color& c) { return c.g > 0.8f && c.r < 0.1f && c.b < 0.1f; };
		auto isBlue  = [](const color& c) { return c.b > 0.8f && c.r < 0.1f && c.g < 0.1f; };
		auto isWhite = [](const color& c) { return c.r > 0.8f && c.g > 0.8f && c.b > 0.8f; };

		// 1. Baseline: both inside and outside are red (idx ~= 0.03).
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isRed(img[insideIdx]));
			CHECK(isRed(img[outsideIdx]));
		}

		// 2. Shift inside only by +0.25 (lookup at 0.03 - 0.25 = 0.78 -> white):
		//    inside becomes white, outside stays red.
		L().cf.insideGradientShift = 0.25f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isWhite(img[insideIdx]));
			CHECK(isRed(img[outsideIdx]));
		}

		// 3. Shift outside independently by +0.50 (lookup at 0.03 - 0.50 = 0.53 -> blue):
		//    inside stays white, outside becomes blue.
		L().cf.outsideGradientShift = 0.50f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isWhite(img[insideIdx]));
			CHECK(isBlue(img[outsideIdx]));
		}

		// 4. Add gradient-level shift +0.25 on top:
		//    inside total = 0.50 -> lookup 0.03 - 0.50 = 0.53 -> blue;
		//    outside total = 0.75 -> lookup 0.03 - 0.75 = 0.28 -> green.
		L().cf.gradient.setShift(0.25f);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isBlue(img[insideIdx]));
			CHECK(isGreen(img[outsideIdx]));
		}

		// 5. Gradient shift alone (+0.25, inside=0, outside=0) matches
		//    (gradient=0, inside=0.25, outside=0.25) across the whole image.
		L().cf.gradient.setShift(0.25f);
		L().cf.insideGradientShift = 0.f;
		L().cf.outsideGradientShift = 0.f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		const std::vector<color> gradShiftImg = L().layerImageToFloat();

		L().cf.gradient.setShift(0.f);
		L().cf.insideGradientShift = 0.25f;
		L().cf.outsideGradientShift = 0.25f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		const std::vector<color> bothColShiftImg = L().layerImageToFloat();
		CHECK(meanAbsDiff(gradShiftImg, bothColShiftImg) < 1e-6);
	}

	std::printf("XIV GPU independent coloring transfer functions\n");
	{
		newCLF(app);
		runUntilIdle(app);
		// Mandelbrot with debug_gradient.cl (colors by z0.x * colorDensity) for both
		// inside and outside. Along the real axis (row 16, y = 0):
		//   span.x = 2.0, center = (0.5, 0.0) => x(col) = col / 32.0 - 0.5
		//   col 4  -> x = -0.375 (inside, negative)
		//   col 16 -> x =  0.000 (inside, zero)
		//   col 20 -> x = +0.125 (inside, positive)
		//   col 36 -> x = +0.625 (outside, positive)
		//   col 52 -> x = +1.125 (outside, > 1)
		L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/debug_gradient.cl";
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/debug_gradient.cl";
		L().cf.maxIter = 30;
		L().cf.bailout = 4.f;
		L().cf.image.size = clSize(64, 32);
		L().cf.image.center = Complex<double>(0.5, 0.0);
		L().cf.image.zoom = 2.0;
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().cf.image.resetStatus();
		// Smooth grayscale ramp [0, 399] -> [0, 1] for exact numerical verification.
		L().cf.gradient = Gradient(400,
			{ color(0.f, 0.f, 0.f), color(1.f, 1.f, 1.f) },
			{ 0, 399 });
		L().cf.gradient.setShift(0.f);
		L().cf.insideGradientShift = 0.f;
		L().cf.outsideGradientShift = 0.f;
		L().cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		auto cpuTransfer = [](const float x, const int tf) -> float {
			switch (tf)
			{
			default:
			case 1: return x;
			case 2: return x * x;
			case 3: return x * x * x;
			case 4: return std::sqrt(std::fabs(x));
			case 5: return std::cbrt(x);
			case 6: return (x < 88.f) ? std::expm1(x) : 0.f;
			case 7: return std::copysign(std::log1p(std::fabs(x)), x);
			case 8: return std::min(std::sin(x), 0x1.fffffep-1f);
			case 9: return std::min(std::tanh(x), 0x1.fffffep-1f);
			}
		};
		auto cpuLinearR = [&](const float idxIn, const float shift, const int tf) -> float {
			const float mapped = cpuTransfer(idxIn, tf) - shift;
			float t = mapped - std::floor(mapped);
			if (!(t >= 0.f && t < 1.f)) t = 0.f;
			const int n = L().cf.gradient.fineLength;
			const float scaled = t * static_cast<float>(n);
			const float f = std::floor(scaled);
			const int seg = std::clamp(static_cast<int>(f), 0, n - 1);
			const float frac = scaled - f;
			const float c0 = sRGBtoLinear(L().cf.gradient.fineColors[seg].r);
			const float c1 = sRGBtoLinear(L().cf.gradient.fineColorsEnd[seg].r);
			return c0 + (c1 - c0) * frac;
		};

		const int row = 16;
		const int colsInside[] = { 4, 16, 20 };   // x = -0.375, 0.0, +0.125
		const int colsOutside[] = { 36, 52 };     // x = +0.625, +1.125

		// 1. Verify all 9 curve transfer functions against CPU reference on inside & outside pixels.
		for (int tf = static_cast<int>(ColorTransferFunction::Linear);
			tf < static_cast<int>(ColorTransferFunction::Count); ++tf)
		{
			L().cf.insideTransferFunction = tf;
			L().cf.outsideTransferFunction = tf;
			L().markChanged(Change::Render);
			runUntilIdle(app);
			CHECK(!L().hasError() && L().cf.status.done);
			const std::vector<color> img = L().layerImageToFloat();
			for (const int col : colsInside)
			{
				const float x = static_cast<float>(col) / 32.f - 0.5f;
				const color& px = img[row * 64 + col];
				const float expected = cpuLinearR(x, 0.f, tf);
				CHECK(std::isfinite(px.r) && std::isfinite(px.g) && std::isfinite(px.b));
				CHECK(std::fabs(px.r - expected) < 0.01f);
			}
			for (const int col : colsOutside)
			{
				const float x = static_cast<float>(col) / 32.f - 0.5f;
				const color& px = img[row * 64 + col];
				const float expected = cpuLinearR(x, 0.f, tf);
				CHECK(std::isfinite(px.r) && std::isfinite(px.g) && std::isfinite(px.b));
				CHECK(std::fabs(px.r - expected) < 0.01f);
			}
		}

		// 2. Verify inside and outside transfer functions are independent, including with shifts.
		L().cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::Sqrt);
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Cube);
		L().cf.insideGradientShift = 0.25f;
		L().cf.outsideGradientShift = 0.40f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			for (const int col : colsInside)
			{
				const float x = static_cast<float>(col) / 32.f - 0.5f;
				const float expected = cpuLinearR(x, 0.25f, static_cast<int>(ColorTransferFunction::Sqrt));
				CHECK(std::fabs(img[row * 64 + col].r - expected) < 0.01f);
			}
			for (const int col : colsOutside)
			{
				const float x = static_cast<float>(col) / 32.f - 0.5f;
				const float expected = cpuLinearR(x, 0.40f, static_cast<int>(ColorTransferFunction::Cube));
				CHECK(std::fabs(img[row * 64 + col].r - expected) < 0.01f);
			}
		}

		// 3. Large positive index: Tanh saturates at right end of gradient (White, NOT wrapping to Red),
		//    and Exp (> 88) stays finite without NaN/Inf.
		L().cf.gradient = Gradient(400,
			{ color(1.f, 1.f, 1.f), color(1.f, 0.f, 0.f),
			  color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f),
			  color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f),
			  color(0.f, 0.f, 1.f), color(1.f, 1.f, 1.f) },
			{ 0, 0, 100, 100, 200, 200, 300, 300 });
		L().cf.insideGradientShift = 0.f;
		L().cf.outsideGradientShift = 0.f;
		L().cf.insideColorDensity = 1.f;
		L().cf.outsideColorDensity = 1.f;
		// Zoom out so col 36 sits at z0.x = 125.0 (outside Mandelbrot).
		L().cf.image.center = Complex<double>(100.0, 0.0);
		L().cf.image.zoom = 0.01; // span.x = 400 -> x(36) = (36/64 - 0.5)*400 + 100 = 125.0
		L().cf.image.updateComplexSubplane();
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Tanh);
		L().cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const color& px = img[row * 64 + 36]; // x = 125 -> tanh saturates at 1- (white)
			CHECK(px.r > 0.8f && px.g > 0.8f && px.b > 0.8f);
		}

		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Exp);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const color& px = img[row * 64 + 36]; // x = 125 > 88 -> guarded finite (red)
			CHECK(std::isfinite(px.r) && std::isfinite(px.g) && std::isfinite(px.b));
			CHECK(px.r > 0.8f && px.g < 0.1f && px.b < 0.1f);
		}

		// Restore original viewport for solid-color checks.
		L().cf.image.center = Complex<double>(0.5, 0.0);
		L().cf.image.zoom = 2.0;
		L().cf.image.updateComplexSubplane();

		// 4. TransferFunction::None renders the pickable solid RGBA color independently
		//    for inside and outside (premultiplied linear light, unaffected by index, density, or shift).
		L().cf.insideColorDensity = 5.0f;
		L().cf.outsideColorDensity = 1.0f;
		L().cf.insideGradientShift = 0.37f;
		L().cf.outsideGradientShift = 0.61f;
		L().cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::None);
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		const color insideSolid(0.25f, 0.5f, 0.75f, 0.5f);
		L().cf.insideSolidColor = insideSolid;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			// imgProcessing un-premultiplies back to straight linear RGBA16F.
			const float expR = sRGBtoLinear(insideSolid.r);
			const float expG = sRGBtoLinear(insideSolid.g);
			const float expB = sRGBtoLinear(insideSolid.b);
			const float expA = insideSolid.a;
			for (const int col : colsInside)
			{
				const color& px = img[row * 64 + col];
				CHECK(std::fabs(px.r - expR) < 0.01f);
				CHECK(std::fabs(px.g - expG) < 0.01f);
				CHECK(std::fabs(px.b - expB) < 0.01f);
				CHECK(std::fabs(px.a - expA) < 0.01f);
			}
			// Outside still uses the 4-band gradient (Linear, shifted by 0.61:
			// col 36 -> x=0.625, 0.625 - 0.61 = 0.015 -> red).
			const color& outPx = img[row * 64 + 36];
			CHECK(outPx.r > 0.8f && outPx.g < 0.1f && outPx.b < 0.1f && outPx.a > 0.99f);
		}

		// Independent outside solid color (opaque green-ish) + transparent inside solid color (a = 0).
		L().cf.insideSolidColor = color(1.f, 0.5f, 0.25f, 0.f);
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::None);
		const color outsideSolid(0.f, 0.8f, 0.2f, 1.f);
		L().cf.outsideSolidColor = outsideSolid;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			for (const int col : colsInside)
			{
				const color& px = img[row * 64 + col];
				CHECK(px.r == 0.f && px.g == 0.f && px.b == 0.f && px.a == 0.f);
			}
			const float expR = sRGBtoLinear(outsideSolid.r);
			const float expG = sRGBtoLinear(outsideSolid.g);
			const float expB = sRGBtoLinear(outsideSolid.b);
			for (const int col : colsOutside)
			{
				const color& px = img[row * 64 + col];
				CHECK(std::fabs(px.r - expR) < 0.01f);
				CHECK(std::fabs(px.g - expG) < 0.01f);
				CHECK(std::fabs(px.b - expB) < 0.01f);
				CHECK(std::fabs(px.a - 1.f) < 0.01f);
			}
		}

		// Opaque black solid color (0, 0, 0, 1) writes alpha = 1.
		L().cf.insideSolidColor = color(0.f, 0.f, 0.f, 1.f);
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			const color& px = img[row * 64 + 16];
			CHECK(px.r == 0.f && px.g == 0.f && px.b == 0.f && std::fabs(px.a - 1.f) < 0.01f);
		}
	}

	std::printf("XV GPU independent color density (inside, outside, transfer functions)\n");
	{
		newCLF(app);
		runUntilIdle(app);
		L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/debug_gradient.cl";
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/debug_gradient.cl";
		L().cf.maxIter = 30;
		L().cf.bailout = 4.f;
		L().cf.image.size = clSize(64, 32);
		L().cf.image.center = Complex<double>(0.5, 0.0);
		L().cf.image.zoom = 2.0; // span.x = 2.0 -> x(col) = col / 32.0 - 0.5
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().cf.image.resetStatus();
		// Sharp 4-band gradient: [0, 0.25)=red, [0.25, 0.5)=green, [0.5, 0.75)=blue, [0.75, 1.0)=white
		L().cf.gradient = Gradient(400,
			{ color(1.f, 1.f, 1.f), color(1.f, 0.f, 0.f),
			  color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f),
			  color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f),
			  color(0.f, 0.f, 1.f), color(1.f, 1.f, 1.f) },
			{ 0, 0, 100, 100, 200, 200, 300, 300 });
		L().cf.gradient.setShift(0.f);
		L().cf.insideGradientShift = 0.f;
		L().cf.outsideGradientShift = 0.f;
		L().cf.insideColorDensity = 1.f;
		L().cf.outsideColorDensity = 1.f;
		L().cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		// Confirm colorDensity is no longer an explicit fragment parameter.
		CHECK(L().cf.params.insideColoringParameterMaps.realParameters.count("colorDensity") == 0);
		CHECK(L().cf.params.outsideColoringParameterMaps.realParameters.count("colorDensity") == 0);

		const int row = 16;
		const int insideIdx = row * 64 + 20;  // x = 0.125 (inside)
		const int outsideIdx = row * 64 + 36; // x = 0.625 (outside)
		auto isRed   = [](const color& c) { return c.r > 0.8f && c.g < 0.1f && c.b < 0.1f; };
		auto isGreen = [](const color& c) { return c.g > 0.8f && c.r < 0.1f && c.b < 0.1f; };
		auto isBlue  = [](const color& c) { return c.b > 0.8f && c.r < 0.1f && c.g < 0.1f; };
		auto isWhite = [](const color& c) { return c.r > 0.8f && c.g > 0.8f && c.b > 0.8f; };

		// 1. Baseline (density 1.0): inside x=0.125 -> red; outside x=0.625 -> blue.
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isRed(img[insideIdx]));
			CHECK(isBlue(img[outsideIdx]));
		}

		// 2. Increase insideColorDensity only to 3.0:
		//    inside idx = 0.125 * 3 = 0.375 -> green; outside stays blue.
		L().cf.insideColorDensity = 3.0f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isGreen(img[insideIdx]));
			CHECK(isBlue(img[outsideIdx]));
		}

		// 3. Change outsideColorDensity independently to -1.0 (reverses gradient):
		//    outside idx = -0.625 -> frac = 0.375 -> green; inside stays green.
		L().cf.outsideColorDensity = -1.0f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isGreen(img[insideIdx]));
			CHECK(isGreen(img[outsideIdx]));
		}

		// 4. Density applies AFTER transfer function:
		//    For Log transfer on x=0.625, log1p(0.625) ~= 0.4855.
		//    With density=1.0 -> 0.4855 (green); with density=1.7 -> 0.825 (white).
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Log);
		L().cf.outsideColorDensity = 1.0f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isGreen(img[outsideIdx]));
		}
		L().cf.outsideColorDensity = 1.7f;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			CHECK(isWhite(img[outsideIdx]));
		}
	}

	std::printf("XV Function parameters: complex/real overloads, __functions:, abs vs cabs, all 29 builtins\n");
	{
		const std::filesystem::path tmpFormula =
			std::filesystem::temp_directory_path() / "gputopia_func_param_test.cl";
		{
			std::ofstream out(tmpFormula);
			out <<
				"__parameters:\n"
				"func parameter fnC = sqr;\n"
				"func parameter fnR = ident();\n"
				"enum parameter mode = 0 {ComplexOnly, RealOnly, BothInHelper};\n"
				"__init:\n"
				"    complex z = z0;\n"
				"__loop:\n"
				"    if (@mode == 0)\n"
				"        z = @fnC(z0);\n"
				"    else if (@mode == 1)\n"
				"        z = (complex)(@fnR(z0.x), (real)0);\n"
				"    else\n"
				"        z = helperEval(z0);\n"
				"__bailout:\n"
				"    bailedOut = false;\n"
				"__functions:\n"
				"complex helperEval(const complex w)\n"
				"{\n"
				"    const complex c = @fnC(w);\n"
				"    const real r = @fnR(w.x);\n"
				"    return (complex)(c.x + r, c.y);\n"
				"}\n";
		}

		newCLF(app);
		runUntilIdle(app);
		L().cf.fractalCLFragmentFile = tmpFormula.string();
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/by_z.x.cl";
		L().cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/by_z.x.cl";
		L().cf.maxIter = 1;
		L().cf.image.size = clSize(16, 16);
		// Center at (-0.3, -0.4) with huge zoom so every pixel has z0 ≈ (-0.3, -0.4).
		L().cf.image.center = Complex<double>(-0.3, -0.4);
		L().cf.image.zoom = 1e6;
		L().cf.image.updateComplexSubplane();
		L().cf.image.targetQuality = 1;
		L().cf.image.resetStatus();
		// Exact 0..1 sRGB grayscale ramp so pixel brightness directly reflects index in [0, 1).
		Gradient gray;
		gray.fineLength = 400;
		gray.fineColors.resize(400);
		gray.fineColorsEnd.resize(400);
		for (int k = 0; k < 400; ++k)
		{
			const float v0 = static_cast<float>(k) / 400.f;
			const float v1 = static_cast<float>(k + 1) / 400.f;
			gray.fineColors[k] = color(v0, v0, v0, 1.f);
			gray.fineColorsEnd[k] = color(v1, v1, v1, 1.f);
		}
		L().cf.gradient = gray;
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		CHECK(L().cf.params.fractalParameterMaps.funcParameters.at("fnC").value == fragment::findBuiltinFunction("sqr"));
		CHECK(L().cf.params.fractalParameterMaps.funcParameters.at("fnR").value == fragment::findBuiltinFunction("ident"));

		auto centerRed = [&]() -> float {
			const std::vector<color> img = L().layerImageToFloat();
			return img[8 * 16 + 8].r;
		};

		// GPUtopia2 convention: abs((-0.3, -0.4)) = (0.5, 0.0); cabs((-0.3, -0.4)) = (0.3, 0.4).
		L().cf.params.fractalParameterMaps.enumParameters["mode"].first.value = 0; // ComplexOnly
		L().cf.params.fractalParameterMaps.funcParameters["fnC"].value = fragment::findBuiltinFunction("abs");
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		CHECK(std::fabs(centerRed() - sRGBtoLinear(0.5f)) < 0.02f);

		L().cf.params.fractalParameterMaps.funcParameters["fnC"].value = fragment::findBuiltinFunction("cabs");
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		CHECK(std::fabs(centerRed() - sRGBtoLinear(0.3f)) < 0.02f);

		// Check imaginary component with by_z.y: abs gives y=0.0, cabs gives y=0.4.
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/by_z.y.cl";
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		// Reloading coloring kept formula's fnC = cabs!
		CHECK(L().cf.params.fractalParameterMaps.funcParameters.at("fnC").value == fragment::findBuiltinFunction("cabs"));
		CHECK(std::fabs(centerRed() - sRGBtoLinear(0.4f)) < 0.02f);

		L().cf.params.fractalParameterMaps.funcParameters["fnC"].value = fragment::findBuiltinFunction("abs");
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		CHECK(centerRed() < 0.01f);

		// Real overload: fnR(-0.3) -> sqr gives 0.09, abs gives 0.3, flip gives 0.0.
		L().cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/by_z.x.cl";
		L().cf.params.fractalParameterMaps.enumParameters["mode"].first.value = 1; // RealOnly
		L().cf.params.fractalParameterMaps.funcParameters["fnR"].value = fragment::findBuiltinFunction("sqr");
		L().markChanged(Change::Fragments);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		CHECK(std::fabs(centerRed() - sRGBtoLinear(0.09f)) < 0.02f);

		L().cf.params.fractalParameterMaps.funcParameters["fnR"].value = fragment::findBuiltinFunction("abs");
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		CHECK(std::fabs(centerRed() - sRGBtoLinear(0.3f)) < 0.02f);

		// Compile & run all 29 built-in functions through BothInHelper (exercises
		// complex overload, real overload, and __functions: simultaneously).
		L().cf.params.fractalParameterMaps.enumParameters["mode"].first.value = 2; // BothInHelper
		const int nFuncs = static_cast<int>(fragment::builtinFunctionNames().size());
		CHECK(nFuncs == 29);
		for (int i = 0; i < nFuncs; ++i)
		{
			L().cf.params.fractalParameterMaps.funcParameters["fnC"].value = i;
			L().cf.params.fractalParameterMaps.funcParameters["fnR"].value = i;
			L().markChanged(Change::Render);
			runUntilIdle(app);
			CHECK(!L().hasError() && L().cf.status.done);
		}

		// Also verify double precision compiles cleanly with func parameters.
		L().cf.useDouble = true;
		L().cf.params.fractalParameterMaps.funcParameters["fnC"].value = fragment::findBuiltinFunction("sin");
		L().cf.params.fractalParameterMaps.funcParameters["fnR"].value = fragment::findBuiltinFunction("cotanh");
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		std::error_code ec;
		std::filesystem::remove(tmpFormula, ec);
	}

	std::printf("XVI Conditional #solid masking in mappings and colorings\n");
	{
		newCLF(app);
		runUntilIdle(app);
		L().cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L().cf.insideColoringCLFragmentFile = "../tests/fragments/coloring_solid.cl";
		L().cf.outsideColoringCLFragmentFile = "../tests/fragments/coloring_solid.cl";
		L().cf.mappings.clear();
		MappingSlot ms;
		ms.fragmentFile = "../tests/fragments/mapping_solid.cl";
		ms.enabled = true;
		L().cf.mappings.push_back(ms);
		L().cf.maxIter = 20;
		L().cf.bailout = 4.f;
		L().cf.image.size = clSize(64, 32);
		L().cf.image.center = Complex<double>(0.0, 0.0);
		L().cf.image.zoom = 1.0; // span.x = 4.0 -> x in [-2, 2], y in [-1, 1]
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().cf.image.resetStatus();
		L().cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L().cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		const color mapSolid(0.8f, 0.2f, 0.4f, 0.75f);
		const color inSolid(0.1f, 0.9f, 0.3f, 0.5f);
		L().cf.mappingSolidColor = mapSolid;
		L().cf.insideSolidColor = inSolid;
		L().cf.outsideSolidColor = color(0.2f, 0.3f, 0.9f, 1.f);
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		{
			const std::vector<color> img = L().layerImageToFloat();
			// Corner pixel (col 0, row 16 -> x = -2.0, y = 0): |z|^2 = 4 > radius^2 (1) -> masked by mapping!
			const color& maskedPx = img[16 * 64 + 0];
			CHECK(std::fabs(maskedPx.r - sRGBtoLinear(mapSolid.r)) < 0.02f);
			CHECK(std::fabs(maskedPx.g - sRGBtoLinear(mapSolid.g)) < 0.02f);
			CHECK(std::fabs(maskedPx.b - sRGBtoLinear(mapSolid.b)) < 0.02f);
			CHECK(std::fabs(maskedPx.a - mapSolid.a) < 0.02f);

			// Center pixel (col 32, row 16 -> x = 0, y = 0): passes mapping (z = 0), stays inside,
			// hits dot(z, z) < 1.0 in coloring_solid.cl -> paints insideSolidColor even though Transfer == Linear!
			const color& solidColPx = img[16 * 64 + 32];
			CHECK(std::fabs(solidColPx.r - sRGBtoLinear(inSolid.r)) < 0.02f);
			CHECK(std::fabs(solidColPx.g - sRGBtoLinear(inSolid.g)) < 0.02f);
			CHECK(std::fabs(solidColPx.b - sRGBtoLinear(inSolid.b)) < 0.02f);
			CHECK(std::fabs(solidColPx.a - inSolid.a) < 0.02f);
		}
	}

	std::printf("XVII Built-in calcPurpose specialization\n");
	{
		const std::filesystem::path tmpCol =
			std::filesystem::temp_directory_path() / "gputopia_calc_purpose_test.cl";
		{
			std::ofstream out(tmpCol);
			out <<
				"__parameters:\n"
				"__init:\n"
				"__loop:\n"
				"__final:\n"
				"    if (calcPurpose == 1)\n"
				"        outColor += toColor4((float4)(0.0f, 1.0f, 0.0f, 1.0f));\n"
				"    else if (calcPurpose == 2)\n"
				"        outColor += toColor4((float4)(0.0f, 0.0f, 1.0f, 1.0f));\n"
				"    else\n"
				"        outColor += toColor4((float4)(1.0f, 0.0f, 0.0f, 1.0f));\n";
		}

		newCLF(app);
		runUntilIdle(app);
		L().cf.insideColoringCLFragmentFile = tmpCol.string();
		L().cf.outsideColoringCLFragmentFile = tmpCol.string();
		L().cf.image.size = clSize(16, 16);
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().cf.image.resetStatus();
		L().cf.calcPurpose = 0;
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		{
			const color px = L().layerImageToFloat()[8 * 16 + 8];
			CHECK(px.r > 0.95f && px.g < 0.05f && px.b < 0.05f);
		}

		L().cf.calcPurpose = 1;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const color px = L().layerImageToFloat()[8 * 16 + 8];
			CHECK(px.r < 0.05f && px.g > 0.95f && px.b < 0.05f);
		}

		L().cf.calcPurpose = 2;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);
		{
			const color px = L().layerImageToFloat()[8 * 16 + 8];
			CHECK(px.r < 0.05f && px.g < 0.05f && px.b > 0.95f);
		}

		L().cf.calcPurpose = 0;
		std::error_code ec;
		std::filesystem::remove(tmpCol, ec);
	}

	std::printf("XVIII Native color parameter (straight sRGB float4 in float and double modes)\n");
	{
		newCLF(app);
		runUntilIdle(app);
		L().cf.insideColoringCLFragmentFile = "../tests/fragments/coloring_color_parameter.cl";
		L().cf.outsideColoringCLFragmentFile = "../tests/fragments/coloring_color_parameter.cl";
		L().cf.image.size = clSize(16, 16);
		L().cf.image.targetQuality = 1;
		L().cf.image.updateComplexSubplane();
		L().cf.image.resetStatus();
		L().markChanged(Change::Fragments | Change::Size);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);

		const color c1(0.8f, 0.2f, 0.4f, 0.6f);
		const color c2(0.2f, 0.6f, 0.8f, 0.8f);
		L().cf.params.insideColoringParameterMaps.colorParameters.at("tint").first = c1;
		L().cf.params.insideColoringParameterMaps.colorParameters.at("accent").first = c2;
		L().cf.params.outsideColoringParameterMaps.colorParameters.at("tint").first = c1;
		L().cf.params.outsideColoringParameterMaps.colorParameters.at("accent").first = c2;
		L().markChanged(Change::Render);
		runUntilIdle(app);
		CHECK(!L().hasError() && L().cf.status.done);

		const float expR = sRGBtoLinear(0.5f * (c1.r + c2.r));
		const float expG = sRGBtoLinear(0.5f * (c1.g + c2.g));
		const float expB = sRGBtoLinear(0.5f * (c1.b + c2.b));
		const float expA = 0.5f * (c1.a + c2.a);
		{
			const color px = L().layerImageToFloat()[8 * 16 + 8];
			CHECK(std::fabs(px.r - expR) < 0.015f);
			CHECK(std::fabs(px.g - expG) < 0.015f);
			CHECK(std::fabs(px.b - expB) < 0.015f);
			CHECK(std::fabs(px.a - expA) < 0.015f);
		}

		// Verify double precision mode also passes const float4 color parameters cleanly.
		L().cf.useDouble = true;
		L().markChanged(Change::Code);
		runUntilIdle(app);
		CHECK(L().fractalKernelReady && !L().hasError() && L().cf.status.done);
		{
			const color px = L().layerImageToFloat()[8 * 16 + 8];
			CHECK(std::fabs(px.r - expR) < 0.015f);
			CHECK(std::fabs(px.g - expG) < 0.015f);
			CHECK(std::fabs(px.b - expB) < 0.015f);
			CHECK(std::fabs(px.a - expA) < 0.015f);
		}
	}

	std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
