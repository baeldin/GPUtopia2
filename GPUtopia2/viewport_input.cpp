#include "viewport_input.h"

#include <iostream>

#include "log.h"

#include "clipboard_ops.h"
#include "compositor.h"
#include "fileOperations.h"
#include "history.h"

namespace input
{
	void handleShortcuts(AppState& app)
	{
		FractalLayer& L = app.active();
		clFractal& cf = L.cf;
		ImGuiIO& io = ImGui::GetIO();
		// While a text field has the keyboard, Ctrl+Z and friends are its own
		// (ImGui's text undo), not the application's.
		if (io.WantTextInput)
			return;
		// Check if Ctrl is held and the key was just pressed (without auto-repeat):
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_N, false))
			newCLF(app);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false))
			openCLF(app);
		if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S, false))
			saveCLF(app);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_E, false))
			savePNG(compositor::readViewport(app), cf.image.size);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
		{
			undo(app);
		}
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
		{
			redo(app);
		}
		// Copy / Paste: Shift+Ctrl+C always copies the merged viewport image;
		// Ctrl+C / Ctrl+V act on whichever UI panel currently has focus.
		if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_C, false))
		{
			clipboardOps::copyMergedImage(app);
		}
		else if (io.KeyCtrl && !io.KeyShift && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
		{
			if (ImGui::IsKeyPressed(ImGuiKey_C, false))
				clipboardOps::copyFromPanel(app, app.focusedPanel);
			if (ImGui::IsKeyPressed(ImGuiKey_V, false))
				clipboardOps::pasteIntoPanel(app, app.focusedPanel, true);
		}
	}

	void handleMouse(AppState& app)
	{
		FractalLayer& L = app.active();
		clFractal& cf = L.cf;
		fractalNavigationParameters& nav = app.nav;
		ImGuiIO& io = ImGui::GetIO();

		// Navigation drags only start on the fractal image; a Ctrl-drag on a
		// slider elsewhere must not pan. The hover state is from the previous
		// frame, as the image is drawn after this.
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
			app.dragFromViewport = app.viewportHovered;
		if (app.dragFromViewport && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			if (io.KeyCtrl)
			{
				dragPan(cf, nav, io);
				compositor::drawNavigationPreview(app, compositor::Preview::Pan);
			}
			else if (io.KeyShift)
			{
				dragZoom(cf, nav, io);
				nav.dragStart.x = (int)((io.MousePos.x - ImGui::GetCursorScreenPos().x - ImGui::GetMouseDragDelta(0).x)); // / zoom_factor);
				nav.dragStart.y = (int)((io.MousePos.y - ImGui::GetCursorScreenPos().y - ImGui::GetMouseDragDelta(0).y)); // / zoom_factor);
				nav.newImgCenter = imgCoordinateCenterAfterZoom(cf, nav);
				nav.newSubplaneCenter = cf.image.image2complex(nav.newImgCenter);
				compositor::drawNavigationPreview(app, compositor::Preview::Zoom);
			}
			else if (io.KeyAlt)
			{
				nav.dragStart.x = (int)((io.MousePos.x - ImGui::GetCursorScreenPos().x - ImGui::GetMouseDragDelta(0).x)); // / zoom_factor);
				nav.dragStart.y = (int)((io.MousePos.y - ImGui::GetCursorScreenPos().y - ImGui::GetMouseDragDelta(0).y)); // / zoom_factor);
				dragRotate(cf, nav, io);
				compositor::drawNavigationPreview(app, compositor::Preview::Rotate);
			}
		}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && nav.draggingCenter)
		{
			nav.draggingCenter = false;
			nav.centerOffset = get_complex_offset(nav.dragOffset.x, nav.dragOffset.y, cf);
			cf.image.center.x += nav.centerOffset.x;
			cf.image.center.y += nav.centerOffset.y;
			// Linked layers are moved by layerSync::applyChanges next frame.
			L.markChanged(Change::Navigation);
		}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && nav.draggingZoom)
		{
			nav.draggingZoom = false;
			// calculate coordinate of pixel in the middle of the displayed image
			cf.image.center = nav.newSubplaneCenter;
			cf.image.zoom *= nav.dragZoomFactor;
			// Linked layers follow via layerSync::applyChanges next frame.
			L.markChanged(Change::Navigation);
			logOut(LogLevel::Trace) << "cf.image.center.x " << cf.image.center.x << "\n";
			logOut(LogLevel::Trace) << "cf.image.center.y " << cf.image.center.y << "\n";
			logOut(LogLevel::Trace) << "cf.image.zoom " << cf.image.zoom << "\n";
		}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && nav.draggingRotate)
		{
			nav.draggingRotate = false;
			// calculate coordinate of pixel in the middle of the displayed image
			cf.image.angle += 180. / CL_M_PI * nav.dragAngle;
			// Linked layers follow via layerSync::applyChanges next frame.
			L.markChanged(Change::Navigation);
		}
	}
}
