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
		focus.note(imageSettingsWindow(L), FocusPanel::None);
		focus.note(flameRenderSettingsWindow(L), FocusPanel::None);
		focus.note(infoWindow(app, font_mono), FocusPanel::None);
		focus.note(gradientWindow(L), FocusPanel::Gradient);
		focus.note(layers::drawLayerWindow(app), FocusPanel::Layers);
		focus.note(paramExplorer::drawExplorerWindow(app), FocusPanel::None);
	}
}

namespace mainView
{
	void mainViewPort(ImFont* font_mono)
	{
		static AppState app;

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
		ImGui::Begin((cf.name + "###Main View").c_str(), nullptr, ImGuiWindowFlags_HorizontalScrollbar);
		drawPanels(app, font_mono, focus);
		layerSync::applyChanges(app);
		scheduler::step(app);
		focus.note(paramExplorer::drawPreviewWindow(app), FocusPanel::None);
		compositor::compositeAndUpload(app);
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
		ImGui::End();

		// Update focusedPanel whenever a regular window holds focus. While a
		// menu bar or context popup is open, no regular window is focused, so
		// the previously focused panel stays active for Edit -> Copy / Paste.
		if (focus.anyFocused)
			app.focusedPanel = focus.panel;
	}
};
