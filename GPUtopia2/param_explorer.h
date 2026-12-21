#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glad/glad.h>
#include "imgui.h"

#include "cl_fractal.h"
#include "color.h"
#include "complex_number.h"
#include "gpu_worker.h"

struct AppState;
struct FractalLayer;

namespace paramExplorer
{
	// Register the ImGui settings handler that persists global explorer
	// preferences (such as "Use main view") in imgui.ini across sessions.
	// Call once right after ImGui::CreateContext().
	void registerSettingsHandler();

	// Global persisted preference for previewing in the Main View instead of
	// the separate small Preview window.
	bool useMainViewPreference();
	void setUseMainViewPreference(bool enabled);
}

enum class ParamSection
{
	Formula,
	Inside,
	Outside,
	Mapping
};

enum class ParamKind
{
	Int,     // 1D integer scalar
	Real,    // 1D floating-point scalar
	Complex  // 2D complex value
};

// Built-in general settings that also support the Parameter Explorer.
enum class BuiltinParam
{
	None,
	ColorDensity // insideColorDensity (ParamSection::Inside) or outsideColorDensity (ParamSection::Outside)
};

enum class ComplexAxisLock
{
	None,
	Real, // Lock Re component to current value; vary Im only
	Imag  // Lock Im component to current value; vary Re only
};

// Which scalar quantity of a complex coordinate `z` picked from an open fractal
// viewport is used when exploring a 1D (real or int) parameter.
enum class ScalarPickComponent
{
	Real,      // Re(z)
	Imag,      // Im(z)
	Magnitude  // |z|
};

// Identifies one editable 1D or 2D parameter on a specific layer.
struct ParamRef
{
	uint64_t layerId = 0;
	ParamSection section = ParamSection::Formula;
	ParamKind kind = ParamKind::Real;
	std::string name;
	int mappingIndex = -1; // index into clFractal::mappings when section == ParamSection::Mapping
	BuiltinParam builtin = BuiltinParam::None;

	bool valid() const { return layerId != 0 && !name.empty(); }
	bool operator==(const ParamRef& o) const = default;
};

// Persistent UI and GPU-preview state for the interactive parameter explorer.
// Lives in AppState.
struct ParamExplorerState
{
	bool open = false;
	bool explorerWindowOpen = false;
	bool previewOpen = false;
	bool useMainView = paramExplorer::useMainViewPreference();
	bool focusExplorer = false;
	bool focusPreview = false;

	// When true, hovering over any open fractal viewport drives `hoveredValue`
	// and left-clicking applies it without switching the active document.
	bool pickFromFractal = false;
	ScalarPickComponent scalarPickComponent = ScalarPickComponent::Real;
	uint64_t hoveredSourceDocId = 0;
	ImVec2 hoveredSourceScreenPos = ImVec2(0.f, 0.f);
	Complex<double> hoveredSourceZ = { 0., 0. };
	bool mouseOverSourceViewport = false;

	ParamRef target;

	// Tracks which parameter widget is currently being edited so the small
	// explorer icon pops up beside it and stays clickable while the input box
	// loses focus to the button click.
	ParamRef editingParam;
	bool editingWidgetActiveThisFrame = false;
	bool editingIconHoveredThisFrame = false;

	// Coordinate view state for the 2D complex plane or 1D scalar ruler.
	Complex<double> viewCenter = { 0., 0. };
	double unitsPerPixel = 0.01;
	double pendingInitialSpan = 0.; // applied on the first frame once canvas size is known
	bool hasHoveredValue = false;
	Complex<double> hoveredValue = { 0., 0. };
	Complex<double> lastKnownCurrentValue = { 0., 0. };
	bool snapToGrid = false;
	ComplexAxisLock axisLock = ComplexAxisLock::None;

	// Pan state (right-drag or middle-drag inside the explorer canvas).
	bool panning = false;
	ImVec2 panStartMouse = ImVec2(0.f, 0.f);
	Complex<double> panStartCenter = { 0., 0. };

