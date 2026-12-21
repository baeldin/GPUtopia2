#include "display.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "app_menu.h"
#include "app_state.h"
#include "cl_error_window.h"
#include "clipboard_ops.h"
#include "compositor.h"
#include "element_browser.h"
#include "fileOperations.h"
#include "flameRenderSettings.h"
#include "formula_switch.h"
#include "gradientWindow.h"
#include "gradient_browser.h"
#include "history.h"
#include "imageSettings.h"
#include "info.h"
#include "layer_manager.h"
#include "layer_scheduler.h"
#include "layer_sync.h"
#include "param_explorer.h"
#include "settingsPanels.h"
#include "stack_file.h"
#include "viewport_input.h"

namespace
{
	struct WorkspaceState
	{
		std::shared_ptr<GpuWorker> gpu;
		std::vector<std::unique_ptr<AppState>> docs;
		uint64_t activeDocId = 0;
		uint64_t prevFrameActiveDocId = 0;
		uint64_t pendingFocusDocId = 0;
		uint64_t closingDocId = 0;
		bool closingApp = false;
		std::vector<uint64_t> appCloseHandledDocs;
		bool exitRequested = false;
		bool workspaceDirty = false;
		int spawnOffsetCount = 0;
		SwitchModeState switchMode;
	};

	std::function<void()> g_gpuWakeCallback;
	WorkspaceState* g_workspace = nullptr;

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

