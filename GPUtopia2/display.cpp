#include "display.h"

#include "app_menu.h"
#include "app_state.h"
#include "cl_error_window.h"
#include "compositor.h"
#include "flameRenderSettings.h"
#include "gradientWindow.h"
#include "imageSettings.h"
#include "info.h"
#include "layer_manager.h"
#include "layer_scheduler.h"
#include "layer_sync.h"
#include "param_explorer.h"
#include "settingsPanels.h"
#include "viewport_input.h"

namespace
{
	std::function<void()> g_gpuWakeCallback;
	AppState* g_appInstance = nullptr;

	struct FrameFocus
	{
		bool anyFocused = false;
		FocusPanel panel = FocusPanel::None;

		void note(const bool focused, const FocusPanel p)
		{
			if (focused)
			{
				anyFocused = true;
				panel = p;
			}
		}
	};

	// Stop rendering and raise the error log when anything failed to build or parse.
	bool drawErrorLog(AppState& app, ImFont* font_mono)
	{
		FractalLayer& L = app.active();
		// The scheduler does not render a layer with errors.
		const bool hasError = L.hasError();
		if (hasError)
			app.showErrorWindow = true;
		return showErrorLogWindow(L.cf, L.fractalBuild, L.imgBuild, font_mono, hasError);
	}

	// The dockable tool windows, drawn in a fixed order.
	void drawPanels(AppState& app, ImFont* font_mono, FrameFocus& focus)
	{
		FractalLayer& L = app.active();
		paramExplorer::beginPanels(app);
		focus.note(formulaSettingsWindow(L, app.paramExplorer), FocusPanel::Formula);
		focus.note(outsideSettingsWindow(L, app.paramExplorer), FocusPanel::OutsideColoring);
		focus.note(insideSettingsWindow(L, app.paramExplorer), FocusPanel::InsideColoring);
		focus.note(mappingSettingsWindow(L, app.paramExplorer), FocusPanel::Mapping);
		focus.note(imageSettingsWindow(app), FocusPanel::None);
		focus.note(flameRenderSettingsWindow(L), FocusPanel::None);
		focus.note(infoWindow(app, font_mono), FocusPanel::None);
		focus.note(gradientWindow(L), FocusPanel::Gradient);
		focus.note(layers::drawLayerWindow(app), FocusPanel::Layers);
		focus.note(paramExplorer::drawExplorerWindow(app), FocusPanel::None);
	}

	FrameRefreshHint computeRefreshHint(const AppState& app, const int resultsConsumed)
	{
		FrameRefreshHint hint;

		// Panels (Info, Error Log, Compile modal) draw before scheduler::step(),
		// so consuming a GPU result needs a follow-up frame to reflect the new
		// status/progress/modal state. Likewise if another result already
		// landed while we finished drawing, or if deferred state changes wait
		// for next frame's beginFrame().
		if (resultsConsumed > 0 || app.gpu.hasPendingResults() || app.compositeDirty || app.layerChanged)
			hint.needsImmediateNextFrame = true;

		if (app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()) &&
			app.layers[app.activeLayer].get() != app.frameLayer)
		{
			hint.needsImmediateNextFrame = true;
		}

		if (app.history.requestedSteps != 0 || app.stackRequest.kind != StackRequest::Kind::None)
			hint.needsImmediateNextFrame = true;

		if (app.paramExplorer.focusExplorer || app.paramExplorer.focusPreview || app.paramExplorer.textureDirty)
			hint.needsImmediateNextFrame = true;

		const auto now = RenderTimer::Clock::now();
		double minRunningElapsed = -1.0;

		for (const auto& lp : app.layers)
		{
			const FractalLayer& li = *lp;
			if (li.pendingRemoval || li.needsStartup || li.pendingChanges != Change::None)
				hint.needsImmediateNextFrame = true;
			if (app.infoWindowVisible && !li.pendingRemoval && li.renderTimer.running)
			{
				const double elapsed = li.renderTimer.elapsed(now);
				if (minRunningElapsed < 0.0 || elapsed < minRunningElapsed)
					minRunningElapsed = elapsed;
			}
		}

