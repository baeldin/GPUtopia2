// Unit tests for multi-layer selection (Shift+click toggling, sanitization,
// group interaction, undo/redo preservation) and multi-edit helpers (fragment
// comparison, mapping sequence matching, shared value detection, numeric parsing).
// Needs no GPU or display.
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "app_state.h"
#include "history.h"
#include "layer_manager.h"
#include "multi_edit.h"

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

	void initApp(AppState& app, const int n)
	{
		for (int i = 0; i < n; ++i)
		{
			auto L = std::make_unique<FractalLayer>();
			L->name = "L" + std::to_string(i);
			L->needsStartup = false;
			L->imgKernelRequested = true;
			app.layers.push_back(std::move(L));
		}
		layers::selectSingleLayer(app, n - 1);
	}

	void testSelectionToggleAndSingle()
	{
		AppState app;
		initApp(app, 4); // L0, L1, L2, L3; active = L3

		CHECK(layers::isLayerSelected(app, 3));
		CHECK(!layers::isLayerSelected(app, 0));
		CHECK(layers::resolveSelectedLayers(app).size() == 1);

		// Shift+click L1 -> selects L3 and L1, active becomes L1.
		layers::toggleLayerSelection(app, 1);
		CHECK(app.activeLayer == 1);
		CHECK(layers::isLayerSelected(app, 3));
		CHECK(layers::isLayerSelected(app, 1));
		CHECK(!layers::isLayerSelected(app, 0));
		CHECK(!layers::isLayerSelected(app, 2));
		{
			const auto sel = layers::resolveSelectedLayers(app);
			CHECK(sel.size() == 2);
			CHECK(sel[0] == app.layers[1].get()); // primary active layer first
			CHECK(sel[1] == app.layers[3].get());
		}

		// Shift+click L0 -> adds L0.
		layers::toggleLayerSelection(app, 0);
		CHECK(app.activeLayer == 0);
		CHECK(layers::resolveSelectedLayers(app).size() == 3);

		// Shift+click L0 again -> removes L0, active falls back to a remaining selected layer.
		layers::toggleLayerSelection(app, 0);
		CHECK(!layers::isLayerSelected(app, 0));
		CHECK(layers::isLayerSelected(app, 1));
		CHECK(layers::isLayerSelected(app, 3));
		CHECK(app.activeLayer == 1 || app.activeLayer == 3);
		CHECK(layers::resolveSelectedLayers(app).size() == 2);

		// Shift+click L3 -> removes L3, leaving only L1.
		layers::toggleLayerSelection(app, 3);
		CHECK(!layers::isLayerSelected(app, 3));
		CHECK(layers::isLayerSelected(app, 1));
		CHECK(app.activeLayer == 1);
		CHECK(layers::resolveSelectedLayers(app).size() == 1);

		// Shift+click L1 (the last remaining selected layer) -> stays selected.
		layers::toggleLayerSelection(app, 1);
		CHECK(layers::isLayerSelected(app, 1));
		CHECK(app.activeLayer == 1);
		CHECK(layers::resolveSelectedLayers(app).size() == 1);

		// Add L2 then normal click L0 -> collapses to single selection L0.
		layers::toggleLayerSelection(app, 2);
		CHECK(layers::resolveSelectedLayers(app).size() == 2);
		layers::selectSingleLayer(app, 0);
		CHECK(app.activeLayer == 0);
		CHECK(layers::isLayerSelected(app, 0));
		CHECK(!layers::isLayerSelected(app, 1));
		CHECK(!layers::isLayerSelected(app, 2));
		CHECK(layers::resolveSelectedLayers(app).size() == 1);
	}

	void testSelectionWithGroupsAndRemoval()
	{
		AppState app;
		initApp(app, 3); // L0, L1, L2; active = L2
		const uint64_t g0 = layers::addGroup(app);
		CHECK(app.selectedGroupId == g0);

		// While a group is selected, no fractal layer row is highlighted and
		// resolveSelectedLayers falls back to the single active fractal layer.
		CHECK(!layers::isLayerSelected(app, 2));
		{
			const auto sel = layers::resolveSelectedLayers(app);
			CHECK(sel.size() == 1);
			CHECK(sel[0] == app.layers[app.activeLayer].get());
		}

		// Shift+clicking a different layer while a group is selected clears
		// group selection and selects both the active layer and clicked layer.
		layers::toggleLayerSelection(app, 0);
		CHECK(app.selectedGroupId == 0);
		CHECK(layers::isLayerSelected(app, 0));
		CHECK(layers::isLayerSelected(app, 2));
		CHECK(layers::resolveSelectedLayers(app).size() == 2);

		// Removing a selected layer drops its stale key cleanly on sanitizeSelection.
		app.layers.erase(app.layers.begin()); // remove L0 (which was activeLayer == 0)
		layers::sanitizeSelection(app);
		CHECK(app.selectedLayerKeys.size() >= 1);
		for (const uint64_t key : app.selectedLayerKeys)
		{
			bool found = false;
			for (const auto& lp : app.layers)
				if (lp->historyKey == key) found = true;
			CHECK(found);
		}
		CHECK(layers::isLayerSelected(app, app.activeLayer));
	}

	void testFragmentAndMappingComparison()
	{
		CHECK(multiEdit::sameFragmentFile("", ""));
		CHECK(!multiEdit::sameFragmentFile("", "a.cl"));
		CHECK(multiEdit::sameFragmentFile("clFragments/fractalFormulas/mandelbrot.cl",
			"clFragments/fractalFormulas/mandelbrot.cl"));
		CHECK(multiEdit::sameFragmentFile("clFragments\\fractalFormulas\\mandelbrot.cl",
			"clFragments/fractalFormulas/mandelbrot.cl"));
		CHECK(!multiEdit::sameFragmentFile("clFragments/fractalFormulas/mandelbrot.cl",
			"clFragments/fractalFormulas/julia.cl"));

		FractalLayer L0, L1, L2;
		L0.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L1.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L2.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/julia.cl";
		L0.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/smoothMandelbrot.cl";
		L1.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/exp_smoothing.cl";

		std::vector<FractalLayer*> sameFormula = { &L0, &L1 };
		CHECK(multiEdit::allSameFragment(sameFormula,
			[](const FractalLayer& L) -> const std::string& { return L.cf.fractalCLFragmentFile; }));
		CHECK(!multiEdit::allSameFragment(sameFormula,
			[](const FractalLayer& L) -> const std::string& { return L.cf.outsideColoringCLFragmentFile; }));

		std::vector<FractalLayer*> diffFormula = { &L0, &L2 };
		CHECK(!multiEdit::allSameFragment(diffFormula,
			[](const FractalLayer& L) -> const std::string& { return L.cf.fractalCLFragmentFile; }));

		// Mapping sequence matching
		CHECK(multiEdit::allSameMappingSequence(sameFormula)); // both empty
		MappingSlot mPower; mPower.fragmentFile = "clFragments/mappings/power.cl"; mPower.enabled = true;
		MappingSlot mPowerOff; mPowerOff.fragmentFile = "clFragments/mappings/power.cl"; mPowerOff.enabled = false;
		MappingSlot mMJ; mMJ.fragmentFile = "clFragments/mappings/mandeljulia.cl"; mMJ.enabled = true;

		L0.cf.mappings = { mPower, mMJ };
		L1.cf.mappings = { mPowerOff, mMJ };
		CHECK(multiEdit::allSameMappingSequence(sameFormula)); // same fragments, enabled may differ

		L1.cf.mappings = { mMJ, mPower };
		CHECK(!multiEdit::allSameMappingSequence(sameFormula)); // different order

		L1.cf.mappings = { mPower };
		CHECK(!multiEdit::allSameMappingSequence(sameFormula)); // different count
	}

	void testSharedValueAggregation()
	{
		FractalLayer L0, L1;
		L0.cf.maxIter = 200;
		L1.cf.maxIter = 200;
		L0.cf.bailout = 128.f;
		L1.cf.bailout = 256.f;
		L0.cf.useDouble = true;
		L1.cf.useDouble = false;
		L0.cf.insideSolidColor = color(1.f, 0.5f, 0.f, 1.f);
		L1.cf.insideSolidColor = color(1.f, 0.5f, 0.f, 1.f);

		std::vector<FractalLayer*> sel = { &L0, &L1 };

		const auto iter = multiEdit::sharedValue(sel, [](const FractalLayer& L) { return L.cf.maxIter; });
		CHECK(iter.has_value() && *iter == 200);

		const auto bailout = multiEdit::sharedValue(sel, [](const FractalLayer& L) { return L.cf.bailout; });
		CHECK(!bailout.has_value());

		const auto dbl = multiEdit::sharedValue(sel, [](const FractalLayer& L) { return L.cf.useDouble; });
		CHECK(!dbl.has_value());

		const auto col = multiEdit::sharedValue(sel, [](const FractalLayer& L) { return L.cf.insideSolidColor; });
		CHECK(col.has_value() && *col == color(1.f, 0.5f, 0.f, 1.f));

		// Empty vector yields nullopt safely.
		std::vector<FractalLayer*> empty;
		CHECK(!multiEdit::sharedValue(empty, [](const FractalLayer& L) { return L.cf.maxIter; }).has_value());
	}

	void testNumericParsers()
	{
		int iv = 0;
		CHECK(multiEdit::parseIntText("42", iv) && iv == 42);
		CHECK(multiEdit::parseIntText("  -100  ", iv) && iv == -100);
		CHECK(!multiEdit::parseIntText("", iv));
		CHECK(!multiEdit::parseIntText("   ", iv));
		CHECK(!multiEdit::parseIntText("12abc", iv));
		CHECK(!multiEdit::parseIntText("3.14", iv));
		CHECK(!multiEdit::parseIntText("99999999999999999999", iv));

		float fv = 0.f;
		CHECK(multiEdit::parseFloatText("3.5", fv) && std::fabs(fv - 3.5f) < 1e-6f);
		CHECK(multiEdit::parseFloatText(" -1.25e-2 ", fv) && std::fabs(fv - (-0.0125f)) < 1e-6f);
		CHECK(!multiEdit::parseFloatText("", fv));
		CHECK(!multiEdit::parseFloatText("nan", fv));
		CHECK(!multiEdit::parseFloatText("inf", fv));
		CHECK(!multiEdit::parseFloatText("1.2x", fv));

		double dv = 0.0;
		CHECK(multiEdit::parseDoubleText("0.123456789012", dv) && std::fabs(dv - 0.123456789012) < 1e-12);
		CHECK(multiEdit::parseDoubleText("-2e5", dv) && std::fabs(dv - (-200000.0)) < 1e-6);
		CHECK(!multiEdit::parseDoubleText("", dv));
		CHECK(!multiEdit::parseDoubleText("NaN", dv));
		CHECK(!multiEdit::parseDoubleText("Infinity", dv));
		CHECK(!multiEdit::parseDoubleText("5 6", dv));
	}

	void testUndoPreservesMultiSelection()
	{
		AppState app;
		initApp(app, 3); // L0, L1, L2
		app.layers[0]->cf.maxIter = 100;
		app.layers[1]->cf.maxIter = 100;
		app.layers[2]->cf.maxIter = 100;
		app.history.recordRequested = true;
		recordHistoryStep(app);

		// Multi-select L1 and L2 (active = L1) and edit both.
		layers::selectSingleLayer(app, 2);
		layers::toggleLayerSelection(app, 1);
		CHECK(layers::resolveSelectedLayers(app).size() == 2);

		app.layers[1]->cf.maxIter = 250;
		app.layers[2]->cf.maxIter = 250;
		app.layers[1]->historyDirty = true;
		app.layers[2]->historyDirty = true;
		recordHistoryStep(app);

		// Undo should restore both layers and keep L1 + L2 selected.
		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(app.layers[1]->cf.maxIter == 100);
		CHECK(app.layers[2]->cf.maxIter == 100);
		CHECK(layers::isLayerSelected(app, 1));
		CHECK(layers::isLayerSelected(app, 2));
		CHECK(!layers::isLayerSelected(app, 0));
	}
}

int main()
{
	// Pure tests that do not instantiate AppState / OpenCL always run first.
	testFragmentAndMappingComparison();
	testSharedValueAggregation();
	testNumericParsers();
	if (failures > 0)
	{
		std::printf("%d failure(s)\n", failures);
		return 1;
	}

	// Selection and history tests instantiate AppState (which creates GpuWorker/OpenCL).
	try
	{
		testSelectionToggleAndSingle();
		testSelectionWithGroupsAndRemoval();
		testUndoPreservesMultiSelection();
	}
	catch (const std::exception& e)
	{
		std::printf("SKIP AppState tests: %s\n", e.what());
		return 77;
	}

	if (failures > 0)
	{
		std::printf("%d failure(s)\n", failures);
		return 1;
	}
	std::printf("All multi_edit tests passed.\n");
	return 0;
}
