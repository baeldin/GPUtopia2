// Unit and headless ImGui interaction tests for parameter default tracking,
// double-click-to-reset on every widget type (DragInt, DragFloat, InputDouble,
// Complex .R/.I, Enum Combo, Func Combo, Transfer Function Combo, Solid Color,
// Gradient Shift Slider), and the "Reset Parameters" button in Formulas,
// Inside, Outside, and Mapping panels (single- and multi-layer).
// Needs no GPU, OpenCL, or display.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include "app_state.h"
#include "cl_fractal.h"
#include "fractal_layer.h"
#include "param_explorer.h"
#include "settingsPanels.h"
#include "stack_file.h"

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

	struct Rect { ImVec2 min, max; };

	struct ImGuiHarness
	{
		ImGuiContext* ctx = nullptr;
		std::vector<unsigned char> pixels;

		ImGuiHarness()
		{
			ctx = ImGui::CreateContext();
			ImGuiIO& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.DisplaySize = ImVec2(1024.f, 768.f);
			io.DeltaTime = 1.f / 60.f;
			unsigned char* texPixels = nullptr;
			int w = 0, h = 0;
			io.Fonts->GetTexDataAsRGBA32(&texPixels, &w, &h);
		}

		~ImGuiHarness()
		{
			if (ctx)
				ImGui::DestroyContext(ctx);
		}

		template <typename DrawFn>
		void step(const ImVec2 mousePos, const bool mouseDown, const bool ctrl, DrawFn&& drawFn)
		{
			ImGuiIO& io = ImGui::GetIO();
			io.DeltaTime = 1.f / 60.f;
			io.MousePos = mousePos;
			io.MouseDown[0] = mouseDown;
			io.KeyCtrl = ctrl;
			ImGui::NewFrame();
			drawFn();
			ImGui::Render();
		}

		template <typename DrawFn>
		void clickAt(const ImVec2 pos, DrawFn&& drawFn, const bool ctrl = false)
		{
			step(pos, false, ctrl, drawFn);
			step(pos, true, ctrl, drawFn);
			step(pos, false, ctrl, drawFn);
		}

		template <typename DrawFn>
		void doubleClickAt(const ImVec2 pos, DrawFn&& drawFn, const bool ctrl = false)
		{
			step(pos, false, ctrl, drawFn);
			step(pos, true, ctrl, drawFn);
			step(pos, false, ctrl, drawFn);
			step(pos, true, ctrl, drawFn);
			step(pos, false, ctrl, drawFn);
		}

		// Wait long enough that ImGui's double-click timer resets between tests.
		template <typename DrawFn>
		void settle(DrawFn&& drawFn)
		{
			ImGuiIO& io = ImGui::GetIO();
			for (int i = 0; i < 40; ++i)
				step(ImVec2(900.f, 700.f), false, false, drawFn);
			(void)io;
		}
	};

	// Locate a named item's screen-space rect inside a named window by running
	// a single layout pass and scanning ImGui's internal window/item geometry?
	// Easier and exact: ImGui doesn't keep per-item rects, so we locate items
	// cleanly by querying a small probe or walking cursor positions? Even better:
	// we can compute exact widget positions by drawing a mirror or using a helper!
	// Actually, we can find any button/widget rect by testing mouse hover on a
	// vertical scan line or inspecting the panel layout directly!
	// Even cleaner: scan Y at two X coordinates (left = widget frame, right = label)
	// using a probe function that records LastItem? No, our panels are black-box
	// functions (`formulaSettingsWindow`, etc.) — let's find item rects by scanning
	// ImGui's DrawList text/rects OR by inspecting `GImGui->HoveredId` as we move
	// the mouse!
	// Wait: scanning Y with ImGui::GetID() on the window gives us the EXACT ID of
	// any widget (e.g., window->GetID("Bailout"), window->GetID("Reset Parameters")),
	// and moving the mouse down X=windowPos.x + offset finds the exact pixel where
	// GImGui->HoveredId == targetId! That works for EVERY widget with ZERO coupling
	// to internal panel layout!
	template <typename DrawFn>
	bool findWidgetFrameCenter(ImGuiHarness& h, const char* windowName, const char* itemLabel,
		ImVec2& outFrameCenter, ImVec2& outLabelCenter, DrawFn&& drawFn,
		const int pushId = -1)
	{
		// First frame to let the window size/position itself.
		h.step(ImVec2(900.f, 700.f), false, false, drawFn);
		ImGuiWindow* win = ImGui::FindWindowByName(windowName);
		if (!win)
			return false;
		ImGuiID targetId = 0;
		if (pushId >= 0)
		{
			const ImGuiID scopeId = win->GetID(pushId);
			targetId = ImHashStr(itemLabel, 0, scopeId);
		}
		else
		{
			targetId = win->GetID(itemLabel);
		}

		// Scan vertically inside the window to find the row where HoveredId == targetId.
		// Check only GImGui->HoveredId (current frame) so the previous mouse position
		// from an earlier scan step cannot pollute the bounding box of this item.
		const float minX = win->Pos.x + 12.f;
		const float maxX = win->Pos.x + win->Size.x - 12.f;
		const float minY = win->Pos.y + 24.f;
		const float maxY = win->Pos.y + win->Size.y - 4.f;
		float foundMinX = 1e9f, foundMaxX = -1e9f;
		float foundY = -1.f;
		for (float y = minY; y <= maxY; y += 6.f)
		{
			for (float x = minX; x <= maxX; x += 24.f)
			{
				h.step(ImVec2(x, y), false, false, drawFn);
				if (GImGui->HoveredId == targetId)
				{
					foundY = y;
					break;
				}
			}
			if (foundY >= 0.f)
				break;
		}
		if (foundY < 0.f)
			return false;
		// Refine horizontal extent of the interactive frame on `foundY`.
		for (float x = minX; x <= maxX; x += 2.f)
		{
			h.step(ImVec2(x, foundY), false, false, drawFn);
			if (GImGui->HoveredId == targetId)
			{
				if (x < foundMinX) foundMinX = x;
				if (x > foundMaxX) foundMaxX = x;
			}
		}
		outFrameCenter = ImVec2(0.5f * (foundMinX + foundMaxX), foundY);
		// Label sits right after the frame (ItemInnerSpacing.x + 3px fits even 1-char labels like "t").
		outLabelCenter = ImVec2(foundMaxX + ImGui::GetStyle().ItemInnerSpacing.x + 3.f, foundY);
		h.settle(drawFn);
		return true;
	}

	template <typename DrawFn>
	bool findColorEditSubItem(ImGuiHarness& h, const char* windowName, const char* colorLabel,
		const char* subItemName, ImVec2& outCenter, DrawFn&& drawFn)
	{
		h.step(ImVec2(900.f, 700.f), false, false, drawFn);
		ImGuiWindow* win = ImGui::FindWindowByName(windowName);
		if (!win)
			return false;
		const ImGuiID groupScope = win->GetID(colorLabel);
		const ImGuiID targetId = ImHashStr(subItemName, 0, groupScope);

		const float minX = win->Pos.x + 12.f;
		const float maxX = win->Pos.x + win->Size.x - 12.f;
		const float minY = win->Pos.y + 24.f;
		const float maxY = win->Pos.y + win->Size.y - 4.f;
		float foundMinX = 1e9f, foundMaxX = -1e9f;
		float foundY = -1.f;
		for (float y = minY; y <= maxY; y += 6.f)
		{
			for (float x = minX; x <= maxX; x += 8.f)
			{
				h.step(ImVec2(x, y), false, false, drawFn);
				if (GImGui->HoveredId == targetId)
				{
					foundY = y;
					break;
				}
			}
			if (foundY >= 0.f)
				break;
		}
		if (foundY < 0.f)
			return false;
		for (float x = minX; x <= maxX; x += 2.f)
		{
			h.step(ImVec2(x, foundY), false, false, drawFn);
			if (GImGui->HoveredId == targetId)
			{
				if (x < foundMinX) foundMinX = x;
				if (x > foundMaxX) foundMaxX = x;
			}
		}
		outCenter = ImVec2(0.5f * (foundMinX + foundMaxX), foundY);
		h.settle(drawFn);
		return true;
	}

	FractalLayer makeDefaultLayer()
	{
		FractalLayer L;
		L.id = 1;
		L.needsStartup = false;
		L.cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot_with_func.cl";
		L.cf.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/gaussian_integer.cl";
		L.cf.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/smoothMandelbrot.cl";
		MappingSlot m0;
		m0.fragmentFile = "clFragments/mappings/mandeljulia.cl";
		m0.enabled = true;
		MappingSlot m1;
		m1.fragmentFile = "clFragments/mappings/power.cl";
		m1.enabled = false;
		L.cf.mappings = { m0, m1 };
		const bool ok = L.cf.makeCLCode(NEW_FILES);
		CHECK(ok);
		return L;
	}

	void testDefaultCaptureAndHelpers()
	{
		FractalLayer L = makeDefaultLayer();
		auto& fp = L.cf.params.fractalParameterMaps;
		const auto& fdef = L.cf.defaultParams.fractalParameterMaps;
		CHECK(parametersMatchDefaults(fp, fdef));
		CHECK(parametersMatchDefaults(L.cf.params.insideColoringParameterMaps, L.cf.defaultParams.insideColoringParameterMaps));
		CHECK(parametersMatchDefaults(L.cf.params.outsideColoringParameterMaps, L.cf.defaultParams.outsideColoringParameterMaps));
		CHECK(parametersMatchDefaults(L.cf.mappings[0].params, L.cf.mappings[0].defaultParams));
		CHECK(parametersMatchDefaults(L.cf.mappings[1].params, L.cf.mappings[1].defaultParams));

		// Record original kernel arg indices to verify reset never alters them.
		const int expArgIdx = fp.complexParameters.at("exponent").second;
		const int tArgIdx = fp.realParameters.at("t").second;
		const int testArgIdx = fp.enumParameters.at("test").second;
		const auto testLabels = fp.enumParameters.at("test").first.labels;

		// Mutate every parameter kind in formula and both mappings (including disabled m1).
		fp.complexParameters.at("exponent").first = Complex<double>(5.0, -2.5);
		fp.realParameters.at("t").first = 0.25;
		fp.enumParameters.at("test").first.value = 2;
		fp.funcParameters.at("fn1").value = fragment::findBuiltinFunction("sin");
		L.cf.mappings[0].params.integerParameters.at("iterations").first = 7;
		L.cf.mappings[1].params.complexParameters.at("pow").first = Complex<double>(4.0, 1.0);

		CHECK(!parametersMatchDefaults(fp, fdef));
		CHECK(!parametersMatchDefaults(L.cf.mappings[0].params, L.cf.mappings[0].defaultParams));
		CHECK(!parametersMatchDefaults(L.cf.mappings[1].params, L.cf.mappings[1].defaultParams));

		// Reload with SAME_FILES: keeps user values in params AND preserves true defaults in defaultParams.
		CHECK(L.cf.makeCLCode(SAME_FILES));
		CHECK(L.cf.params.fractalParameterMaps.complexParameters.at("exponent").first == Complex<double>(5.0, -2.5));
		CHECK(L.cf.defaultParams.fractalParameterMaps.complexParameters.at("exponent").first == Complex<double>(2.0, 0.0));
		CHECK(L.cf.params.fractalParameterMaps.realParameters.at("t").first == 0.25);
		CHECK(L.cf.defaultParams.fractalParameterMaps.realParameters.at("t").first == 1.0);
		CHECK(L.cf.params.fractalParameterMaps.enumParameters.at("test").first.value == 2);
		CHECK(L.cf.defaultParams.fractalParameterMaps.enumParameters.at("test").first.value == 0);
		CHECK(L.cf.params.fractalParameterMaps.funcParameters.at("fn1").value == fragment::findBuiltinFunction("sin"));
		CHECK(L.cf.defaultParams.fractalParameterMaps.funcParameters.at("fn1").value == fragment::findBuiltinFunction("ident"));
		CHECK(L.cf.mappings[0].params.integerParameters.at("iterations").first == 7);
		CHECK(L.cf.mappings[0].defaultParams.integerParameters.at("iterations").first == 1);
		CHECK(L.cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(4.0, 1.0));
		CHECK(L.cf.mappings[1].defaultParams.complexParameters.at("pow").first == Complex<double>(2.0, 0.0));

		// Reset returns true on first call, false on second, and preserves arg indices + enum labels.
		CHECK(resetParametersToDefaults(L.cf.params.fractalParameterMaps, L.cf.defaultParams.fractalParameterMaps));
		CHECK(!resetParametersToDefaults(L.cf.params.fractalParameterMaps, L.cf.defaultParams.fractalParameterMaps));
		CHECK(parametersMatchDefaults(L.cf.params.fractalParameterMaps, L.cf.defaultParams.fractalParameterMaps));
		CHECK(L.cf.params.fractalParameterMaps.complexParameters.at("exponent").second == expArgIdx);
		CHECK(L.cf.params.fractalParameterMaps.realParameters.at("t").second == tArgIdx);
		CHECK(L.cf.params.fractalParameterMaps.enumParameters.at("test").second == testArgIdx);
		CHECK(L.cf.params.fractalParameterMaps.enumParameters.at("test").first.labels == testLabels);
		CHECK(L.cf.params.fractalParameterMaps.funcParameters.at("fn1").value == fragment::findBuiltinFunction("ident"));

		// Reset disabled mapping works too.
		CHECK(resetParametersToDefaults(L.cf.mappings[1].params, L.cf.mappings[1].defaultParams));
		CHECK(L.cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(2.0, 0.0));
	}

	void testFormulaDoubleClickAndResetButton()
	{
		ImGuiHarness h;
		FractalLayer L = makeDefaultLayer();
		ParamExplorerState explorer;
		std::vector<FractalLayer*> selected{ &L };

		auto draw = [&]() {
			ImGui::SetNextWindowPos(ImVec2(10.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 520.f), ImGuiCond_Always);
			formulaSettingsWindow(selected, explorer);
		};

		// 0. Iterations sits at the top of Formulas (above Bailout) and is untouched by Reset Parameters.
		ImVec2 iterFrame, iterLabel, bailFrame, bailLabel;
		CHECK(findWidgetFrameCenter(h, "Formulas", "Iterations", iterFrame, iterLabel, draw));
		CHECK(findWidgetFrameCenter(h, "Formulas", "Bailout", bailFrame, bailLabel, draw));
		CHECK(iterFrame.y < bailFrame.y);

		// 1. Bailout: double-click frame, double-click label, Ctrl+double-click ignored.

		L.cf.bailout = 512.f;
		L.pendingChanges = Change::None;
		h.doubleClickAt(bailFrame, draw, /*ctrl=*/true);
		CHECK(L.cf.bailout == 512.f);
		CHECK(L.pendingChanges == Change::None);
		h.settle(draw);

		L.cf.bailout = 512.f;
		L.pendingChanges = Change::None;
		h.doubleClickAt(bailFrame, draw);
		CHECK(L.cf.bailout == clFractal::defaultBailout);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK((L.pendingChanges & Change::NoHistory) == 0);
		CHECK(GImGui->ActiveId == 0);
		CHECK(GImGui->TempInputId == 0);
		h.settle(draw);

		L.cf.bailout = 999.f;
		L.pendingChanges = Change::None;
		h.doubleClickAt(bailLabel, draw);
		CHECK(L.cf.bailout == clFractal::defaultBailout);
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(draw);

		// 2. Real parameter `t` (InputDouble): double-click frame & label.
		ImVec2 tFrame, tLabel;
		CHECK(findWidgetFrameCenter(h, "Formulas", "t", tFrame, tLabel, draw));
		L.cf.params.fractalParameterMaps.realParameters.at("t").first = 0.42;
		L.pendingChanges = Change::None;
		h.doubleClickAt(tFrame, draw);
		CHECK(L.cf.params.fractalParameterMaps.realParameters.at("t").first == 1.0);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(GImGui->ActiveId == 0);
		h.settle(draw);

		L.cf.params.fractalParameterMaps.realParameters.at("t").first = -3.25;
		L.pendingChanges = Change::None;
		h.doubleClickAt(tLabel, draw);
		CHECK(L.cf.params.fractalParameterMaps.realParameters.at("t").first == 1.0);
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(draw);

		// 3. Complex parameter `exponent.R` and `exponent.I`: independent resets.
		ImVec2 expRFrame, expRLabel, expIFrame, expILabel;
		CHECK(findWidgetFrameCenter(h, "Formulas", "exponent.R", expRFrame, expRLabel, draw));
		CHECK(findWidgetFrameCenter(h, "Formulas", "exponent.I", expIFrame, expILabel, draw));
		L.cf.params.fractalParameterMaps.complexParameters.at("exponent").first = Complex<double>(7.0, 3.5);
		L.pendingChanges = Change::None;
		h.doubleClickAt(expRFrame, draw);
		CHECK(L.cf.params.fractalParameterMaps.complexParameters.at("exponent").first == Complex<double>(2.0, 3.5));
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(GImGui->ActiveId == 0);
		h.settle(draw);

		L.pendingChanges = Change::None;
		h.doubleClickAt(expILabel, draw);
		CHECK(L.cf.params.fractalParameterMaps.complexParameters.at("exponent").first == Complex<double>(2.0, 0.0));
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(draw);

		// 4. Enum parameter `test` (Combo): double-click combo box AND label; popup closes.
		ImVec2 enumFrame, enumLabel;
		CHECK(findWidgetFrameCenter(h, "Formulas", "test", enumFrame, enumLabel, draw));
		L.cf.params.fractalParameterMaps.enumParameters.at("test").first.value = 2;
		L.pendingChanges = Change::None;
		h.doubleClickAt(enumFrame, draw);
		CHECK(L.cf.params.fractalParameterMaps.enumParameters.at("test").first.value == 0);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
		h.settle(draw);

		L.cf.params.fractalParameterMaps.enumParameters.at("test").first.value = 1;
		L.pendingChanges = Change::None;
		h.doubleClickAt(enumLabel, draw);
		CHECK(L.cf.params.fractalParameterMaps.enumParameters.at("test").first.value == 0);
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(draw);

		// 5. Func parameter `fn1` (Combo): double-click combo box; popup closes.
		ImVec2 fnFrame, fnLabel;
		CHECK(findWidgetFrameCenter(h, "Formulas", "fn1", fnFrame, fnLabel, draw));
		L.cf.params.fractalParameterMaps.funcParameters.at("fn1").value = fragment::findBuiltinFunction("cos");
		L.pendingChanges = Change::None;
		h.doubleClickAt(fnFrame, draw);
		CHECK(L.cf.params.fractalParameterMaps.funcParameters.at("fn1").value == fragment::findBuiltinFunction("ident"));
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
		h.settle(draw);

		// 6. "Reset Parameters" button resets bailout + all formula params, preserves useDouble and maxIter.
		L.cf.useDouble = true;
		L.cf.maxIter = 777;
		L.cf.bailout = 2048.f;
		L.cf.params.fractalParameterMaps.realParameters.at("t").first = 0.1;
		L.cf.params.fractalParameterMaps.complexParameters.at("exponent").first = Complex<double>(4.0, 1.0);
		L.cf.params.fractalParameterMaps.enumParameters.at("test").first.value = 2;
		L.cf.params.fractalParameterMaps.funcParameters.at("fn1").value = fragment::findBuiltinFunction("sin");
		L.pendingChanges = Change::None;

		ImVec2 resetBtn, unusedLabel;
		CHECK(findWidgetFrameCenter(h, "Formulas", "Reset Parameters", resetBtn, unusedLabel, draw));
		h.clickAt(resetBtn, draw);
		CHECK(L.cf.useDouble == true); // precision toggle untouched
		CHECK(L.cf.maxIter == 777);    // max iterations untouched
		CHECK(L.cf.bailout == clFractal::defaultBailout);
		CHECK(parametersMatchDefaults(L.cf.params.fractalParameterMaps, L.cf.defaultParams.fractalParameterMaps));
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK((L.pendingChanges & Change::Code) == 0);
	}

	void testColoringDoubleClickAndResetButton()
	{
		ImGuiHarness h;
		FractalLayer L = makeDefaultLayer();
		ParamExplorerState explorer;
		std::vector<FractalLayer*> selected{ &L };

		auto drawOutside = [&]() {
			ImGui::SetNextWindowPos(ImVec2(10.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 520.f), ImGuiCond_Always);
			outsideSettingsWindow(selected, explorer);
		};

		// 1. Gradient Shift slider double-click resets to 0.f WITH history (no NoHistory flag).
		// Clear pendingChanges between click 1 and click 2 just like layerSync::applyChanges does each frame.
		ImVec2 shiftFrame, shiftLabel;
		CHECK(findWidgetFrameCenter(h, "Outside", "Gradient Shift", shiftFrame, shiftLabel, drawOutside));
		L.cf.outsideGradientShift = 0.42f;
		L.pendingChanges = Change::None;
		h.step(shiftFrame, false, false, drawOutside);
		h.step(shiftFrame, true, false, drawOutside);
		L.pendingChanges = Change::None; // consumed by end-of-frame sync
		h.step(shiftFrame, false, false, drawOutside);
		L.pendingChanges = Change::None;
		h.step(shiftFrame, true, false, drawOutside); // double-click triggers reset here
		CHECK(L.cf.outsideGradientShift == 0.f);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK((L.pendingChanges & Change::NoHistory) == 0);
		CHECK(GImGui->ActiveId == 0);
		h.step(shiftFrame, false, false, drawOutside);
		CHECK(L.cf.outsideGradientShift == 0.f);
		h.settle(drawOutside);

		// Also verify double-clicking the Gradient Shift label directly.
		L.cf.outsideGradientShift = 0.65f;
		L.pendingChanges = Change::None;
		h.doubleClickAt(shiftLabel, drawOutside);
		CHECK(L.cf.outsideGradientShift == 0.f);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK((L.pendingChanges & Change::NoHistory) == 0);
		h.settle(drawOutside);

		// 1b. Color Density drag widget double-click (frame and label) resets to 1.f WITH history.
		ImVec2 densityFrame, densityLabel;
		CHECK(findWidgetFrameCenter(h, "Outside", "Color Density", densityFrame, densityLabel, drawOutside));
		L.cf.outsideColorDensity = 4.25f;
		L.pendingChanges = Change::None;
		h.doubleClickAt(densityFrame, drawOutside);
		CHECK(L.cf.outsideColorDensity == clFractal::defaultColorDensity);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK((L.pendingChanges & Change::NoHistory) == 0);
		CHECK(GImGui->ActiveId == 0);
		h.settle(drawOutside);

		L.cf.outsideColorDensity = -2.5f;
		L.pendingChanges = Change::None;
		h.doubleClickAt(densityLabel, drawOutside);
		CHECK(L.cf.outsideColorDensity == clFractal::defaultColorDensity);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK((L.pendingChanges & Change::NoHistory) == 0);
		h.settle(drawOutside);

		// 2. Transfer Function combo double-click resets from Log to Linear.
		ImVec2 tfFrame, tfLabel;
		CHECK(findWidgetFrameCenter(h, "Outside", "Transfer Function", tfFrame, tfLabel, drawOutside));
		L.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Log);
		L.pendingChanges = Change::None;
		h.doubleClickAt(tfFrame, drawOutside);
		CHECK(L.cf.outsideTransferFunction == clFractal::defaultTransferFunction);
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
		h.settle(drawOutside);

		// 3. Solid Color (when Transfer Function == None): double-click on channel box,
		// color swatch (closing picker popup), and label resets to default opaque black.
		L.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::None);
		L.cf.outsideSolidColor = color(0.25f, 0.5f, 0.75f, 0.5f);
		ImVec2 colRBox;
		CHECK(findColorEditSubItem(h, "Outside", "Solid Color", "##X", colRBox, drawOutside));
		// Walk rightward on colRBox.y to find the last distinct hovered item on the row (the color swatch).
		ImVec2 colSwatch = colRBox;
		float swatchMaxX = colRBox.x;
		{
			ImGuiWindow* win = ImGui::FindWindowByName("Outside");
			CHECK(win != nullptr);
			if (win)
			{
				ImGuiID lastId = 0;
				float curMinX = 0.f, curMaxX = 0.f;
				for (float x = colRBox.x; x <= win->Pos.x + win->Size.x - 4.f; x += 2.f)
				{
					h.step(ImVec2(x, colRBox.y), false, false, drawOutside);
					if (GImGui->HoveredId != 0)
					{
						if (GImGui->HoveredId != lastId)
						{
							lastId = GImGui->HoveredId;
							curMinX = x;
						}
						curMaxX = x;
						colSwatch = ImVec2(0.5f * (curMinX + curMaxX), colRBox.y);
						swatchMaxX = curMaxX;
					}
				}
				h.settle(drawOutside);
			}
		}
		CHECK(colSwatch.x > colRBox.x + 20.f);

		L.pendingChanges = Change::None;
		h.doubleClickAt(colRBox, drawOutside);
		CHECK(L.cf.outsideSolidColor == clFractal::defaultSolidColor());
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(GImGui->ActiveId == 0);
		h.settle(drawOutside);

		L.cf.outsideSolidColor = color(0.8f, 0.2f, 0.1f, 0.9f);
		L.pendingChanges = Change::None;
		h.doubleClickAt(colSwatch, drawOutside);
		CHECK(L.cf.outsideSolidColor == clFractal::defaultSolidColor());
		CHECK((L.pendingChanges & Change::Render) != 0);
		CHECK(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
		h.settle(drawOutside);

		// Label sits right after the color swatch button.
		const ImVec2 colLabel(swatchMaxX + ImGui::GetStyle().ItemInnerSpacing.x + 6.f, colSwatch.y);
		L.cf.outsideSolidColor = color(0.1f, 0.9f, 0.3f, 0.7f);
		L.pendingChanges = Change::None;
		h.doubleClickAt(colLabel, drawOutside);
		CHECK(L.cf.outsideSolidColor == clFractal::defaultSolidColor());
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(drawOutside);

		// 4. Outside fragment parameter `power` double-click resets to 2.0.
		ImVec2 powerFrame, powerLabel;
		CHECK(findWidgetFrameCenter(h, "Outside", "power", powerFrame, powerLabel, drawOutside));
		L.cf.params.outsideColoringParameterMaps.realParameters.at("power").first = 6.5;
		L.pendingChanges = Change::None;
		h.doubleClickAt(powerFrame, drawOutside);
		CHECK(L.cf.params.outsideColoringParameterMaps.realParameters.at("power").first == 2.0);
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(drawOutside);

		// 5. "Reset Parameters" button in Outside resets transfer function, solid color, density, shift, and fragment params.
		L.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::None);
		L.cf.outsideSolidColor = color(1.f, 0.f, 0.f, 1.f);
		L.cf.outsideColorDensity = 9.0f;
		L.cf.outsideGradientShift = 0.75f;
		L.cf.params.outsideColoringParameterMaps.realParameters.at("power").first = 5.0;
		L.pendingChanges = Change::None;

		ImVec2 resetBtn, unusedLabel;
		CHECK(findWidgetFrameCenter(h, "Outside", "Reset Parameters", resetBtn, unusedLabel, drawOutside));
		h.clickAt(resetBtn, drawOutside);
		CHECK(L.cf.outsideTransferFunction == clFractal::defaultTransferFunction);
		CHECK(L.cf.outsideSolidColor == clFractal::defaultSolidColor());
		CHECK(L.cf.outsideColorDensity == clFractal::defaultColorDensity);
		CHECK(L.cf.outsideGradientShift == clFractal::defaultGradientShift);
		CHECK(parametersMatchDefaults(L.cf.params.outsideColoringParameterMaps, L.cf.defaultParams.outsideColoringParameterMaps));
		CHECK((L.pendingChanges & Change::Render) != 0);

		// 6. Inside coloring "Reset Parameters" button works identically.
		auto drawInside = [&]() {
			ImGui::SetNextWindowPos(ImVec2(500.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 520.f), ImGuiCond_Always);
			insideSettingsWindow(selected, explorer);
		};
		L.cf.insideTransferFunction = static_cast<int>(ColorTransferFunction::Exp);
		L.cf.insideColorDensity = 4.2f;
		L.cf.insideGradientShift = 0.3f;
		L.pendingChanges = Change::None;

		ImVec2 insideResetBtn, unusedLabel2;
		CHECK(findWidgetFrameCenter(h, "Inside", "Reset Parameters", insideResetBtn, unusedLabel2, drawInside));
		h.clickAt(insideResetBtn, drawInside);
		CHECK(L.cf.insideTransferFunction == clFractal::defaultTransferFunction);
		CHECK(L.cf.insideColorDensity == clFractal::defaultColorDensity);
		CHECK(L.cf.insideGradientShift == clFractal::defaultGradientShift);
		CHECK(parametersMatchDefaults(L.cf.params.insideColoringParameterMaps, L.cf.defaultParams.insideColoringParameterMaps));
		CHECK((L.pendingChanges & Change::Render) != 0);
	}

	void testMappingAndMultiEditDoubleClickAndReset()
	{
		ImGuiHarness h;
		FractalLayer L0 = makeDefaultLayer();
		FractalLayer L1 = makeDefaultLayer();
		L1.id = 2;
		L0.selectedMapping = 0;
		L1.selectedMapping = 0;
		ParamExplorerState explorer;
		std::vector<FractalLayer*> selected{ &L0, &L1 };

		auto drawMapping = [&]() {
			ImGui::SetNextWindowPos(ImVec2(10.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 520.f), ImGuiCond_Always);
			mappingSettingsWindow(selected, explorer);
		};

		// 1. Int parameter `iterations` (DragInt) with mixed values across L0 and L1:
		// double-click resets BOTH layers to default (1).
		L0.cf.mappings[0].params.integerParameters.at("iterations").first = 4;
		L1.cf.mappings[0].params.integerParameters.at("iterations").first = 9;
		ImVec2 iterFrame, iterLabel;
		CHECK(findWidgetFrameCenter(h, "Mapping", "iterations", iterFrame, iterLabel, drawMapping, /*pushId=*/0));
		L0.pendingChanges = Change::None;
		L1.pendingChanges = Change::None;
		h.doubleClickAt(iterFrame, drawMapping);
		CHECK(L0.cf.mappings[0].params.integerParameters.at("iterations").first == 1);
		CHECK(L1.cf.mappings[0].params.integerParameters.at("iterations").first == 1);
		CHECK((L0.pendingChanges & Change::Render) != 0);
		CHECK((L1.pendingChanges & Change::Render) != 0);
		CHECK(GImGui->ActiveId == 0);
		CHECK(GImGui->TempInputId == 0);
		h.settle(drawMapping);

		// 2. Mixed enum parameter `mode` across L0 (0) and L1 (1): double-click resets both to 0.
		L0.cf.mappings[0].params.enumParameters.at("mode").first.value = 0;
		L1.cf.mappings[0].params.enumParameters.at("mode").first.value = 1;
		ImVec2 modeFrame, modeLabel;
		CHECK(findWidgetFrameCenter(h, "Mapping", "mode", modeFrame, modeLabel, drawMapping, /*pushId=*/0));
		L0.pendingChanges = Change::None;
		L1.pendingChanges = Change::None;
		h.doubleClickAt(modeFrame, drawMapping);
		CHECK(L0.cf.mappings[0].params.enumParameters.at("mode").first.value == 0);
		CHECK(L1.cf.mappings[0].params.enumParameters.at("mode").first.value == 0);
		CHECK((L0.pendingChanges & Change::Render) != 0);
		CHECK((L1.pendingChanges & Change::Render) != 0);
		CHECK(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId));
		h.settle(drawMapping);

		// 3. "Reset Parameters" button in Mapping resets ONLY the selected mapping (#0),
		// leaving mapping #1's customized parameters untouched!
		L0.cf.mappings[0].params.integerParameters.at("iterations").first = 5;
		L0.cf.mappings[0].params.complexParameters.at("power").first = Complex<double>(3.0, 2.0);
		L1.cf.mappings[0].params.complexParameters.at("seed").first = Complex<double>(0.5, -0.5);
		L0.cf.mappings[1].params.complexParameters.at("pow").first = Complex<double>(6.0, 0.0);
		L1.cf.mappings[1].params.complexParameters.at("pow").first = Complex<double>(6.0, 0.0);
		L0.pendingChanges = Change::None;
		L1.pendingChanges = Change::None;

		ImVec2 resetBtn, unusedLabel;
		CHECK(findWidgetFrameCenter(h, "Mapping", "Reset Parameters", resetBtn, unusedLabel, drawMapping));
		h.clickAt(resetBtn, drawMapping);
		CHECK(parametersMatchDefaults(L0.cf.mappings[0].params, L0.cf.mappings[0].defaultParams));
		CHECK(parametersMatchDefaults(L1.cf.mappings[0].params, L1.cf.mappings[0].defaultParams));
		CHECK(L0.cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(6.0, 0.0));
		CHECK(L1.cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(6.0, 0.0));
		CHECK((L0.pendingChanges & Change::Render) != 0);
		CHECK((L1.pendingChanges & Change::Render) != 0);
		h.settle(drawMapping);

		// 4. Disabled mapping (#1 has enabled == false on both layers): double-clicking
		// its parameter widget does NOT reset it.
		L0.selectedMapping = 1;
		L1.selectedMapping = 1;
		ImVec2 powRFrame, powRLabel;
		// Even when disabled, find its rect by temporarily checking with enabled=true?
		// Better: enable -> find rect -> disable -> double-click -> verify unchanged!
		L0.cf.mappings[1].enabled = true;
		L1.cf.mappings[1].enabled = true;
		CHECK(findWidgetFrameCenter(h, "Mapping", "pow.R", powRFrame, powRLabel, drawMapping, /*pushId=*/1));
		L0.cf.mappings[1].enabled = false;
		L1.cf.mappings[1].enabled = false;
		L0.pendingChanges = Change::None;
		L1.pendingChanges = Change::None;
		h.doubleClickAt(powRFrame, drawMapping);
		CHECK(L0.cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(6.0, 0.0));
		CHECK(L1.cf.mappings[1].params.complexParameters.at("pow").first == Complex<double>(6.0, 0.0));
		CHECK(L0.pendingChanges == Change::None);
		CHECK(L1.pendingChanges == Change::None);
	}
	void testBlueNoiseDefault()
	{
		StackSnapshot snap;
		CHECK(snap.blueNoiseDither == true);

		// Missing "blueNoiseDither" in JSON (e.g. default.clf or legacy files) defaults to true.
		json jLegacy = {
			{ "format", "GPUtopia2 layer stack" },
			{ "version", 3 },
			{ "activeLayer", 0 },
			{ "layers", json::array({ { { "name", "L0" }, { "fractal", clFractal().toExport() } } }) }
		};
		CHECK(stackFile::fromJson(jLegacy, "test").blueNoiseDither == true);

		// Explicit false is preserved on load.
		jLegacy["blueNoiseDither"] = false;
		CHECK(stackFile::fromJson(jLegacy, "test").blueNoiseDither == false);
	}

	void testBoolParameterAndBooleanEnumCheckbox()
	{
		const fragment::Prefixes pfx{ "fPar_", "fVar_", "fFunc_" };

		// Native bool parameter parsing: true, false, 1, 0
		const std::string src = R"(
__parameters:
bool parameter flagA = true;
bool parameter flagB = false;
bool parameter flagC = 1;
bool parameter flagD = 0;
__init:
    complex z = z0;
__loop:
    if (@flagA && !@flagB)
        z = cmul(z, z) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
)";
		const fragment::Result r = fragment::parse(src, fragment::Kind::Formula, pfx);
		CHECK(r.status == fragment::Ok);
		CHECK(r.parameters.size() == 4);
		CHECK(r.parameters[0].type == fragment::ParameterType::Bool && r.parameters[0].integer == 1);
		CHECK(r.parameters[1].type == fragment::ParameterType::Bool && r.parameters[1].integer == 0);
		CHECK(r.parameters[2].type == fragment::ParameterType::Bool && r.parameters[2].integer == 1);
		CHECK(r.parameters[3].type == fragment::ParameterType::Bool && r.parameters[3].integer == 0);

		// Invalid bool defaults fail with InvalidParameter
		const std::string badNum = R"(
