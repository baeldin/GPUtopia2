#include "compositor.h"

#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>

#include "blue_noise.h"
#include "layer_manager.h"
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

namespace compositor
{
	// Everything the GPU compositor keeps between frames. Created with the
	// first composite, when the GL context exists. Its GL objects are not
	// deleted at exit: the context is gone by the time AppState is destroyed.
	struct GpuState
	{
		bool initialised = false;
		bool failed = false; // a shader did not build; nothing is composited
		GLuint vertexArray = 0;
		GLuint framebuffer = 0;
		GLuint blendProgram = 0;
		GLuint encodeProgram = 0;
		GLuint previewProgram = 0;
		// Cached uniform locations (resolved once at shader link time).
		GLint uBlendBackdrop = -1, uBlendLayer = -1, uBlendMask = -1;
		GLint uBlendMode = -1, uBlendOpacity = -1, uBlendSrcPremultiplied = -1, uBlendHasMask = -1;
		GLint uEncodeComposite = -1, uEncodeBlueNoise = -1, uEncodeDither = -1;
		GLuint blueNoiseTexture = 0;
		GLint uPrevImage = -1, uPrevKind = -1, uPrevOffset = -1, uPrevZoomCenter = -1;
		GLint uPrevZoomFactor = -1, uPrevRotation = -1, uPrevSize = -1;
		// Double-buffered pixel unpack buffers for async texture uploads.
		GLuint uploadPBO[2] = { 0, 0 };
		int pboIndex = 0;
		// the stack so far, linear light, premultiplied; passes alternate
		GLuint accumulator[2] = { 0, 0 };
		// scratch accumulators for compositing a layer group before blending
		// (or fading in Pass Through mode) onto the outer stack; lazy-allocated
		GLuint groupAccum[2] = { 0, 0 };
		int groupAccumWidth = 0;
		int groupAccumHeight = 0;
		// scratch accumulators for multiplying 2+ consecutive mask layers; lazy-allocated
		GLuint maskAccum[2] = { 0, 0 };
		int maskAccumWidth = 0;
		int maskAccumHeight = 0;
		GLuint viewport = 0; // RGBA8, sRGB-encoded composite: what the main view shows
		GLuint preview = 0;  // RGBA8, the viewport moved by a navigation drag
		bool showPreview = false;
		// Cached transform of the currently rendered navigation preview so
		// stationary drags do not re-run the preview shader every frame.
		int lastPreviewKind = -1;
		float lastPreviewOffsetX = 0.f;
		float lastPreviewOffsetY = 0.f;
		float lastPreviewZoomCenterX = 0.f;
		float lastPreviewZoomCenterY = 0.f;
		float lastPreviewZoomFactor = 1.f;
		float lastPreviewAngle = 0.f;
		int width = 0;
		int height = 0;
		struct LayerTexture
		{
			GLuint texture = 0;
			GLint internalFormat = 0;
			int width = 0;
			int height = 0;
			uint64_t version = 0; // FractalLayer::imageVersion it holds
		};
		std::unordered_map<uint64_t, LayerTexture> layers; // by FractalLayer::id
	};

	namespace
	{
		// One triangle that covers the whole target; no vertex buffer needed.
		const char* const fullScreenVertexShader = R"(#version 130
void main()
{
    vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}
)";

