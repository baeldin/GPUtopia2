#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glad/glad.h>
#include "imgui.h"

#include "color.h"
#include "element_browser.h"
#include "fractal_layer.h"
#include "fractal_navigation.h"
#include "gradient_browser.h"
#include "param_explorer.h"

// Everything the main viewport needs to survive between frames. One instance
// lives as a function-local static in mainView::mainViewPort, so the OpenCL
// context is still created on the first frame rather than at static-init time.
// Not copyable: it owns the GPU worker thread.
namespace compositor { struct GpuState; }

// One layer as a history step saw it.
struct LayerSnapshot
{
	uint64_t key = 0; // FractalLayer::historyKey
	std::shared_ptr<const clFractalContainer> fractal;
	std::string name;
	bool visible = true;
	float opacity = 1.f;
	BlendMode blend = BlendMode::Normal;
	bool linkedNavigation = true;
	uint64_t groupId = 0;
	bool isMask = false;
};

// One layer group as a history step (or file load) saw it.
struct GroupSnapshot
{
	uint64_t id = 0;
	std::string name;
	bool visible = true;
	float opacity = 1.f;
	BlendMode blend = BlendMode::PassThrough;
	bool expanded = true;
	int insertPos = 0;
};

// The layer stack after one undoable step: every layer, back to front, any
// layer groups, and what was selected.
struct StackSnapshot
{
	uint64_t revision = 0;
	std::vector<LayerSnapshot> layers;
	std::vector<GroupSnapshot> groups;
	uint64_t activeKey = 0;
	uint64_t selectedGroupId = 0;
	bool blueNoiseDither = true;
	std::string fractalName = "Untitled";
};

// Undo and redo step through snapshots of the whole stack, so a step that
// touched several layers (a linked navigation, a size change) undoes on all of
// them, and adding, duplicating, removing or reordering layers is undone too.
struct StackHistory
{
	std::vector<StackSnapshot> steps;
	int index = -1;
	uint64_t nextRevision = 1;
	// Revision of the last saved (or freshly loaded / startup) state.
	uint64_t savedRevision = 0;
	// When true, the next recorded history step becomes savedRevision
	// (initial startup, File -> Open, File -> New, or a Save issued before
	// that frame's step is recorded).
	bool markNextStepSaved = true;
	// A layer operation this frame is a step of its own, recorded with the
	// fractal changes at the end of layerSync::applyChanges().
	bool recordRequested = false;
	// Undo (negative) or redo (positive) steps requested this frame; carried
	// out by layers::beginFrame() before the layers are bound, because they
	// can add and remove layers.
	int requestedSteps = 0;
};

// A change to the whole stack from a file or the clipboard (stack_file.h),
// carried out at the start of the next frame like undo.
struct StackRequest
{
	enum class Kind { None, Replace, Import, New } kind = Kind::None;
	StackSnapshot stack;
	bool markClean = false;
};

// Which UI window currently owns Copy / Paste. Updated as panels draw each
// frame and preserved while menus/popups are open so Edit -> Copy / Paste acts
// on the panel the user was just working in.
enum class FocusPanel
{
	None,
	MainView,
	Layers,
	Formula,
	OutsideColoring,
	InsideColoring,
	Mapping,
	Gradient
};

// Globally unique, monotonically increasing id for each open fractal document.
inline uint64_t newDocumentId()
{
	static std::atomic<uint64_t> next{ 1 };
	return next.fetch_add(1, std::memory_order_relaxed);
}

struct AppState
{
	uint64_t documentId = newDocumentId();

	// The one thread that talks to OpenCL, shared across all open document
	// windows (or owned solo when default-constructed in headless tests).
	// The UI thread only submits jobs to it and applies its results.
	std::shared_ptr<GpuWorker> gpuOwner;
	GpuWorker& gpu;

	AppState()
		: gpuOwner(std::make_shared<GpuWorker>())
		, gpu(*gpuOwner)
	{}

	explicit AppState(std::shared_ptr<GpuWorker> sharedGpu)
		: gpuOwner(sharedGpu ? std::move(sharedGpu) : std::make_shared<GpuWorker>())
		, gpu(*gpuOwner)
	{}

	AppState(const AppState&) = delete;
	AppState& operator=(const AppState&) = delete;

	// layer system
	std::vector<std::unique_ptr<FractalLayer>> layers;
	std::vector<LayerGroup> groups;
	int activeLayer = 0;
	// Stable historyKeys of all currently selected fractal layers when
	// selectedGroupId == 0. Always contains app.layers[activeLayer]->historyKey
	// after sanitization; size > 1 enables multi-layer editing in settings panels.
	std::vector<uint64_t> selectedLayerKeys;
	// Non-zero when a group row is selected in the Layers window. Toolbar
	// actions target the group while activeLayer / frameLayer stay bound to
	// the last selected fractal layer so settings panels keep working.
	uint64_t selectedGroupId = 0;
	// The layer active when the frame started. Selecting a different layer in
	// the Layers window changes activeLayer, but the rest of the frame keeps
	// working on the layer it began with; the switch takes effect next frame.
	FractalLayer* frameLayer = nullptr;
	// The selected fractal layers as of the start of the frame (always non-empty
	// after layers::beginFrame(), and contains frameLayer). When selectedGroupId != 0
	// this holds only { frameLayer }.
	std::vector<FractalLayer*> frameSelectedLayers;
	// True for the frame that starts on a different layer than the last one.
	// Panels that cache layer state in statics must resync when this is set,
	// or they write the previous layer's values into the new one.
	bool layerChanged = false;
	// True for the frame whose selected layer set differs from the previous frame.
	bool selectionChanged = false;

	// The GPU compositor's textures and shaders (compositor.cpp); the main
	// view shows compositor::viewportTexture(). Set when a layer image
	// arrives, or by the Layers window when visibility, opacity, blend mode
	// or stacking order changed, to composite again.
	std::shared_ptr<compositor::GpuState> gpuComposite;
	bool compositeDirty = false;
	bool blueNoiseDither = true;

	StackHistory history;
	StackRequest stackRequest;

	fractalNavigationParameters nav;
	ParamExplorerState paramExplorer;
	GradientBrowserState gradientBrowser;
	ElementBrowserState elementBrowser;
	bool viewportHovered = false;     // the mouse was over the fractal image last frame
	bool dragFromViewport = false;    // the current left-button press started on it
	int viewportZoomStep = 0;         // 0 = 100% (1:1 physical), 1..11 = 200%..1200%, -1..-31 = 1/2..1/32
	float viewportWheelAccum = 0.0f;  // fractional scroll-wheel accumulator for smooth trackpads
	bool viewportPanning = false;     // unmodified LMB drag moving the image inside scrolled viewport
	ImVec2 viewportPanScroll = { 0.f, 0.f };
	bool viewportNeedsRefresh = false; // request follow-up frame after zoom/scroll update
	bool infoWindowVisible = false; // Info window was expanded/visible this frame
	bool showErrorWindow = true;
	bool closePromptOpen = false;
	bool exitRequested = false;
	FocusPanel focusedPanel = FocusPanel::None;

	// Valid from layers::beginFrame() onwards.
	FractalLayer& active() { return *frameLayer; }
};