__parameters:
bool parameter bad = 2;
__init:
    complex z = z0;
__loop:
    z = z + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
)";
		CHECK(fragment::parse(badNum, fragment::Kind::Formula, pfx).status == fragment::InvalidParameter);

		const std::string badIdent = R"(
__parameters:
bool parameter bad = maybe;
__init:
    complex z = z0;
__loop:
    z = z + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
)";
		CHECK(fragment::parse(badIdent, fragment::Kind::Formula, pfx).status == fragment::InvalidParameter);

		// makeCLCode + buildSpecializationFlags on bool_parameter.cl
		clFractal cf;
		cf.fractalCLFragmentFile = "../tests/fragments/bool_parameter.cl";
		CHECK(cf.makeCLCode(NEW_FILES));
		CHECK(cf.params.fractalParameterMaps.boolParameters.count("smooth") == 1);
		CHECK(cf.params.fractalParameterMaps.boolParameters.at("smooth").first == true);
		CHECK(cf.fullCLcode.find("const int fPar_smooth_arg") != std::string::npos);
		CHECK(cf.fullCLcode.find("const bool fPar_smooth = (SPEC_fPar_smooth != 0);") != std::string::npos);
		CHECK(buildSpecializationFlags(cf).find("-DSPEC_fPar_smooth=1") != std::string::npos);
		cf.params.fractalParameterMaps.boolParameters.at("smooth").first = false;
		CHECK(buildSpecializationFlags(cf).find("-DSPEC_fPar_smooth=0") != std::string::npos);

		// isBooleanEnumLabels detection
		int trueIdx = -1;
		CHECK(isBooleanEnumLabels({ "False", "True" }, trueIdx) && trueIdx == 1);
		CHECK(isBooleanEnumLabels({ "false", "true" }, trueIdx) && trueIdx == 1);
		CHECK(isBooleanEnumLabels({ "True", "False" }, trueIdx) && trueIdx == 0);
		CHECK(isBooleanEnumLabels({ "TRUE", "FALSE" }, trueIdx) && trueIdx == 0);
		CHECK(!isBooleanEnumLabels({ "No", "Yes" }, trueIdx));
		CHECK(!isBooleanEnumLabels({ "Off", "On" }, trueIdx));
		CHECK(!isBooleanEnumLabels({ "False", "True", "Auto" }, trueIdx));

		// UI test: both native bool parameter and {False, True} enum render as checkboxes
		// and toggle on single click in formulaSettingsWindow.
		FractalLayer L;
		L.id = 42;
		L.needsStartup = false;
		L.cf.fractalCLFragmentFile = "../tests/fragments/bool_parameter.cl";
		CHECK(L.cf.makeCLCode(NEW_FILES));
		// Also attach a {False, True} enum parameter (as produced by converted UF formulas)
		L.cf.params.fractalParameterMaps.enumParameters["ufFlag"] = {
			enumParameter{ 0, { "False", "True" } }, 99
		};
		L.cf.defaultParams.fractalParameterMaps.enumParameters["ufFlag"] = {
			enumParameter{ 0, { "False", "True" } }, 99
		};

		ParamExplorerState explorer;
		std::vector<FractalLayer*> selected = { &L };
		ImGuiHarness h;
		auto draw = [&]() {
			ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(500, 700), ImGuiCond_Always);
			formulaSettingsWindow(selected, explorer);
		};
		h.settle(draw);

		ImVec2 smoothPt, smoothLblPt, ufFlagPt, ufFlagLblPt;
		CHECK(findWidgetFrameCenter(h, "Formulas", "smooth", smoothPt, smoothLblPt, draw));
		CHECK(findWidgetFrameCenter(h, "Formulas", "ufFlag", ufFlagPt, ufFlagLblPt, draw));

		// Single click toggles native bool from true -> false
		h.step(smoothPt, true, false, draw);
		h.step(smoothPt, false, false, draw);
		CHECK(L.cf.params.fractalParameterMaps.boolParameters.at("smooth").first == false);

		// Single click toggles {False, True} enum from 0 (False) -> 1 (True)
		h.step(ufFlagPt, true, false, draw);
		h.step(ufFlagPt, false, false, draw);
		CHECK(L.cf.params.fractalParameterMaps.enumParameters.at("ufFlag").first.value == 1);
	}

	void testConditionalSolidMasking()
	{
		// Verify parser preserves `solid` (mappings) and `solidColor` (colorings),
		// and makeCLCode emits mappingSolid short-circuit + solidColor macros.
		clFractal cf;
		cf.outsideColoringCLFragmentFile = "../tests/fragments/coloring_solid.cl";
		MappingSlot ms;
		ms.fragmentFile = "../tests/fragments/mapping_solid.cl";
		ms.enabled = true;
		cf.mappings = { ms };
		CHECK(cf.makeCLCode(NEW_FILES));
		CHECK(cf.fullCLcode.find("m0Var_solid") == std::string::npos);
		CHECK(cf.fullCLcode.find("coVar_solidColor") == std::string::npos);
		CHECK(cf.fullCLcode.find("bool mappingSolid = false;") != std::string::npos);
		CHECK(cf.fullCLcode.find("bool solid = false;") != std::string::npos);
		CHECK(cf.fullCLcode.find("solid = true;") != std::string::npos);
		CHECK(cf.fullCLcode.find("mappingSolid = solid;") != std::string::npos);
		CHECK(cf.fullCLcode.find("outColor += toColor4(mapping_solid_color);") != std::string::npos);
		CHECK(cf.fullCLcode.find("#define solidColor toColor4(outside_solid_color)") != std::string::npos);
		CHECK(cf.fullCLcode.find("#define solidColor toColor4(inside_solid_color)") != std::string::npos);
		CHECK(cf.fullCLcode.find("outColor += solidColor;") != std::string::npos);

		// Mapping Solid Color picker in Mapping panel: double-click resets to default.
		// Outside Solid Color picker is also visible when Transfer Function != None.
		ImGuiHarness h;
		FractalLayer L = makeDefaultLayer();
		L.cf.mappingSolidColor = color(0.2f, 0.7f, 0.4f, 0.8f);
		L.cf.outsideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
		L.cf.outsideSolidColor = color(0.6f, 0.3f, 0.1f, 0.9f);
		ParamExplorerState explorer;
		std::vector<FractalLayer*> selected{ &L };

		auto drawMapping = [&]() {
			ImGui::SetNextWindowPos(ImVec2(10.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 520.f), ImGuiCond_Always);
			mappingSettingsWindow(selected, explorer);
		};
		ImVec2 mapColR;
		CHECK(findColorEditSubItem(h, "Mapping", "Solid Color", "##X", mapColR, drawMapping));
		L.pendingChanges = Change::None;
		h.doubleClickAt(mapColR, drawMapping);
		CHECK(L.cf.mappingSolidColor == clFractal::defaultSolidColor());
		CHECK((L.pendingChanges & Change::Render) != 0);
		h.settle(drawMapping);

		auto drawOutside = [&]() {
			ImGui::SetNextWindowPos(ImVec2(500.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 520.f), ImGuiCond_Always);
			outsideSettingsWindow(selected, explorer);
		};
		ImVec2 outColR;
		CHECK(findColorEditSubItem(h, "Outside", "Solid Color", "##X", outColR, drawOutside));
		L.pendingChanges = Change::None;
		h.doubleClickAt(outColR, drawOutside);
		CHECK(L.cf.outsideSolidColor == clFractal::defaultSolidColor());
		CHECK((L.pendingChanges & Change::Render) != 0);
	}

	void testCalcPurposeSpecialization()
	{
		clFractal cf;
		CHECK(cf.calcPurpose == 0);
		CHECK(cf.makeCLCode(NEW_FILES));
		CHECK(cf.fullCLcode.find("#ifndef SPEC_CALC_PURPOSE") != std::string::npos);
		CHECK(cf.fullCLcode.find("const int calcPurpose = SPEC_CALC_PURPOSE;") != std::string::npos);
		CHECK(buildSpecializationFlags(cf).find("SPEC_CALC_PURPOSE") == std::string::npos);

		cf.calcPurpose = 1;
		CHECK(buildSpecializationFlags(cf).find("-DSPEC_CALC_PURPOSE=1") != std::string::npos);
		cf.calcPurpose = 2;
		CHECK(buildSpecializationFlags(cf).find("-DSPEC_CALC_PURPOSE=2") != std::string::npos);
	}

	void testColorParameter()
	{
		const fragment::Prefixes pfx{ "coPar_", "coVar_", "coFunc_" };

		// Parse 4-component and 3-component defaults, plus clamping out-of-range components.
		const std::string src = R"(
__parameters:
color parameter c4 = (0.86, 0.92, 0.73, 0.5);
color parameter c3 = (0.25, 0.5, 0.75);
color parameter clamped = (-0.5, 1.5, 0.25, 2.0);
__init:
__loop:
__final:
    outColor += toColor4(sRGBtoPremulLinear(@c4));
)";
		const fragment::Result r = fragment::parse(src, fragment::Kind::Coloring, pfx);
		CHECK(r.status == fragment::Ok);
		CHECK(r.parameters.size() == 3);
		CHECK(r.parameters[0].type == fragment::ParameterType::Color);
		CHECK(std::fabs(r.parameters[0].rgba[0] - 0.86f) < 1e-6f);
		CHECK(std::fabs(r.parameters[0].rgba[1] - 0.92f) < 1e-6f);
		CHECK(std::fabs(r.parameters[0].rgba[2] - 0.73f) < 1e-6f);
		CHECK(std::fabs(r.parameters[0].rgba[3] - 0.5f) < 1e-6f);
		CHECK(r.parameters[1].type == fragment::ParameterType::Color);
		CHECK(std::fabs(r.parameters[1].rgba[0] - 0.25f) < 1e-6f);
		CHECK(std::fabs(r.parameters[1].rgba[1] - 0.5f) < 1e-6f);
		CHECK(std::fabs(r.parameters[1].rgba[2] - 0.75f) < 1e-6f);
		CHECK(std::fabs(r.parameters[1].rgba[3] - 1.0f) < 1e-6f);
		CHECK(r.parameters[2].rgba[0] == 0.f && r.parameters[2].rgba[1] == 1.f &&
			std::fabs(r.parameters[2].rgba[2] - 0.25f) < 1e-6f && r.parameters[2].rgba[3] == 1.f);

		// Malformed defaults fail with InvalidParameter.
		const std::string tooFew = R"(
