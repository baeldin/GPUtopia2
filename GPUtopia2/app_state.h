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

	// viewport texture and the images feeding it
	GLuint textureID = 0;          // RGBA8, recreated only when the image size changes
	int textureWidth = 0;
	int textureHeight = 0;
	std::vector<uint8_t> textureRGBA8; // staging for the texture upload
	bool updateTexture = false;
	// Set by the Layers window when visibility, opacity or stacking order
	// changed but no layer produced a new image; forces a re-blend anyway.
	bool compositeDirty = false;
	std::vector<color> textureColors;     // result of compositing all visible layers
	std::vector<color> navPreviewImage;   // warped copy shown while dragging

	fractalNavigationParameters nav;
	ImVec2 mainViewportSize{};
	bool imgBlocked = false;
	bool viewportHovered = false;  // the mouse was over the fractal image last frame
	bool dragFromViewport = false; // the current left-button press started on it
	bool showErrorWindow = true;

	// Valid from layers::beginFrame() onwards.
	FractalLayer& active() { return *frameLayer; }
};