	// Dedicated GPU preview state: borrows the active layer's compiled
	// OpenCL program while keeping its own small per-pixel buffers under
	// `previewLayerId` so main-view rendering is never disturbed.
	uint64_t previewLayerId = 0;
	std::shared_ptr<std::atomic<uint64_t>> generation = std::make_shared<std::atomic<uint64_t>>(0);
	int jobsInFlight = 0;
	std::shared_ptr<const clFractal> renderSnapshot;
	uint32_t currentSamples = 0;
	uint32_t targetSamples = 1;
	uint32_t nextUpdateSample = 1;

	clSize desiredPreviewSize = { 320, 184 };
	clSize renderedSize = { 0, 0 };

	// Source-fractal signature that the current preview render matches.
	uint64_t renderedSourceLayerId = 0;
	uint64_t renderedSourceCompileSeq = 0;
	uint64_t renderedSourceGeneration = 0;
	flameRenderSettings renderedFrs;
	Complex<double> renderedParamValue = { 0., 0. };
	bool hasRenderedState = false;
	bool hasReleasedGpu = true;

	// Latest preview image from the GPU worker and its display texture.
	std::vector<HalfColor> imageHalf;
	clSize imageHalfSize = { 0, 0 };
	Complex<double> previewTexParamValue = { 0., 0. };
	bool hasPreviewTexParam = false;
	std::vector<uint8_t> uploadRgba8;
	bool textureDirty = false;
	GLuint previewTex = 0;
	int previewTexW = 0;
	int previewTexH = 0;
};

namespace paramExplorer
{
	// --- Pure math & parameter-access helpers (unit-tested headlessly) -----

	inline ParamRef colorDensityRef(const uint64_t layerId, const ParamSection section)
	{
		return ParamRef{ layerId, section, ParamKind::Real, "Color Density", -1, BuiltinParam::ColorDensity };
	}

	parameterMaps* sectionParamsPtr(clFractal& cf, const ParamRef& ref);
	const parameterMaps* sectionParamsPtr(const clFractal& cf, const ParamRef& ref);

	// Read or write a 1D/2D parameter on `cf`. Scalar parameters use `.x`.
	// Returns false if the parameter no longer exists in `cf`.
	bool readParamValue(const clFractal& cf, const ParamRef& ref, Complex<double>& outVal);
	bool writeParamValue(clFractal& cf, const ParamRef& ref, const Complex<double>& val);

	// Nearest nice 1-2-5 * 10^k grid step for `rawStep > 0`.
	double niceGridStep(double rawStep);

	// Minor subdivisions per major step for a nice 1-2-5 step (10, 4, or 5).
	int minorSubdivisionsForStep(double majorStep, bool is1DRuler);

	// Sensible initial visible span (in parameter units) around a value of
	// magnitude `magnitude`.
	double niceInitialSpan(double magnitude, bool isInt);

	// 2D complex plane screen <-> parameter transforms (+Im points up).
	Complex<double> screenToComplex(const ImVec2& screenPos, const ImVec2& canvasCenter,
		const Complex<double>& viewCenter, double unitsPerPixel);
	ImVec2 complexToScreen(const Complex<double>& z, const ImVec2& canvasCenter,
		const Complex<double>& viewCenter, double unitsPerPixel);

	// Toggle a complex axis lock tickbox: clicking the checked lock unlocks it;
	// clicking the unchecked lock while the other is checked switches to it.
	ComplexAxisLock toggleComplexAxisLock(ComplexAxisLock current, ComplexAxisLock clicked);

	// Constrain `candidate` to keep the locked component equal to `lockedRef`.
	Complex<double> applyComplexAxisLock(const Complex<double>& candidate,
		const Complex<double>& lockedRef, ComplexAxisLock lock);

	// Convert a complex coordinate `pickedZ` hovered/clicked on an open fractal
	// viewport into a parameter value for `kind` (applying `axisLock` for
	// Complex, or projecting via `component` and rounding for Int).
	Complex<double> projectPickedComplex(const Complex<double>& pickedZ, ParamKind kind,
		ScalarPickComponent component, const Complex<double>& currentVal, ComplexAxisLock axisLock);

