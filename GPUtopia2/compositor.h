#pragma once

#include <cstdint>
#include <vector>

#include <glad/glad.h>

#include "app_state.h"
#include "color.h"

// GL texture helpers (used by the gradient window).
void prepTexture(GLuint& texture);
void makeTexture(GLuint& texture, const int sizeX, const int sizeY, std::vector<color>& imgData);

// The layer stack is composited on the GPU: every layer image is a float
// texture, each visible layer is blended onto the stack below it in a shader
// pass, and a final pass encodes the result to 8-bit sRGB in the viewport
// texture the main view shows. The drag preview is drawn from that texture by
// another shader, so neither needs per-pixel work on the CPU.
namespace compositor
{
	// Take a freshly tonemapped linear RGBA16F image for the layer and recycle
	// the layer's previous buffer back to the GPU worker pool.
	void storeLayerImage(FractalLayer& layer, std::vector<HalfColor>&& linearHalf, GpuWorker& gpu);
	// Overload for CPU/test callers supplying float RGBA.
	void storeLayerImage(FractalLayer& layer, std::vector<color>&& linearImage);

	// If any layer image changed or the stack was edited (app.compositeDirty),
	// composite the visible layers into the viewport texture.
	void compositeAndUpload(AppState& app);

	// Draw the viewport texture moved by the navigation drag in progress
	// (app.nav) into the preview texture, and show that instead until the
	// next composite.
	enum class Preview { Pan, Zoom, Rotate };
	void drawNavigationPreview(AppState& app, Preview preview);

	// The texture the main view shows: the drag preview while it is current,
	// otherwise the composite. 0 before the first composite.
	GLuint viewportTexture(const AppState& app);

	// The composite as 8-bit RGBA, rows in display order (top first), for
	// saving or copying; empty before the first composite. When `outSize` is
	// non-null, receives the actual texture dimensions that were read.
	std::vector<uint8_t> readViewport(const AppState& app, clSize* outSize = nullptr);

	// Delete all OpenGL objects held by `app.gpuComposite` and clear it.
	// Call while the OpenGL context is still current (e.g. closing a window).
	void releaseGpuState(AppState& app);
}
