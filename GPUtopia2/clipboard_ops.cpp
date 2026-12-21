#include "clipboard_ops.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

#include "clipboard.h"
#include "compositor.h"
#include "layer_manager.h"
#include "log.h"
#include "selectFile.h"
#include "stack_file.h"

namespace clipboardOps
{
	namespace
	{
		constexpr const char* kFormatStack = "GPUtopia2 layer stack";
		constexpr const char* kFormatLayer = "GPUtopia2 layer";
		constexpr const char* kFormatGroup = "GPUtopia2 layer group";
		constexpr const char* kFormatColoring = "GPUtopia2 coloring algorithm";
		constexpr const char* kFormatFormula = "GPUtopia2 fractal formula";
		constexpr const char* kFormatMapping = "GPUtopia2 mapping";
		constexpr const char* kFormatGradient = "GPUtopia2 gradient";
	}

	json serializeStack(AppState& app)
	{
		return stackFile::toJson(app);
	}

	json serializeLayer(FractalLayer& L)
	{
		json j;
		j["format"] = kFormatLayer;
		j["version"] = 1;
		j["layer"] = stackFile::layerToJson(L);
		return j;
	}

	json serializeGroup(AppState& app, const uint64_t groupId)
	{
		json j;
		j["format"] = kFormatGroup;
		j["version"] = 1;
		j["group"] = stackFile::groupToJson(app, groupId);
		return j;
	}

	json serializeColoring(const std::string& fragmentFile, const parameterMaps& params,
		const float gradientShift, const int transferFunction, const color& solidColor,
		const std::string& fragmentEntry, const float colorDensity)
	{
		json j;
		j["format"] = kFormatColoring;
		j["version"] = 1;
		j["fragmentFile"] = fragmentFile;
		if (!fragmentEntry.empty())
			j["fragmentEntry"] = fragmentEntry;
		j["params"] = params;
		j["gradientShift"] = Gradient::normalizeShift(gradientShift);
		j["colorDensity"] = sanitizeColorDensity(colorDensity);
		j["transferFunction"] = sanitizeColorTransferFunction(transferFunction);
		j["solidColor"] = clamp(solidColor);
		return j;
	}

	json serializeFormula(const clFractal& cf)
	{
		json j;
		j["format"] = kFormatFormula;
		j["version"] = 1;
		j["fragmentFile"] = cf.fractalCLFragmentFile;
		if (!cf.fractalCLFragmentEntry.empty())
			j["fragmentEntry"] = cf.fractalCLFragmentEntry;
		j["params"] = cf.params.fractalParameterMaps;
		j["bailout"] = cf.bailout;
		j["useDouble"] = cf.useDouble;
		return j;
	}

	json serializeMapping(const MappingSlot& slot)
	{
		json j;
		j["format"] = kFormatMapping;
		j["version"] = 1;
		j["mapping"] = slot;
		return j;
	}

	json serializeGradient(const Gradient& grad)
	{
		json j;
		j["format"] = kFormatGradient;
		j["version"] = 1;
		j["gradient"] = grad.toExport();
		return j;
	}