__parameters:
color parameter bad = (0.5, 0.5);
__init:
__loop:
__final:
    outColor += solidColor;
)";
		CHECK(fragment::parse(tooFew, fragment::Kind::Coloring, pfx).status == fragment::InvalidParameter);

		const std::string tooMany = R"(
__parameters:
color parameter bad = (0.5, 0.5, 0.5, 1.0, 0.0);
__init:
__loop:
__final:
    outColor += solidColor;
)";
		CHECK(fragment::parse(tooMany, fragment::Kind::Coloring, pfx).status == fragment::InvalidParameter);

		// makeCLCode, defaultParams, SAME_FILES value preservation, and reset helpers.
		FractalLayer L;
		L.id = 77;
		L.needsStartup = false;
		L.cf.outsideColoringCLFragmentFile = "../tests/fragments/coloring_color_parameter.cl";
		CHECK(L.cf.makeCLCode(NEW_FILES));
		auto& colMap = L.cf.params.outsideColoringParameterMaps.colorParameters;
		const auto& defMap = L.cf.defaultParams.outsideColoringParameterMaps.colorParameters;
		CHECK(colMap.count("tint") == 1 && colMap.count("accent") == 1);
		CHECK(colMap.at("tint").first == color(0.86f, 0.92f, 0.73f, 1.0f));
		CHECK(colMap.at("accent").first == color(0.25f, 0.5f, 0.75f, 1.0f));
		CHECK(L.cf.fullCLcode.find("const float4 coPar_tint") != std::string::npos);
		CHECK(L.cf.fullCLcode.find("const float4 coPar_accent") != std::string::npos);
		CHECK(parametersMatchDefaults(L.cf.params.outsideColoringParameterMaps,
			L.cf.defaultParams.outsideColoringParameterMaps));

		const color editedTint(0.1f, 0.2f, 0.3f, 0.4f);
		colMap.at("tint").first = editedTint;
		CHECK(!parametersMatchDefaults(L.cf.params.outsideColoringParameterMaps,
			L.cf.defaultParams.outsideColoringParameterMaps));
		CHECK(L.cf.makeCLCode(SAME_FILES));
		CHECK(L.cf.params.outsideColoringParameterMaps.colorParameters.at("tint").first == editedTint);
		CHECK(L.cf.defaultParams.outsideColoringParameterMaps.colorParameters.at("tint").first == color(0.86f, 0.92f, 0.73f, 1.0f));

		// UI test: color parameter renders as ColorEdit4 in Outside panel and resets on double-click.
		ImGuiHarness h;
		ParamExplorerState explorer;
		std::vector<FractalLayer*> selected{ &L };
		auto drawOutside = [&]() {
			ImGui::SetNextWindowPos(ImVec2(10.f, 10.f), ImGuiCond_Always);
			ImGui::SetNextWindowSize(ImVec2(480.f, 600.f), ImGuiCond_Always);
			outsideSettingsWindow(selected, explorer);
		};
		ImVec2 tintRBox;
		CHECK(findColorEditSubItem(h, "Outside", "tint", "##X", tintRBox, drawOutside));
		L.pendingChanges = Change::None;
		h.doubleClickAt(tintRBox, drawOutside);
		CHECK(L.cf.params.outsideColoringParameterMaps.colorParameters.at("tint").first == defMap.at("tint").first);
		CHECK((L.pendingChanges & Change::Render) != 0);
	}
}

int main()
{
	if (!std::filesystem::exists("clFragments/full_template.cl"))
	{
		std::fprintf(stderr, "Run param_reset_test from a directory containing clFragments/\n");
		return 2;
	}

	testDefaultCaptureAndHelpers();
	testBlueNoiseDefault();
	testBoolParameterAndBooleanEnumCheckbox();
	testConditionalSolidMasking();
	testCalcPurposeSpecialization();
	testColorParameter();
	testFormulaDoubleClickAndResetButton();
	testColoringDoubleClickAndResetButton();
	testMappingAndMultiEditDoubleClickAndReset();

	if (failures > 0)
	{
		std::printf("%d failure(s)\n", failures);
		return 1;
	}
	std::printf("All param_reset tests passed.\n");
	return 0;
}