		// Blends one layer onto the stack below it. The layer is straight
		// linear colour plus coverage (alpha); the stack is premultiplied.
		//
		// The blend functions are the W3C compositing spec's, fed LINEAR light
		// rather than the display-encoded values Photoshop blends, because
		// linear is what the rest of the pipeline works in. Add and Screen
		// therefore stack like real light, which is what a fractal stack
		// wants; the trade-off is that the contrast modes (Overlay, Soft Light,
		// Hard Light) pivot around linear 0.5 rather than mid-grey, so they
		// bite harder than their Photoshop namesakes.
		const char* const blendFragmentShader = R"(#version 130
uniform sampler2D backdrop;
uniform sampler2D layer;
uniform sampler2D mask;
uniform int mode;             // BlendMode (0..13), -1 to lerp premultiplied backdrop -> layer, -2 to multiply mask alphas
uniform float opacity;
uniform int srcPremultiplied; // 0 for straight layer textures, 1 for premultiplied group accumulators
uniform int hasMask;          // 1 when `mask` texture's alpha modulates this layer/group's coverage
out vec4 fragColor;

float sat(float x) { return clamp(x, 0.0, 1.0); }

float blendChannel(float s, float d)
{
    if (mode == 1) return s * d;                                              // Multiply
    if (mode == 2) return s + d - s * d;                                      // Screen
    if (mode == 3) return (d <= 0.5) ? 2.0 * s * d : 1.0 - 2.0 * (1.0 - s) * (1.0 - d); // Overlay
    if (mode == 4) return min(s, d);                                          // Darken
    if (mode == 5) return max(s, d);                                          // Lighten
    if (mode == 6) return (d <= 0.0) ? 0.0 : (s >= 1.0) ? 1.0 : sat(d / (1.0 - s));     // Color Dodge
    if (mode == 7) return (d >= 1.0) ? 1.0 : (s <= 0.0) ? 0.0 : 1.0 - sat((1.0 - d) / s); // Color Burn
    if (mode == 8) return (s <= 0.5) ? 2.0 * s * d : 1.0 - 2.0 * (1.0 - s) * (1.0 - d); // Hard Light
    if (mode == 9)                                                            // Soft Light
    {
        if (s <= 0.5) return d - (1.0 - 2.0 * s) * d * (1.0 - d);
        float dd = (d <= 0.25) ? ((16.0 * d - 12.0) * d + 4.0) * d : sqrt(d);
        return d + (2.0 * s - 1.0) * (dd - d);
    }
    if (mode == 10) return abs(d - s);                                        // Difference
    if (mode == 11) return s + d - 2.0 * s * d;                               // Exclusion
    if (mode == 12) return sat(s + d);                                        // Add
    if (mode == 13) return sat(d - s);                                        // Subtract
    return s;                                                                 // Normal
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 dst = texelFetch(backdrop, p, 0);
    vec4 src = texelFetch(layer, p, 0);
    // Combine two stacked mask layers by multiplying their alphas.
    if (mode == -2)
    {
        fragColor = vec4(0.0, 0.0, 0.0, sat(dst.a) * sat(src.a));
        return;
    }
    float maskAlpha = (hasMask != 0) ? sat(texelFetch(mask, p, 0).a) : 1.0;
    // Pass Through group with opacity < 1 or a mask: fade linearly between the
    // premultiplied backdrop before the group and the premultiplied result
    // after compositing the group's children onto it.
    if (mode < 0)
    {
        fragColor = mix(dst, src, opacity * maskAlpha);
        return;
    }
    vec3 srcRgb = (srcPremultiplied != 0) ? ((src.a > 0.0) ? src.rgb / src.a : vec3(0.0)) : src.rgb;
    // Coverage is the layer's own alpha scaled by its opacity and mask alpha;
    // using opacity alone would let transparent parts of a flame layer occlude
    // everything underneath. Clamped: a coverage above 1 would subtract the backdrop.
    float as = sat(src.a) * opacity * maskAlpha;
    if (mode == 0)
    {
        fragColor = vec4(srcRgb * as + dst.rgb * (1.0 - as), as + dst.a * (1.0 - as));
        return;
    }
    // Blend functions are defined against a plain backdrop colour, so undo
    // the premultiplication first. Where the backdrop is transparent there is
    // nothing to blend with and the source shows through unblended: the
    // (1 - ab) term of the compositing formula.
    float ab = dst.a;
    vec3 d = (ab > 0.0) ? dst.rgb / ab : vec3(0.0);
    vec3 blended = vec3(blendChannel(srcRgb.r, d.r), blendChannel(srcRgb.g, d.g), blendChannel(srcRgb.b, d.b));
    vec3 s = srcRgb * (1.0 - ab) + blended * ab;
    fragColor = vec4(s * as + dst.rgb * (1.0 - as), as + ab * (1.0 - as));
}
)";

		// Back to display space: the screen applies the sRGB curve to what it
		// is handed. NaN maps to 0 (NaN > 0.0 is false).
		// When `dither` is non-zero, a precalculated 128x128 Void-and-Cluster
		// blue-noise threshold in (0, 1) is added in 8-bit sRGB units before
		// quantization so a sub-LSB value k + f rounds up to k + 1 with
		// probability f (0 for exact integer levels, including pure black/white).
		const char* const encodeFragmentShader = R"(#version 130
uniform sampler2D composite;
uniform sampler2D blueNoise;
uniform int dither;
out vec4 fragColor;

float unit(float x) { return (x > 0.0) ? min(x, 1.0) : 0.0; }
float encode(float x)
{
    x = unit(x);
    return (x <= 0.0031308) ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 c = texelFetch(composite, p, 0);
    vec3 srgb = vec3(encode(c.r), encode(c.g), encode(c.b));
    if (dither != 0)
    {
        float n = texelFetch(blueNoise, ivec2(p.x & 127, p.y & 127), 0).r;
        srgb = min(floor(srgb * 255.0 + n), vec3(255.0)) / 255.0;
    }
    // The composite buffer is already premultiplied over black, so encode RGB
    // directly and emit opaque alpha: ImGui::Image blends the viewport texture
    // with GL_SRC_ALPHA, so a fractional alpha here would attenuate semi-
    // transparent layers a second time and bleed the window background through.
    fragColor = vec4(srgb, 1.0);
}
)";

		// The viewport moved by a navigation drag. Pixel coordinates are
		// texture rows as displayed (row 0 on top), the same as the mouse's.
		// Each output pixel looks up where it came from; outside the image it
		// is opaque black.
		const char* const previewFragmentShader = R"(#version 130