	std::string currentFractalName(const AppState& app)
	{
		std::string name;
		if (app.frameLayer != nullptr)
			name = app.frameLayer->cf.name;
		else if (app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()))
			name = app.layers[app.activeLayer]->cf.name;
		else if (!app.layers.empty())
			name = app.layers[0]->cf.name;
		return name.empty() ? std::string("Untitled") : name;
	}

	int countLiveLayers(const AppState& app)
	{
		int count = 0;
		for (const auto& lp : app.layers)
			if (lp && !lp->pendingRemoval)
				++count;
		return count;
	}

	AppState* findDoc(WorkspaceState& ws, const uint64_t docId)
	{
		if (docId == 0) return nullptr;
		for (auto& dp : ws.docs)
			if (dp && dp->documentId == docId)
				return dp.get();
		return nullptr;
	}

	AppState& createDocument(WorkspaceState& ws, std::optional<StackSnapshot> initialStack = std::nullopt,
		const bool markClean = true, const bool focusNew = true)
	{
		if (!ws.gpu)
		{
			ws.gpu = std::make_shared<GpuWorker>();
			if (g_gpuWakeCallback)
				ws.gpu->setResultCallback(g_gpuWakeCallback);
		}
		auto doc = std::make_unique<AppState>(ws.gpu);
		if (initialStack.has_value())
		{
			stackFile::requestReplace(*doc, std::move(*initialStack), markClean);
		}
		AppState& ref = *doc;
		ws.docs.push_back(std::move(doc));
		if (focusNew || ws.activeDocId == 0)
		{
			ws.activeDocId = ref.documentId;
			ws.pendingFocusDocId = ref.documentId;
		}
		ws.workspaceDirty = true;
		return ref;
	}

	void ensureWorkspaceReady(WorkspaceState& ws)
	{
		if (ws.docs.empty())
			createDocument(ws, std::nullopt, true, true);
		if (!findDoc(ws, ws.activeDocId))
			ws.activeDocId = ws.docs.front()->documentId;
	}

	AppState& activeDocument(WorkspaceState& ws)
	{
		ensureWorkspaceReady(ws);
		AppState* d = findDoc(ws, ws.activeDocId);
		return d ? *d : *ws.docs.front();
	}

	void destroyDocumentNow(WorkspaceState& ws, const uint64_t docId)
	{
		if (ws.switchMode.active && ws.switchMode.sourceDocId == docId && ws.gpu)
			formulaSwitch::cancel(ws.switchMode, *ws.gpu);

		auto it = std::find_if(ws.docs.begin(), ws.docs.end(),
			[docId](const std::unique_ptr<AppState>& dp) { return dp && dp->documentId == docId; });
		if (it == ws.docs.end())
			return;

		AppState& doc = **it;
		scheduler::releaseAllLayers(doc);
		compositor::releaseGpuState(doc);
		gradientBrowser::releaseTextures(doc.gradientBrowser);
		elementBrowser::releaseTextures(doc.elementBrowser);
		ws.docs.erase(it);

		if (ws.activeDocId == docId && !ws.docs.empty())
		{
			ws.activeDocId = ws.docs.back()->documentId;
			ws.pendingFocusDocId = ws.activeDocId;
		}
		ws.workspaceDirty = true;
	}

	AppState* findNextDirtyDocForAppClose(WorkspaceState& ws)
	{
		for (auto& dp : ws.docs)
		{
			if (!dp) continue;
			const bool alreadyHandled = std::find(
				ws.appCloseHandledDocs.begin(), ws.appCloseHandledDocs.end(), dp->documentId) != ws.appCloseHandledDocs.end();
			if (!alreadyHandled && hasUnsavedChanges(*dp))
				return dp.get();
		}
		return nullptr;
	}

	bool requestWorkspaceClose(WorkspaceState& ws)
	{
		if (ws.exitRequested)
			return true;
		ws.appCloseHandledDocs.clear();
		AppState* dirty = findNextDirtyDocForAppClose(ws);
		if (!dirty)
		{
			ws.closingApp = false;
			ws.closingDocId = 0;
			ws.exitRequested = true;
			return true;
		}
		ws.closingApp = true;
		ws.closingDocId = dirty->documentId;
		ws.activeDocId = dirty->documentId;
		ws.pendingFocusDocId = dirty->documentId;
		ws.workspaceDirty = true;
		return false;
	}

	void requestDocumentClose(WorkspaceState& ws, const uint64_t docId)
	{
		if (ws.docs.size() <= 1)
			return;
		AppState* doc = findDoc(ws, docId);
		if (!doc)
			return;
		if (!hasUnsavedChanges(*doc))
		{
			destroyDocumentNow(ws, docId);
			return;
		}
		ws.closingApp = false;
		ws.closingDocId = docId;
		ws.activeDocId = docId;
		ws.pendingFocusDocId = docId;
		ws.workspaceDirty = true;
	}

	void advanceAppClosePrompt(WorkspaceState& ws)
	{
		ws.appCloseHandledDocs.push_back(ws.closingDocId);
		AppState* nextDirty = findNextDirtyDocForAppClose(ws);
		if (!nextDirty)
		{
			ws.closingApp = false;
			ws.closingDocId = 0;
			ws.exitRequested = true;
		}
		else
		{
			ws.closingDocId = nextDirty->documentId;
			ws.activeDocId = nextDirty->documentId;
			ws.pendingFocusDocId = nextDirty->documentId;
		}
		ws.workspaceDirty = true;
	}

	void drawClosePrompt(WorkspaceState& ws)
	{
		constexpr const char* kClosePromptPopup = "Unsaved Changes";
		AppState* doc = findDoc(ws, ws.closingDocId);
		if (!doc)
		{
			ws.closingDocId = 0;
			ws.closingApp = false;
			return;
		}

		if (!ImGui::IsPopupOpen(kClosePromptPopup))
			ImGui::OpenPopup(kClosePromptPopup);

		if (const ImGuiViewport* vp = ImGui::GetMainViewport())
		{
			ImGui::SetNextWindowViewport(vp->ID);
			ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		}

		bool open = true;
		const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
		if (ImGui::BeginPopupModal(kClosePromptPopup, &open, flags))
		{
			const std::string name = currentFractalName(*doc);
			ImGui::Text("Save changes to \"%s\" before closing?", name.c_str());
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();

			const float buttonW = 100.0f;
			if (ImGui::Button("Save", ImVec2(buttonW, 0.0f)))
			{
				if (saveCLF(*doc))
				{
					ImGui::CloseCurrentPopup();
					if (ws.closingApp)
						advanceAppClosePrompt(ws);
					else
					{
						const uint64_t id = ws.closingDocId;
						ws.closingDocId = 0;
						destroyDocumentNow(ws, id);
					}
				}
				else
				{
					doc->viewportNeedsRefresh = true;
				}
			}
			ImGui::SetItemDefaultFocus();
			ImGui::SameLine();
			if (ImGui::Button("Discard", ImVec2(buttonW, 0.0f)))
			{
				ImGui::CloseCurrentPopup();
				if (ws.closingApp)
					advanceAppClosePrompt(ws);
				else
				{
					const uint64_t id = ws.closingDocId;
					ws.closingDocId = 0;
					destroyDocumentNow(ws, id);
				}
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(buttonW, 0.0f)))
			{
				ws.closingDocId = 0;
				ws.closingApp = false;
				ws.appCloseHandledDocs.clear();
				ImGui::CloseCurrentPopup();
			}

			if (ws.closingDocId != 0 && (!open || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
			{
				ws.closingDocId = 0;
				ws.closingApp = false;
				ws.appCloseHandledDocs.clear();
				ImGui::CloseCurrentPopup();
			}

			ImGui::EndPopup();
		}
	}

	// Stop rendering and raise the error log when anything failed to build or parse.
	bool drawErrorLog(AppState& app, ImFont* font_mono)
	{
		FractalLayer& L = app.active();
		const bool hasError = L.hasError();
		if (hasError)
			app.showErrorWindow = true;
		return showErrorLogWindow(L.cf, L.fractalBuild, L.imgBuild, font_mono, hasError);
	}

	// The dockable tool windows, drawn in a fixed order and bound to the active document.
	void drawPanels(AppState& app, ImFont* font_mono, FrameFocus& focus)
	{
		const std::vector<FractalLayer*>& selected = app.frameSelectedLayers;
		paramExplorer::beginPanels(app);
		focus.note(formulaSettingsWindow(selected, app.paramExplorer, &app), FocusPanel::Formula);
		focus.note(outsideSettingsWindow(selected, app.paramExplorer, &app), FocusPanel::OutsideColoring);
		focus.note(insideSettingsWindow(selected, app.paramExplorer, &app), FocusPanel::InsideColoring);
		focus.note(mappingSettingsWindow(selected, app.paramExplorer, &app), FocusPanel::Mapping);
		focus.note(imageSettingsWindow(app), FocusPanel::None);
		focus.note(flameRenderSettingsWindow(selected), FocusPanel::None);
		focus.note(infoWindow(app, font_mono), FocusPanel::None);
		focus.note(gradientWindow(app), FocusPanel::Gradient);
		focus.note(gradientBrowser::drawBrowserWindow(app), FocusPanel::Gradient);
		focus.note(elementBrowser::drawBrowserWindow(app), FocusPanel::None);
		focus.note(layers::drawLayerWindow(app), FocusPanel::Layers);
		focus.note(paramExplorer::drawExplorerWindow(app), FocusPanel::None);
	}

	void accumulateDocRefreshHint(const AppState& app, FrameRefreshHint& hint,
		const RenderTimer::TimePoint now, double& minRunningElapsed)
	{
		if (app.compositeDirty || app.layerChanged || app.selectionChanged || app.viewportNeedsRefresh)
			hint.needsImmediateNextFrame = true;

		if (app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()) &&
			app.layers[app.activeLayer].get() != app.frameLayer)
		{
			hint.needsImmediateNextFrame = true;
		}
		else if (app.selectedGroupId == 0 && app.selectedLayerKeys.size() != app.frameSelectedLayers.size())
		{
			hint.needsImmediateNextFrame = true;
		}
		else if (app.selectedGroupId != 0 && app.frameSelectedLayers.size() > 1)
		{
			hint.needsImmediateNextFrame = true;
		}
		else if (app.selectedGroupId == 0 && !app.selectedLayerKeys.empty())
		{
			for (const FractalLayer* lp : app.frameSelectedLayers)
			{
				if (std::find(app.selectedLayerKeys.begin(), app.selectedLayerKeys.end(), lp->historyKey) == app.selectedLayerKeys.end())
				{
					hint.needsImmediateNextFrame = true;
					break;
				}
			}
		}

		if (app.history.requestedSteps != 0 || app.stackRequest.kind != StackRequest::Kind::None)
			hint.needsImmediateNextFrame = true;

		if (app.paramExplorer.focusExplorer || app.paramExplorer.focusPreview || app.paramExplorer.textureDirty)
			hint.needsImmediateNextFrame = true;

		if (app.gradientBrowser.focusWindow || app.gradientBrowser.texturesDirty)
			hint.needsImmediateNextFrame = true;

		if (app.elementBrowser.focusWindow || app.elementBrowser.anyTextureDirty || app.elementBrowser.collectionModalOpen)
			hint.needsImmediateNextFrame = true;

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
	}

	FrameRefreshHint computeWorkspaceRefreshHint(const WorkspaceState& ws, const int resultsConsumed)
	{
		FrameRefreshHint hint;
		if (resultsConsumed > 0 || (ws.gpu && ws.gpu->hasPendingResults()) || ws.workspaceDirty ||
			ws.pendingFocusDocId != 0)
		{
			hint.needsImmediateNextFrame = true;
		}

		if (ws.switchMode.focusPreview || ws.switchMode.textureDirty || ws.switchMode.errorPopupOpen)
			hint.needsImmediateNextFrame = true;

		const auto now = RenderTimer::Clock::now();
		double minRunningElapsed = -1.0;

		for (const auto& dp : ws.docs)
		{
			if (dp)
				accumulateDocRefreshHint(*dp, hint, now, minRunningElapsed);
		}

		if (minRunningElapsed >= 0.0)
		{
			if (minRunningElapsed < 10.0)
				hint.requestWakeIn(0.05);
			else if (minRunningElapsed < 60.0)
				hint.requestWakeIn(0.10);
			else
				hint.requestWakeIn(0.50);
		}

		// Flashing Error Log tab when the active document's active layer has an error.
		for (const auto& dp : ws.docs)
		{
			if (dp && dp->documentId == ws.activeDocId)
			{
				if (dp->frameLayer && dp->frameLayer->hasError())
					hint.requestWakeIn(1.0 / 30.0);
				break;
			}
		}

		if (ImGui::GetIO().WantTextInput)
			hint.requestWakeIn(0.25);

		return hint;
	}

	// Physical framebuffer pixels per logical ImGui unit for the current
	// window's platform viewport.
	ImVec2 currentViewportFramebufferScale()
	{
		if (const ImGuiViewport* vp = ImGui::GetWindowViewport())
		{
			if (auto* win = static_cast<GLFWwindow*>(vp->PlatformHandle))
			{
				int winW = 0, winH = 0, fbW = 0, fbH = 0;
				glfwGetWindowSize(win, &winW, &winH);
				glfwGetFramebufferSize(win, &fbW, &fbH);
				if (winW > 0 && winH > 0 && fbW > 0 && fbH > 0)
				{
					return ImVec2(
						static_cast<float>(fbW) / static_cast<float>(winW),
						static_cast<float>(fbH) / static_cast<float>(winH));
				}
			}
		}
		const ImVec2 s = ImGui::GetIO().DisplayFramebufferScale;
		return ImVec2(s.x > 0.0f ? s.x : 1.0f, s.y > 0.0f ? s.y : 1.0f);
	}
}

