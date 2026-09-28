#include "app_menu.h"

#include "clipboard.h"
#include "compositor.h"
#include "fileOperations.h"
#include "history.h"
#include "selectFile.h"
#include "stack_file.h"

namespace menu
{
	void drawMainMenuBar(AppState& app)
	{
		FractalLayer& L = app.active();
		clFractal& cf = L.cf;

		if (ImGui::BeginMainMenuBar())
		{
			if (ImGui::BeginMenu("File"))
			{
				if (ImGui::MenuItem("New", "Ctrl+N"))
					newCLF(app);
				if (ImGui::MenuItem("Open", "Ctrl+O"))
					openCLF(app);
				if (ImGui::MenuItem("Import as layer"))
					importCLF(app);
				if (ImGui::MenuItem("Save As", "Ctrl+Shift+S"))
					saveCLF(app);
				if (ImGui::MenuItem("Export Image", "Ctrl+E"))
					savePNG(compositor::readViewport(app), cf.image.size);
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("Edit"))
			{
				if (ImGui::MenuItem("Undo", "Ctrl+Z"))
				{
					undo(app);
				}
				if (ImGui::MenuItem("Redo", "Ctrl+Y"))
				{
					redo(app);
				}
				if (ImGui::MenuItem("Copy layer"))
					CopyStringToClipboard(json(cf.toExport()).dump(4));
				if (ImGui::MenuItem("Copy all layers"))
					CopyStringToClipboard(stackFile::toJson(app).dump(4));
				// A single fractal replaces the selected layer's; copied layers
				// are added on top of the stack.
				if (ImGui::MenuItem("Paste"))
				{
					try {
						const json pasted = json::parse(ReadStringFromClipboard());
						if (pasted.is_object() && pasted.contains("layers"))
							stackFile::requestImport(app, stackFile::fromJson(pasted, L.name));
						else
						{
							clFractal fractal(pasted.get<clFractalContainer>());
							fractal.name = cf.name;
							cf = fractal;
							L.markChanged(Change::Replaced);
						}
					}
					catch (const std::exception& e) {
						showErrorMessage("Paste", std::string("The clipboard does not hold a fractal or layers:\n") + e.what());
					}
				}
				if (ImGui::MenuItem("TODO: Copy Image"))
				{
					// redo
				}
				ImGui::EndMenu();
			}
			if (ImGui::BeginMenu("Fractal"))
			{
				if (ImGui::MenuItem("Reset Location"))
				{
					cf.image.center.x = 0.;
					cf.image.center.y = 0.;
					cf.image.zoom = 1.;
					cf.image.angle = 0.;
					L.markChanged(Change::Navigation);
				}
				ImGui::EndMenu();
			}
				ImGui::EndMainMenuBar();
		}
	}
}
