// Unit tests for focus-aware copy & paste: payload classification, panel/content
// compatibility rules, formula/coloring/mapping/gradient serialization & apply,
// PNG/BMP image clipboard encoding, and (when OpenCL is available) layer,
// layer group, and full-stack paste with undo/redo.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <stb_image.h>

#include "app_state.h"
#include "clipboard.h"
#include "clipboard_ops.h"
#include "history.h"
#include "layer_manager.h"
#include "log.h"
#include "stack_file.h"
#include "test_gradients.h"

namespace
{
	int failures = 0;

	void check(const bool cond, const char* expr, const int line)
	{
		if (!cond)
		{
			std::printf("FAIL (line %d): %s\n", line, expr);
			failures++;
		}
	}

#define CHECK(expr) check((expr), #expr, __LINE__)

	void testFocusCompatibilityMatrix()
	{
		using clipboardOps::ContentKind;
		using clipboardOps::canPasteKindIntoPanel;

		const ContentKind allKinds[] = {
			ContentKind::None,
			ContentKind::FractalStack,
			ContentKind::Layer,
			ContentKind::LayerGroup,
			ContentKind::ColoringAlgorithm,
			ContentKind::FractalFormula,
			ContentKind::Mapping,
			ContentKind::Gradient
		};
		const FocusPanel allPanels[] = {
			FocusPanel::None,
			FocusPanel::MainView,
			FocusPanel::Layers,
			FocusPanel::Formula,
			FocusPanel::OutsideColoring,
			FocusPanel::InsideColoring,
			FocusPanel::Mapping,
			FocusPanel::Gradient
		};

		for (ContentKind k : allKinds)
		{
			for (FocusPanel p : allPanels)
			{
				const bool expected =
					(k == ContentKind::FractalStack && p == FocusPanel::MainView) ||
					((k == ContentKind::Layer || k == ContentKind::LayerGroup) && p == FocusPanel::Layers) ||
					(k == ContentKind::ColoringAlgorithm && (p == FocusPanel::InsideColoring || p == FocusPanel::OutsideColoring)) ||
					(k == ContentKind::FractalFormula && p == FocusPanel::Formula) ||
					(k == ContentKind::Mapping && p == FocusPanel::Mapping) ||
					(k == ContentKind::Gradient && p == FocusPanel::Gradient);
				CHECK(canPasteKindIntoPanel(k, p) == expected);
			}
		}

		// Disabled reason messages should be informative when mismatched.
		CHECK(!clipboardOps::pasteDisabledReason(ContentKind::ColoringAlgorithm, FocusPanel::Formula).empty());
		CHECK(clipboardOps::pasteDisabledReason(ContentKind::ColoringAlgorithm, FocusPanel::InsideColoring).empty());
		CHECK(clipboardOps::pasteDisabledReason(ContentKind::ColoringAlgorithm, FocusPanel::OutsideColoring).empty());
	}

	void testClassificationAndRejection()
	{
		using clipboardOps::ContentKind;
		using clipboardOps::classifyText;
		using clipboardOps::classifyJson;

		CHECK(classifyText("") == ContentKind::None);
		CHECK(classifyText("hello world") == ContentKind::None);
		CHECK(classifyText("{not valid json") == ContentKind::None);
		CHECK(classifyText("[1, 2, 3]") == ContentKind::None);
		CHECK(classifyText("{\"format\": \"unknown format\"}") == ContentKind::None);
		CHECK(classifyText("{\"format\": \"GPUtopia2 fractal formula\"}") == ContentKind::None); // missing fields
		CHECK(classifyText("{\"format\": \"GPUtopia2 layer\", \"layer\": {}}") == ContentKind::None); // missing fractal

		// Legacy single-fractal .clf JSON
		clFractal cf;
		const json legacyFractal = cf.toExport();
		CHECK(classifyJson(legacyFractal) == ContentKind::FractalStack);

		// Legacy raw gradientContainer JSON
		const json legacyGrad = uf_default.toExport();
		CHECK(classifyJson(legacyGrad) == ContentKind::Gradient);
	}

