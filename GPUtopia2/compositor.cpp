#include "compositor.h"

#include <cmath>
#include <iostream>

#include "log.h"

void prepTexture(GLuint& texture)
{
	glGenTextures(1, &texture);
	glBindTexture(GL_TEXTURE_2D, texture);

	// Setup filtering parameters for display
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); // This is required on WebGL for non power-of-two textures
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); // Same

	// Upload pixels into texture
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
	glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
}

// color the texture
void makeTexture(GLuint& texture, const int sizeX, const int sizeY, std::vector<color>& imgData)
{
	prepTexture(texture);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, sizeX, sizeY, 0, GL_RGBA, GL_FLOAT, imgData.data());
}

// Replace the contents of an existing texture of the same size, keeping its
// storage and format (the viewport texture is 8-bit; GL converts the floats).
void refreshTexture(GLuint& texture, const int sizeX, const int sizeY, std::vector<color>& imgData)
{
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sizeX, sizeY, GL_RGBA, GL_FLOAT, imgData.data());
}

namespace compositor
{
	void storeLayerImage(FractalLayer& layer, std::vector<color>&& linearImage)
	{
		layer.layerImageLinear = std::move(linearImage);
	}

	void compositeAndUpload(AppState& app)
	{
		if (app.compositeDirty) {
			int pixelCount = app.layers[0]->cf.image.size.x * app.layers[0]->cf.image.size.y;
			app.textureColors.resize(pixelCount);
			for (auto& p : app.textureColors) p = color(0.f, 0.f, 0.f, 0.f);
			// Back-to-front compositing, in linear light. textureColors holds the
			// backdrop premultiplied by its own alpha.
			for (auto& lp : app.layers) {
				if (!lp->visible || (int)lp->layerImageLinear.size() != pixelCount) continue;
				const float opacity = lp->opacity;
				const BlendMode mode = lp->blend;
				if (mode == BlendMode::Normal)
				{
					// Plain source-over, kept as its own loop because it is the
					// common case and needs none of the work below.
					for (int p = 0; p < pixelCount; p++) {
						const color& src = lp->layerImageLinear[p];
						color& dst = app.textureColors[p];
						// Coverage is the layer's own alpha scaled by its opacity;
						// using opacity alone would let transparent parts of a
						// flame layer occlude everything underneath.
						const float as = src.a * opacity;
						const float invAs = 1.f - as;
						dst.r = src.r * as + dst.r * invAs;
						dst.g = src.g * as + dst.g * invAs;
						dst.b = src.b * as + dst.b * invAs;
						dst.a = as + dst.a * invAs;
					}
					continue;
				}
				for (int p = 0; p < pixelCount; p++) {
					const color& src = lp->layerImageLinear[p];
					color& dst = app.textureColors[p];
					const float as = src.a * opacity;
					const float ab = dst.a;
					// Blend functions are defined against a plain backdrop
					// colour, so undo the premultiplication first.
					const float invAb = (ab > 0.f) ? 1.f / ab : 0.f;
					const float db = dst.r * invAb, dg = dst.g * invAb, dbb = dst.b * invAb;
					// Where the backdrop is transparent there is nothing to blend
					// with, so the source shows through unblended - that is the
					// (1 - ab) term of the compositing formula.
					const float sr = src.r * (1.f - ab) + blendChannel(mode, src.r, db) * ab;
					const float sg = src.g * (1.f - ab) + blendChannel(mode, src.g, dg) * ab;
					const float sb = src.b * (1.f - ab) + blendChannel(mode, src.b, dbb) * ab;
					const float invAs = 1.f - as;
					dst.r = sr * as + dst.r * invAs;
					dst.g = sg * as + dst.g * invAs;
					dst.b = sb * as + dst.b * invAs;
					dst.a = as + ab * invAs;
				}
			}
			// Back to display space for the PNG export and the navigation
			// preview, which expect encoded values, and to 8 bits per channel
			// for the texture: the screen shows no more, and it is a quarter
			// of the float data to upload.
			app.textureRGBA8.resize(4 * app.textureColors.size());
			uint8_t* out = app.textureRGBA8.data();
			for (auto& p : app.textureColors)
			{
				const int r = transferLUTIndex(p.r), g = transferLUTIndex(p.g), b = transferLUTIndex(p.b);
				const float a = (p.a < 0.f) ? 0.f : (p.a > 1.f) ? 1.f : p.a;
				p = color(transferLUT.toSRGB[r], transferLUT.toSRGB[g], transferLUT.toSRGB[b], p.a);
				*out++ = transferLUT.toSRGB8[r];
				*out++ = transferLUT.toSRGB8[g];
				*out++ = transferLUT.toSRGB8[b];
				*out++ = static_cast<uint8_t>(a * 255.f + 0.5f);
			}
			app.compositeDirty = false;
			app.updateTexture = true;
		}
		// Upload into the existing texture; it is only recreated when the
		// image size changes.
		if (app.updateTexture) {
			const clFractalImage& img = app.active().cf.image;
			if (app.textureID == 0 || app.textureWidth != img.size.x || app.textureHeight != img.size.y)
			{
				glDeleteTextures(1, &app.textureID);
				prepTexture(app.textureID);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.size.x, img.size.y, 0, GL_RGBA, GL_UNSIGNED_BYTE, app.textureRGBA8.data());
				app.textureWidth = img.size.x;
				app.textureHeight = img.size.y;
			}
			else
			{
				glBindTexture(GL_TEXTURE_2D, app.textureID);
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, img.size.x, img.size.y, GL_RGBA, GL_UNSIGNED_BYTE, app.textureRGBA8.data());
			}
			app.updateTexture = false;
		}
	}
}
