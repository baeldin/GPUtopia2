#include "app_menu.h"

#include "clipboard_ops.h"
#include "compositor.h"
#include "element_browser.h"
#include "fileOperations.h"
#include "gradient_browser.h"
#include "history.h"

namespace menu
{
	void drawMainMenuBar(AppState& app, const WorkspaceHooks* workspace)
	{
		FractalLayer& L = app.active();
		clFractal& cf = L.cf;

		if (ImGui::BeginMainMenuBar())
		{
			if (ImGui::BeginMenu("File"))
			{
				if (ImGui::MenuItem("New", "Ctrl+N"))
					newCLF(app);
				if (workspace && workspace->newWindow)
				{
					if (ImGui::MenuItem("New Window", "Ctrl+Shift+N"))
						workspace->newWindow();
				}
				if (ImGui::MenuItem("Open", "Ctrl+O"))
					openCLF(app);
				if (workspace && workspace->openInNewWindow)
				{
					if (ImGui::MenuItem("Open in New Window", "Ctrl+Shift+O"))
						workspace->openInNewWindow();
				}
				if (ImGui::MenuItem("Browse...", "Ctrl+B"))
					elementBrowser::open(app, BrowserCategory::Parameters);
				if (ImGui::MenuItem("Import as layer"))
					importCLF(app);
				if (ImGui::MenuItem("Save As", "Ctrl+Shift+S"))
					saveCLF(app);
				if (ImGui::MenuItem("Save to Collection..."))
					elementBrowser::openSaveCollectionModal(app);
				if (ImGui::MenuItem("Append to Parameter File..."))
					elementBrowser::openAppendParameterModal(app);
				if (ImGui::MenuItem("Export Image", "Ctrl+E"))
				{
					clSize imgSize(0, 0);
					const std::vector<uint8_t> rgba = compositor::readViewport(app, &imgSize);
					savePNG(rgba, imgSize, cf.name);
				}
				ImGui::Separator();
				if (ImGui::MenuItem("Import Gradient..."))
					gradientBrowser::openImportDialog(app);
				if (ImGui::MenuItem("Export Gradient..."))
					gradientBrowser::exportGradientDialog(app);
				if (ImGui::MenuItem("Append Gradient to .ugr..."))
					gradientBrowser::appendGradientDialog(app);
				if (workspace && workspace->closeActiveWindow)
				{
					ImGui::Separator();
					if (ImGui::MenuItem("Close Window", "Ctrl+W", false, workspace->canCloseActiveWindow))
						workspace->closeActiveWindow();
				}
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("Edit"))
			{
				if (ImGui::MenuItem("Undo", "Ctrl+Z"))
					undo(app);
				if (ImGui::MenuItem("Redo", "Ctrl+Y"))
					redo(app);
				ImGui::Separator();

				const FocusPanel panel = app.focusedPanel;
				const bool canCopy = clipboardOps::canCopyFromPanel(app, panel);
				if (ImGui::MenuItem(clipboardOps::copyLabel(app, panel), "Ctrl+C", false, canCopy))
					clipboardOps::copyFromPanel(app, panel);

				// Inspect the OS clipboard once when the menu opens so we avoid
				// per-frame X11 selection round-trips while the menu stays open.
				static clipboardOps::ContentKind cachedClipKind = clipboardOps::ContentKind::None;
				if (ImGui::IsWindowAppearing())
					cachedClipKind = clipboardOps::inspectClipboard();

				const bool canPaste = clipboardOps::canPasteKindIntoPanel(cachedClipKind, panel);
				if (ImGui::MenuItem(clipboardOps::pasteLabel(cachedClipKind), "Ctrl+V", false, canPaste))
					clipboardOps::pasteIntoPanel(app, panel, true);
				if (!canPaste && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					const std::string reason = clipboardOps::pasteDisabledReason(cachedClipKind, panel);
					if (!reason.empty())
						ImGui::SetTooltip("%s", reason.c_str());
				}

				ImGui::Separator();
				const bool hasImage = (compositor::viewportTexture(app) != 0);
				if (ImGui::MenuItem("Copy Image", "Ctrl+Shift+C", false, hasImage))
					clipboardOps::copyMergedImage(app);

				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("Fractal"))
			{
				if (ImGui::MenuItem("Reset Location"))
				{
					const auto& selected = app.frameSelectedLayers;
					if (selected.size() > 1)
					{
						for (FractalLayer* lp : selected)
						{
							lp->cf.image.center.x = 0.;
							lp->cf.image.center.y = 0.;
							lp->cf.image.zoom = 1.;
							lp->cf.image.angle = 0.;
							lp->markChanged(Change::Render);
						}
					}
					else
					{
						cf.image.center.x = 0.;
						cf.image.center.y = 0.;
						cf.image.zoom = 1.;
						cf.image.angle = 0.;
						L.markChanged(Change::Navigation);
					}
				}
				ImGui::EndMenu();
			}
			if (workspace && !workspace->openWindows.empty())
			{
				if (ImGui::BeginMenu("Window"))
				{
					for (const OpenWindowEntry& entry : workspace->openWindows)
					{
						const std::string label = (entry.unsaved ? (entry.title + "*") : entry.title)
							+ "##win_" + std::to_string(entry.documentId);
						if (ImGui::MenuItem(label.c_str(), nullptr, entry.active))
						{
							if (workspace->focusWindow)
								workspace->focusWindow(entry.documentId);
						}
					}
					ImGui::EndMenu();
				}
			}
			ImGui::EndMainMenuBar();
		}
	}
}
