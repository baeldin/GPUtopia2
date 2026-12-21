#pragma once

#include <cstdint>
#include <string>

#include "app_state.h"
#include "json.hpp"

using json = nlohmann::ordered_json;

namespace clipboardOps
{
	enum class ContentKind
	{
		None,
		FractalStack,      // entire fractal (layer stack or legacy single-fractal .clf)
		Layer,             // single layer (visibility/opacity/blend/linkedNav + fractal)
		LayerGroup,        // layer group + its child layers
		ColoringAlgorithm, // coloring fragmentFile + parameterMaps (Inside or Outside)
		FractalFormula,    // formula fragmentFile + parameterMaps + bailout + useDouble
		Mapping,           // single MappingSlot (fragmentFile + enabled + params)
		Gradient           // Gradient (wrapped format or legacy gradientContainer)
	};

	// --- Pure JSON serialization / classification (no ImGui / OS clipboard) ---
	json serializeStack(AppState& app);
	json serializeLayer(FractalLayer& L);
	json serializeGroup(AppState& app, uint64_t groupId);
	json serializeColoring(const std::string& fragmentFile, const parameterMaps& params,
		float gradientShift = 0.f,
		int transferFunction = static_cast<int>(ColorTransferFunction::Linear),
		const color& solidColor = color(0.f, 0.f, 0.f, 1.f),
		const std::string& fragmentEntry = "",
		float colorDensity = clFractal::defaultColorDensity);
	json serializeFormula(const clFractal& cf);
	json serializeMapping(const MappingSlot& slot);
	json serializeGradient(const Gradient& grad);

	// Classify arbitrary clipboard text or parsed JSON without throwing.
	ContentKind classifyText(const std::string& text);
	ContentKind classifyJson(const json& j);

	// Focus compatibility rules: pasting is only allowed when the matching UI
	// panel is in focus.
	bool canPasteKindIntoPanel(ContentKind content, FocusPanel panel);
	bool canCopyFromPanel(const AppState& app, FocusPanel panel);

	// Human-readable UI labels and tooltips.
	const char* copyLabel(const AppState& app, FocusPanel panel);
	const char* pasteLabel(ContentKind content);
	const char* contentName(ContentKind content);
	const char* expectedPanelsForContent(ContentKind content);
	std::string pasteDisabledReason(ContentKind content, FocusPanel panel);

	// --- Pure JSON apply helpers (throw on invalid schema; unit-testable) ---
	void applyFormulaJson(FractalLayer& L, const json& j);
	void applyColoringJson(FractalLayer& L, bool isInside, const json& j);
	void applyMappingJson(FractalLayer& L, ParamExplorerState* explorer, const json& j);
	void applyGradientJson(FractalLayer& L, const json& j);

	void applyStackJson(AppState& app, const json& j);
	int applyLayerJson(AppState& app, const json& j);
	uint64_t applyGroupJson(AppState& app, const json& j);

	// --- High-level UI actions (read/write OS clipboard) ---
	bool copyFromPanel(AppState& app, FocusPanel panel);
	bool copyLayer(FractalLayer& L);
	bool copyGroup(AppState& app, uint64_t groupId);
	bool copyMapping(const MappingSlot& slot);
	bool copyGradient(const Gradient& grad);
	bool copyMergedImage(AppState& app);

	// Direct panel paste helpers for context menus in windows that only hold FractalLayer&.
	bool pasteMapping(FractalLayer& L, ParamExplorerState* explorer, bool showErrors = true);
	bool pasteGradient(FractalLayer& L, bool showErrors = true);

	// Read and classify current OS clipboard text. Call only when a menu opens
	// or on Ctrl+V (never unconditionally every frame, to avoid X11 round-trips).
	ContentKind inspectClipboard();

	// Paste from OS clipboard into `panel` if the clipboard holds a compatible
	// element. Returns true if pasted.
	bool pasteIntoPanel(AppState& app, FocusPanel panel, bool showErrors = true);
}
