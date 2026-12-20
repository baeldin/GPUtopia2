// Checks the GPU compositor (compositor.cpp) against a CPU reference: the
// CPU compositor it replaced. Every blend mode is composited over another,
// with partial coverage, opacity and a hidden layer, and the 8-bit results
// must agree within 1/255 (the reference encodes with the lookup table in
// color.h, the shader with the exact curve). The navigation previews must
// move pixels exactly like the CPU functions they replaced.
//
// Needs an OpenGL context; exits with 77 (skipped) if none can be created.
#include <algorithm>
#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "app_state.h"
#include "blue_noise.h"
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


// Blend one source pixel (straight or premultiplied) onto a premultiplied backdrop pixel.
static void cpuBlendPixel(color& dst, const color& src, const BlendMode mode, const float opacity,
    const bool srcPremultiplied, const float maskAlpha = 1.f)
{
    const float srcA = std::clamp(src.a, 0.f, 1.f);
    const float sr0 = srcPremultiplied ? ((src.a > 0.f) ? src.r / src.a : 0.f) : src.r;
    const float sg0 = srcPremultiplied ? ((src.a > 0.f) ? src.g / src.a : 0.f) : src.g;
    const float sb0 = srcPremultiplied ? ((src.a > 0.f) ? src.b / src.a : 0.f) : src.b;
    const float as = srcA * opacity * std::clamp(maskAlpha, 0.f, 1.f);
    if (mode == BlendMode::Normal) {
        const float invAs = 1.f - as;
        dst.r = sr0 * as + dst.r * invAs;
        dst.g = sg0 * as + dst.g * invAs;
        dst.b = sb0 * as + dst.b * invAs;
        dst.a = as + dst.a * invAs;
        return;
    }
    const float ab = dst.a;
    const float invAb = (ab > 0.f) ? 1.f / ab : 0.f;
    const float db = dst.r * invAb, dg = dst.g * invAb, dbb = dst.b * invAb;
    const float sr = sr0 * (1.f - ab) + blendChannel(mode, sr0, db) * ab;
    const float sg = sg0 * (1.f - ab) + blendChannel(mode, sg0, dg) * ab;
    const float sb = sb0 * (1.f - ab) + blendChannel(mode, sb0, dbb) * ab;
    const float invAs = 1.f - as;
    dst.r = sr * as + dst.r * invAs;
    dst.g = sg * as + dst.g * invAs;
    dst.b = sb * as + dst.b * invAs;
    dst.a = as + ab * invAs;
}

static float evalMaskAlpha(const std::vector<const FractalLayer*>& masks, int p)
{
    float m = 1.f;
    for (const FractalLayer* ml : masks)
        m *= std::clamp(ml->layerImageLinear[p].a, 0.f, 1.f);
    return m;
}