	ContentKind classifyJson(const json& j)
	{
		if (!j.is_object())
			return ContentKind::None;

		if (j.contains("format") && j["format"].is_string())
		{
			const std::string fmt = j["format"].get<std::string>();
			if (fmt == kFormatStack)
			{
				if (j.contains("layers") && j["layers"].is_array())
					return ContentKind::FractalStack;
				return ContentKind::None;
			}
			if (fmt == kFormatLayer)
			{
				if (j.contains("layer") && j["layer"].is_object() && j["layer"].contains("fractal"))
					return ContentKind::Layer;
				return ContentKind::None;
			}
			if (fmt == kFormatGroup)
			{
				if (j.contains("group") && j["group"].is_object() &&
					j["group"].value("type", std::string()) == "group")
					return ContentKind::LayerGroup;
				return ContentKind::None;
			}
			if (fmt == kFormatColoring)
			{
				if (j.contains("fragmentFile") && j["fragmentFile"].is_string() &&
					j.contains("params") && j["params"].is_object())
					return ContentKind::ColoringAlgorithm;
				return ContentKind::None;
			}
			if (fmt == kFormatFormula)
			{
				if (j.contains("fragmentFile") && j["fragmentFile"].is_string() &&
					j.contains("params") && j["params"].is_object())
					return ContentKind::FractalFormula;
				return ContentKind::None;
			}
			if (fmt == kFormatMapping)
			{
				if (j.contains("mapping") && j["mapping"].is_object() &&
					j["mapping"].contains("fragmentFile") && j["mapping"]["fragmentFile"].is_string())
					return ContentKind::Mapping;
				return ContentKind::None;
			}
			if (fmt == kFormatGradient)
			{
				if (j.contains("gradient") && j["gradient"].is_object())
					return ContentKind::Gradient;
				return ContentKind::None;
			}
			return ContentKind::None;
		}

		// Legacy untagged formats kept for backwards compatibility:
		// 1. Untagged layer stack
		if (j.contains("layers") && j["layers"].is_array())
			return ContentKind::FractalStack;
		// 2. Legacy single-fractal .clf (clFractalContainer)
		if (j.contains("fractalCLfragmentFile") && j.contains("params") && j.contains("image"))
			return ContentKind::FractalStack;
		// 3. Legacy raw gradientContainer
		if (j.contains("length") && j.contains("colors") && j.contains("indices") &&
			j["colors"].is_array() && j["indices"].is_array())
			return ContentKind::Gradient;

		return ContentKind::None;
	}

	ContentKind classifyText(const std::string& text)
	{
		if (text.empty())
			return ContentKind::None;
		// Quick reject before running the JSON parser on arbitrary clipboard text.
		const size_t first = text.find_first_not_of(" \t\r\n");
		if (first == std::string::npos || text[first] != '{')
			return ContentKind::None;
		try
		{
			return classifyJson(json::parse(text));
		}
		catch (const std::exception&)
		{
			return ContentKind::None;
		}
	}

	bool canPasteKindIntoPanel(const ContentKind content, const FocusPanel panel)
	{
		switch (content)
		{
		case ContentKind::FractalStack:
			return panel == FocusPanel::MainView;
		case ContentKind::Layer:
		case ContentKind::LayerGroup:
			return panel == FocusPanel::Layers;
		case ContentKind::ColoringAlgorithm:
			return panel == FocusPanel::InsideColoring || panel == FocusPanel::OutsideColoring;
		case ContentKind::FractalFormula:
			return panel == FocusPanel::Formula;
		case ContentKind::Mapping:
			return panel == FocusPanel::Mapping;
		case ContentKind::Gradient:
			return panel == FocusPanel::Gradient;
		case ContentKind::None:
		default:
			return false;
		}
	}