	void testFormulaCopyPaste()
	{
		FractalLayer src;
		src.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/julia.cl";
		src.cf.bailout = 123.5f;
		src.cf.useDouble = true;
		src.cf.params.fractalParameterMaps.integerParameters["power"] = { 5, 0 };
		src.cf.params.fractalParameterMaps.realParameters["scale"] = { 2.25, 1 };
		src.cf.params.fractalParameterMaps.complexParameters["seed"] = { Complex<double>(-0.4, 0.6), 2 };
		src.cf.params.fractalParameterMaps.enumParameters["variant"] = { enumParameter{ 1, { "A", "B" } }, 3 };
		src.cf.params.fractalParameterMaps.funcParameters["fn1"] = funcParameter{ fragment::findBuiltinFunction("cabs") };

		const json j = clipboardOps::serializeFormula(src.cf);
		CHECK(clipboardOps::classifyJson(j) == clipboardOps::ContentKind::FractalFormula);
		CHECK(clipboardOps::classifyText(j.dump(4)) == clipboardOps::ContentKind::FractalFormula);
		CHECK(j.at("params").at("funcParameters").at("fn1") == "cabs");

		FractalLayer dst;
		dst.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/abs.cl";
		dst.cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/dist.cl";
		dst.pendingChanges = Change::None;

		clipboardOps::applyFormulaJson(dst, j);
		CHECK(dst.cf.fractalCLFragmentFile == "clFragments/fractalFormulas/julia.cl");
		CHECK(dst.cf.bailout == 123.5f);
		CHECK(dst.cf.useDouble == true);
		CHECK(dst.cf.params.fractalParameterMaps.integerParameters.at("power").first == 5);
		CHECK(dst.cf.params.fractalParameterMaps.realParameters.at("scale").first == 2.25);
		CHECK(dst.cf.params.fractalParameterMaps.complexParameters.at("seed").first.x == -0.4);
		CHECK(dst.cf.params.fractalParameterMaps.complexParameters.at("seed").first.y == 0.6);
		CHECK(dst.cf.params.fractalParameterMaps.enumParameters.at("variant").first.value == 1);
		CHECK(dst.cf.params.fractalParameterMaps.funcParameters.at("fn1").value == fragment::findBuiltinFunction("cabs"));

		// Legacy JSON without funcParameters loads cleanly with an empty funcParameters map.
		json legacy = j;
		legacy["params"].erase("funcParameters");
		FractalLayer legacyDst;
		clipboardOps::applyFormulaJson(legacyDst, legacy);
		CHECK(legacyDst.cf.params.fractalParameterMaps.funcParameters.empty());
		CHECK(legacyDst.cf.params.fractalParameterMaps.integerParameters.at("power").first == 5);
		CHECK((dst.pendingChanges & Change::Code) != 0);
		// Coloring files must remain untouched.
		CHECK(dst.cf.outsideColoringCLFragmentFile == "clFragments/coloringAlgorithms/abs.cl");
		CHECK(dst.cf.insideColoringCLFragmentFile == "clFragments/coloringAlgorithms/dist.cl");

		// Reject applying a formula as a coloring algorithm.
		bool threw = false;
		try { clipboardOps::applyColoringJson(dst, false, j); }
		catch (const std::exception&) { threw = true; }
		CHECK(threw);
	}

	void testColoringCrossPaste()
	{
		FractalLayer src;
		src.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/exp_smoothing.cl";
		src.cf.params.outsideColoringParameterMaps.realParameters["density"] = { 3.5, 0 };
		src.cf.params.outsideColoringParameterMaps.integerParameters["steps"] = { 12, 1 };
		src.cf.outsideGradientShift = 0.375f;
		src.cf.outsideColorDensity = 2.75f;
		src.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::None);
		src.cf.outsideSolidColor = color(0.25f, 0.5f, 0.75f, 0.6f);

		const json j = clipboardOps::serializeColoring(
			src.cf.outsideColoringCLFragmentFile, src.cf.params.outsideColoringParameterMaps,
			src.cf.outsideGradientShift, src.cf.outsideTransferFunction, src.cf.outsideSolidColor,
			src.cf.outsideColoringCLFragmentEntry, src.cf.outsideColorDensity);
		CHECK(clipboardOps::classifyJson(j) == clipboardOps::ContentKind::ColoringAlgorithm);