// CPU reference matching the GPU compositor, including layer groups, Pass Through, and masks.
static std::vector<uint8_t> cpuComposite(AppState& app, int pixelCount)
{
    std::vector<color> tex(pixelCount, color(0.f, 0.f, 0.f, 0.f));
    std::vector<const FractalLayer*> pendingMasks;
    const auto top = layers::buildTopLevel(app);
    for (const auto& item : top) {
        if (!item.isGroup) {
            const FractalLayer& L = *app.layers[item.layerIndex];
            if (L.isMask) {
                if (L.visible && (int)L.layerImageLinear.size() == pixelCount)
                    pendingMasks.push_back(&L);
                continue;
            }
            std::vector<const FractalLayer*> itemMasks = std::move(pendingMasks);
            pendingMasks.clear();
            if (!L.visible || (int)L.layerImageLinear.size() != pixelCount) continue;
            for (int p = 0; p < pixelCount; p++)
                cpuBlendPixel(tex[p], L.layerImageLinear[p], L.blend, L.opacity, false, evalMaskAlpha(itemMasks, p));
            continue;
        }
        std::vector<const FractalLayer*> groupMasks = std::move(pendingMasks);
        pendingMasks.clear();
        const LayerGroup& G = app.groups[item.groupIndex];
        if (!G.visible || G.opacity <= 0.f) continue;
        struct ChildEntry { const FractalLayer* layer; std::vector<const FractalLayer*> masks; };
        std::vector<ChildEntry> vis;
        std::vector<const FractalLayer*> childMasks;
        for (int idx : item.childLayers) {
            const FractalLayer& L = *app.layers[idx];
            if (L.isMask) {
                if (L.visible && (int)L.layerImageLinear.size() == pixelCount)
                    childMasks.push_back(&L);
                continue;
            }
            std::vector<const FractalLayer*> masksForChild = std::move(childMasks);
            childMasks.clear();
            if (L.visible && (int)L.layerImageLinear.size() == pixelCount)
                vis.push_back({ &L, std::move(masksForChild) });
        }
        if (vis.empty()) continue;
        if (G.blend == BlendMode::PassThrough) {
            const bool needFade = (G.opacity < 1.f) || !groupMasks.empty();
            std::vector<color> before = needFade ? tex : std::vector<color>{};
            for (const ChildEntry& ce : vis)
                for (int p = 0; p < pixelCount; p++)
                    cpuBlendPixel(tex[p], ce.layer->layerImageLinear[p], ce.layer->blend, ce.layer->opacity, false,
                        evalMaskAlpha(ce.masks, p));
            if (needFade) {
                for (int p = 0; p < pixelCount; p++) {
                    const float op = G.opacity * evalMaskAlpha(groupMasks, p);
                    const float inv = 1.f - op;
                    tex[p].r = before[p].r * inv + tex[p].r * op;
                    tex[p].g = before[p].g * inv + tex[p].g * op;
                    tex[p].b = before[p].b * inv + tex[p].b * op;
                    tex[p].a = before[p].a * inv + tex[p].a * op;
                }
            }
        } else {
            std::vector<color> gbuf(pixelCount, color(0.f, 0.f, 0.f, 0.f));
            for (const ChildEntry& ce : vis)
                for (int p = 0; p < pixelCount; p++)
                    cpuBlendPixel(gbuf[p], ce.layer->layerImageLinear[p], ce.layer->blend, ce.layer->opacity, false,
                        evalMaskAlpha(ce.masks, p));
            for (int p = 0; p < pixelCount; p++)
                cpuBlendPixel(tex[p], gbuf[p], G.blend, G.opacity, true, evalMaskAlpha(groupMasks, p));
        }
    }
    std::vector<uint8_t> out(4 * pixelCount);
    for (int i = 0; i < pixelCount; i++) {
        const color& p = tex[i];
        out[4 * i] = transferLUT.toSRGB8[transferLUTIndex(p.r)];
        out[4 * i + 1] = transferLUT.toSRGB8[transferLUTIndex(p.g)];
        out[4 * i + 2] = transferLUT.toSRGB8[transferLUTIndex(p.b)];
        out[4 * i + 3] = 255;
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
    glfwMakeContextCurrent(w);
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) { std::printf("SKIP: failed to load OpenGL\n"); return 77; }
    AppState app;
    // Blend reference checks below compare against an undithered CPU reference;
    // blue-noise dithering (active by default) is verified in its own section below.
    app.blueNoiseDither = false;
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

    // A single semi-transparent layer (like a flame layer) must encode its
    // premultiplied RGB over black with opaque viewport alpha (255), so
    // ImGui::Image does not attenuate it a second time.
    int singleAlphaDiff = 0;
    {
        app.layers[0]->layerImageLinear.assign(N, color(1.f, 0.5f, 0.f, 0.25f)); app.layers[0]->imageVersion++;
        app.layers[0]->visible = true; app.layers[0]->blend = BlendMode::Normal; app.layers[0]->opacity = 1.f;
        app.layers[1]->visible = false;
        app.layers[2]->visible = false;
        app.layers[3]->visible = false;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        const std::vector<uint8_t> gpu = compositor::readViewport(app);
        const std::vector<uint8_t> cpu = cpuComposite(app, N);
        for (size_t i = 0; i < cpu.size(); i++)
            singleAlphaDiff = std::max(singleAlphaDiff, std::abs(int(gpu[i]) - int(cpu[i])));
        std::printf("  single semi-transparent layer (opaque viewport alpha): max diff %d/255\n", singleAlphaDiff);
        app.layers[1]->visible = true;
    }

    // Layer group compositing: isolated groups (every blend mode), Pass Through
    // at opacity 1.0 and < 1.0, hidden group, empty group.
    int groupWorst = 0;
    int passThroughDiff = 0;
    bool isolationDiffers = false;
    {
        app.layers[0]->layerImageLinear = pattern(W, H, 0.3f, false); app.layers[0]->imageVersion++;
        app.layers[0]->visible = true; app.layers[0]->blend = BlendMode::Normal; app.layers[0]->opacity = 1.f;
        app.layers[1]->layerImageLinear = pattern(W, H, 1.7f, true);  app.layers[1]->imageVersion++;
        app.layers[1]->visible = true; app.layers[1]->blend = BlendMode::Multiply; app.layers[1]->opacity = 0.8f;
        app.layers[2]->layerImageLinear = pattern(W, H, 2.9f, true);  app.layers[2]->imageVersion++;
        app.layers[2]->visible = true; app.layers[2]->blend = BlendMode::Screen; app.layers[2]->opacity = 0.6f;
        app.layers[3]->layerImageLinear = pattern(W, H, 4.1f, true);  app.layers[3]->imageVersion++;
        app.layers[3]->visible = true; app.layers[3]->blend = BlendMode::Overlay; app.layers[3]->opacity = 0.5f;

        // Baseline ungrouped render
        app.groups.clear();
        for (auto& lp : app.layers) lp->groupId = 0;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        const std::vector<uint8_t> ungroupedGpu = compositor::readViewport(app);

        // Group layers 1 and 2 together, plus an empty group after layer 3
        LayerGroup g;
        g.name = "Group 0";
        g.blend = BlendMode::PassThrough;
        g.opacity = 1.f;
        g.visible = true;
        g.insertPos = 1;
        app.layers[1]->groupId = g.id;
        app.layers[2]->groupId = g.id;
        app.groups.push_back(g);

        LayerGroup emptyG;
        emptyG.name = "Empty";
        emptyG.blend = BlendMode::Multiply;
        emptyG.opacity = 0.5f;
        emptyG.insertPos = 4;
        app.groups.push_back(emptyG);

        // Pass Through @ opacity 1.0 must match ungrouped bit-for-bit
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        const std::vector<uint8_t> passThroughGpu = compositor::readViewport(app);
        for (size_t i = 0; i < ungroupedGpu.size(); i++)
            passThroughDiff = std::max(passThroughDiff, std::abs(int(passThroughGpu[i]) - int(ungroupedGpu[i])));
        std::printf("  group PassThrough @1.0 vs ungrouped: max diff %d/255\n", passThroughDiff);

        // Pass Through @ opacity 0.45 vs CPU reference
        app.groups[0].opacity = 0.45f;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        {
            const std::vector<uint8_t> gpu = compositor::readViewport(app);
            const std::vector<uint8_t> cpu = cpuComposite(app, N);
            int maxDiff = 0;
            for (size_t i = 0; i < cpu.size(); i++)
                maxDiff = std::max(maxDiff, std::abs(int(gpu[i]) - int(cpu[i])));
            groupWorst = std::max(groupWorst, maxDiff);
            std::printf("  group PassThrough @0.45: max diff %d/255\n", maxDiff);
        }

        // Isolated group @ opacity 0.7 across all 14 blend modes
        app.groups[0].opacity = 0.7f;
        std::vector<uint8_t> isolatedNormalGpu;
        for (int m = 0; m < 14; m++)
        {
            app.groups[0].blend = (BlendMode)m;
            app.compositeDirty = true;
            compositor::compositeAndUpload(app);
            const std::vector<uint8_t> gpu = compositor::readViewport(app);
            const std::vector<uint8_t> cpu = cpuComposite(app, N);
            if (m == 0) isolatedNormalGpu = gpu;
            int maxDiff = 0;
            for (size_t i = 0; i < cpu.size(); i++)
                maxDiff = std::max(maxDiff, std::abs(int(gpu[i]) - int(cpu[i])));
            groupWorst = std::max(groupWorst, maxDiff);
        }
        // Verify isolated Normal (at opacity 1.0) actually differs from Pass Through because child 1 uses Multiply
        app.groups[0].blend = BlendMode::Normal;
        app.groups[0].opacity = 1.f;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        const std::vector<uint8_t> iso1 = compositor::readViewport(app);
        for (size_t i = 0; i < iso1.size(); i++)
            if (std::abs(int(iso1[i]) - int(ungroupedGpu[i])) > 5) { isolationDiffers = true; break; }
        std::printf("  isolated groups (all 14 modes): max diff %d/255, differs from PassThrough: %s\n",
            groupWorst, isolationDiffers ? "yes" : "NO");

        // Hidden group must leave children out completely
        app.groups[0].visible = false;
        app.compositeDirty = true;
        compositor::compositeAndUpload(app);
        {
            const std::vector<uint8_t> gpu = compositor::readViewport(app);
            const std::vector<uint8_t> cpu = cpuComposite(app, N);
            int maxDiff = 0;
            for (size_t i = 0; i < cpu.size(); i++)
                maxDiff = std::max(maxDiff, std::abs(int(gpu[i]) - int(cpu[i])));
            groupWorst = std::max(groupWorst, maxDiff);
            std::printf("  hidden group: max diff %d/255\n", maxDiff);
        }
    }

    // Layer mask compositing: single mask, stacked masks, hidden mask, hidden target
    // (must not leak mask to next layer), mask inside group, mask on isolated & Pass Through groups.
    int maskWorst = 0;
    {
        auto checkMaskCase = [&](const char* label) {
            app.compositeDirty = true;
            compositor::compositeAndUpload(app);
            const std::vector<uint8_t> gpu = compositor::readViewport(app);
            const std::vector<uint8_t> cpu = cpuComposite(app, N);
            int maxDiff = 0;
            for (size_t i = 0; i < cpu.size(); i++)
                maxDiff = std::max(maxDiff, std::abs(int(gpu[i]) - int(cpu[i])));
            maskWorst = std::max(maskWorst, maxDiff);
            std::printf("  mask %-28s: max diff %d/255\n", label, maxDiff);
        };

        app.groups.clear();
        for (auto& lp : app.layers) { lp->groupId = 0; lp->isMask = false; lp->visible = true; lp->opacity = 1.f; lp->blend = BlendMode::Normal; }
        app.layers[0]->layerImageLinear = pattern(W, H, 0.3f, false); app.layers[0]->imageVersion++;
        app.layers[1]->layerImageLinear = pattern(W, H, 1.7f, true);  app.layers[1]->imageVersion++;
        app.layers[2]->layerImageLinear = pattern(W, H, 2.9f, true);  app.layers[2]->imageVersion++;
        app.layers[3]->layerImageLinear = pattern(W, H, 4.1f, true);  app.layers[3]->imageVersion++;

        // 1. Single mask on layer 2 (with Multiply blend and opacity 0.75)
        app.layers[1]->isMask = true;
        app.layers[2]->blend = BlendMode::Multiply;
        app.layers[2]->opacity = 0.75f;
        app.layers[3]->visible = false;
        checkMaskCase("single mask on layer");

        // 2. Hidden mask leaves target unmasked
        app.layers[1]->visible = false;
        checkMaskCase("hidden mask");
        app.layers[1]->visible = true;

        // 3. Hidden target consumes mask without leaking to layer 3
        app.layers[2]->visible = false;
        app.layers[3]->visible = true;
        app.layers[3]->blend = BlendMode::Screen;
        checkMaskCase("hidden target consumes mask");
        app.layers[2]->visible = true;

        // 4. Stacked consecutive masks (L1 + L2 mask L3)
        app.layers[2]->isMask = true;
        checkMaskCase("stacked masks");

        // 5. Mask inside a group + mask on isolated group and Pass Through group
        app.layers[1]->isMask = true;  // top-level mask for Group 0
        app.layers[2]->isMask = true;  // internal mask for L3 inside Group 0
        LayerGroup mg;
        mg.name = "MaskedGroup";
        mg.blend = BlendMode::Overlay;
        mg.opacity = 0.8f;
        mg.visible = true;
        mg.insertPos = 2;
        app.layers[2]->groupId = mg.id;
        app.layers[3]->groupId = mg.id;
        app.groups.push_back(mg);
        checkMaskCase("mask on isolated group");

        app.groups[0].blend = BlendMode::PassThrough;
        app.groups[0].opacity = 1.f;
        checkMaskCase("mask on PassThrough @1.0");

        app.groups[0].opacity = 0.55f;
        checkMaskCase("mask on PassThrough @0.55");
    }

    // Blue-noise dithering: mask integrity, pure black/white preservation,
    // proportional sub-LSB shift probability across a single 8-bit band,
    // exact CPU/GPU tile match, and clean toggle back off.
    bool ditherOk = true;
    {
        // 1. Verify the precalculated 128x128 mask is an exact permutation of [0, 16383].
        std::vector<int> seen(blueNoise::kCount, 0);
        double meanSum = 0.0;
        for (int i = 0; i < blueNoise::kCount; ++i)
        {
            const uint16_t r = blueNoise::kMask128x128[i];
            if (r >= blueNoise::kCount) { ditherOk = false; break; }
            seen[r]++;
            meanSum += blueNoise::sampleNormalized(i % blueNoise::kSize, i / blueNoise::kSize);
        }
        for (int c : seen) if (c != 1) ditherOk = false;
        if (std::abs(meanSum / blueNoise::kCount - 0.5) > 1e-6) ditherOk = false;

        // 2. Test on a 256x256 image (exact 2x2 tiling of the 128x128 mask).
        const int DW = 256, DH = 256, DN = DW * DH;
        app.groups.clear();
        for (auto& lp : app.layers) {
            lp->cf.image.size = clSize(DW, DH);
            lp->groupId = 0;
            lp->isMask = false;
            lp->visible = false;
            lp->opacity = 1.f;
            lp->blend = BlendMode::Normal;
        }
        app.layers[0]->visible = true;
        app.blueNoiseDither = true;

        auto renderFlatSrgb = [&](float srgbVal) {
            const float lin = sRGBtoLinear(srgbVal);
            app.layers[0]->layerImageLinear.assign(DN, color(lin, lin, lin, 1.f));
            app.layers[0]->imageVersion++;
            app.compositeDirty = true;
            compositor::compositeAndUpload(app);
            return compositor::readViewport(app);
        };

        // Pure black and pure white must stay completely noise-free.
        {
            const std::vector<uint8_t> blackOut = renderFlatSrgb(0.f);
            const std::vector<uint8_t> whiteOut = renderFlatSrgb(1.f);
            for (int i = 0; i < DN; ++i) {
                for (int c = 0; c < 3; ++c) {
                    if (blackOut[4 * i + c] != 0) ditherOk = false;
                    if (whiteOut[4 * i + c] != 255) ditherOk = false;
                }
            }
        }

        // Within band [40, 41], shift probability must track fractional position f
        // and match the CPU blue-noise reference per pixel.
        const int baseCode = 40;
        const float fracs[] = { 0.10f, 0.25f, 0.50f, 0.75f, 0.90f };
        for (float f : fracs)
        {
            const float targetSrgb = (static_cast<float>(baseCode) + f) / 255.f;
            const std::vector<uint8_t> out = renderFlatSrgb(targetSrgb);
            int countHi = 0;
            int outOfBand = 0;
            int cpuMismatches = 0;
            const float encodedExact = linearToSRGB(sRGBtoLinear(targetSrgb));
            for (int y = 0; y < DH; ++y)
            {
                for (int x = 0; x < DW; ++x)
                {
                    const int i = y * DW + x;
                    const uint8_t r = out[4 * i];
                    const uint8_t g = out[4 * i + 1];
                    const uint8_t b = out[4 * i + 2];
                    if (r != g || r != b) ditherOk = false; // monochrome dither on gray
                    if (r == baseCode + 1) countHi++;
                    else if (r != baseCode) outOfBand++;
                    const float n = blueNoise::sampleNormalized(x, y);
                    const uint8_t expected = static_cast<uint8_t>(std::min(std::floor(encodedExact * 255.f + n), 255.f));
                    if (r != expected) cpuMismatches++;
                }
            }
            const double observed = static_cast<double>(countHi) / DN;
            const bool okFrac = (outOfBand == 0) && (std::abs(observed - f) < 0.002) && (cpuMismatches <= 4);
            if (!okFrac) ditherOk = false;
            std::printf("  blue-noise band 40+%.2f: shifted %.4f (expected %.2f), outOfBand=%d, cpuMismatches=%d\n",
                f, observed, f, outOfBand, cpuMismatches);
        }

        // Turning dithering back off restores flat undithered quantization.
        app.blueNoiseDither = false;
        const std::vector<uint8_t> undithered = renderFlatSrgb((40.25f) / 255.f);
        for (int i = 0; i < DN; ++i)
            if (undithered[4 * i] != 40) ditherOk = false;
    }

    // Multi-document readViewport isolation, actual-dimension reporting, and GL pack state safety.
    bool multiDocReadOk = true;
    {
        AppState doc2(app.gpuOwner);
        doc2.blueNoiseDither = false;
        doc2.layers.push_back(std::make_unique<FractalLayer>());
        doc2.layers[0]->cf.image.size = clSize(19, 13);
        doc2.layers[0]->visible = true;
        doc2.layers[0]->opacity = 1.f;
        doc2.layers[0]->blend = BlendMode::Normal;
        const float linR = sRGBtoLinear(180.f / 255.f);
        const float linG = sRGBtoLinear(90.f / 255.f);
        const float linB = sRGBtoLinear(45.f / 255.f);
        doc2.layers[0]->layerImageLinear.assign(19 * 13, color(linR, linG, linB, 1.f));
        doc2.layers[0]->imageVersion++;
        doc2.compositeDirty = true;
        compositor::compositeAndUpload(doc2);

        // Simulate a pending image-size change on the layer before recompositing,
        // plus non-default GL pack state: readViewport must still report the
        // composited texture's real dimensions and restore GL pack state cleanly.
        doc2.layers[0]->cf.image.size = clSize(512, 512);
        glPixelStorei(GL_PACK_ROW_LENGTH, 7);
        glPixelStorei(GL_PACK_ALIGNMENT, 8);
        clSize readSize(0, 0);
        const std::vector<uint8_t> rgba2 = compositor::readViewport(doc2, &readSize);
        GLint afterRowLen = -1, afterAlign = -1;
        glGetIntegerv(GL_PACK_ROW_LENGTH, &afterRowLen);
        glGetIntegerv(GL_PACK_ALIGNMENT, &afterAlign);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);

        if (readSize.x != 19 || readSize.y != 13 || rgba2.size() != 4u * 19u * 13u)
            multiDocReadOk = false;
        if (afterRowLen != 7 || afterAlign != 8)
            multiDocReadOk = false;
        if (multiDocReadOk)
        {
            for (int i = 0; i < 19 * 13; ++i)
            {
                if (std::abs(int(rgba2[4 * i + 0]) - 180) > 1 ||
                    std::abs(int(rgba2[4 * i + 1]) - 90) > 1 ||
                    std::abs(int(rgba2[4 * i + 2]) - 45) > 1 ||
                    rgba2[4 * i + 3] != 255)
                {
                    multiDocReadOk = false;
                    break;
                }
            }
        }
        compositor::releaseGpuState(doc2);
        std::printf("  multi-doc readViewport: %s (size=%dx%d)\n",
            multiDocReadOk ? "ok" : "FAIL", readSize.x, readSize.y);
    }

    const bool passed = worst <= 1 && previewMismatches == 0 && coverageDiff <= 1
        && singleAlphaDiff <= 1 && passThroughDiff == 0 && groupWorst <= 1 && isolationDiffers && maskWorst <= 1
        && ditherOk && multiDocReadOk;
    std::printf("%s (largest blend difference %d/255, group diff %d/255, mask diff %d/255, %d preview mismatches, dither=%s, multiDocRead=%s)\n",
        passed ? "PASSED" : "FAILED", worst, groupWorst, maskWorst, previewMismatches,
        ditherOk ? "ok" : "FAIL", multiDocReadOk ? "ok" : "FAIL");
    return passed ? 0 : 1;
}
