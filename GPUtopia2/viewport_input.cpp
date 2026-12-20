#include "viewport_input.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>

#include "log.h"

#include "clipboard_ops.h"
#include "compositor.h"
#include "element_browser.h"
#include "fileOperations.h"
#include "history.h"

namespace input
{
	int clampViewportZoomStep(const int step)
	{
		return std::clamp(step, kMinViewportZoomStep, kMaxViewportZoomStep);
	}

	double viewportZoomFactor(const int step)
	{
		const int clamped = clampViewportZoomStep(step);
		if (clamped >= 0)
			return static_cast<double>(clamped + 1);
		return 1.0 / static_cast<double>(1 - clamped);
	}

	std::string formatMainViewTitle(const std::string& name, const int zoomStep)
	{
		static const std::string kDefaultName = "Untitled";
		const std::string& displayName = name.empty() ? kDefaultName : name;
		const double pct = viewportZoomFactor(zoomStep) * 100.0;
		char buf[64];
		std::snprintf(buf, sizeof(buf), " (%.2f%%)###Main View", pct);
		return displayName + buf;
	}

	std::string formatDocumentViewTitle(const std::string& name, const int zoomStep,
		const uint64_t documentId, const bool unsaved)
	{
		static const std::string kDefaultName = "Untitled";
		const std::string& displayName = name.empty() ? kDefaultName : name;
		const double pct = viewportZoomFactor(zoomStep) * 100.0;
		char buf[96];
		if (documentId <= 1)
			std::snprintf(buf, sizeof(buf), "%s (%.2f%%)###Main View", unsaved ? "*" : "", pct);
		else
			std::snprintf(buf, sizeof(buf), "%s (%.2f%%)###Fractal View %llu",
				unsaved ? "*" : "", pct, static_cast<unsigned long long>(documentId));
		return displayName + buf;
	}

	ImVec2 computeViewportDisplaySize(const clSize& imageSize, const int zoomStep, const ImVec2& fbScale)
	{
		const float sx = (fbScale.x > 0.0f) ? fbScale.x : 1.0f;
		const float sy = (fbScale.y > 0.0f) ? fbScale.y : 1.0f;
		const int clampedStep = clampViewportZoomStep(zoomStep);
		const double zoom = viewportZoomFactor(clampedStep);
		float physW = static_cast<float>(static_cast<double>(std::max(imageSize.x, 1)) * zoom);
		float physH = static_cast<float>(static_cast<double>(std::max(imageSize.y, 1)) * zoom);
		if (clampedStep < 0)
		{
			physW = std::max(1.0f, std::round(physW));
			physH = std::max(1.0f, std::round(physH));
		}
		return ImVec2(physW / sx, physH / sy);
	}

	ImVec2 snapToPhysicalPixel(const ImVec2& screenPos, const ImVec2& viewportPos, const ImVec2& fbScale)
	{
		const float sx = (fbScale.x > 0.0f) ? fbScale.x : 1.0f;
		const float sy = (fbScale.y > 0.0f) ? fbScale.y : 1.0f;
		return ImVec2(
			viewportPos.x + std::round((screenPos.x - viewportPos.x) * sx) / sx,
			viewportPos.y + std::round((screenPos.y - viewportPos.y) * sy) / sy);
	}

	ImVec2 computeZoomedScroll(const ImVec2& mousePos, const ImVec2& imgOrigin,
		const ImVec2& currentScroll, const double oldZoom, const double newZoom)
	{
		if (oldZoom <= 0.0 || newZoom <= 0.0)
			return currentScroll;
		const double ratio = newZoom / oldZoom;
		const float mouseInContentX = mousePos.x - (imgOrigin.x + currentScroll.x);
		const float mouseInContentY = mousePos.y - (imgOrigin.y + currentScroll.y);
		const double oldOffsetX = static_cast<double>(mousePos.x - imgOrigin.x);
		const double oldOffsetY = static_cast<double>(mousePos.y - imgOrigin.y);
		const float newScrollX = std::max(0.0f, static_cast<float>(oldOffsetX * ratio - mouseInContentX));
		const float newScrollY = std::max(0.0f, static_cast<float>(oldOffsetY * ratio - mouseInContentY));
		return ImVec2(newScrollX, newScrollY);
	}

