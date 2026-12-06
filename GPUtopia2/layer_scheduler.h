#pragma once

#include "app_state.h"

namespace scheduler
{
	// Build the layer's fractal kernel from cf.fullCLcode. Cancels the layer's
	// renders; rendering resumes once the build succeeds.
	void requestCompile(AppState& app, FractalLayer& L);

	// Build the layer's image (tonemapping) kernel.
	void requestImgCompile(AppState& app, FractalLayer& L);

	// Cancel the layer's work and free its GPU resources. Call before the
	// layer is destroyed.
	void releaseLayer(AppState& app, FractalLayer& L);

	// Show the modal that blocks the UI while the active layer's kernel compiles.
	void showCompileModal(AppState& app);

	// Apply finished GPU work to the layers, then give every visible layer
	// that is idle its next job. Each layer has at most one render or tonemap
	// job in flight; the GpuWorker runs the jobs of all layers in order.
	// Returns the number of finished GPU results consumed this frame.
	int step(AppState& app);
}
