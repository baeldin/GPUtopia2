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
	// Stop rendering and raise the error log when anything failed to build or parse.
	void drawErrorLog(AppState& app, ImFont* font_mono)
	{
		FractalLayer& L = app.active();
		// The scheduler does not render a layer with errors.
		const bool hasError = L.hasError();
		if (hasError)
			app.showErrorWindow = true;
		showErrorLogWindow(L.cf, L.fractalBuild, L.imgBuild, font_mono, hasError);
	}

	// The dockable tool windows, drawn in a fixed order.
	void drawPanels(AppState& app, ImFont* font_mono)
	{
		FractalLayer& L = app.active();
		paramExplorer::beginPanels(app);
		formulaSettingsWindow(L, app.paramExplorer);
		outsideSettingsWindow(L, app.paramExplorer);
		insideSettingsWindow(L, app.paramExplorer);
		mappingSettingsWindow(L, app.paramExplorer);
		imageSettingsWindow(L);
		flameRenderSettingsWindow(L);
		infoWindow(L, app.nav, font_mono);
		gradientWindow(L);
		layers::drawLayerWindow(app);
		paramExplorer::drawExplorerWindow(app);
	}
}

namespace mainView
{
	void mainViewPort(ImFont* font_mono)
	{
		static AppState app;

		layers::beginFrame(app);
		scheduler::showCompileModal(app);
		drawErrorLog(app, font_mono);
		menu::drawMainMenuBar(app);
		input::handleShortcuts(app);

		const clFractal& cf = app.active().cf;
		// The panels, navigation and compositing all run inside the main view
		// window: input::handleMouse() measures drags against its cursor
		// origin, which is where the image is drawn right after it.
		ImGui::Begin((cf.name + "###Main View").c_str(), nullptr, ImGuiWindowFlags_HorizontalScrollbar);
		drawPanels(app, font_mono);
		layerSync::applyChanges(app);
		scheduler::step(app);
		paramExplorer::drawPreviewWindow(app);
		compositor::compositeAndUpload(app);
		input::handleMouse(app);
		ImGui::Image((void*)(intptr_t)compositor::viewportTexture(app), ImVec2(
			cf.image.size.x, cf.image.size.y));
		app.viewportHovered = ImGui::IsItemHovered();
		ImGui::End();
	}
};