uniform sampler2D image;
uniform int kind;          // 0 pan, 1 zoom, 2 rotate
uniform vec2 offset;       // pan: drag distance in pixels
uniform vec2 zoomCenter;   // zoom: the fixed point, in pixels
uniform float zoomFactor;
uniform vec2 rotation;     // rotate: conj(e^(i angle)) as (cos, -sin)
uniform vec2 size;
out vec4 fragColor;

void main()
{
    vec2 p = floor(gl_FragCoord.xy);
    vec2 from;
    if (kind == 0)
        from = p - offset;
    else if (kind == 1)
        from = trunc(zoomCenter - (zoomCenter - p) / zoomFactor);
    else
    {
        vec2 c = size * 0.5;
        vec2 q = p - c;
        from = trunc(vec2(q.x * rotation.x - q.y * rotation.y, q.x * rotation.y + q.y * rotation.x) + c);
    }
    if (any(lessThan(from, vec2(0.0))) || any(greaterThanEqual(from, size)))
        fragColor = vec4(0.0, 0.0, 0.0, 1.0);
    else
        fragColor = texelFetch(image, ivec2(from), 0);
}
)";

		GLuint compileShader(const GLenum type, const char* source, const char* name)
		{
			const GLuint shader = glCreateShader(type);
			glShaderSource(shader, 1, &source, nullptr);
			glCompileShader(shader);
			GLint ok = GL_FALSE;
			glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
			if (!ok)
			{
				char log[4096] = {};
				glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
				logErr(LogLevel::Error) << "[COMPOSITOR] " << name << " shader failed to compile:\n" << log << "\n";
				glDeleteShader(shader);
				return 0;
			}
			return shader;
		}

		GLuint linkProgram(const char* fragmentSource, const char* name)
		{
			const GLuint vs = compileShader(GL_VERTEX_SHADER, fullScreenVertexShader, name);
			const GLuint fs = compileShader(GL_FRAGMENT_SHADER, fragmentSource, name);
			if (!vs || !fs) return 0;
			const GLuint program = glCreateProgram();
			glAttachShader(program, vs);
			glAttachShader(program, fs);
			glBindFragDataLocation(program, 0, "fragColor");
			glLinkProgram(program);
			glDeleteShader(vs);
			glDeleteShader(fs);
			GLint ok = GL_FALSE;
			glGetProgramiv(program, GL_LINK_STATUS, &ok);
			if (!ok)
			{
				char log[4096] = {};
				glGetProgramInfoLog(program, sizeof(log), nullptr, log);
				logErr(LogLevel::Error) << "[COMPOSITOR] " << name << " program failed to link:\n" << log << "\n";
				glDeleteProgram(program);
				return 0;
			}
			return program;
		}

		// A texture sampled with texelFetch only, so without filtering.
		void allocateTexture(GLuint& texture, const GLint internalFormat, const int width, const int height)
		{
			if (texture == 0) glGenTextures(1, &texture);
			glBindTexture(GL_TEXTURE_2D, texture);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			const GLenum glType = (internalFormat == GL_RGBA8) ? GL_UNSIGNED_BYTE
				: (internalFormat == GL_RGBA16F) ? GL_HALF_FLOAT : GL_FLOAT;
			glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, GL_RGBA, glType, nullptr);
		}

		// The displayed textures use trilinear mipmaps when zoomed out (down to
		// 1/32) and nearest-neighbor when zoomed in (integer 100%..1200% blocks).
		void allocateDisplayTexture(GLuint& texture, const int width, const int height)
		{
			allocateTexture(texture, GL_RGBA8, width, height);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glGenerateMipmap(GL_TEXTURE_2D);
		}

		void rebuildDisplayMipmaps(const GLuint texture)
		{
			// Unbind the FBO before regenerating mipmaps to avoid feedback loops.
			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D, texture);
			glGenerateMipmap(GL_TEXTURE_2D);
		}

		GpuState& state(AppState& app)
		{
			if (!app.gpuComposite) app.gpuComposite = std::make_shared<GpuState>();
			GpuState& s = *app.gpuComposite;
			if (!s.initialised)
			{
				s.initialised = true;
				s.blendProgram = linkProgram(blendFragmentShader, "blend");
				s.encodeProgram = linkProgram(encodeFragmentShader, "encode");
				s.previewProgram = linkProgram(previewFragmentShader, "preview");
				s.failed = !s.blendProgram || !s.encodeProgram || !s.previewProgram;
				if (!s.failed)
				{
					s.uBlendBackdrop = glGetUniformLocation(s.blendProgram, "backdrop");
					s.uBlendLayer = glGetUniformLocation(s.blendProgram, "layer");
					s.uBlendMask = glGetUniformLocation(s.blendProgram, "mask");
					s.uBlendMode = glGetUniformLocation(s.blendProgram, "mode");
					s.uBlendOpacity = glGetUniformLocation(s.blendProgram, "opacity");
					s.uBlendSrcPremultiplied = glGetUniformLocation(s.blendProgram, "srcPremultiplied");
					s.uBlendHasMask = glGetUniformLocation(s.blendProgram, "hasMask");
					s.uEncodeComposite = glGetUniformLocation(s.encodeProgram, "composite");
					s.uEncodeBlueNoise = glGetUniformLocation(s.encodeProgram, "blueNoise");
					s.uEncodeDither = glGetUniformLocation(s.encodeProgram, "dither");
					s.uPrevImage = glGetUniformLocation(s.previewProgram, "image");
					s.uPrevKind = glGetUniformLocation(s.previewProgram, "kind");
					s.uPrevOffset = glGetUniformLocation(s.previewProgram, "offset");
					s.uPrevZoomCenter = glGetUniformLocation(s.previewProgram, "zoomCenter");
					s.uPrevZoomFactor = glGetUniformLocation(s.previewProgram, "zoomFactor");
					s.uPrevRotation = glGetUniformLocation(s.previewProgram, "rotation");
					s.uPrevSize = glGetUniformLocation(s.previewProgram, "size");
				}
				glGenVertexArrays(1, &s.vertexArray);
				glGenFramebuffers(1, &s.framebuffer);
				glGenBuffers(2, s.uploadPBO);
			}
			return s;
		}

		// The GL state the passes change, put back afterwards: ImGui draws the
		// frame later and main() clears the default framebuffer.
		struct SavedGLState
		{
			GLint framebuffer, program, vertexArray, texture0, texture1, texture2, activeTexture, unpackPBO;
			GLint viewport[4];
			GLboolean blend, scissor, depth, cull;
			SavedGLState()
			{
				glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
				glGetIntegerv(GL_CURRENT_PROGRAM, &program);
				glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vertexArray);
				glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackPBO);
				glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
				glActiveTexture(GL_TEXTURE2);
				glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture2);
				glActiveTexture(GL_TEXTURE1);
				glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture1);
				glActiveTexture(GL_TEXTURE0);
				glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture0);
				glGetIntegerv(GL_VIEWPORT, viewport);
				blend = glIsEnabled(GL_BLEND);
				scissor = glIsEnabled(GL_SCISSOR_TEST);
				depth = glIsEnabled(GL_DEPTH_TEST);
				cull = glIsEnabled(GL_CULL_FACE);
				glDisable(GL_BLEND);
				glDisable(GL_SCISSOR_TEST);
				glDisable(GL_DEPTH_TEST);
				glDisable(GL_CULL_FACE);
				glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
			}
			~SavedGLState()
			{
				glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpackPBO);
				glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
				glUseProgram(program);
				glBindVertexArray(vertexArray);
				glActiveTexture(GL_TEXTURE2);
				glBindTexture(GL_TEXTURE_2D, texture2);
				glActiveTexture(GL_TEXTURE1);
				glBindTexture(GL_TEXTURE_2D, texture1);
				glActiveTexture(GL_TEXTURE0);
				glBindTexture(GL_TEXTURE_2D, texture0);
				glActiveTexture(activeTexture);
				glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
				if (blend) glEnable(GL_BLEND);
				if (scissor) glEnable(GL_SCISSOR_TEST);
				if (depth) glEnable(GL_DEPTH_TEST);
				if (cull) glEnable(GL_CULL_FACE);
			}
		};

		// Render a full-screen triangle with the bound program into `target`.
		void drawInto(GpuState& s, const GLuint target)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, s.framebuffer);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
			glViewport(0, 0, s.width, s.height);
			glBindVertexArray(s.vertexArray);
			glDrawArrays(GL_TRIANGLES, 0, 3);
		}

		void clearTexture(GpuState& s, const GLuint target)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, s.framebuffer);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
			glViewport(0, 0, s.width, s.height);
			glClearColor(0.f, 0.f, 0.f, 0.f);
			glClear(GL_COLOR_BUFFER_BIT);
		}

		void ensureGroupAccumulators(GpuState& s)
		{
			if (s.groupAccum[0] != 0 && s.groupAccumWidth == s.width && s.groupAccumHeight == s.height)
				return;
			allocateTexture(s.groupAccum[0], GL_RGBA32F, s.width, s.height);
			allocateTexture(s.groupAccum[1], GL_RGBA32F, s.width, s.height);
			s.groupAccumWidth = s.width;
			s.groupAccumHeight = s.height;
		}

		void ensureBlueNoiseTexture(GpuState& s)
		{
			if (s.blueNoiseTexture != 0)
				return;
			std::vector<float> thresholds(blueNoise::kCount);
			for (int i = 0; i < blueNoise::kCount; ++i)
				thresholds[i] = (static_cast<float>(blueNoise::kMask128x128[i]) + 0.5f) / static_cast<float>(blueNoise::kCount);
			glGenTextures(1, &s.blueNoiseTexture);
			glBindTexture(GL_TEXTURE_2D, s.blueNoiseTexture);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, blueNoise::kSize, blueNoise::kSize,
				0, GL_RED, GL_FLOAT, thresholds.data());
		}

		void ensureMaskAccumulators(GpuState& s)
		{
			if (s.maskAccum[0] != 0 && s.maskAccumWidth == s.width && s.maskAccumHeight == s.height)
				return;
			allocateTexture(s.maskAccum[0], GL_RGBA32F, s.width, s.height);
			allocateTexture(s.maskAccum[1], GL_RGBA32F, s.width, s.height);
			s.maskAccumWidth = s.width;
			s.maskAccumHeight = s.height;
		}

		void blendPass(GpuState& s, const GLuint backdropTex, const GLuint srcTex,
			const int mode, const float opacity, const int srcPremultiplied, const GLuint targetTex,
			const GLuint maskTex = 0)
		{
			glUniform1i(s.uBlendMode, mode);
			glUniform1f(s.uBlendOpacity, opacity);
			glUniform1i(s.uBlendSrcPremultiplied, srcPremultiplied);
			glUniform1i(s.uBlendHasMask, maskTex != 0 ? 1 : 0);
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D, backdropTex);
			glActiveTexture(GL_TEXTURE1);
			glBindTexture(GL_TEXTURE_2D, srcTex);
			if (maskTex != 0)
			{
				glActiveTexture(GL_TEXTURE2);
				glBindTexture(GL_TEXTURE_2D, maskTex);
			}
			drawInto(s, targetTex);
		}

		GLuint resolveMaskTexture(GpuState& s, const std::vector<GLuint>& masks)
		{
			if (masks.empty()) return 0;
			if (masks.size() == 1) return masks[0];
			ensureMaskAccumulators(s);
			GLuint curTex = masks[0];
			int dstSlot = 0;
			for (size_t i = 1; i < masks.size(); ++i)
			{
				blendPass(s, curTex, masks[i], -2, 1.f, 0, s.maskAccum[dstSlot], 0);
				curTex = s.maskAccum[dstSlot];
				dstSlot = 1 - dstSlot;
			}
			return curTex;
		}
	}

	void storeLayerImage(FractalLayer& layer, std::vector<HalfColor>&& linearHalf, GpuWorker& gpu)
	{
		std::vector<HalfColor> old = std::move(layer.layerImageHalf);
		layer.layerImageHalf = std::move(linearHalf);
		layer.layerImageLinear.clear();
		layer.imageVersion++;
		if (!old.empty())
			gpu.recycleImage(std::move(old));
	}

	void storeLayerImage(FractalLayer& layer, std::vector<color>&& linearImage)
	{
		layer.layerImageHalf.clear();
		layer.layerImageLinear = std::move(linearImage);
		layer.imageVersion++;
	}

	void compositeAndUpload(AppState& app)
	{
		if (!app.compositeDirty) return;
		app.compositeDirty = false;
		GpuState& s = state(app);
		if (s.failed) return;
		const SavedGLState saved;

		// the stack is as large as the image; all layers share its size
		const clSize size = app.layers[0]->cf.image.size;
		if (s.width != size.x || s.height != size.y || s.viewport == 0)
		{
			s.width = size.x;
			s.height = size.y;
			allocateTexture(s.accumulator[0], GL_RGBA32F, s.width, s.height);
			allocateTexture(s.accumulator[1], GL_RGBA32F, s.width, s.height);
			allocateDisplayTexture(s.viewport, s.width, s.height);
			allocateDisplayTexture(s.preview, s.width, s.height);
		}
		const size_t pixels = static_cast<size_t>(s.width) * s.height;

		// Forget the textures of layers that are gone, and upload the layer
		// images that changed.
		for (auto it = s.layers.begin(); it != s.layers.end(); )
		{
			bool alive = false;
			for (auto& lp : app.layers) alive = alive || lp->id == it->first;
			if (alive) { ++it; continue; }
			glDeleteTextures(1, &it->second.texture);
			it = s.layers.erase(it);
		}
		for (auto& lp : app.layers)
		{
			const FractalLayer& L = *lp;
			const bool hasHalf = (L.layerImageHalf.size() == pixels);
			const bool hasFloat = (!hasHalf && L.layerImageLinear.size() == pixels);
			if (!hasHalf && !hasFloat) continue; // not rendered at this size yet
			GpuState::LayerTexture& t = s.layers[L.id];
			const GLint wantFormat = hasHalf ? GL_RGBA16F : GL_RGBA32F;
			if (t.texture != 0 && t.version == L.imageVersion && t.width == s.width && t.height == s.height && t.internalFormat == wantFormat)
				continue;
			if (t.texture == 0 || t.width != s.width || t.height != s.height || t.internalFormat != wantFormat)
			{
				allocateTexture(t.texture, wantFormat, s.width, s.height);
				t.internalFormat = wantFormat;
				t.width = s.width;
				t.height = s.height;
			}
			glBindTexture(GL_TEXTURE_2D, t.texture);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
			const void* srcData = hasHalf
				? static_cast<const void*>(L.layerImageHalf.data())
				: static_cast<const void*>(L.layerImageLinear.data());
			const size_t bytes = pixels * (hasHalf ? sizeof(HalfColor) : sizeof(color));
			const GLenum glType = hasHalf ? GL_HALF_FLOAT : GL_FLOAT;
			const GLuint pbo = s.uploadPBO[s.pboIndex];
			s.pboIndex ^= 1;
			glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
			glBufferData(GL_PIXEL_UNPACK_BUFFER, static_cast<GLsizeiptr>(bytes), nullptr, GL_STREAM_DRAW);
			void* mapped = glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes),
				GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
			if (mapped)
			{
				std::memcpy(mapped, srcData, bytes);
				glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER);
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s.width, s.height, GL_RGBA, glType, nullptr);
			}
			else
			{
				glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s.width, s.height, GL_RGBA, glType, srcData);
			}
			glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
			t.version = L.imageVersion;
		}

		// Start from transparent black and blend the visible top-level items
		// back-to-front, alternating between the two accumulators.
		int current = 0;
		clearTexture(s, s.accumulator[current]);
		glUseProgram(s.blendProgram);
		glUniform1i(s.uBlendBackdrop, 0);
		glUniform1i(s.uBlendLayer, 1);
		glUniform1i(s.uBlendMask, 2);

		auto hasReadyImage = [pixels](const FractalLayer& L) {
			return L.visible && (L.layerImageHalf.size() == pixels || L.layerImageLinear.size() == pixels);
		};

		struct ReadyLayerEntry
		{
			const FractalLayer* layer = nullptr;
			std::vector<GLuint> masks;
		};

		std::vector<GLuint> pendingMasks;
		const std::vector<layers::TopLevelItem> topLevel = layers::buildTopLevel(app);
		for (const layers::TopLevelItem& item : topLevel)
		{
			if (!item.isGroup)
			{
				const FractalLayer& L = *app.layers[item.layerIndex];
				if (L.isMask)
				{
					if (hasReadyImage(L))
						pendingMasks.push_back(s.layers[L.id].texture);
					continue;
				}
				std::vector<GLuint> itemMasks = std::move(pendingMasks);
				pendingMasks.clear();
				if (!hasReadyImage(L)) continue;
				const GLuint maskTex = resolveMaskTexture(s, itemMasks);
				blendPass(s, s.accumulator[current], s.layers[L.id].texture,
					static_cast<int>(L.blend), L.opacity, 0, s.accumulator[1 - current], maskTex);
				current = 1 - current;
				continue;
			}

			// A group consumes any top-level mask layers directly below it.
			std::vector<GLuint> groupMasks = std::move(pendingMasks);
			pendingMasks.clear();

			const LayerGroup& G = app.groups[item.groupIndex];
			if (!G.visible || G.opacity <= 0.f) continue;

			// Collect visible rendered children (and any internal mask layers)
			// first so empty/unrendered groups do not allocate scratch buffers.
			std::vector<ReadyLayerEntry> visibleChildren;
			visibleChildren.reserve(item.childLayers.size());
			std::vector<GLuint> childMasks;
			for (const int childIdx : item.childLayers)
			{
				const FractalLayer& L = *app.layers[childIdx];
				if (L.isMask)
				{
					if (hasReadyImage(L))
						childMasks.push_back(s.layers[L.id].texture);
					continue;
				}
				std::vector<GLuint> masksForChild = std::move(childMasks);
				childMasks.clear();
				if (hasReadyImage(L))
					visibleChildren.push_back({ &L, std::move(masksForChild) });
			}
			if (visibleChildren.empty()) continue;

			const bool hasGroupMask = !groupMasks.empty();
			if (G.blend == BlendMode::PassThrough)
			{
				if (G.opacity >= 1.f && !hasGroupMask)
				{
					// Pass Through at full opacity and unmasked: identical to ungrouped layers.
					for (const ReadyLayerEntry& entry : visibleChildren)
					{
						const GLuint childMaskTex = resolveMaskTexture(s, entry.masks);
						blendPass(s, s.accumulator[current], s.layers[entry.layer->id].texture,
							static_cast<int>(entry.layer->blend), entry.layer->opacity, 0,
							s.accumulator[1 - current], childMaskTex);
						current = 1 - current;
					}
				}
				else
				{
					// Pass Through with opacity < 1 or a group mask: keep pre-group backdrop
					// in accumulator[current], composite children onto it in groupAccum,
					// then fade between backdrop and result using G.opacity * maskAlpha.
					ensureGroupAccumulators(s);
					const GLuint preGroupBackdrop = s.accumulator[current];
					int gCur = -1;
					for (const ReadyLayerEntry& entry : visibleChildren)
					{
						const GLuint srcBackdrop = (gCur < 0) ? preGroupBackdrop : s.groupAccum[gCur];
						const int nextG = (gCur < 0) ? 0 : (1 - gCur);
						const GLuint childMaskTex = resolveMaskTexture(s, entry.masks);
						blendPass(s, srcBackdrop, s.layers[entry.layer->id].texture,
							static_cast<int>(entry.layer->blend), entry.layer->opacity, 0,
							s.groupAccum[nextG], childMaskTex);
						gCur = nextG;
					}
					const GLuint groupMaskTex = resolveMaskTexture(s, groupMasks);
					blendPass(s, preGroupBackdrop, s.groupAccum[gCur],
						-1, G.opacity, 0, s.accumulator[1 - current], groupMaskTex);
					current = 1 - current;
				}
			}
			else
			{
				// Isolated group: composite children over transparent black,
				// then blend the premultiplied group result onto the outer stack.
				ensureGroupAccumulators(s);
				int gCur = 0;
				clearTexture(s, s.groupAccum[gCur]);
				for (const ReadyLayerEntry& entry : visibleChildren)
				{
					const GLuint childMaskTex = resolveMaskTexture(s, entry.masks);
					blendPass(s, s.groupAccum[gCur], s.layers[entry.layer->id].texture,
						static_cast<int>(entry.layer->blend), entry.layer->opacity, 0,
						s.groupAccum[1 - gCur], childMaskTex);
					gCur = 1 - gCur;
				}
				const GLuint groupMaskTex = resolveMaskTexture(s, groupMasks);
				blendPass(s, s.accumulator[current], s.groupAccum[gCur],
					static_cast<int>(G.blend), G.opacity, 1, s.accumulator[1 - current], groupMaskTex);
				current = 1 - current;
			}
		}

		ensureBlueNoiseTexture(s);
		glUseProgram(s.encodeProgram);
		glUniform1i(s.uEncodeComposite, 0);
		glUniform1i(s.uEncodeBlueNoise, 1);
		glUniform1i(s.uEncodeDither, app.blueNoiseDither ? 1 : 0);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, s.accumulator[current]);
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, s.blueNoiseTexture);
		drawInto(s, s.viewport);
		rebuildDisplayMipmaps(s.viewport);
		s.showPreview = false;
	}

	void drawNavigationPreview(AppState& app, const Preview preview)
	{
		GpuState& s = state(app);
		if (s.failed || s.viewport == 0) return;
		const fractalNavigationParameters& nav = app.nav;
		const int kind = static_cast<int>(preview);
		const float offX = static_cast<float>(nav.dragOffset.x);
		const float offY = static_cast<float>(nav.dragOffset.y);
		const float zcX = static_cast<float>(nav.dragStart.x);
		const float zcY = static_cast<float>(nav.dragStart.y);
		const float zf = static_cast<float>(nav.dragZoomFactor);
		const float angle = static_cast<float>(nav.dragAngle);
		if (s.showPreview &&
			s.lastPreviewKind == kind &&
			s.lastPreviewOffsetX == offX &&
			s.lastPreviewOffsetY == offY &&
			s.lastPreviewZoomCenterX == zcX &&
			s.lastPreviewZoomCenterY == zcY &&
			s.lastPreviewZoomFactor == zf &&
			s.lastPreviewAngle == angle)
		{
			return;
		}
		const SavedGLState saved;
		glUseProgram(s.previewProgram);
		glUniform1i(s.uPrevImage, 0);
		glUniform1i(s.uPrevKind, kind);
		glUniform2f(s.uPrevOffset, offX, offY);
		glUniform2f(s.uPrevZoomCenter, zcX, zcY);
		glUniform1f(s.uPrevZoomFactor, zf);
		glUniform2f(s.uPrevRotation, std::cos(angle), -std::sin(angle));
		glUniform2f(s.uPrevSize, (float)s.width, (float)s.height);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, s.viewport);
		drawInto(s, s.preview);
		rebuildDisplayMipmaps(s.preview);
		s.showPreview = true;
		s.lastPreviewKind = kind;
		s.lastPreviewOffsetX = offX;
		s.lastPreviewOffsetY = offY;
		s.lastPreviewZoomCenterX = zcX;
		s.lastPreviewZoomCenterY = zcY;
		s.lastPreviewZoomFactor = zf;
		s.lastPreviewAngle = angle;
	}

	GLuint viewportTexture(const AppState& app)
	{
		if (!app.gpuComposite) return 0;
		const GpuState& s = *app.gpuComposite;
		return s.showPreview ? s.preview : s.viewport;
	}

	std::vector<uint8_t> readViewport(const AppState& app, clSize* outSize)
	{
		std::vector<uint8_t> rgba;
		if (!app.gpuComposite || app.gpuComposite->viewport == 0)
		{
			if (outSize) *outSize = clSize(0, 0);
			return rgba;
		}
		const GpuState& s = *app.gpuComposite;
		if (s.width <= 0 || s.height <= 0)
		{
			if (outSize) *outSize = clSize(0, 0);
			return rgba;
		}
		rgba.resize(4 * static_cast<size_t>(s.width) * static_cast<size_t>(s.height));
		GLint prevActiveTex = GL_TEXTURE0;
		GLint prevTex = 0;
		GLint prevPackPbo = 0;
		GLint prevPackAlign = 4;
		GLint prevPackRowLen = 0;
		glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
		glActiveTexture(GL_TEXTURE0);
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
		glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackPbo);
		glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlign);
		glGetIntegerv(GL_PACK_ROW_LENGTH, &prevPackRowLen);

		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
		glBindTexture(GL_TEXTURE_2D, s.viewport);
		glPixelStorei(GL_PACK_ALIGNMENT, 1);
		glPixelStorei(GL_PACK_ROW_LENGTH, 0);
		glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());

		glPixelStorei(GL_PACK_ROW_LENGTH, prevPackRowLen);
		glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlign);
		glBindBuffer(GL_PIXEL_PACK_BUFFER, prevPackPbo);
		glBindTexture(GL_TEXTURE_2D, prevTex);
		glActiveTexture(prevActiveTex);

		if (outSize) *outSize = clSize(s.width, s.height);
		return rgba;
	}

	void releaseGpuState(AppState& app)
	{
		if (!app.gpuComposite) return;
		GpuState& s = *app.gpuComposite;
		for (auto& [id, lt] : s.layers)
			if (lt.texture != 0) glDeleteTextures(1, &lt.texture);
		s.layers.clear();
		if (s.accumulator[0] != 0) glDeleteTextures(2, s.accumulator);
		if (s.groupAccum[0] != 0) glDeleteTextures(2, s.groupAccum);
		if (s.maskAccum[0] != 0) glDeleteTextures(2, s.maskAccum);
		if (s.viewport != 0) glDeleteTextures(1, &s.viewport);
		if (s.preview != 0) glDeleteTextures(1, &s.preview);
		if (s.blueNoiseTexture != 0) glDeleteTextures(1, &s.blueNoiseTexture);
		if (s.uploadPBO[0] != 0) glDeleteBuffers(2, s.uploadPBO);
		if (s.framebuffer != 0) glDeleteFramebuffers(1, &s.framebuffer);
		if (s.vertexArray != 0) glDeleteVertexArrays(1, &s.vertexArray);
		if (s.blendProgram != 0) glDeleteProgram(s.blendProgram);
		if (s.encodeProgram != 0) glDeleteProgram(s.encodeProgram);
		if (s.previewProgram != 0) glDeleteProgram(s.previewProgram);
		app.gpuComposite.reset();
	}
}