		for (const LayerGroup& g : app.groups)
		{
			if (g.pendingRemoval)
				hint.needsImmediateNextFrame = true;
		}

		// Active render elapsed timer in the Info window: only tick while visible.
		if (minRunningElapsed >= 0.0)
		{
			if (minRunningElapsed < 10.0)
				hint.requestWakeIn(0.05);       // 20 Hz for "0.42 s" display
			else if (minRunningElapsed < 60.0)
				hint.requestWakeIn(0.10);       // 10 Hz for "12.3 s" display
			else
				hint.requestWakeIn(0.50);       // 2 Hz for "1m 05s" display
		}

		// Flashing Error Log tab when the active layer has a parse/compile error.
		if (app.frameLayer && app.frameLayer->hasError())
			hint.requestWakeIn(1.0 / 30.0);

		// Blinking text cursor when an InputText widget has keyboard focus.
		if (ImGui::GetIO().WantTextInput)
			hint.requestWakeIn(0.25);

		return hint;
	}
}

namespace mainView
{
	void setGpuWakeCallback(std::function<void()> cb)
	{
		g_gpuWakeCallback = std::move(cb);
		if (g_appInstance)
			g_appInstance->gpu.setResultCallback(g_gpuWakeCallback);
	}

	FrameRefreshHint mainViewPort(ImFont* font_mono)
	{
		static AppState app;
		if (!g_appInstance)
		{
			g_appInstance = &app;
			if (g_gpuWakeCallback)
				app.gpu.setResultCallback(g_gpuWakeCallback);
		}

		layers::beginFrame(app);
		scheduler::showCompileModal(app);

		FrameFocus focus;
		focus.note(drawErrorLog(app, font_mono), FocusPanel::None);
		menu::drawMainMenuBar(app);
		input::handleShortcuts(app);

		const clFractal& cf = app.active().cf;
		// The panels, navigation and compositing all run inside the main view
		// window: input::handleMouse() measures drags against its cursor
		// origin, which is where the image is drawn right after it.
		const bool mainViewVisible = ImGui::Begin((cf.name + "###Main View").c_str(), nullptr, ImGuiWindowFlags_HorizontalScrollbar);
		drawPanels(app, font_mono, focus);
		layerSync::applyChanges(app);
		const int resultsConsumed = scheduler::step(app);
		focus.note(paramExplorer::drawPreviewWindow(app), FocusPanel::None);
		compositor::compositeAndUpload(app);
		if (mainViewVisible)
		{
			input::handleMouse(app);
			const GLuint mainPreviewTex = paramExplorer::mainViewPreviewTexture(app);
			const GLuint displayTex = (mainPreviewTex != 0) ? mainPreviewTex : compositor::viewportTexture(app);
			const ImVec2 imgOrigin = ImGui::GetCursorScreenPos();
			const ImVec2 imgSize(static_cast<float>(cf.image.size.x), static_cast<float>(cf.image.size.y));
			ImGui::Image((void*)(intptr_t)displayTex, imgSize);
			if (mainPreviewTex != 0)
				paramExplorer::drawMainViewPreviewOverlay(app, imgOrigin, imgSize);
			app.viewportHovered = ImGui::IsItemHovered();
			focus.note(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows), FocusPanel::MainView);
		}
		else
		{
			app.viewportHovered = false;
			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				app.dragFromViewport = false;
		}
		ImGui::End();

		// Update focusedPanel whenever a regular window holds focus. While a
		// menu bar or context popup is open, no regular window is focused, so
		// the previously focused panel stays active for Edit -> Copy / Paste.
		if (focus.anyFocused)
			app.focusedPanel = focus.panel;

		return computeRefreshHint(app, resultsConsumed);
	}
};
