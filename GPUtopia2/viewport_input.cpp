#include "viewport_input.h"

#include <iostream>

#include "log.h"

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
			newCLF(L);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false))
			openCLF(L);
		if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S, false))
			saveCLF(cf);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_E, false))
			savePNG(app.textureColors, cf.image.size);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
		{
			undo(L);
		}
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
		{
			redo(L);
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
				app.imgBlocked = true;
				dragPan(cf, nav, io);
				offsetImageInBox(app.textureColors, app.navPreviewImage, cf, nav);
				refreshTexture(app.textureID, cf.image.size.x, cf.image.size.y, app.navPreviewImage);
			}
			else if (io.KeyShift)
			{
				app.imgBlocked = true;
				dragZoom(cf, nav, io);
				nav.dragStart.x = (int)((io.MousePos.x - ImGui::GetCursorScreenPos().x - ImGui::GetMouseDragDelta(0).x)); // / zoom_factor);
				nav.dragStart.y = (int)((io.MousePos.y - ImGui::GetCursorScreenPos().y - ImGui::GetMouseDragDelta(0).y)); // / zoom_factor);
				nav.newImgCenter = imgCoordinateCenterAfterZoom(cf, nav);
				nav.newSubplaneCenter = cf.image.image2complex(nav.newImgCenter);
				zoomImageInBox(app.textureColors, app.navPreviewImage, cf, nav);
				refreshTexture(app.textureID, cf.image.size.x, cf.image.size.y, app.navPreviewImage);
			}
			else if (io.KeyAlt)
			{
				app.imgBlocked = true;
				nav.dragStart.x = (int)((io.MousePos.x - ImGui::GetCursorScreenPos().x - ImGui::GetMouseDragDelta(0).x)); // / zoom_factor);
				nav.dragStart.y = (int)((io.MousePos.y - ImGui::GetCursorScreenPos().y - ImGui::GetMouseDragDelta(0).y)); // / zoom_factor);
				dragRotate(cf, nav, io);
				rotateImageInBox(app.textureColors, app.navPreviewImage, cf, nav);
				refreshTexture(app.textureID, cf.image.size.x, cf.image.size.y, app.navPreviewImage);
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
			app.textureColors = app.navPreviewImage;
			app.imgBlocked = false;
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
			app.textureColors = app.navPreviewImage;
			app.imgBlocked = false;
		}
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && nav.draggingRotate)
		{
			nav.draggingRotate = false;
			// calculate coordinate of pixel in the middle of the displayed image
			cf.image.angle += 180. / CL_M_PI * nav.dragAngle;
			// Linked layers follow via layerSync::applyChanges next frame.
			L.markChanged(Change::Navigation);
			app.textureColors = app.navPreviewImage;
			app.imgBlocked = false;
		}
	}
}
