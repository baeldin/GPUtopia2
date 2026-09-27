#pragma once

#include <vector>

#include "GL/glew.h"

#include "app_state.h"
#include "color.h"

// GL texture helpers for the viewport image.
void prepTexture(GLuint& texture);
void makeTexture(GLuint& texture, const int sizeX, const int sizeY, std::vector<color>& imgData);
void refreshTexture(GLuint& texture, const int sizeX, const int sizeY, std::vector<color>& imgData);

namespace compositor
{
	// Take a freshly tonemapped image for the layer, already decoded to linear
	// light by the GPU worker.
	void storeLayerImage(FractalLayer& layer, std::vector<color>&& linearImage);

	// If any layer image changed or the stack was edited, composite the visible
	// layers back-to-front and upload the result to the viewport texture.
	void compositeAndUpload(AppState& app);
}
