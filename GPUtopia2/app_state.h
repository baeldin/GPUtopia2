#pragma once

#include <memory>
#include <vector>

#include "GL/glew.h"
#include "imgui.h"

#include "color.h"
#include "fractal_layer.h"
#include "fractal_navigation.h"

// Everything the main viewport needs to survive between frames. One instance
// lives as a function-local static in mainView::mainViewPort, so the OpenCL
// context is still created on the first frame rather than at static-init time.
// Not copyable: it owns the GPU worker thread.
namespace compositor { struct GpuState; }

struct AppState
{
	// The one thread that talks to OpenCL, for all layers. The UI thread only
	// submits jobs to it and applies its results (see layer_scheduler.h).
	GpuWorker gpu;

	// layer system
	std::vector<std::unique_ptr<FractalLayer>> layers;
	int activeLayer = 0;
	// The layer active when the frame started. Selecting a different layer in
	// the Layers window changes activeLayer, but the rest of the frame keeps
	// working on the layer it began with; the switch takes effect next frame.
	FractalLayer* frameLayer = nullptr;
	// True for the frame that starts on a different layer than the last one.
	// Panels that cache layer state in statics must resync when this is set,
	// or they write the previous layer's values into the new one.
	bool layerChanged = false;

	// The GPU compositor's textures and shaders (compositor.cpp); the main
	// view shows compositor::viewportTexture(). Set when a layer image
	// arrives, or by the Layers window when visibility, opacity, blend mode
	// or stacking order changed, to composite again.
	std::shared_ptr<compositor::GpuState> gpuComposite;
	bool compositeDirty = false;

	fractalNavigationParameters nav;
	bool viewportHovered = false;  // the mouse was over the fractal image last frame
	bool dragFromViewport = false; // the current left-button press started on it
	bool showErrorWindow = true;

	// Valid from layers::beginFrame() onwards.
	FractalLayer& active() { return *frameLayer; }
};