	bool canCopyFromPanel(const AppState& app, const FocusPanel panel)
	{
		if (app.layers.empty() || !app.frameLayer)
			return false;
		switch (panel)
		{
		case FocusPanel::MainView:
		case FocusPanel::Formula:
		case FocusPanel::InsideColoring:
		case FocusPanel::OutsideColoring:
		case FocusPanel::Gradient:
			return true;
		case FocusPanel::Layers:
			if (app.selectedGroupId != 0)
				return layers::findGroup(app, app.selectedGroupId) != nullptr;
			return app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size());
		case FocusPanel::Mapping:
		{
			const FractalLayer& L = *app.frameLayer;
			return L.selectedMapping >= 0 &&
				L.selectedMapping < static_cast<int>(L.cf.mappings.size());
		}
		case FocusPanel::None:
		default:
			return false;
		}
	}

	const char* copyLabel(const AppState& app, const FocusPanel panel)
	{
		switch (panel)
		{
		case FocusPanel::MainView:        return "Copy Fractal";
		case FocusPanel::Layers:          return (app.selectedGroupId != 0) ? "Copy Layer Group" : "Copy Layer";
		case FocusPanel::Formula:         return "Copy Fractal Formula";
		case FocusPanel::InsideColoring:  return "Copy Inside Coloring";
		case FocusPanel::OutsideColoring: return "Copy Outside Coloring";
		case FocusPanel::Mapping:         return "Copy Mapping";
		case FocusPanel::Gradient:        return "Copy Gradient";
		case FocusPanel::None:
		default:                          return "Copy";
		}
	}

	const char* pasteLabel(const ContentKind content)
	{
		switch (content)
		{
		case ContentKind::FractalStack:      return "Paste Fractal";
		case ContentKind::Layer:             return "Paste Layer";
		case ContentKind::LayerGroup:        return "Paste Layer Group";
		case ContentKind::ColoringAlgorithm: return "Paste Coloring Algorithm";
		case ContentKind::FractalFormula:    return "Paste Fractal Formula";
		case ContentKind::Mapping:           return "Paste Mapping";
		case ContentKind::Gradient:          return "Paste Gradient";
		case ContentKind::None:
		default:                             return "Paste";
		}
	}

	const char* contentName(const ContentKind content)
	{
		switch (content)
		{
		case ContentKind::FractalStack:      return "Fractal";
		case ContentKind::Layer:             return "Layer";
		case ContentKind::LayerGroup:        return "Layer Group";
		case ContentKind::ColoringAlgorithm: return "Coloring Algorithm";
		case ContentKind::FractalFormula:    return "Fractal Formula";
		case ContentKind::Mapping:           return "Mapping";
		case ContentKind::Gradient:          return "Gradient";
		case ContentKind::None:
		default:                             return "nothing";
		}
	}

	const char* expectedPanelsForContent(const ContentKind content)
	{
		switch (content)
		{
		case ContentKind::FractalStack:      return "Main View";
		case ContentKind::Layer:
		case ContentKind::LayerGroup:        return "Layers";
		case ContentKind::ColoringAlgorithm: return "Inside or Outside";
		case ContentKind::FractalFormula:    return "Formulas";
		case ContentKind::Mapping:           return "Mapping";
		case ContentKind::Gradient:          return "Gradient";
		case ContentKind::None:
		default:                             return "";
		}
	}

	std::string pasteDisabledReason(const ContentKind content, const FocusPanel panel)
	{
		if (content == ContentKind::None)
			return "Clipboard does not hold a GPUtopia2 element.";
		if (canPasteKindIntoPanel(content, panel))
			return "";
		return std::string("Clipboard holds a ") + contentName(content) +
			"; focus " + expectedPanelsForContent(content) + " to paste.";
	}

	void applyFormulaJson(FractalLayer& L, const json& j)
	{
		if (classifyJson(j) != ContentKind::FractalFormula)
			throw std::runtime_error("Clipboard does not hold a fractal formula.");
		const std::string file = j.at("fragmentFile").get<std::string>();
		const std::string entry = j.value("fragmentEntry", std::string());
		const parameterMaps params = j.at("params").get<parameterMaps>();
		const float bailout = j.value("bailout", L.cf.bailout);
		const bool useDouble = j.value("useDouble", L.cf.useDouble);

		L.cf.fractalCLFragmentFile = file;
		L.cf.fractalCLFragmentEntry = entry;
		L.cf.params.fractalParameterMaps = params;
		L.cf.paramsFractalFile = file;
		L.cf.paramsFractalEntry = entry;
		L.cf.bailout = bailout;
		L.cf.useDouble = useDouble;
		L.markChanged(Change::Code);
	}

	void applyColoringJson(FractalLayer& L, const bool isInside, const json& j)
	{
		if (classifyJson(j) != ContentKind::ColoringAlgorithm)
			throw std::runtime_error("Clipboard does not hold a coloring algorithm.");
		const std::string file = j.at("fragmentFile").get<std::string>();
		const std::string entry = j.value("fragmentEntry", std::string());
		const parameterMaps params = j.at("params").get<parameterMaps>();
		const float gradientShift = Gradient::normalizeShift(j.value("gradientShift", 0.f));
		float colorDensity = clFractal::defaultColorDensity;
		if (j.contains("colorDensity"))
			colorDensity = sanitizeColorDensity(j.value("colorDensity", clFractal::defaultColorDensity));
		else if (const auto it = params.realParameters.find("colorDensity");
			it != params.realParameters.end())
			colorDensity = sanitizeColorDensity(static_cast<float>(it->second.first));
		const int transferFunction = sanitizeColorTransferFunction(
			j.value("transferFunction", static_cast<int>(ColorTransferFunction::Linear)));
		const color solidColor = j.contains("solidColor")
			? clamp(j.at("solidColor").get<color>())
			: color(0.f, 0.f, 0.f, 1.f);

		if (isInside)
		{
			L.cf.insideColoringCLFragmentFile = file;
			L.cf.insideColoringCLFragmentEntry = entry;
			L.cf.params.insideColoringParameterMaps = params;
			L.cf.paramsInsideFile = file;
			L.cf.paramsInsideEntry = entry;
			L.cf.insideGradientShift = gradientShift;
			L.cf.insideColorDensity = colorDensity;
			L.cf.insideTransferFunction = transferFunction;
			L.cf.insideSolidColor = solidColor;
		}
		else
		{
			L.cf.outsideColoringCLFragmentFile = file;
			L.cf.outsideColoringCLFragmentEntry = entry;
			L.cf.params.outsideColoringParameterMaps = params;
			L.cf.paramsOutsideFile = file;
			L.cf.paramsOutsideEntry = entry;
			L.cf.outsideGradientShift = gradientShift;
			L.cf.outsideColorDensity = colorDensity;
			L.cf.outsideTransferFunction = transferFunction;
			L.cf.outsideSolidColor = solidColor;
		}
		L.markChanged(Change::Code);
	}

	void applyMappingJson(FractalLayer& L, ParamExplorerState* explorer, const json& j)
	{
		if (classifyJson(j) != ContentKind::Mapping)
			throw std::runtime_error("Clipboard does not hold a mapping.");
		MappingSlot slot = j.at("mapping").get<MappingSlot>();
		slot.paramsFile = slot.fragmentFile;
		slot.paramsEntry = slot.fragmentEntry;

		const int n = static_cast<int>(L.cf.mappings.size());
		const int insertPos = (L.selectedMapping >= 0 && L.selectedMapping < n)
			? (L.selectedMapping + 1)
			: n;
		L.cf.mappings.insert(L.cf.mappings.begin() + insertPos, std::move(slot));
		L.selectedMapping = insertPos;

		if (explorer)
		{
			auto shift = [&](int& idx) {
				if (idx >= insertPos) idx++;
			};
			if (explorer->open && explorer->target.layerId == L.id &&
				explorer->target.section == ParamSection::Mapping)
				shift(explorer->target.mappingIndex);
			if (explorer->editingParam.layerId == L.id &&
				explorer->editingParam.section == ParamSection::Mapping)
				shift(explorer->editingParam.mappingIndex);
		}

		L.markChanged(Change::Code);
	}

	void applyGradientJson(FractalLayer& L, const json& j)
	{
		if (classifyJson(j) != ContentKind::Gradient)
			throw std::runtime_error("Clipboard does not hold a gradient.");
		const json& gradJson = j.contains("gradient") ? j.at("gradient") : j;
		Gradient pasted(gradJson.get<gradientContainer>());
		if (pasted.nodeCount <= 0)
			throw std::runtime_error("The clipboard gradient has no nodes.");
		L.cf.gradient = std::move(pasted);
		L.cf.gradient.isNew = true;
		L.markChanged(Change::Render);
	}

	void applyStackJson(AppState& app, const json& j)
	{
		if (classifyJson(j) != ContentKind::FractalStack)
			throw std::runtime_error("Clipboard does not hold a fractal.");
		const std::string fallbackName = (app.frameLayer != nullptr)
			? app.frameLayer->name
			: (app.layers.empty() ? std::string("Layer 0") : app.layers[0]->name);
		const std::string currentFractalName = (app.frameLayer != nullptr)
			? app.frameLayer->cf.name
			: (app.layers.empty() ? std::string("Untitled") : app.layers[0]->cf.name);
		StackSnapshot stack = stackFile::fromJson(j, fallbackName);
		stack.fractalName = currentFractalName;
		stackFile::requestReplace(app, std::move(stack));
	}

	int applyLayerJson(AppState& app, const json& j)
	{
		if (classifyJson(j) != ContentKind::Layer)
			throw std::runtime_error("Clipboard does not hold a layer.");
		const LayerSnapshot snap = stackFile::layerFromJson(j.at("layer"), "Layer");
		return layers::insertLayerSnapshot(app, snap);
	}

	uint64_t applyGroupJson(AppState& app, const json& j)
	{
		if (classifyJson(j) != ContentKind::LayerGroup)
			throw std::runtime_error("Clipboard does not hold a layer group.");
		GroupSnapshot gs;
		std::vector<LayerSnapshot> children;
		stackFile::groupFromJson(j.at("group"), gs, children);
		return layers::insertGroupSnapshot(app, gs, children);
	}

	bool copyLayer(FractalLayer& L)
	{
		return CopyStringToClipboard(serializeLayer(L).dump(4));
	}

	bool copyGroup(AppState& app, const uint64_t groupId)
	{
		try
		{
			return CopyStringToClipboard(serializeGroup(app, groupId).dump(4));
		}
		catch (const std::exception& e)
		{
			logErr(LogLevel::Warn) << "[CLIPBOARD] copyGroup failed: " << e.what() << "\n";
			return false;
		}
	}

	bool copyMapping(const MappingSlot& slot)
	{
		return CopyStringToClipboard(serializeMapping(slot).dump(4));
	}

	bool copyGradient(const Gradient& grad)
	{
		return CopyStringToClipboard(serializeGradient(grad).dump(4));
	}

	bool pasteMapping(FractalLayer& L, ParamExplorerState* explorer, const bool showErrors)
	{
		const std::string raw = ReadStringFromClipboard();
		if (raw.empty()) return false;
		try
		{
			const json parsed = json::parse(raw);
			if (classifyJson(parsed) != ContentKind::Mapping)
				return false;
			applyMappingJson(L, explorer, parsed);
			return true;
		}
		catch (const std::exception& e)
		{
			if (showErrors)
				showErrorMessage("Paste Mapping", std::string("Could not paste mapping:\n") + e.what());
			return false;
		}
	}

	bool pasteGradient(FractalLayer& L, const bool showErrors)
	{
		const std::string raw = ReadStringFromClipboard();
		if (raw.empty()) return false;
		try
		{
			const json parsed = json::parse(raw);
			if (classifyJson(parsed) != ContentKind::Gradient)
				return false;
			applyGradientJson(L, parsed);
			return true;
		}
		catch (const std::exception& e)
		{
			if (showErrors)
				showErrorMessage("Paste Gradient", std::string("Could not paste gradient:\n") + e.what());
			return false;
		}
	}

	bool copyMergedImage(AppState& app)
	{
		if (app.layers.empty() || !app.frameLayer)
			return false;
		clSize size(0, 0);
		const std::vector<uint8_t> rgba = compositor::readViewport(app, &size);
		if (rgba.empty() || size.x <= 0 || size.y <= 0)
			return false;
		const bool ok = CopyImageToClipboard(rgba, size.x, size.y);
		if (!ok)
			showErrorMessage("Copy Image", "Could not place the merged image on the system clipboard.");
		else
			logErr(LogLevel::Trace) << "[CLIPBOARD] copied merged image (" << size.x << "x" << size.y << ")\n";
		return ok;
	}

	bool copyFromPanel(AppState& app, const FocusPanel panel)
	{
		if (!canCopyFromPanel(app, panel))
			return false;
		FractalLayer& L = app.active();
		switch (panel)
		{
		case FocusPanel::MainView:
			return CopyStringToClipboard(serializeStack(app).dump(4));
		case FocusPanel::Layers:
			if (app.selectedGroupId != 0)
				return copyGroup(app, app.selectedGroupId);
			return copyLayer(*app.layers[app.activeLayer]);
		case FocusPanel::Formula:
			return CopyStringToClipboard(serializeFormula(L.cf).dump(4));
		case FocusPanel::InsideColoring:
			return CopyStringToClipboard(
				serializeColoring(L.cf.insideColoringCLFragmentFile, L.cf.params.insideColoringParameterMaps,
					L.cf.insideGradientShift, L.cf.insideTransferFunction, L.cf.insideSolidColor,
					L.cf.insideColoringCLFragmentEntry, L.cf.insideColorDensity).dump(4));
		case FocusPanel::OutsideColoring:
			return CopyStringToClipboard(
				serializeColoring(L.cf.outsideColoringCLFragmentFile, L.cf.params.outsideColoringParameterMaps,
					L.cf.outsideGradientShift, L.cf.outsideTransferFunction, L.cf.outsideSolidColor,
					L.cf.outsideColoringCLFragmentEntry, L.cf.outsideColorDensity).dump(4));
		case FocusPanel::Mapping:
			return copyMapping(L.cf.mappings[L.selectedMapping]);
		case FocusPanel::Gradient:
			return CopyStringToClipboard(serializeGradient(L.cf.gradient).dump(4));
		case FocusPanel::None:
		default:
			return false;
		}
	}

	ContentKind inspectClipboard()
	{
		return classifyText(ReadStringFromClipboard());
	}

	bool pasteIntoPanel(AppState& app, const FocusPanel panel, const bool showErrors)
	{
		if (panel == FocusPanel::None || app.layers.empty() || !app.frameLayer)
			return false;

		const std::string raw = ReadStringFromClipboard();
		if (raw.empty())
			return false;

		json parsed;
		try
		{
			parsed = json::parse(raw);
		}
		catch (const std::exception&)
		{
			return false;
		}

		const ContentKind kind = classifyJson(parsed);
		if (!canPasteKindIntoPanel(kind, panel))
		{
			logErr(LogLevel::Trace) << "[CLIPBOARD] paste ignored: " << pasteDisabledReason(kind, panel) << "\n";
			return false;
		}

		try
		{
			FractalLayer& L = app.active();
			std::vector<FractalLayer*> targets = app.frameSelectedLayers;
			if (targets.empty())
				targets.push_back(&L);
			switch (kind)
			{
			case ContentKind::FractalStack:
				applyStackJson(app, parsed);
				return true;
			case ContentKind::Layer:
				applyLayerJson(app, parsed);
				return true;
			case ContentKind::LayerGroup:
				applyGroupJson(app, parsed);
				return true;
			case ContentKind::ColoringAlgorithm:
				for (FractalLayer* lp : targets)
					applyColoringJson(*lp, panel == FocusPanel::InsideColoring, parsed);
				return true;
			case ContentKind::FractalFormula:
				for (FractalLayer* lp : targets)
					applyFormulaJson(*lp, parsed);
				return true;
			case ContentKind::Mapping:
				for (FractalLayer* lp : targets)
					applyMappingJson(*lp, &app.paramExplorer, parsed);
				return true;
			case ContentKind::Gradient:
				applyGradientJson(L, parsed);
				return true;
			case ContentKind::None:
			default:
				return false;
			}
		}
		catch (const std::exception& e)
		{
			if (showErrors)
				showErrorMessage("Paste", std::string("Could not paste clipboard contents:\n") + e.what());
			return false;
		}
	}
}