	void handleShortcuts(AppState& app)
	{
		FractalLayer& L = app.active();
		clFractal& cf = L.cf;
		ImGuiIO& io = ImGui::GetIO();
		// While a text field has the keyboard, Ctrl+Z and friends are its own
		// (ImGui's text undo), not the application's. Ignore shortcuts while
		// the close confirmation prompt is open as well.
		if (io.WantTextInput || app.closePromptOpen)
			return;
		// Check if Ctrl is held and the key was just pressed (without auto-repeat):
		if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_N, false))
			newCLF(app);
		if (io.KeyCtrl && !io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_O, false))
			openCLF(app);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_B, false))
			elementBrowser::open(app, app.elementBrowser.category);
		if (io.KeyCtrl && io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_S, false))
			saveCLF(app);
		if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_E, false))
		{
			clSize imgSize(0, 0);
			const std::vector<uint8_t> rgba = compositor::readViewport(app, &imgSize);
			savePNG(rgba, imgSize, cf.name);
		}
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

	void handleViewportWheel(AppState& app, const ImVec2& imgOrigin)
	{
		if (!ImGui::IsWindowHovered())
		{
			app.viewportWheelAccum = 0.0f;
			return;
		}
		const ImGuiIO& io = ImGui::GetIO();
		if (io.MouseWheel == 0.0f)
			return;

		if ((io.MouseWheel > 0.0f && app.viewportWheelAccum < 0.0f) ||
			(io.MouseWheel < 0.0f && app.viewportWheelAccum > 0.0f))
		{
			app.viewportWheelAccum = 0.0f;
		}
		app.viewportWheelAccum += io.MouseWheel;
		const int deltaSteps = static_cast<int>(std::trunc(app.viewportWheelAccum));
		if (deltaSteps == 0)
			return;
		app.viewportWheelAccum -= static_cast<float>(deltaSteps);

		const int oldStep = app.viewportZoomStep;
		const int newStep = clampViewportZoomStep(oldStep + deltaSteps);
		if (newStep == oldStep)
		{
			app.viewportWheelAccum = 0.0f;
			return;
		}

		const double oldZoom = viewportZoomFactor(oldStep);
		const double newZoom = viewportZoomFactor(newStep);
		const ImVec2 currentScroll(ImGui::GetScrollX(), ImGui::GetScrollY());
		const ImVec2 newScroll = computeZoomedScroll(io.MousePos, imgOrigin, currentScroll, oldZoom, newZoom);
		app.viewportZoomStep = newStep;
		ImGui::SetScrollX(newScroll.x);
		ImGui::SetScrollY(newScroll.y);
		if (app.viewportPanning)
			app.viewportPanScroll = newScroll;
		app.viewportNeedsRefresh = true;
	}

	void handleMouse(AppState& app, const ImVec2& imgOrigin, const ImVec2& displaySize,
		const bool switchModePicking)
	{
		FractalLayer& L = app.active();
		clFractal& cf = L.cf;
		fractalNavigationParameters& nav = app.nav;
		ImGuiIO& io = ImGui::GetIO();

		const ImVec2 imgPerLogical(
			displaySize.x > 0.0f ? static_cast<float>(cf.image.size.x) / displaySize.x : 1.0f,
			displaySize.y > 0.0f ? static_cast<float>(cf.image.size.y) / displaySize.y : 1.0f);

		// Navigation drags only start on the fractal image; a Ctrl-drag on a
		// slider elsewhere must not pan. The hover state is from the previous
		// frame, as the image is drawn after this.
		if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			app.dragFromViewport = app.viewportHovered;
			const bool hasScrollbars = (ImGui::GetScrollMaxX() > 0.0f || ImGui::GetScrollMaxY() > 0.0f);
			const bool anyModifier = (io.KeyCtrl || io.KeyShift || io.KeyAlt);
			if (!switchModePicking && app.viewportHovered && hasScrollbars && !anyModifier)
			{
				app.viewportPanning = true;
				app.viewportPanScroll = ImVec2(ImGui::GetScrollX(), ImGui::GetScrollY());
			}
			else
			{
				app.viewportPanning = false;
			}
		}

		// Plain LMB drag moves the image around in the viewport when scrollbars are shown.
		if (app.viewportPanning)
		{
			if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
			{
				const float maxX = ImGui::GetScrollMaxX();
				const float maxY = ImGui::GetScrollMaxY();
				if (maxX > 0.0f || maxY > 0.0f)
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
					if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)
					{
						app.viewportPanScroll.x = std::clamp(app.viewportPanScroll.x - io.MouseDelta.x, 0.0f, maxX);
						app.viewportPanScroll.y = std::clamp(app.viewportPanScroll.y - io.MouseDelta.y, 0.0f, maxY);
						ImGui::SetScrollX(app.viewportPanScroll.x);
						ImGui::SetScrollY(app.viewportPanScroll.y);
						app.viewportNeedsRefresh = true;
					}
				}
				else
				{
					app.viewportPanning = false;
				}
			}
			else
			{
				app.viewportPanning = false;
			}
		}

		if (app.dragFromViewport && !app.viewportPanning && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			if (io.KeyCtrl)
			{
				dragPan(cf, nav, io, imgPerLogical);
				compositor::drawNavigationPreview(app, compositor::Preview::Pan);
			}
			else if (io.KeyShift)
			{
				const ImVec2 delta = ImGui::GetMouseDragDelta(0);
				dragZoom(cf, nav, io, imgPerLogical);
				nav.dragStart.x = static_cast<cl_int>(std::lround((io.MousePos.x - imgOrigin.x - delta.x) * imgPerLogical.x));
				nav.dragStart.y = static_cast<cl_int>(std::lround((io.MousePos.y - imgOrigin.y - delta.y) * imgPerLogical.y));
				nav.newImgCenter = imgCoordinateCenterAfterZoom(cf, nav);
				nav.newSubplaneCenter = cf.image.image2complex(nav.newImgCenter);
				compositor::drawNavigationPreview(app, compositor::Preview::Zoom);
			}
			else if (io.KeyAlt)
			{
				const ImVec2 delta = ImGui::GetMouseDragDelta(0);
				nav.dragStart.x = static_cast<cl_int>(std::lround((io.MousePos.x - imgOrigin.x - delta.x) * imgPerLogical.x));
				nav.dragStart.y = static_cast<cl_int>(std::lround((io.MousePos.y - imgOrigin.y - delta.y) * imgPerLogical.y));
				dragRotate(cf, nav, io, imgPerLogical);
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
		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			app.dragFromViewport = false;
			app.viewportPanning = false;
		}
	}
}
