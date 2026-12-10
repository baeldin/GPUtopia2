// Unit tests for main-view DPI-exempt sizing, discrete zoom ladder, tab title
// formatting, physical-pixel snapping, and zoom-toward-cursor scroll math
// (needs no GPU).
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "clipboard_ops.h"
#include "display.h"
#include "fileOperations.h"
#include "history.h"
#include "layer_manager.h"
#include "selectFile.h"
#include "stack_file.h"
#include "viewport_input.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define CHECK_NEAR(a, b, eps) do { \
	const double _a = (a), _b = (b); \
	if (std::fabs(_a - _b) > (eps)) { \
		std::printf("  FAIL %s:%d  %s (%.6f vs %.6f)\n", __FILE__, __LINE__, #a " == " #b, _a, _b); \
		failures++; \
	} \
} while (0)

int main()
{
	std::printf("A Discrete zoom ladder covers 1/32..1/2, 1, 2..12 and clamps bounds\n");
	{
		CHECK_NEAR(input::viewportZoomFactor(0), 1.0, 1e-12);
		for (int mult = 2; mult <= 12; ++mult)
		{
			const int step = mult - 1;
			CHECK(input::clampViewportZoomStep(step) == step);
			CHECK_NEAR(input::viewportZoomFactor(step), static_cast<double>(mult), 1e-12);
		}
		for (int denom = 2; denom <= 32; ++denom)
		{
			const int step = -(denom - 1);
			CHECK(input::clampViewportZoomStep(step) == step);
			CHECK_NEAR(input::viewportZoomFactor(step), 1.0 / static_cast<double>(denom), 1e-12);
		}
		CHECK(input::clampViewportZoomStep(100) == input::kMaxViewportZoomStep);
		CHECK(input::clampViewportZoomStep(-100) == input::kMinViewportZoomStep);
		CHECK_NEAR(input::viewportZoomFactor(100), 12.0, 1e-12);
		CHECK_NEAR(input::viewportZoomFactor(-100), 1.0 / 32.0, 1e-12);
	}

	std::printf("B Tab descriptor shows scale percentage with 2 decimals and stable ImGui ID\n");
	{
		CHECK(input::formatMainViewTitle("Untitled", 0) == "Untitled (100.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", 1) == "Untitled (200.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", 11) == "Untitled (1200.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", -1) == "Untitled (50.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", -2) == "Untitled (33.33%)###Main View");
		CHECK(input::formatMainViewTitle("My Fractal", -5) == "My Fractal (16.67%)###Main View");
		const std::string minTitle = input::formatMainViewTitle("Untitled", -31);
		CHECK(minTitle == "Untitled (3.12%)###Main View" || minTitle == "Untitled (3.13%)###Main View");
		CHECK(input::formatMainViewTitle("", 0) == "Untitled (100.00%)###Main View");
	}

	std::printf("C Display size exempts main view from OS framebuffer scaling\n");
	{
		const clSize img{ 1000, 800 };
		const ImVec2 scale125(1.25f, 1.25f);

		const ImVec2 s100 = input::computeViewportDisplaySize(img, 0, scale125);
		CHECK_NEAR(s100.x, 800.0, 1e-5);
		CHECK_NEAR(s100.y, 640.0, 1e-5);
		CHECK_NEAR(s100.x * scale125.x, 1000.0, 1e-4);
		CHECK_NEAR(s100.y * scale125.y, 800.0, 1e-4);

		// 300% -> exact 3x physical pixels
		const ImVec2 s300 = input::computeViewportDisplaySize(img, 2, scale125);
		CHECK_NEAR(s300.x * scale125.x, 3000.0, 1e-4);
		CHECK_NEAR(s300.y * scale125.y, 2400.0, 1e-4);

		// 50% -> exact 1/2 physical pixels
		const ImVec2 s50 = input::computeViewportDisplaySize(img, -1, scale125);
		CHECK_NEAR(s50.x * scale125.x, 500.0, 1e-4);
		CHECK_NEAR(s50.y * scale125.y, 400.0, 1e-4);

		// 1/3 -> rounded to integer physical pixels (333 x 267)
		const ImVec2 sThird = input::computeViewportDisplaySize(img, -2, scale125);
		CHECK_NEAR(sThird.x * scale125.x, 333.0, 1e-4);
		CHECK_NEAR(sThird.y * scale125.y, 267.0, 1e-4);

		// Small image at 1/32 stays at least 1 physical pixel
		const ImVec2 tiny = input::computeViewportDisplaySize(clSize{ 8, 4 }, -31, scale125);
		CHECK_NEAR(tiny.x * scale125.x, 1.0, 1e-4);
		CHECK_NEAR(tiny.y * scale125.y, 1.0, 1e-4);

		// Scale (1, 1) and invalid (0, 0) fall back cleanly
		const ImVec2 s1x = input::computeViewportDisplaySize(img, 0, ImVec2(1.0f, 1.0f));
		CHECK_NEAR(s1x.x, 1000.0, 1e-5);
		CHECK_NEAR(s1x.y, 800.0, 1e-5);
		const ImVec2 s0 = input::computeViewportDisplaySize(img, 0, ImVec2(0.0f, -1.0f));
		CHECK_NEAR(s0.x, 1000.0, 1e-5);
		CHECK_NEAR(s0.y, 800.0, 1e-5);
	}

	std::printf("D Physical-pixel snapping aligns image origin to integer framebuffer pixels\n");
	{
		const ImVec2 snapped = input::snapToPhysicalPixel(ImVec2(13.0f, 51.0f), ImVec2(0.0f, 0.0f), ImVec2(1.25f, 1.25f));
		CHECK_NEAR(snapped.x * 1.25f, 16.0, 1e-5);
		CHECK_NEAR(snapped.y * 1.25f, 64.0, 1e-5);

		const ImVec2 vpPos(100.0f, 200.0f);
		const ImVec2 scale15(1.5f, 1.5f);
		const ImVec2 snappedVp = input::snapToPhysicalPixel(ImVec2(113.0f, 221.0f), vpPos, scale15);
		const double physX = (snappedVp.x - vpPos.x) * scale15.x;
		const double physY = (snappedVp.y - vpPos.y) * scale15.y;
		CHECK_NEAR(physX, std::round(physX), 1e-5);
		CHECK_NEAR(physY, std::round(physY), 1e-5);
	}

	std::printf("E Zoom-toward-cursor keeps the hovered image point stationary\n");
	{
		// Window content starts at (10, 50), scroll=(0,0), mouse at (110, 150) -> 100px into image.
		const ImVec2 sIn = input::computeZoomedScroll(
			ImVec2(110.0f, 150.0f), ImVec2(10.0f, 50.0f), ImVec2(0.0f, 0.0f), 1.0, 2.0);
		CHECK_NEAR(sIn.x, 100.0, 1e-5);
		CHECK_NEAR(sIn.y, 100.0, 1e-5);

		// Zooming back out from 2x to 1x with imgOrigin shifted by -scroll restores (0, 0).
		const ImVec2 sOut = input::computeZoomedScroll(
			ImVec2(110.0f, 150.0f), ImVec2(-90.0f, -50.0f), ImVec2(100.0f, 100.0f), 2.0, 1.0);
		CHECK_NEAR(sOut.x, 0.0, 1e-5);
		CHECK_NEAR(sOut.y, 0.0, 1e-5);

		// Never returns negative scroll.
		const ImVec2 sClamped = input::computeZoomedScroll(
			ImVec2(50.0f, 50.0f), ImVec2(10.0f, 10.0f), ImVec2(0.0f, 0.0f), 1.0, 0.5);
		CHECK_NEAR(sClamped.x, 0.0, 1e-5);
		CHECK_NEAR(sClamped.y, 0.0, 1e-5);
	}

	std::printf("F Fractal name defaults to Untitled, strips .clf on save, and drives save dialog suggestions\n");
	{
		clFractal fresh;
		CHECK(fresh.name == "Untitled");

		CHECK(getFileFromPath("/tmp/my_fractal.clf") == "my_fractal");
		CHECK(getFileFromPath("smooth_mb_banding.CLF") == "smooth_mb_banding");
		CHECK(getFileFromPath("/tmp/v1.2.art.clf") == "v1.2.art");
		CHECK(getFileFromPath("/tmp/no_ext") == "no_ext");
		CHECK(getFileFromPath("") == "Untitled");

		CHECK(suggestedSaveFileName("Untitled", "clf") == "Untitled.clf");
		CHECK(suggestedSaveFileName("my_fractal", "clf") == "my_fractal.clf");
		CHECK(suggestedSaveFileName("my_fractal.clf", "clf") == "my_fractal.clf");
		CHECK(suggestedSaveFileName("my_fractal.CLF", "clf") == "my_fractal.CLF");
		CHECK(suggestedSaveFileName("my_fractal", "png") == "my_fractal.png");
		CHECK(suggestedSaveFileName("", "clf") == "Untitled.clf");
		CHECK(suggestedSaveFileName("a'b\"c`d", "clf") == "abcd.clf");
	}

	std::printf("G Saving, opening, adding layers, clipboard paste, and undo/redo keep fractal name consistent\n");
	try
	{
		AppState app;
		auto L0 = std::make_unique<FractalLayer>();
		L0->needsStartup = false;
		L0->imgKernelRequested = true;
		app.layers.push_back(std::move(L0));
		app.activeLayer = 0;
		app.frameLayer = app.layers[0].get();
		CHECK(app.active().cf.name == "Untitled");
		CHECK(input::formatMainViewTitle(app.active().cf.name, 0) == "Untitled (100.00%)###Main View");

		// Record step 0 (Untitled) and add a second layer (step 1, still Untitled).
		app.history.recordRequested = true;
		recordHistoryStep(app);
		layers::addLayer(app, 0);
		app.layers[1]->needsStartup = false;
		app.layers[1]->imgKernelRequested = true;
		app.history.recordRequested = true;
		recordHistoryStep(app);
		CHECK(app.layers.size() == 2);
		CHECK(app.layers[0]->cf.name == "Untitled" && app.layers[1]->cf.name == "Untitled");

		// Save to a temporary .clf file -> updates cf.name on every layer.
		const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "gputopia2_name_test";
		std::filesystem::create_directories(tmpDir);
		const std::filesystem::path savedPath = tmpDir / "nebula_spiral.clf";
		CHECK(saveCLFToPath(app, savedPath.string()));
		CHECK(std::filesystem::exists(savedPath));
		CHECK(app.layers[0]->cf.name == "nebula_spiral");
		CHECK(app.layers[1]->cf.name == "nebula_spiral");
		CHECK(input::formatMainViewTitle(app.active().cf.name, 0) == "nebula_spiral (100.00%)###Main View");
		CHECK(suggestedSaveFileName(app.active().cf.name, "clf") == "nebula_spiral.clf");

		// Failed save must leave cf.name untouched.
		CHECK(!saveCLFToPath(app, (tmpDir / "nonexistent_subdir" / "fail.clf").string()));
		CHECK(app.layers[0]->cf.name == "nebula_spiral");

		// Undoing an edit made before Save As keeps the saved fractal name.
		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(app.layers.size() == 1);
		CHECK(app.layers[0]->cf.name == "nebula_spiral");
		redo(app);
		applyRequestedHistorySteps(app);
		CHECK(app.layers.size() == 2);
		CHECK(app.layers[0]->cf.name == "nebula_spiral" && app.layers[1]->cf.name == "nebula_spiral");

		// Adding a layer, wrapping/adding to group, duplicating, and pasting keep cf.name.
		const int addedIdx = layers::addLayer(app, 0);
		CHECK(app.layers[addedIdx]->cf.name == "nebula_spiral");
		const uint64_t gid = layers::addGroup(app);
		const int groupLayerIdx = layers::addLayerToGroup(app, gid);
		CHECK(groupLayerIdx >= 0 && app.layers[groupLayerIdx]->cf.name == "nebula_spiral");
		const json layerClip = clipboardOps::serializeLayer(*app.layers[0]);
		const int pastedLayerIdx = clipboardOps::applyLayerJson(app, layerClip);
		CHECK(pastedLayerIdx >= 0 && app.layers[pastedLayerIdx]->cf.name == "nebula_spiral");

		// Importing another .clf keeps the current document's fractal name.
		std::ifstream inFile(savedPath);
		std::stringstream buf;
		buf << inFile.rdbuf();
		const json savedJson = json::parse(buf.str());
		stackFile::requestImport(app, stackFile::fromJson(savedJson, "imported_file"));
		stackFile::applyRequest(app);
		for (const auto& lp : app.layers)
			CHECK(lp->cf.name == "nebula_spiral");

		// Pasting a full stack from clipboard keeps the current document's fractal name.
		app.frameLayer = app.layers[0].get();
		clipboardOps::applyStackJson(app, savedJson);
		stackFile::applyRequest(app);
		for (const auto& lp : app.layers)
			CHECK(lp->cf.name == "nebula_spiral");

		// Opening a .clf file sets cf.name to the opened file name (without .clf).
		stackFile::requestReplace(app, stackFile::fromJson(savedJson, getFileFromPath("/some/dir/aurora_bloom.clf")));
		stackFile::applyRequest(app);
		recordHistoryStep(app);
		for (const auto& lp : app.layers)
			CHECK(lp->cf.name == "aurora_bloom");
		CHECK(input::formatMainViewTitle(app.layers[0]->cf.name, 0) == "aurora_bloom (100.00%)###Main View");

		// Undoing Open restores the previous fractal's name.
		undo(app);
		applyRequestedHistorySteps(app);
		for (const auto& lp : app.layers)
			CHECK(lp->cf.name == "nebula_spiral");

		// File > New resets cf.name to "Untitled".
		newCLF(app);
		stackFile::applyRequest(app);
		CHECK(app.layers.size() == 1 && app.layers[0]->cf.name == "Untitled");

		std::error_code ec;
		std::filesystem::remove_all(tmpDir, ec);
	}
	catch (const std::exception& e)
	{
		// Constructing AppState requires OpenCL (GpuWorker); pure tests A..F still ran.
		std::printf("  NOTE: skipped AppState fractal name test (%s)\n", e.what());
	}

	std::printf("H Unsaved-changes tracking and close-prompt decisions across startup, edits, save, open, new, and undo/redo\n");
	{
		std::unique_ptr<AppState> appOwner;
		try
		{
			appOwner = std::make_unique<AppState>();
		}
		catch (const std::exception& e)
		{
			std::printf("  NOTE: skipped AppState close-prompt test (%s)\n", e.what());
		}
		if (appOwner)
		{
			AppState& app = *appOwner;
			auto syncFrameLayer = [&app]() {
				app.frameLayer = app.layers[app.activeLayer].get();
			};

			auto L0 = std::make_unique<FractalLayer>();
			L0->needsStartup = false;
			L0->imgKernelRequested = true;
			app.layers.push_back(std::move(L0));
			app.activeLayer = 0;
			syncFrameLayer();

			// Before step 0 is recorded, nothing has been edited yet.
			CHECK(!hasUnsavedChanges(app));

			// Step 0 (startup default fractal) is clean and must not trigger the close prompt.
			app.history.recordRequested = true;
			recordHistoryStep(app);
			CHECK(!hasUnsavedChanges(app));
			CHECK(mainView::requestAppClose(app));
			CHECK(!app.closePromptOpen && app.exitRequested);
			app.exitRequested = false;

			// A pending unrecorded edit already marks the document dirty.
			app.layers[0]->markChanged(Change::Render);
			CHECK(hasUnsavedChanges(app));
			CHECK(!mainView::requestAppClose(app));
			CHECK(app.closePromptOpen && !app.exitRequested);
			app.closePromptOpen = false;
			app.layers[0]->pendingChanges = Change::None;

			// Recording an edit (step 1) makes the document dirty and triggers the close prompt.
			app.layers[0]->cf.maxIter = 750;
			app.layers[0]->historyDirty = true;
			recordHistoryStep(app);
			CHECK(hasUnsavedChanges(app));
			CHECK(!mainView::requestAppClose(app));
			CHECK(app.closePromptOpen && !app.exitRequested);
			app.closePromptOpen = false;

			// Undoing back to the untouched startup step restores clean state; redoing makes it dirty again.
			undo(app);
			applyRequestedHistorySteps(app);
			syncFrameLayer();
			CHECK(!hasUnsavedChanges(app));
			CHECK(mainView::requestAppClose(app));
			CHECK(!app.closePromptOpen && app.exitRequested);
			app.exitRequested = false;

			redo(app);
			applyRequestedHistorySteps(app);
			syncFrameLayer();
			CHECK(hasUnsavedChanges(app));

			// Failed save must keep the document dirty.
			const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "gputopia2_close_prompt_test";
			std::filesystem::create_directories(tmpDir);
			const std::filesystem::path savedPath = tmpDir / "saved_fractal.clf";
			CHECK(!saveCLFToPath(app, (tmpDir / "missing_dir" / "fail.clf").string()));
			CHECK(hasUnsavedChanges(app));

			// Successful save clears unsaved changes so closing no longer prompts.
			CHECK(saveCLFToPath(app, savedPath.string()));
			CHECK(!hasUnsavedChanges(app));
			CHECK(mainView::requestAppClose(app));
			CHECK(!app.closePromptOpen && app.exitRequested);
			app.exitRequested = false;

			// Editing after save makes it dirty again; undoing back to the saved step makes it clean.
			app.layers[0]->cf.maxIter = 900;
			app.layers[0]->historyDirty = true;
			recordHistoryStep(app);
			CHECK(hasUnsavedChanges(app));
			undo(app);
			applyRequestedHistorySteps(app);
			syncFrameLayer();
			CHECK(!hasUnsavedChanges(app));

			// Undoing past the saved step and branching history to the same index must stay dirty
			// (revision ID distinguishes the new step from the previously saved step at index 1).
			undo(app);
			applyRequestedHistorySteps(app);
			syncFrameLayer();
			CHECK(hasUnsavedChanges(app));
			app.layers[0]->cf.maxIter = 1234;
			app.layers[0]->historyDirty = true;
			recordHistoryStep(app);
			CHECK(app.history.index == 1);
			CHECK(hasUnsavedChanges(app));

			// Opening a .clf file (markClean = true) resets unsaved changes until edited.
			std::ifstream inFile(savedPath);
			std::stringstream buf;
			buf << inFile.rdbuf();
			const json savedJson = json::parse(buf.str());
			stackFile::requestReplace(app, stackFile::fromJson(savedJson, "saved_fractal"), true);
			stackFile::applyRequest(app);
			syncFrameLayer();
			app.layers[0]->pendingChanges = Change::None;
			recordHistoryStep(app);
			CHECK(!hasUnsavedChanges(app));

			// Undoing File -> Open back to the earlier unsaved step makes it dirty again; redoing returns to clean.
			undo(app);
			applyRequestedHistorySteps(app);
			syncFrameLayer();
			CHECK(hasUnsavedChanges(app));
			redo(app);
			applyRequestedHistorySteps(app);
			syncFrameLayer();
			CHECK(!hasUnsavedChanges(app));

			// Pasting a full stack from clipboard (markClean = false) marks the document dirty.
			clipboardOps::applyStackJson(app, savedJson);
			stackFile::applyRequest(app);
			syncFrameLayer();
			app.layers[0]->pendingChanges = Change::None;
			recordHistoryStep(app);
			CHECK(hasUnsavedChanges(app));

			// Save again, then Import as layer -> importing modifies the open fractal, so it must be dirty.
			CHECK(saveCLFToPath(app, savedPath.string()));
			CHECK(!hasUnsavedChanges(app));
			stackFile::requestImport(app, stackFile::fromJson(savedJson, "imported"));
			stackFile::applyRequest(app);
			syncFrameLayer();
			for (auto& lp : app.layers)
				lp->needsStartup = false;
			recordHistoryStep(app);
			CHECK(hasUnsavedChanges(app));

			// File -> New starts a fresh unmodified default fractal (clean until changed).
			newCLF(app);
			stackFile::applyRequest(app);
			syncFrameLayer();
			app.layers[0]->needsStartup = false;
			app.layers[0]->historyDirty = true;
			recordHistoryStep(app);
			CHECK(!hasUnsavedChanges(app));
			CHECK(mainView::requestAppClose(app));
			CHECK(!app.closePromptOpen && app.exitRequested);
			app.exitRequested = false;

			// Editing the new fractal makes it dirty.
			app.layers[0]->cf.maxIter = 600;
			app.layers[0]->historyDirty = true;
			recordHistoryStep(app);
			CHECK(hasUnsavedChanges(app));

			std::error_code ec;
			std::filesystem::remove_all(tmpDir, ec);
		}
	}

	if (failures)
	{
		std::printf("FAILED: %d check(s)\n", failures);
		return 1;
	}
	std::printf("PASS\n");
	return 0;
}