namespace mainView
{
	void setGpuWakeCallback(std::function<void()> cb)
	{
		g_gpuWakeCallback = std::move(cb);
		if (g_workspace && g_workspace->gpu)
			g_workspace->gpu->setResultCallback(g_gpuWakeCallback);
	}

	bool requestAppClose(AppState& app)
	{
		if (app.exitRequested)
			return true;
		if (!hasUnsavedChanges(app))
		{
			app.closePromptOpen = false;
			app.exitRequested = true;
			return true;
		}
		app.closePromptOpen = true;
		app.viewportNeedsRefresh = true;
		return false;
	}

	bool requestClose()
	{
		if (!g_workspace)
			return true;
		return requestWorkspaceClose(*g_workspace);
	}

	bool shouldExit()
	{
		return g_workspace && g_workspace->exitRequested;
	}

	FrameRefreshHint mainViewPort(ImFont* font_mono)
	{
		static WorkspaceState ws;
		if (!g_workspace)
		{
			g_workspace = &ws;
		}
		ws.workspaceDirty = false;
		ensureWorkspaceReady(ws);

		for (auto& dp : ws.docs)
		{
			dp->viewportNeedsRefresh = false;
			layers::beginFrame(*dp);
		}

		AppState& active = activeDocument(ws);
		if (ws.prevFrameActiveDocId != active.documentId)
		{
			active.layerChanged = true;
			ws.prevFrameActiveDocId = active.documentId;
		}

		// Deferred workspace actions collected during menus, shortcuts, and viewports.
		bool reqNewWindow = false;
		bool reqOpenInNewWindow = false;
		uint64_t reqCloseDocId = 0;
		uint64_t reqFocusDocId = 0;
		uint64_t reqActivateDocId = 0;
		struct SwitchActivateReq { uint64_t docId = 0; SwitchScope scope = SwitchScope::ActiveLayerOnly; };
		std::optional<SwitchActivateReq> reqSwitchActivate;
		struct SwitchPickReq { uint64_t docId = 0; Complex<double> z = { 0., 0. }; };
		std::optional<SwitchPickReq> reqSwitchPick;

		if (ws.closingDocId == 0 && !ws.switchMode.errorPopupOpen)
			scheduler::showCompileModal(active);

		FrameFocus focus;
		focus.note(drawErrorLog(active, font_mono), FocusPanel::None);

		// Build workspace menu hooks for File & Window menus.
		menu::WorkspaceHooks menuHooks;
		menuHooks.newWindow = [&reqNewWindow]() { reqNewWindow = true; };
		menuHooks.openInNewWindow = [&reqOpenInNewWindow]() { reqOpenInNewWindow = true; };
		menuHooks.closeActiveWindow = [&reqCloseDocId, id = active.documentId]() { reqCloseDocId = id; };
		menuHooks.focusWindow = [&reqFocusDocId](const uint64_t id) { reqFocusDocId = id; };
		menuHooks.canCloseActiveWindow = (ws.docs.size() > 1);
		menuHooks.openWindows.reserve(ws.docs.size());
		for (const auto& dp : ws.docs)
		{
			menuHooks.openWindows.push_back({
				dp->documentId,
				currentFractalName(*dp),
				dp->documentId == active.documentId,
				hasUnsavedChanges(*dp)
			});
		}

		menu::drawMainMenuBar(active, &menuHooks);

		// Shortcuts on the active document + workspace shortcuts.
		const bool modalBlocking = (ws.closingDocId != 0) || ws.switchMode.errorPopupOpen;
		if (!modalBlocking)
		{
			input::handleShortcuts(active);
			const ImGuiIO& io = ImGui::GetIO();
			if (!io.WantTextInput)
			{
				if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_N, false))
					reqNewWindow = true;
				if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_O, false))
					reqOpenInNewWindow = true;
				if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_W, false) && ws.docs.size() > 1)
					reqCloseDocId = active.documentId;
				if (ws.switchMode.active && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
					formulaSwitch::cancel(ws.switchMode, *ws.gpu);
				else if (active.paramExplorer.open && active.paramExplorer.pickFromFractal &&
					ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				{
					if (!active.paramExplorer.explorerWindowOpen)
						paramExplorer::close(active);
					else
					{
						active.paramExplorer.pickFromFractal = false;
						active.paramExplorer.mouseOverSourceViewport = false;
						active.paramExplorer.hoveredSourceDocId = 0;
					}
					active.viewportNeedsRefresh = true;
				}
			}
		}

		// Tool panels bound to the currently active document.
		drawPanels(active, font_mono, focus);

		// Cancel Switch Mode if the user activated Parameter Explorer fractal picking.
		if (active.paramExplorer.open && active.paramExplorer.pickFromFractal && ws.switchMode.active)
			formulaSwitch::cancel(ws.switchMode, *ws.gpu);

		for (auto& dp : ws.docs)
			layerSync::applyChanges(*dp);

		// Drain finished GPU jobs once and route each result to its owning
		// preview or document layer.
		std::vector<GpuResult> finished = ws.gpu->takeResults();
		const int resultsConsumed = static_cast<int>(finished.size());
		for (GpuResult& r : finished)
		{
			if (formulaSwitch::applyGpuResult(ws.switchMode, *ws.gpu, r))
				continue;
			bool consumed = false;
			for (auto& dp : ws.docs)
			{
				if (scheduler::applyResult(*dp, r))
				{
					consumed = true;
					break;
				}
			}
			if (!consumed)
				ws.gpu->recycleImage(std::move(r.image));
		}

		// Schedule GPU work: interactive previews first. Pause main/document
		// renders while any preview is actively compiling or rendering samples
		// so previews stay maximally responsive.
		AppState* switchSourceDoc = findDoc(ws, ws.switchMode.sourceDocId);
		formulaSwitch::stepPreview(ws.switchMode, switchSourceDoc, *ws.gpu);
		paramExplorer::stepPreview(active);
		elementBrowser::stepPreview(active);
		const bool elementBrowserRendering = active.elementBrowser.open &&
			(active.elementBrowser.jobsInFlight > 0 || active.elementBrowser.hasPendingThumbnails);
		const bool pauseMainRenders =
			formulaSwitch::isPreviewRendering(ws.switchMode) ||
			paramExplorer::isPreviewRendering(active.paramExplorer) ||
			elementBrowserRendering;
		scheduler::schedulePending(active, false, pauseMainRenders);
		for (auto& dp : ws.docs)
		{
			if (dp.get() != &active)
				scheduler::schedulePending(*dp, false, pauseMainRenders);
		}

		focus.note(paramExplorer::drawPreviewWindow(active), FocusPanel::None);
		focus.note(formulaSwitch::drawPreviewWindow(ws.switchMode, switchSourceDoc, *ws.gpu), FocusPanel::None);

		for (auto& dp : ws.docs)
			compositor::compositeAndUpload(*dp);

		// Render every open fractal document viewport window.
		const bool paramFractalPicking = active.paramExplorer.open && active.paramExplorer.pickFromFractal;
		if (paramFractalPicking)
		{
			active.paramExplorer.mouseOverSourceViewport = false;
			active.paramExplorer.hoveredSourceDocId = 0;
		}
		const ImGuiWindowFlags mainViewFlags = ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
		const ImGuiViewport* mainVp = ImGui::GetMainViewport();
		const bool hadPendingFocus = (ws.pendingFocusDocId != 0);
		for (auto& dp : ws.docs)
		{
			AppState& doc = *dp;
			const clFractal& cf = doc.active().cf;
			const bool isSwitchSource = (ws.switchMode.active && ws.switchMode.sourceDocId == doc.documentId);
			const bool viewportPicking = isSwitchSource || paramFractalPicking;
			const bool unsaved = hasUnsavedChanges(doc);
			const std::string viewTitle = input::formatDocumentViewTitle(
				cf.name, doc.viewportZoomStep, doc.documentId, unsaved);

			if (doc.documentId > 1 && mainVp)
			{
				const float offset = static_cast<float>((doc.documentId - 2) % 6) * 28.0f;
				const float w = std::min(900.0f, std::max(480.0f, mainVp->WorkSize.x * 0.65f));
				const float h = std::min(600.0f, std::max(360.0f, mainVp->WorkSize.y * 0.65f));
				ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
				ImGui::SetNextWindowPos(
					ImVec2(mainVp->WorkPos.x + 80.0f + offset, mainVp->WorkPos.y + 60.0f + offset),
					ImGuiCond_FirstUseEver);
			}
			if (ws.pendingFocusDocId == doc.documentId)
			{
				ImGui::SetNextWindowFocus();
				ws.pendingFocusDocId = 0;
			}

			bool keepOpen = true;
			bool* pOpen = (ws.docs.size() > 1) ? &keepOpen : nullptr;
			const bool viewVisible = ImGui::Begin(viewTitle.c_str(), pOpen, mainViewFlags);
			if (viewVisible)
			{
				const ImVec2 fbScale = currentViewportFramebufferScale();
				const ImGuiViewport* vp = ImGui::GetWindowViewport();
				const ImVec2 vpPos = vp ? vp->Pos : ImVec2(0.0f, 0.0f);
				const ImVec2 itemPos = ImGui::GetCursorScreenPos();
				const ImVec2 imgOrigin = input::snapToPhysicalPixel(itemPos, vpPos, fbScale);

				input::handleViewportWheel(doc, imgOrigin);
				const ImVec2 displaySize = input::computeViewportDisplaySize(cf.image.size, doc.viewportZoomStep, fbScale);
				input::handleMouse(doc, imgOrigin, displaySize, viewportPicking);

				const GLuint mainPreviewTex = (doc.documentId == active.documentId)
					? paramExplorer::mainViewPreviewTexture(doc)
					: 0;
				const GLuint displayTex = (mainPreviewTex != 0) ? mainPreviewTex : compositor::viewportTexture(doc);

				ImGui::InvisibleButton("##main_view_canvas", displaySize,
					ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
				const bool canvasHovered = ImGui::IsItemHovered();
				const ImVec2 imgMax(imgOrigin.x + displaySize.x, imgOrigin.y + displaySize.y);
				if (displayTex != 0)
					ImGui::GetWindowDrawList()->AddImage((ImTextureID)(intptr_t)displayTex, imgOrigin, imgMax);
				if (mainPreviewTex != 0 ||
					(doc.documentId == active.documentId && paramFractalPicking && active.paramExplorer.useMainView))
				{
					paramExplorer::drawMainViewPreviewOverlay(doc, imgOrigin, displaySize);
				}

				// Interactive Switch Mode coordinate picking over the source viewport.
				if (isSwitchSource)
				{
					const ImGuiIO& io = ImGui::GetIO();
					const bool navDragging = doc.nav.draggingCenter || doc.nav.draggingZoom || doc.nav.draggingRotate;
					const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
					if (canvasHovered && !navDragging && !popupOpen && displaySize.x > 0.f && displaySize.y > 0.f)
					{
						const double imgX = static_cast<double>(io.MousePos.x - imgOrigin.x) *
							static_cast<double>(cf.image.size.x) / static_cast<double>(displaySize.x);
						const double imgY = static_cast<double>(io.MousePos.y - imgOrigin.y) *
							static_cast<double>(cf.image.size.y) / static_cast<double>(displaySize.y);
						const Complex<double> pickedZ = cf.image.image2complex(cl_double2{ imgX, imgY });
						ws.switchMode.hoveredZ = pickedZ;
						ws.switchMode.hasHoveredZ = true;
						ws.switchMode.hoveredScreenPos = io.MousePos;
						ws.switchMode.mouseOverSourceViewport = true;

						const bool anyModifier = (io.KeyCtrl || io.KeyShift || io.KeyAlt);
						if (!anyModifier)
						{
							ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
							if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
								reqSwitchPick = SwitchPickReq{ doc.documentId, pickedZ };
						}
					}
					else
					{
						ws.switchMode.mouseOverSourceViewport = false;
					}
					formulaSwitch::drawSourceViewportOverlay(ws.switchMode, imgOrigin, displaySize);
				}
				// Cross-window Parameter Explorer picking: hover ANY open fractal window
				// to preview its complex coordinate on the active document's target parameter,
				// and click to apply without switching the active document.
				else if (paramFractalPicking)
				{
					ParamExplorerState& ex = active.paramExplorer;
					const ImGuiIO& io = ImGui::GetIO();
					const bool navDragging = doc.nav.draggingCenter || doc.nav.draggingZoom || doc.nav.draggingRotate;
					const bool popupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
					if (canvasHovered && !navDragging && !popupOpen && displaySize.x > 0.f && displaySize.y > 0.f)
					{
						const double imgX = static_cast<double>(io.MousePos.x - imgOrigin.x) *
							static_cast<double>(cf.image.size.x) / static_cast<double>(displaySize.x);
						const double imgY = static_cast<double>(io.MousePos.y - imgOrigin.y) *
							static_cast<double>(cf.image.size.y) / static_cast<double>(displaySize.y);
						const Complex<double> hoveredZ = cf.image.image2complex(cl_double2{ imgX, imgY });

						Complex<double> curVal = ex.lastKnownCurrentValue;
						paramExplorer::readParamValue(active.active().cf, ex.target, curVal);
						const Complex<double> projected = paramExplorer::projectPickedComplex(
							hoveredZ, ex.target.kind, ex.scalarPickComponent, curVal, ex.axisLock);

						if (!ex.hasHoveredValue || projected.x != ex.hoveredValue.x || projected.y != ex.hoveredValue.y)
							active.viewportNeedsRefresh = true;

						ex.hoveredValue = projected;
						ex.hasHoveredValue = true;
						ex.hoveredSourceDocId = doc.documentId;
						ex.hoveredSourceScreenPos = io.MousePos;
						ex.hoveredSourceZ = hoveredZ;
						ex.mouseOverSourceViewport = true;

						const bool anyModifier = (io.KeyCtrl || io.KeyShift || io.KeyAlt);
						if (!anyModifier)
						{
							ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
							if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
							{
								if (paramExplorer::writeParamValue(active.active().cf, ex.target, projected))
								{
									paramExplorer::readParamValue(active.active().cf, ex.target, ex.lastKnownCurrentValue);
									active.active().markChanged(Change::Render);
									active.viewportNeedsRefresh = true;
								}
							}
						}
					}
					paramExplorer::drawFractalPickSourceOverlay(active, doc.documentId, imgOrigin, displaySize);
				}

				// Right-click context menu on the fractal viewport.
				if (ImGui::BeginPopupContextItem("##viewport_context_menu"))
				{
					if (!paramFractalPicking && doc.documentId != ws.activeDocId)
						reqActivateDocId = doc.documentId;

					if (paramFractalPicking)
					{
						ParamExplorerState& ex = active.paramExplorer;
						if (ImGui::MenuItem("Exit Parameter Picking", "Esc"))
						{
							if (!ex.explorerWindowOpen)
								paramExplorer::close(active);
							else
							{
								ex.pickFromFractal = false;
								ex.mouseOverSourceViewport = false;
								ex.hoveredSourceDocId = 0;
							}
							active.viewportNeedsRefresh = true;
						}
						if (ex.target.kind != ParamKind::Complex)
						{
							if (ImGui::BeginMenu("Pick Component"))
							{
								if (ImGui::MenuItem("Re(z)", nullptr, ex.scalarPickComponent == ScalarPickComponent::Real))
									ex.scalarPickComponent = ScalarPickComponent::Real;
								if (ImGui::MenuItem("Im(z)", nullptr, ex.scalarPickComponent == ScalarPickComponent::Imag))
									ex.scalarPickComponent = ScalarPickComponent::Imag;
								if (ImGui::MenuItem("|z|", nullptr, ex.scalarPickComponent == ScalarPickComponent::Magnitude))
									ex.scalarPickComponent = ScalarPickComponent::Magnitude;
								ImGui::EndMenu();
							}
						}
						else
						{
							if (ImGui::MenuItem("Lock Re", nullptr, ex.axisLock == ComplexAxisLock::Real))
								ex.axisLock = paramExplorer::toggleComplexAxisLock(ex.axisLock, ComplexAxisLock::Real);
							if (ImGui::MenuItem("Lock Im", nullptr, ex.axisLock == ComplexAxisLock::Imag))
								ex.axisLock = paramExplorer::toggleComplexAxisLock(ex.axisLock, ComplexAxisLock::Imag);
						}
						if (ImGui::MenuItem("Use Main View Preview", nullptr, ex.useMainView))
						{
							ex.useMainView = !ex.useMainView;
							paramExplorer::setUseMainViewPreference(ex.useMainView);
							ex.previewOpen = !ex.useMainView;
							ex.focusPreview = !ex.useMainView;
							active.viewportNeedsRefresh = true;
						}
						if (!ex.explorerWindowOpen && ImGui::MenuItem("Open Grid Explorer"))
						{
							ex.explorerWindowOpen = true;
							ex.focusExplorer = true;
							active.viewportNeedsRefresh = true;
						}
						ImGui::Separator();
					}

					if (isSwitchSource)
					{
						if (ImGui::MenuItem("Exit Switch Mode", "Esc"))
							formulaSwitch::cancel(ws.switchMode, *ws.gpu);
						ImGui::Separator();
					}

					const fragment::SwitchSpec& swSpec = cf.switchSpec;
					if (swSpec.present)
					{
						const std::string targetLabel = swSpec.targetFormula.empty()
							? std::string("...")
							: formulaSwitch::formulaDisplayName(swSpec.targetFormula);
						const bool needsPick = swSpec.needsCoordinatePick();
						const std::string itemLabel = needsPick
							? ("Switch Mode (-> " + targetLabel + ")")
							: ("Switch to " + targetLabel);

						if (countLiveLayers(doc) <= 1)
						{
							if (ImGui::MenuItem(itemLabel.c_str()))
								reqSwitchActivate = SwitchActivateReq{ doc.documentId, SwitchScope::ActiveLayerOnly };
						}
						else
						{
							if (ImGui::BeginMenu(itemLabel.c_str()))
							{
								if (ImGui::MenuItem("Active Layer Only"))
									reqSwitchActivate = SwitchActivateReq{ doc.documentId, SwitchScope::ActiveLayerOnly };
								if (ImGui::MenuItem("Full Layer Stack"))
									reqSwitchActivate = SwitchActivateReq{ doc.documentId, SwitchScope::FullStack };
								ImGui::EndMenu();
							}
						}
					}
					else
					{
						ImGui::BeginDisabled();
						ImGui::MenuItem("Switch Mode (unavailable)");
						ImGui::EndDisabled();
						if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
							ImGui::SetTooltip("The current formula has no __switch: section.");
					}

					ImGui::Separator();
					const bool docHasImage = (compositor::viewportTexture(doc) != 0);
					if (ImGui::MenuItem("Copy Image", "Ctrl+Shift+C", false, docHasImage))
						clipboardOps::copyMergedImage(doc);
					ImGui::EndPopup();
				}

				doc.viewportHovered = canvasHovered;
				const bool winFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
				if (winFocused)
				{
					if (!hadPendingFocus && !paramFractalPicking && doc.documentId != ws.activeDocId)
						reqActivateDocId = doc.documentId;
					focus.note(true, FocusPanel::MainView);
				}
			}
			else
			{
				doc.viewportHovered = false;
				doc.viewportWheelAccum = 0.0f;
				if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
				{
					doc.dragFromViewport = false;
					doc.viewportPanning = false;
				}
			}
			ImGui::End();

			if (pOpen && !keepOpen)
				reqCloseDocId = doc.documentId;
		}

		// Execute deferred workspace actions safely outside the viewport loop.
		if (reqActivateDocId != 0 && findDoc(ws, reqActivateDocId))
		{
			ws.activeDocId = reqActivateDocId;
			ws.workspaceDirty = true;
		}
		if (reqFocusDocId != 0 && findDoc(ws, reqFocusDocId))
		{
			ws.activeDocId = reqFocusDocId;
			ws.pendingFocusDocId = reqFocusDocId;
			ws.workspaceDirty = true;
		}
		if (reqSwitchActivate.has_value())
		{
			if (AppState* srcDoc = findDoc(ws, reqSwitchActivate->docId))
			{
				StackSnapshot immediateStack;
				bool openImmediate = false;
				if (formulaSwitch::activate(ws.switchMode, *srcDoc, reqSwitchActivate->scope,
					immediateStack, openImmediate))
				{
					if (openImmediate && !immediateStack.layers.empty())
						createDocument(ws, std::move(immediateStack), true, true);
				}
				ws.workspaceDirty = true;
			}
		}
		if (reqSwitchPick.has_value())
		{
			if (AppState* srcDoc = findDoc(ws, reqSwitchPick->docId))
			{
				StackSnapshot switchedStack = formulaSwitch::buildSwitchedStack(
					*srcDoc, ws.switchMode.validation, &reqSwitchPick->z, ws.switchMode.scope);
				if (!switchedStack.layers.empty())
				{
					const bool keepOpen = ws.switchMode.keepOpenAfterClick;
					createDocument(ws, std::move(switchedStack), true, !keepOpen);
					if (!keepOpen)
						formulaSwitch::cancel(ws.switchMode, *ws.gpu);
				}
				ws.workspaceDirty = true;
			}
		}
		if (reqNewWindow)
		{
			createDocument(ws, std::nullopt, true, true);
		}
		if (reqOpenInNewWindow)
		{
			StackSnapshot stack;
			if (openCLFToStack(stack))
				createDocument(ws, std::move(stack), true, true);
		}
		if (reqCloseDocId != 0)
		{
			requestDocumentClose(ws, reqCloseDocId);
		}

		// Modal dialogs (unsaved-changes close confirmation and switch validation errors).
		drawClosePrompt(ws);
		formulaSwitch::drawErrorPopup(ws.switchMode);

		if (focus.anyFocused)
			activeDocument(ws).focusedPanel = focus.panel;

		return computeWorkspaceRefreshHint(ws, resultsConsumed);
	}
};
