#pragma once

#include <string>

#include "app_state.h"

namespace input
{
	// Discrete viewport display zoom steps:
	//   step == 0      -> 100% (1:1 native physical pixels)
	//   step in 1..11  -> 200%..1200% (integer physical pixel scaling 2..12)
	//   step in -31..-1 -> 1/32..1/2 (reduced size)
	constexpr int kMinViewportZoomStep = -31; // 1/32
	constexpr int kMaxViewportZoomStep = 11;  // 12x (1200%)

	int clampViewportZoomStep(int step);
	double viewportZoomFactor(int step);
	std::string formatMainViewTitle(const std::string& name, int zoomStep);
	std::string formatDocumentViewTitle(const std::string& name, int zoomStep, uint64_t documentId, bool unsaved = false);

	// Compute the logical ImGui display size for an image of `imageSize` pixels
	// at `zoomStep`, exempting it from OS framebuffer scaling (`fbScale`).
	ImVec2 computeViewportDisplaySize(const clSize& imageSize, int zoomStep, const ImVec2& fbScale);

	// Snap a logical screen position to the nearest integer physical pixel
	// within the platform viewport rooted at `viewportPos`.
	ImVec2 snapToPhysicalPixel(const ImVec2& screenPos, const ImVec2& viewportPos, const ImVec2& fbScale);

	// Compute the new scroll offsets after changing display zoom from `oldZoom`
	// to `newZoom` so the image pixel currently under `mousePos` stays fixed.
	ImVec2 computeZoomedScroll(const ImVec2& mousePos, const ImVec2& imgOrigin,
		const ImVec2& currentScroll, double oldZoom, double newZoom);

	// Ctrl+N/O/Shift+S/E for file operations and Ctrl+Z / Ctrl+Y for undo/redo.
	void handleShortcuts(AppState& app);

	// Mouse wheel zooming for the main view window. Must be called while the
	// main view window is current, before laying out the image at its new size.
	void handleViewportWheel(AppState& app, const ImVec2& imgOrigin);

	// Mouse interaction inside the main view:
	// - Plain LMB drag pans the scrolled viewport when scrollbars are shown
	//   (disabled when `switchModePicking` is true so plain clicks pick z).
	// - Ctrl+drag pans the fractal, Shift+drag zooms, Alt+drag rotates.
	// Must be called while the main view window is current.
	void handleMouse(AppState& app, const ImVec2& imgOrigin, const ImVec2& displaySize,
		bool switchModePicking = false);
}