	const char* scalarPickComponentLabel(ScalarPickComponent component);

	// 1D ruler screen <-> parameter transforms.
	double screenToScalar(float screenX, float canvasCenterX, double viewCenterX, double unitsPerPixel);
	float scalarToScreen(double x, float canvasCenterX, double viewCenterX, double unitsPerPixel);

	// Zoom around a screen anchor point, keeping the value under the anchor fixed.
	void zoomViewAt(Complex<double>& viewCenter, double& unitsPerPixel,
		const ImVec2& anchorScreen, const ImVec2& canvasCenter,
		double zoomFactor, bool is2D, bool isInt);

	// Compute a fast preview resolution matching `mainSize`'s aspect ratio,
	// fitting inside (availW, availH), capped at `maxSide`, quantized to 8px.
	clSize computePreviewSize(const clSize& mainSize, float availW, float availH, int maxSide = 400);

	// Format a tick label cleanly without "-0" or floating-point noise.
	std::string formatTickLabel(double value, double step);

	// Format a parameter value for readouts.
	std::string formatParamValue(const Complex<double>& val, ParamKind kind, double precisionHint);

	// --- UI & GPU lifecycle ------------------------------------------------

	// Call once per frame before drawing the settings panels.
	void beginPanels(AppState& app);

	// Draw the small pop-up explorer icon next to a parameter's UI widget when
	// it is being edited, hovered, or currently explored. Returns true if clicked.
	bool drawExploreIconButton(ParamExplorerState& explorer, FractalLayer& L,
		const ParamRef& ref, const ImVec2& widgetMin, const ImVec2& widgetMax, bool widgetActive);

	// Open (or refocus) the gridded explorer and preview windows on `ref`.
	void open(ParamExplorerState& explorer, const FractalLayer& L, const ParamRef& ref);

	// Open (or toggle off) direct fractal-viewport picking on `ref` without
	// opening the gridded Explorer window.
	void openFractalPicker(ParamExplorerState& explorer, const FractalLayer& L, const ParamRef& ref);

	// Close explorer/picker and preview windows and release the preview's GPU buffers.
	void close(AppState& app);

	// Draw crosshair and translucent status pill over a fractal viewport being
	// hovered as a coordinate picker for `targetApp.paramExplorer`.
	void drawFractalPickSourceOverlay(const AppState& targetApp, uint64_t sourceDocId,
		const ImVec2& imgOrigin, const ImVec2& imgSize);

	// Draw the Explorer window (complex plane or 1D ruler). Call inside drawPanels
	// before layerSync::applyChanges so click-to-apply takes effect immediately.
	// Returns true when the window (or a child) currently has focus.
	bool drawExplorerWindow(AppState& app);

	// Draw the Preview window showing the fractal at the hovered parameter value.
	// Call after scheduler::step so freshly arrived preview images show immediately.
	// Returns true when the window (or a child) currently has focus.
	bool drawPreviewWindow(AppState& app);

	// When "Use main view" is active and a preview texture should be displayed
	// in the Main View, uploads any pending image and returns its GL texture ID;
	// returns 0 when the Main View should show the normal composited viewport.
	GLuint mainViewPreviewTexture(AppState& app);

	// Draw a compact translucent status pill over the Main View corner while
	// it is displaying an explorer preview.
	void drawMainViewPreviewOverlay(const AppState& app, const ImVec2& imgOrigin, const ImVec2& imgSize);

	// Handle a GPU result belonging to `app.paramExplorer.previewLayerId`.
	void applyGpuResult(AppState& app, GpuResult& r);

	// Schedule or cancel preview GPU render jobs as needed. Called from scheduler::step.
	void stepPreview(AppState& app);

	// True while the explorer preview has GPU work in flight or remaining
	// preview samples to render (used to pause main-window rendering).
	bool isPreviewRendering(const ParamExplorerState& ex);
}
