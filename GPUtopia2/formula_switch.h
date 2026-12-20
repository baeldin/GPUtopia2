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
#include "fragment_parser.h"
#include "gpu_worker.h"

struct AppState;
struct StackSnapshot;

enum class SwitchScope
{
	ActiveLayerOnly,
	FullStack
};

struct SwitchValidationResult
{
	bool ok = false;
	std::string sourceFormulaName;
	std::string targetFormulaName;
	std::string targetFormulaPath;
	fragment::SwitchSpec spec;
	std::vector<fragment::Parameter> sourceParameters;
	std::vector<fragment::Parameter> targetParameters;
	std::vector<std::string> errors;

	std::string formattedErrors() const;
};

// Persistent UI and GPU-preview state for interactive Switch Mode.
// Only one Switch Mode session is active at a time across all open documents.
struct SwitchModeState
{
	bool active = false;
	uint64_t sourceDocId = 0;
	uint64_t sourceLayerId = 0;
	SwitchScope scope = SwitchScope::ActiveLayerOnly;
	bool keepOpenAfterClick = false;
	SwitchValidationResult validation;

	// Current picked coordinate from hovering over the source viewport.
	bool hasHoveredZ = false;
	Complex<double> hoveredZ = { 0., 0. };
	Complex<double> initialDefaultZ = { 0., 0. };
	ImVec2 hoveredScreenPos = ImVec2(0.f, 0.f);
	bool mouseOverSourceViewport = false;
	bool focusPreview = false;

	// Validation error modal popup state (independent of `active`).
	bool errorPopupOpen = false;
	std::string errorTitle;
	std::string errorMessage;

	// Dedicated GPU preview state: compiles and renders the target switch
	// formula under `previewLayerId` without touching any document layer.
	uint64_t previewLayerId = 0;
	std::shared_ptr<std::atomic<uint64_t>> generation = std::make_shared<std::atomic<uint64_t>>(0);
	uint64_t compileSeq = 0;
	int compilesInFlight = 0;
	int jobsInFlight = 0;
	bool imgKernelRequested = false;
	bool imgKernelReady = false;
	bool fractalKernelReady = false;
	KernelBuildStatus fractalBuild;
	KernelBuildStatus imgBuild;

	clFractal previewBaseCf;
	std::string compiledCode;
	bool compiledUseDouble = false;
	std::shared_ptr<const clFractal> renderSnapshot;
	uint32_t currentSamples = 0;
	uint32_t targetSamples = 1;
	uint32_t nextUpdateSample = 1;

	clSize desiredPreviewSize = { 320, 184 };
	clSize renderedSize = { 0, 0 };

	// Source-layer signature the current preview render matches.
	uint64_t renderedSourceCompileSeq = 0;
	uint64_t renderedSourceGeneration = 0;
	flameRenderSettings renderedFrs;
	Complex<double> renderedZ = { 0., 0. };
	bool hasRenderedState = false;
	bool hasReleasedGpu = true;

	// Latest preview image and its OpenGL display texture.
	std::vector<HalfColor> imageHalf;
	clSize imageHalfSize = { 0, 0 };
	std::vector<uint8_t> uploadRgba8;
	bool textureDirty = false;
	GLuint previewTex = 0;
	int previewTexW = 0;
	int previewTexH = 0;

	bool compiling() const { return compilesInFlight > 0 || (imgKernelRequested && !imgKernelReady && imgBuild.ok()); }
	bool hasError() const { return !fractalBuild.ok() || !imgBuild.ok(); }
};

namespace formulaSwitch
{
	// --- Pure validation & fractal construction helpers (unit-tested headlessly) ---

	// Stem of a formula path (e.g. "clFragments/fractalFormulas/julia.cl" -> "julia").
	std::string formulaDisplayName(const std::string& path);

	// Resolve a target formula name from __switch: relative to `currentFormulaPath`
	// or under clFragments/fractalFormulas/. Returns empty string if not found.
	std::string resolveSwitchFormulaPath(const std::string& currentFormulaPath, const std::string& targetSpec);

	// Validate a __switch: block given source and target formula code directly.
	SwitchValidationResult validateSwitchFromSources(
		const std::string& sourceFormulaName,
		const std::string& sourceCode,
		const std::string& targetFormulaName,
		const std::string& targetCode);

	// Validate the __switch: block of `src.fractalCLFragmentFile` against its target formula on disk.
	SwitchValidationResult validateSwitch(const clFractal& src);

	// Reset a fractal image's view location to the standard default
	// (center (0, 0), zoom 0.75, angle 0) while preserving size and quality.
	void resetViewLocation(clFractalImage& img);

	// Apply mapped parameters (and optional picked complex coordinate `z`)
	// from `src` onto `dst` according to `spec`.
	bool applySwitchParameters(clFractal& dst, const clFractal& src,
		const fragment::SwitchSpec& spec, const Complex<double>* pickedZ);

	// Update only the target parameter(s) bound to `z` on `dst`.
	void applyPickedCoordinate(clFractal& dst, const fragment::SwitchSpec& spec, const Complex<double>& pickedZ);

	// Build a switched `clFractal` from `src` using `validated`, resetting
	// location to default while preserving colorings, mappings, gradient, etc.
	bool buildSwitchedFractal(const clFractal& src, const SwitchValidationResult& validated,
		const Complex<double>* pickedZ, clFractal& outDst);

	// Build a new document StackSnapshot for opening the switched fractal in a
	// new window (either active layer only, or the full layer stack).
	StackSnapshot buildSwitchedStack(const AppState& sourceDoc,
		const SwitchValidationResult& activeValidation,
		const Complex<double>* pickedZ, SwitchScope scope);

	// --- Interactive Switch Mode UI & GPU lifecycle ---

	// Activate Switch Mode (or build an immediate StackSnapshot when the target
	// does not need a coordinate pick). On validation error, opens the error
	// popup on `sw` and returns false.
	bool activate(SwitchModeState& sw, AppState& sourceDoc, SwitchScope scope,
		StackSnapshot& outImmediateStack, bool& outOpenImmediate);

	// Exit Switch Mode and release its preview GPU buffers.
	void cancel(SwitchModeState& sw, GpuWorker& gpu);

	// Consume a GPU result if it belongs to `sw.previewLayerId`. Returns true if consumed.
	bool applyGpuResult(SwitchModeState& sw, GpuWorker& gpu, GpuResult& r);

	// Keep the preview compiled and rendering for the currently hovered coordinate.
	void stepPreview(SwitchModeState& sw, AppState* sourceDoc, GpuWorker& gpu);

	// True while Switch Mode's preview is compiling or actively rendering samples
	// (used to pause main-window rendering so previews stay responsive).
	bool isPreviewRendering(const SwitchModeState& sw);

	// Draw crosshair and translucent status pill over the source viewport while picking.
	void drawSourceViewportOverlay(const SwitchModeState& sw, const ImVec2& imgOrigin, const ImVec2& imgSize);

	// Draw the floating Switch Preview window. Returns true if focused.
	bool drawPreviewWindow(SwitchModeState& sw, const AppState* sourceDoc, GpuWorker& gpu);

	// Draw the modal validation error dialog if `sw.errorPopupOpen` is true.
	void drawErrorPopup(SwitchModeState& sw);
}
