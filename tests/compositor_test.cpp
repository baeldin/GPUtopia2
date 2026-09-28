// Checks the GPU compositor (compositor.cpp) against a CPU reference: the
// CPU compositor it replaced. Every blend mode is composited over another,
// with partial coverage, opacity and a hidden layer, and the 8-bit results
// must agree within 1/255 (the reference encodes with the lookup table in
// color.h, the shader with the exact curve). The navigation previews must
// move pixels exactly like the CPU functions they replaced.
//
// Needs an OpenGL context; exits with 77 (skipped) if none can be created.
#include <algorithm>
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "app_state.h"
#include "compositor.h"
#include "layer_manager.h"
#include "log.h"

// The separable blend functions on linear light, s = source, d = backdrop.
inline float blendChannel(const BlendMode mode, const float s, const float d)
{
    auto sat = [](const float x) { return (x < 0.f) ? 0.f : (x > 1.f) ? 1.f : x; };
    switch (mode)
    {
    case BlendMode::Multiply:   return s * d;
    case BlendMode::Screen:     return s + d - s * d;
    case BlendMode::Overlay:    return (d <= 0.5f) ? 2.f * s * d
                                                   : 1.f - 2.f * (1.f - s) * (1.f - d);
    case BlendMode::Darken:     return (s < d) ? s : d;
    case BlendMode::Lighten:    return (s > d) ? s : d;
    case BlendMode::ColorDodge: return (d <= 0.f) ? 0.f
                                     : (s >= 1.f) ? 1.f : sat(d / (1.f - s));
    case BlendMode::ColorBurn:  return (d >= 1.f) ? 1.f
                                     : (s <= 0.f) ? 0.f : 1.f - sat((1.f - d) / s);
    case BlendMode::HardLight:  return (s <= 0.5f) ? 2.f * s * d
                                                   : 1.f - 2.f * (1.f - s) * (1.f - d);
    case BlendMode::SoftLight:
    {
        if (s <= 0.5f) return d - (1.f - 2.f * s) * d * (1.f - d);
        const float dd = (d <= 0.25f) ? ((16.f * d - 12.f) * d + 4.f) * d : std::sqrt(d);
        return d + (2.f * s - 1.f) * (dd - d);
    }
    case BlendMode::Difference: return (d > s) ? d - s : s - d;
    case BlendMode::Exclusion:  return s + d - 2.f * s * d;
    case BlendMode::Add:        return sat(s + d);
    case BlendMode::Subtract:   return sat(d - s);
    case BlendMode::Normal:
    default:                    return s;
    }
}


// the CPU compositor the GPU one replaced
static std::vector<uint8_t> cpuComposite(AppState& app, int pixelCount)
{
    std::vector<color> tex(pixelCount, color(0.f, 0.f, 0.f, 0.f));
    for (auto& lp : app.layers) {
        if (!lp->visible || (int)lp->layerImageLinear.size() != pixelCount) continue;
        const float opacity = lp->opacity; const BlendMode mode = lp->blend;
        for (int p = 0; p < pixelCount; p++) {
            const color& src = lp->layerImageLinear[p]; color& dst = tex[p];
            const float as = std::clamp(src.a, 0.f, 1.f) * opacity; // coverage above 1 would subtract the backdrop
            if (mode == BlendMode::Normal) {
                const float invAs = 1.f - as;
                dst.r = src.r * as + dst.r * invAs; dst.g = src.g * as + dst.g * invAs; dst.b = src.b * as + dst.b * invAs; dst.a = as + dst.a * invAs;
                continue;
            }
            const float ab = dst.a; const float invAb = (ab > 0.f) ? 1.f / ab : 0.f;
            const float db = dst.r * invAb, dg = dst.g * invAb, dbb = dst.b * invAb;
            const float sr = src.r * (1.f - ab) + blendChannel(mode, src.r, db) * ab;
            const float sg = src.g * (1.f - ab) + blendChannel(mode, src.g, dg) * ab;
            const float sb = src.b * (1.f - ab) + blendChannel(mode, src.b, dbb) * ab;
            const float invAs = 1.f - as;
            dst.r = sr * as + dst.r * invAs; dst.g = sg * as + dst.g * invAs; dst.b = sb * as + dst.b * invAs; dst.a = as + ab * invAs;
        }
    }
    std::vector<uint8_t> out(4 * pixelCount);
    for (int i = 0; i < pixelCount; i++) {
        const color& p = tex[i];
        const float a = (p.a < 0.f) ? 0.f : (p.a > 1.f) ? 1.f : p.a;
        out[4 * i] = transferLUT.toSRGB8[transferLUTIndex(p.r)];
        out[4 * i + 1] = transferLUT.toSRGB8[transferLUTIndex(p.g)];
        out[4 * i + 2] = transferLUT.toSRGB8[transferLUTIndex(p.b)];
        out[4 * i + 3] = static_cast<uint8_t>(a * 255.f + 0.5f);
    }
    return out;
}