		// Paste outside coloring into inside coloring!
		FractalLayer dst;
		dst.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/burningship.cl";
		dst.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/by_iteration.cl";
		dst.cf.outsideGradientShift = 0.125f;
		dst.cf.outsideColorDensity = 4.5f;
		dst.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Sqr);
		dst.cf.outsideSolidColor = color(0.9f, 0.1f, 0.2f, 1.f);
		dst.cf.gradient.setShift(0.6f);
		dst.pendingChanges = Change::None;

		clipboardOps::applyColoringJson(dst, true, j);
		CHECK(dst.cf.insideColoringCLFragmentFile == "clFragments/coloringAlgorithms/exp_smoothing.cl");
		CHECK(dst.cf.params.insideColoringParameterMaps.realParameters.at("density").first == 3.5);
		CHECK(dst.cf.params.insideColoringParameterMaps.integerParameters.at("steps").first == 12);
		CHECK(dst.cf.insideGradientShift == 0.375f);
		CHECK(dst.cf.outsideGradientShift == 0.125f); // untouched
		CHECK(dst.cf.insideColorDensity == 2.75f);
		CHECK(dst.cf.outsideColorDensity == 4.5f);    // untouched
		CHECK(dst.cf.insideTransferFunction == static_cast<int>(ColorTransferFunction::None));
		CHECK(dst.cf.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Sqr)); // untouched
		CHECK(dst.cf.insideSolidColor == color(0.25f, 0.5f, 0.75f, 0.6f));
		CHECK(dst.cf.outsideSolidColor == color(0.9f, 0.1f, 0.2f, 1.f)); // untouched
		CHECK(dst.cf.gradient.shift == 0.6f);         // untouched
		CHECK(dst.cf.outsideColoringCLFragmentFile == "clFragments/coloringAlgorithms/by_iteration.cl");
		CHECK(dst.cf.fractalCLFragmentFile == "clFragments/fractalFormulas/burningship.cl");
		CHECK((dst.pendingChanges & Change::Code) != 0);

		// Paste the same clipboard payload into outside coloring as well.
		dst.pendingChanges = Change::None;
		clipboardOps::applyColoringJson(dst, false, j);
		CHECK(dst.cf.outsideColoringCLFragmentFile == "clFragments/coloringAlgorithms/exp_smoothing.cl");
		CHECK(dst.cf.params.outsideColoringParameterMaps.realParameters.at("density").first == 3.5);
		CHECK(dst.cf.outsideGradientShift == 0.375f);
		CHECK(dst.cf.outsideColorDensity == 2.75f);
		CHECK(dst.cf.outsideTransferFunction == static_cast<int>(ColorTransferFunction::None));
		CHECK(dst.cf.outsideSolidColor == color(0.25f, 0.5f, 0.75f, 0.6f));
		CHECK((dst.pendingChanges & Change::Code) != 0);

		// Legacy coloring JSON without gradientShift, colorDensity, transferFunction, or solidColor
		// defaults shift to 0.0, colorDensity to 1.0, transfer to Linear (1), and solidColor to opaque black.
		json legacyColoring = j;
		legacyColoring.erase("gradientShift");
		legacyColoring.erase("colorDensity");
		legacyColoring.erase("transferFunction");
		legacyColoring.erase("solidColor");
		clipboardOps::applyColoringJson(dst, false, legacyColoring);
		CHECK(dst.cf.outsideGradientShift == 0.f);
		CHECK(dst.cf.insideGradientShift == 0.375f);
		CHECK(dst.cf.outsideColorDensity == 1.f);
		CHECK(dst.cf.insideColorDensity == 2.75f);
		CHECK(dst.cf.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));
		CHECK(dst.cf.insideTransferFunction == static_cast<int>(ColorTransferFunction::None));
		CHECK(dst.cf.outsideSolidColor == color(0.f, 0.f, 0.f, 1.f));
		CHECK(dst.cf.insideSolidColor == color(0.25f, 0.5f, 0.75f, 0.6f));

		// Legacy coloring JSON with old per-fragment `colorDensity` parameter migrates it.
		json legacyParamDensity = legacyColoring;
		legacyParamDensity["params"]["realParameters"]["colorDensity"] = json::array({ 6.25, 0 });
		clipboardOps::applyColoringJson(dst, false, legacyParamDensity);
		CHECK(dst.cf.outsideColorDensity == 6.25f);
		CHECK(dst.cf.insideColorDensity == 2.75f);

		// Out-of-range transferFunction in clipboard JSON sanitizes to Linear.
		json invalidTransfer = j;
		invalidTransfer["transferFunction"] = 999;
		clipboardOps::applyColoringJson(dst, false, invalidTransfer);
		CHECK(dst.cf.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));

		// Verify canonical enum order: None at 0, Linear at 1, Exp/Log before Sine before Tanh.
		CHECK(static_cast<int>(ColorTransferFunction::None) == 0);
		CHECK(static_cast<int>(ColorTransferFunction::Linear) == 1);
		CHECK(static_cast<int>(ColorTransferFunction::Exp) == 6);
		CHECK(static_cast<int>(ColorTransferFunction::Log) == 7);
		CHECK(static_cast<int>(ColorTransferFunction::Sine) == 8);
		CHECK(static_cast<int>(ColorTransferFunction::Tanh) == 9);
		CHECK(std::string(colorTransferFunctionNames[0]) == "None");
		CHECK(std::string(colorTransferFunctionNames[6]) == "Exp");
		CHECK(std::string(colorTransferFunctionNames[7]) == "Log");
		CHECK(std::string(colorTransferFunctionNames[8]) == "Sine");
		CHECK(std::string(colorTransferFunctionNames[9]) == "Tanh");

		// Verify real fragment parsing preserves pasted parameter values (when clFragments is in CWD).
		if (dst.cf.clFragmentExists("clFragments/full_template.cl") &&
			dst.cf.clFragmentExists("clFragments/fractalFormulas/julia.cl") &&
			dst.cf.clFragmentExists("clFragments/coloringAlgorithms/smoothMandelbrot.cl"))
		{
			FractalLayer live;
			live.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/julia.cl";
			live.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/smoothMandelbrot.cl";
			CHECK(live.cf.makeCLCode(NEW_FILES));
			CHECK(live.cf.params.fractalParameterMaps.complexParameters.count("seed") == 1);
			live.cf.params.fractalParameterMaps.complexParameters["seed"].first = Complex<double>(0.285, 0.01);
			live.cf.bailout = 42.f;
			live.cf.useDouble = true;
			CHECK(live.cf.params.outsideColoringParameterMaps.realParameters.count("colorDensity") == 0);
			CHECK(live.cf.params.outsideColoringParameterMaps.realParameters.count("power") == 1);
			live.cf.params.outsideColoringParameterMaps.realParameters["power"].first = 3.5;
			live.cf.outsideColorDensity = 4.75f;

			const json fj = clipboardOps::serializeFormula(live.cf);
			const json cj = clipboardOps::serializeColoring(
				live.cf.outsideColoringCLFragmentFile, live.cf.params.outsideColoringParameterMaps,
				live.cf.outsideGradientShift, live.cf.outsideTransferFunction, live.cf.outsideSolidColor,
				live.cf.outsideColoringCLFragmentEntry, live.cf.outsideColorDensity);

			FractalLayer target;
			CHECK(target.cf.makeCLCode(NEW_FILES));
			clipboardOps::applyFormulaJson(target, fj);
			clipboardOps::applyColoringJson(target, true, cj); // cross-paste outside -> inside
			CHECK(target.cf.makeCLCode(SAME_FILES));
			CHECK(target.cf.params.fractalParameterMaps.complexParameters.at("seed").first.x == 0.285);
			CHECK(target.cf.params.fractalParameterMaps.complexParameters.at("seed").first.y == 0.01);
			CHECK(target.cf.bailout == 42.f);
			CHECK(target.cf.useDouble == true);
			CHECK(target.cf.insideColoringCLFragmentFile == "clFragments/coloringAlgorithms/smoothMandelbrot.cl");
			CHECK(target.cf.params.insideColoringParameterMaps.realParameters.at("power").first == 3.5);
			CHECK(target.cf.insideColorDensity == 4.75f);
		}
	}

	void testMappingCopyPaste()
	{
		MappingSlot slot;
		slot.fragmentFile = "clFragments/mappings/power.cl";
		slot.enabled = true;
		slot.params.realParameters["p"] = { 3.0, 0 };

		const json j = clipboardOps::serializeMapping(slot);
		CHECK(clipboardOps::classifyJson(j) == clipboardOps::ContentKind::Mapping);

		FractalLayer dst;
		dst.selectedMapping = -1;
		dst.pendingChanges = Change::None;
		ParamExplorerState explorer;
		explorer.open = true;
		explorer.target = ParamRef{ dst.id, ParamSection::Mapping, ParamKind::Real, "p", 0 };

		// Paste into empty mapping list -> index 0.
		clipboardOps::applyMappingJson(dst, &explorer, j);
		CHECK(dst.cf.mappings.size() == 1);
		CHECK(dst.selectedMapping == 0);
		CHECK(dst.cf.mappings[0].fragmentFile == "clFragments/mappings/power.cl");
		CHECK(dst.cf.mappings[0].params.realParameters.at("p").first == 3.0);
		CHECK((dst.pendingChanges & Change::Code) != 0);
		// Explorer was at 0, insertPos was 0 -> shifted to 1.
		CHECK(explorer.target.mappingIndex == 1);

		// Paste again with selectedMapping == 0 -> inserted at 1, selected becomes 1.
		MappingSlot slot2;
		slot2.fragmentFile = "clFragments/mappings/mandeljulia.cl";
		slot2.enabled = false;
		clipboardOps::applyMappingJson(dst, &explorer, clipboardOps::serializeMapping(slot2));
		CHECK(dst.cf.mappings.size() == 2);
		CHECK(dst.selectedMapping == 1);
		CHECK(dst.cf.mappings[1].fragmentFile == "clFragments/mappings/mandeljulia.cl");
		CHECK(dst.cf.mappings[1].enabled == false);
		CHECK(explorer.target.mappingIndex == 2);
	}

	void testGradientCopyPaste()
	{
		const json wrapped = clipboardOps::serializeGradient(uf_default);
		CHECK(clipboardOps::classifyJson(wrapped) == clipboardOps::ContentKind::Gradient);

		FractalLayer dst;
		dst.cf.gradient = jet;
		dst.cf.gradient.isNew = false;
		dst.pendingChanges = Change::None;

		clipboardOps::applyGradientJson(dst, wrapped);
		CHECK(dst.cf.gradient == Gradient(uf_default.toExport()));
		CHECK(dst.cf.gradient.nodeLocations == uf_default.nodeLocations);
		CHECK(dst.cf.gradient.length == uf_default.length);
		CHECK(dst.cf.gradient.isNew == true);
		CHECK((dst.pendingChanges & Change::Render) != 0);

		// Legacy raw gradientContainer format still pastes cleanly.
		const json legacy = jet.toExport();
		CHECK(clipboardOps::classifyJson(legacy) == clipboardOps::ContentKind::Gradient);
		dst.cf.gradient.isNew = false;
		dst.pendingChanges = Change::None;
		clipboardOps::applyGradientJson(dst, legacy);
		CHECK(dst.cf.gradient == jet);
		CHECK(dst.cf.gradient.isNew == true);
		CHECK((dst.pendingChanges & Change::Render) != 0);

		// Gradient with node groups survives clipboard serialize/paste round-trip.
		Gradient grouped = uf_default;
		const int g1 = grouped.createGroup({ 0, 1 }, "Edges");
		CHECK(g1 > 0);
		const json wrappedGrouped = clipboardOps::serializeGradient(grouped);
		CHECK(clipboardOps::classifyJson(wrappedGrouped) == clipboardOps::ContentKind::Gradient);
		clipboardOps::applyGradientJson(dst, wrappedGrouped);
		CHECK(dst.cf.gradient == Gradient(grouped.toExport()));
		CHECK(dst.cf.gradient.groups.size() == 1);
		CHECK(dst.cf.gradient.findGroup(g1) != nullptr);
		CHECK(dst.cf.gradient.findGroup(g1)->name == "Edges");
		CHECK(dst.cf.gradient.groupOfNode(0) == g1 && dst.cf.gradient.groupOfNode(1) == g1);

		// Gradient with non-opaque alpha survives clipboard serialize/paste round-trip.
		Gradient alphaGrad(400,
			{ color(1.f, 0.f, 0.f, 0.f), color(0.f, 1.f, 0.f, 0.4f), color(0.f, 0.f, 1.f, 1.f) },
			{ 0, 200, 399 });
		const json wrappedAlpha = clipboardOps::serializeGradient(alphaGrad);
		CHECK(clipboardOps::classifyJson(wrappedAlpha) == clipboardOps::ContentKind::Gradient);
		clipboardOps::applyGradientJson(dst, wrappedAlpha);
		CHECK(dst.cf.gradient.nodeCount == 3);
		CHECK(dst.cf.gradient.nodeColors[0].a == 0.f);
		CHECK(dst.cf.gradient.nodeColors[1].a > 0.39f && dst.cf.gradient.nodeColors[1].a < 0.41f);
		CHECK(dst.cf.gradient.nodeColors[2].a == 1.f);

		// Gradient shift survives clipboard serialize/paste round-trip independently of coloring shifts.
		Gradient shiftedGrad = uf_default;
		shiftedGrad.setShift(0.42f);
		dst.cf.insideGradientShift = 0.15f;
		dst.cf.outsideGradientShift = 0.85f;
		const json wrappedShifted = clipboardOps::serializeGradient(shiftedGrad);
		CHECK(clipboardOps::classifyJson(wrappedShifted) == clipboardOps::ContentKind::Gradient);
		clipboardOps::applyGradientJson(dst, wrappedShifted);
		CHECK(dst.cf.gradient.shift == 0.42f);
		CHECK(dst.cf.insideGradientShift == 0.15f);
		CHECK(dst.cf.outsideGradientShift == 0.85f);

		// clFractalContainer round-trip preserves shifts, densities, transfer functions, and solid colors independently.
		dst.cf.gradient.setShift(0.2f);
		dst.cf.insideColorDensity = 0.75f;
		dst.cf.outsideColorDensity = 3.25f;
		dst.cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::None);
		dst.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Tanh);
		dst.cf.insideSolidColor = color(0.1f, 0.2f, 0.3f, 0.4f);
		dst.cf.outsideSolidColor = color(0.8f, 0.7f, 0.6f, 0.9f);
		dst.cf.mappingSolidColor = color(0.3f, 0.6f, 0.9f, 0.75f);
		dst.cf.params.outsideColoringParameterMaps.colorParameters["tint"] =
			std::make_pair(color(0.4f, 0.6f, 0.8f, 0.5f), 5);
		const json cfJson = dst.cf.toExport();
		const clFractal cfReloaded(cfJson.get<clFractalContainer>());
		CHECK(cfReloaded.gradient.shift == 0.2f);
		CHECK(cfReloaded.insideGradientShift == 0.15f);
		CHECK(cfReloaded.outsideGradientShift == 0.85f);
		CHECK(cfReloaded.insideColorDensity == 0.75f);
		CHECK(cfReloaded.outsideColorDensity == 3.25f);
		CHECK(cfReloaded.insideTransferFunction == static_cast<int>(ColorTransferFunction::None));
		CHECK(cfReloaded.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Tanh));
		CHECK(cfReloaded.insideSolidColor == color(0.1f, 0.2f, 0.3f, 0.4f));
		CHECK(cfReloaded.outsideSolidColor == color(0.8f, 0.7f, 0.6f, 0.9f));
		CHECK(cfReloaded.mappingSolidColor == color(0.3f, 0.6f, 0.9f, 0.75f));
		CHECK(cfReloaded.params.outsideColoringParameterMaps.colorParameters.count("tint") == 1);
		CHECK(cfReloaded.params.outsideColoringParameterMaps.colorParameters.at("tint").first == color(0.4f, 0.6f, 0.8f, 0.5f));

		// Legacy clFractalContainer JSON without density/transfer/solid/colorParameters fields defaults cleanly,
		// and out-of-range values sanitize to Linear (1).
		json legacyCfJson = cfJson;
		legacyCfJson["params"]["outsideColoringParameterMaps"].erase("colorParameters");
		legacyCfJson.erase("insideColorDensity");
		legacyCfJson.erase("outsideColorDensity");
		legacyCfJson.erase("insideTransferFunction");
		legacyCfJson.erase("outsideTransferFunction");
		legacyCfJson.erase("insideSolidColor");
		legacyCfJson.erase("outsideSolidColor");
		legacyCfJson.erase("mappingSolidColor");
		const clFractal cfLegacy(legacyCfJson.get<clFractalContainer>());
		CHECK(cfLegacy.params.outsideColoringParameterMaps.colorParameters.empty());
		CHECK(cfLegacy.insideColorDensity == 1.f);
		CHECK(cfLegacy.outsideColorDensity == 1.f);
		CHECK(cfLegacy.insideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));
		CHECK(cfLegacy.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));
		CHECK(cfLegacy.insideSolidColor == color(0.f, 0.f, 0.f, 1.f));
		CHECK(cfLegacy.outsideSolidColor == color(0.f, 0.f, 0.f, 1.f));
		CHECK(cfLegacy.mappingSolidColor == color(0.f, 0.f, 0.f, 1.f));

		// Legacy clFractalContainer JSON with per-fragment realParameters["colorDensity"] migrates cleanly.
		json migratedCfJson = legacyCfJson;
		migratedCfJson["params"]["insideColoringParameterMaps"]["realParameters"]["colorDensity"] = json::array({ 2.5, 0 });
		migratedCfJson["params"]["outsideColoringParameterMaps"]["realParameters"]["colorDensity"] = json::array({ 5.25, 1 });
		const clFractal cfMigrated(migratedCfJson.get<clFractalContainer>());
		CHECK(cfMigrated.insideColorDensity == 2.5f);
		CHECK(cfMigrated.outsideColorDensity == 5.25f);

		json badTransferCfJson = cfJson;
		badTransferCfJson["insideTransferFunction"] = -5;
		badTransferCfJson["outsideTransferFunction"] = 42;
		const clFractal cfSanitized(badTransferCfJson.get<clFractalContainer>());
		CHECK(cfSanitized.insideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));
		CHECK(cfSanitized.outsideTransferFunction == static_cast<int>(ColorTransferFunction::Linear));

		// Empty gradient (0 nodes) is rejected.
		gradientContainer emptyGc;
		json badGrad;
		badGrad["format"] = "GPUtopia2 gradient";
		badGrad["version"] = 1;
		badGrad["gradient"] = emptyGc;
		bool threw = false;
		try { clipboardOps::applyGradientJson(dst, badGrad); }
		catch (const std::exception&) { threw = true; }
		CHECK(threw);
	}

	void testImageEncoding()
	{
		// 3x2 test image (non-4-byte-aligned width to verify BMP row padding too).
		const int w = 3, h = 2;
		const std::vector<uint8_t> rgba = {
			// Row 0 (top)
			255,   0,   0, 255,    0, 255,   0, 128,    0,   0, 255, 255,
			// Row 1 (bottom)
			 10,  20,  30, 255,  100, 150, 200, 255,  250, 240, 230, 255
		};

		const std::vector<uint8_t> png = encodeRgbaToPng(rgba, w, h);
		CHECK(png.size() > 8);
		CHECK(png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G');

		int decW = 0, decH = 0, decCh = 0;
		unsigned char* decoded = stbi_load_from_memory(
			png.data(), static_cast<int>(png.size()), &decW, &decH, &decCh, 3);
		CHECK(decoded != nullptr);
		if (decoded)
		{
			CHECK(decW == w && decH == h);
			for (int i = 0; i < w * h; ++i)
			{
				CHECK(decoded[3 * i + 0] == rgba[4 * i + 0]);
				CHECK(decoded[3 * i + 1] == rgba[4 * i + 1]);
				CHECK(decoded[3 * i + 2] == rgba[4 * i + 2]);
			}
			stbi_image_free(decoded);
		}

		const std::vector<uint8_t> bmp = encodeRgbaToBmp(rgba, w, h);
		// Row stride for 3px * 3B = 9 -> padded to 12 bytes; 14 + 40 + 2 * 12 = 78 bytes.
		CHECK(bmp.size() == 78);
		CHECK(bmp[0] == 'B' && bmp[1] == 'M');
		// Bottom-up row 0 in BMP is row 1 of RGBA: pixel (0,1) = (10,20,30) -> BGR = (30,20,10).
		CHECK(bmp[54 + 0] == 30 && bmp[54 + 1] == 20 && bmp[54 + 2] == 10);
		// Row 1 in BMP (offset 54+12=66) is row 0 of RGBA: pixel (0,0) = (255,0,0) -> BGR = (0,0,255).
		CHECK(bmp[66 + 0] == 0 && bmp[66 + 1] == 0 && bmp[66 + 2] == 255);

		// Invalid inputs return empty.
		CHECK(encodeRgbaToPng({}, 0, 0).empty());
		CHECK(encodeRgbaToPng(rgba, 4, 2).empty());
		CHECK(encodeRgbaToBmp(rgba, 4, 2).empty());
	}

	std::string describeStack(const AppState& app)
	{
		const auto top = layers::buildTopLevel(app);
		std::string s;
		for (size_t t = 0; t < top.size(); ++t)
		{
			if (t > 0) s += ", ";
			if (!top[t].isGroup)
			{
				s += app.layers[top[t].layerIndex]->name;
			}
			else
			{
				const LayerGroup& G = app.groups[top[t].groupIndex];
				s += G.name + "[";
				for (size_t c = 0; c < top[t].childLayers.size(); ++c)
				{
					if (c > 0) s += ", ";
					s += app.layers[top[t].childLayers[c]]->name;
				}
				s += "]";
			}
		}
		return s;
	}

	void initApp(AppState& app, const int n)
	{
		for (int i = 0; i < n; ++i)
		{
			auto L = std::make_unique<FractalLayer>();
			L->name = "L" + std::to_string(i);
			L->cf.image.size = clSize(640, 480);
			L->needsStartup = false;
			L->imgKernelRequested = true;
			app.layers.push_back(std::move(L));
		}
		app.activeLayer = n - 1;
		app.frameLayer = app.layers[app.activeLayer].get();
	}

	void testLayerGroupAndStackPaste()
	{
		AppState app;
		initApp(app, 2); // L0, L1 (active = L1)
		app.layers[1]->blend = BlendMode::Screen;
		app.layers[1]->opacity = 0.6f;
		app.layers[1]->linkedNavigation = false;
		app.layers[1]->cf.bailout = 77.f;
		app.layers[0]->isMask = true;

		// Record initial history step so undo can revert pastes.
		app.history.recordRequested = true;
		recordHistoryStep(app);

		// 1. Copy and paste a single layer while top-level L0 is selected -> inserts above L0.
		const json maskLayerJson = clipboardOps::serializeLayer(*app.layers[0]);
		CHECK(clipboardOps::classifyJson(maskLayerJson) == clipboardOps::ContentKind::Layer);
		const LayerSnapshot parsedMask = stackFile::layerFromJson(maskLayerJson.at("layer"), "Fallback");
		CHECK(parsedMask.isMask == true);
		app.layers[0]->isMask = false;
		const json layerJson = clipboardOps::serializeLayer(*app.layers[1]);
		CHECK(clipboardOps::classifyJson(layerJson) == clipboardOps::ContentKind::Layer);

		app.activeLayer = 0;
		app.selectedGroupId = 0;
		const int pastedIdx = clipboardOps::applyLayerJson(app, layerJson);
		CHECK(pastedIdx == 1);
		CHECK(describeStack(app) == "L0, L1 2, L1");
		CHECK(app.activeLayer == 1);
		CHECK(app.layers[1]->blend == BlendMode::Screen);
		CHECK(app.layers[1]->opacity == 0.6f);
		CHECK(app.layers[1]->linkedNavigation == false);
		CHECK(app.layers[1]->cf.bailout == 77.f);
		CHECK(app.layers[1]->cf.image.size == clSize(640, 480));
		CHECK(app.history.recordRequested == true);
		recordHistoryStep(app);

		// 2. Wrap L1 into a group, copy group, paste group -> inserts above selection.
		const uint64_t g0 = layers::wrapLayerInGroup(app, 2);
		layers::findGroup(app, g0)->blend = BlendMode::Multiply;
		layers::findGroup(app, g0)->opacity = 0.8f;
		recordHistoryStep(app);
		CHECK(describeStack(app) == "L0, L1 2, Group 0[L1]");

		const json groupJson = clipboardOps::serializeGroup(app, g0);
		CHECK(clipboardOps::classifyJson(groupJson) == clipboardOps::ContentKind::LayerGroup);

		// Paste layer while group g0 is selected -> inserts inside g0 at top!
		app.selectedGroupId = g0;
		clipboardOps::applyLayerJson(app, layerJson);
		CHECK(describeStack(app) == "L0, L1 2, Group 0[L1, L1 3]");
		recordHistoryStep(app);

		// Paste group while L0 is selected -> inserts directly above L0!
		app.selectedGroupId = 0;
		app.activeLayer = 0;
		const uint64_t pastedGroupId = clipboardOps::applyGroupJson(app, groupJson);
		CHECK(pastedGroupId != 0 && pastedGroupId != g0);
		CHECK(app.selectedGroupId == pastedGroupId);
		CHECK(describeStack(app) == "L0, Group 0 2[L1 4], L1 2, Group 0[L1, L1 3]");
		CHECK(layers::findGroup(app, pastedGroupId)->blend == BlendMode::Multiply);
		CHECK(layers::findGroup(app, pastedGroupId)->opacity == 0.8f);
		recordHistoryStep(app);

		// Undo reverts pasted group cleanly.
		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(describeStack(app) == "L0, L1 2, Group 0[L1, L1 3]");

		// 3. Copy full stack and paste into Main View (replaces stack via stackRequest).
		const json stackJson = clipboardOps::serializeStack(app);
		CHECK(clipboardOps::classifyJson(stackJson) == clipboardOps::ContentKind::FractalStack);

		AppState dstApp;
		initApp(dstApp, 1);
		clipboardOps::applyStackJson(dstApp, stackJson);
		CHECK(dstApp.stackRequest.kind == StackRequest::Kind::Replace);
		stackFile::applyRequest(dstApp);
		CHECK(describeStack(dstApp) == "L0, L1 2, Group 0[L1, L1 3]");
	}
}

int main()
{
	g_logLevel = LogLevel::Warn;

	testFocusCompatibilityMatrix();
	testClassificationAndRejection();
	testFormulaCopyPaste();
	testColoringCrossPaste();
	testMappingCopyPaste();
	testGradientCopyPaste();
	testImageEncoding();

	try
	{
		testLayerGroupAndStackPaste();
	}
	catch (const std::exception& e)
	{
		// Constructing AppState requires OpenCL (GpuWorker); pure tests above still ran.
		std::printf("NOTE: skipped AppState paste test (%s)\n", e.what());
	}

	if (failures == 0)
	{
		std::printf("PASSED\n");
		return 0;
	}
	std::printf("FAILED (%d checks)\n", failures);
	return 1;
}