static std::vector<color> pattern(int w, int h, float seed, bool partialAlpha)
{
    std::vector<color> img(w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const float u = x / float(w), v = y / float(h);
        float a = partialAlpha ? 0.5f + 0.5f * std::sin(9 * u + 5 * v + seed) : 1.f;
        if (partialAlpha && (x + y) % 17 == 0) a = 0.f;   // empty flame pixels
        img[y * w + x] = color(0.5f + 0.5f * std::sin(7 * u + seed), 0.5f + 0.5f * std::cos(5 * v + 2 * seed), u * v, a);
    }
    return img;
}

int main(int argc, char** argv)
{
    g_logLevel = LogLevel::Warn;
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (!glfwInit()) { std::printf("SKIP: no display\n"); return 77; }
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* w = glfwCreateWindow(64, 64, "compositor_test", nullptr, nullptr);
    if (!w) { std::printf("SKIP: no OpenGL context\n"); return 77; }
    glfwMakeContextCurrent(w); glewInit();
    AppState app;
    layers::beginFrame(app); // the default layer
    while (app.layers.size() < 4) app.layers.push_back(std::make_unique<FractalLayer>());
    const char* modeNames[] = { "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "ColorDodge", "ColorBurn",
        "HardLight", "SoftLight", "Difference", "Exclusion", "Add", "Subtract" };
    const int W = 333, H = 217, N = W * H;
    for (auto& lp : app.layers) lp->cf.image.size = clSize(W, H);
    int worst = 0;
    for (int m = 0; m < 14; m++)
    {
        app.layers[0]->layerImageLinear = pattern(W, H, 0.3f, false); app.layers[0]->imageVersion++; app.layers[0]->blend = BlendMode::Normal; app.layers[0]->opacity = 1.f;
        app.layers[1]->layerImageLinear = pattern(W, H, 1.7f, true);  app.layers[1]->imageVersion++; app.layers[1]->blend = (BlendMode)m; app.layers[1]->opacity = 0.7f;
        app.layers[2]->layerImageLinear = pattern(W, H, 2.9f, true);  app.layers[2]->imageVersion++; app.layers[2]->blend = (BlendMode)((m + 5) % 14); app.layers[2]->opacity = 0.45f;
        app.layers[3]->layerImageLinear = pattern(W, H, 4.1f, true);  app.layers[3]->imageVersion++; app.layers[3]->visible = false;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        const std::vector<uint8_t> gpu = compositor::readViewport(app);
        const std::vector<uint8_t> cpu = cpuComposite(app, N);
        int maxDiff = 0; size_t over1 = 0;
        for (size_t i = 0; i < cpu.size(); i++) { const int d = std::abs(int(gpu[i]) - int(cpu[i])); maxDiff = std::max(maxDiff, d); if (d > 1) over1++; }
        worst = std::max(worst, maxDiff);
        std::printf("  %-11s (over %-11s): max difference %d/255, %zu values off by more than 1\n", modeNames[m], modeNames[(m + 5) % 14], maxDiff, over1);
    }

    // drag preview against the old CPU mappings, on the viewport's own pixels
    const std::vector<uint8_t> base = compositor::readViewport(app);
    auto px = [&](const std::vector<uint8_t>& v, int i) { return uint32_t(v[4*i]) | uint32_t(v[4*i+1]) << 8 | uint32_t(v[4*i+2]) << 16 | uint32_t(v[4*i+3]) << 24; };
    const uint32_t black = 0xff000000u;
    int previewMismatches = 0;
    auto check = [&](const char* name, compositor::Preview kind, auto oldPixel) {
        compositor::drawNavigationPreview(app, kind);
        GLint prev; glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev);
        glBindTexture(GL_TEXTURE_2D, compositor::viewportTexture(app));
        std::vector<uint8_t> out(4 * N); glPixelStorei(GL_PACK_ALIGNMENT, 1); glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, out.data());
        int diff = 0;
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) if (px(out, y * W + x) != oldPixel(x, y)) diff++;
        std::printf("  preview %-6s: %d of %d pixels differ from the CPU mapping\n", name, diff, N);
        previewMismatches += diff;
    };
    app.nav.dragOffset = { 37, -21 };
    check("pan", compositor::Preview::Pan, [&](int x, int y) {   // old: new[(y+dy)*w + x+dx] = old[y*w+x]
        const int ox = x - 37, oy = y + 21;
        return (ox >= 0 && oy >= 0 && ox < W && oy < H) ? px(base, oy * W + ox) : black; });
    app.nav.dragStart = { 120, 80 }; app.nav.dragZoomFactor = 1.37;
    check("zoom", compositor::Preview::Zoom, [&](int x, int y) {
        const int ox = 120 - (120 - x) / 1.37, oy = 80 - (80 - y) / 1.37;
        return (ox >= 0 && oy >= 0 && ox < W && oy < H) ? px(base, oy * W + ox) : black; });
    app.nav.dragAngle = 0.4;
    check("rotate", compositor::Preview::Rotate, [&](int x, int y) {
        const Complex<double> zRot = Complex<double>(std::cos(0.4), std::sin(0.4)).conj();
        const Complex<double> c(W / 2.f, H / 2.f);
        const Complex<double> o = (Complex<double>(x, y) - c) * zRot + c;
        const int ox = (int)o.x, oy = (int)o.y;
        return (ox >= 0 && oy >= 0 && ox < W && oy < H) ? px(base, oy * W + ox) : black; });

    // A bright flame layer can come with a coverage above 1; it has to cover
    // the layer beneath, not subtract it (a dark imprint of the layer on top).
    int coverageDiff = 0;
    {
        app.layers[0]->layerImageLinear.assign(N, color(1.f, 1.f, 1.f, 1.f));  app.layers[0]->imageVersion++;
        app.layers[0]->blend = BlendMode::Normal; app.layers[0]->opacity = 1.f;
        app.layers[1]->layerImageLinear.assign(N, color(0.5f, 0.5f, 0.5f, 2.4f)); app.layers[1]->imageVersion++;
        app.layers[1]->blend = BlendMode::Normal; app.layers[1]->opacity = 1.f;
        app.layers[2]->visible = false;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        const std::vector<uint8_t> gpu = compositor::readViewport(app);
        const int expected = 188; // linear 0.5 in sRGB
        for (int i = 0; i < N; i++)
            for (int c = 0; c < 3; c++)
                coverageDiff = std::max(coverageDiff, std::abs(int(gpu[4 * i + c]) - expected));
        std::printf("  coverage 2.4 over white: largest difference to %d is %d\n", expected, coverageDiff);
    }

    const bool passed = worst <= 1 && previewMismatches == 0 && coverageDiff <= 1;
    std::printf("%s (largest blend difference %d/255, %d preview mismatches)\n",
        passed ? "PASSED" : "FAILED", worst, previewMismatches);
    return passed ? 0 : 1;
}
