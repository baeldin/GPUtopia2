#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "cl_fractal.h"
#include "color.h"
#include "gpu_worker.h"

// What an edit to a layer's fractal requires. Whoever makes the edit (a panel
// widget, the mouse, a menu) marks it on the layer with markChanged(), and
// layerSync::applyChanges() acts on it once per frame.
namespace Change
{
    enum : unsigned
    {
        None       = 0,
        Fragments  = 1u << 0, // different fragment files: new parameters, rebuild the kernel
        Code       = 1u << 1, // same fragments, other code (precision, flame mode, reload): rebuild
        Render     = 1u << 2, // anything the fractal kernel reads: render again from zero
        Navigation = 1u << 3, // center, zoom or angle: render again and move linked layers along
        Size       = 1u << 4, // image size: every layer is resized to match
        Tonemap    = 1u << 5, // flame render settings: rerun only the image kernel
        NoHistory  = 1u << 6, // not an undo step of its own (undo and redo themselves)
        // the whole fractal was replaced (open, paste)
        Replaced   = Code | Render | Navigation | Size | Tonemap
    };
}

// Identifies a layer to the GpuWorker. UI thread only.
inline uint64_t newLayerId()
{
    static uint64_t next = 1;
    return next++;
}

// How a layer is combined with everything already composited beneath it.
// Normal is plain source-over; the rest are the usual separable blend
// functions, evaluated per channel.
enum class BlendMode : int
{
    Normal = 0, Multiply, Screen, Overlay, Darken, Lighten,
    ColorDodge, ColorBurn, HardLight, SoftLight,
    Difference, Exclusion, Add, Subtract,
    Count
};

inline const char* const blendModeNames[] = {
    "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten",
    "Color Dodge", "Color Burn", "Hard Light", "Soft Light",
    "Difference", "Exclusion", "Add", "Subtract"
};
static_assert(sizeof(blendModeNames) / sizeof(blendModeNames[0]) == (size_t)BlendMode::Count,
    "blendModeNames must stay in step with BlendMode");

// The separable blend functions, s = source channel, d = backdrop channel, both
// in [0, 1]. Same formulas as the W3C compositing spec.
//
// The compositor feeds these LINEAR light, not the display-encoded values
// Photoshop blends, because linear is what the rest of the pipeline works in.
// Add and Screen therefore stack like real light, which is what a fractal stack
// wants; the trade-off is that the contrast modes (Overlay, Soft Light, Hard
// Light) pivot around linear 0.5 rather than mid-grey, so they bite harder than
// their Photoshop namesakes.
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

struct FractalLayer {
    clFractal cf;
    // Change:: flags marked since the last layerSync::applyChanges()
    unsigned pendingChanges = Change::None;
    void markChanged(const unsigned changes) { pendingChanges |= changes; }
    // cf.image as of the last applyChanges(); the navigation step a change
    // made is measured from here and replayed on linked layers.
    clFractalImage appliedImage;
    std::vector<clFractalContainer> history;
    int historyIndex = -1;

    // GPU bookkeeping, UI thread only. The kernels and buffers themselves live
    // in the GpuWorker under `id`; everything here is updated from its results.
    uint64_t id = newLayerId();
    // Bumped to cancel queued and running renders; the worker compares it with
    // the generation each job was submitted with.
    std::shared_ptr<std::atomic<uint64_t>> generation = std::make_shared<std::atomic<uint64_t>>(0);
    // The fractal as it was when the current generation started rendering.
    std::shared_ptr<const clFractal> renderSnapshot;
    int jobsInFlight = 0;
    int compilesInFlight = 0;
    uint64_t compileSeq = 0;     // of the latest fractal kernel build requested
    bool imgKernelRequested = false;
    bool fractalKernelReady = false;
    bool imgKernelReady = false;
    bool tonemapPending = false; // re-run only the image kernel, e.g. after a brightness change
    KernelBuildStatus fractalBuild;
    KernelBuildStatus imgBuild;

    bool compiling() const { return compilesInFlight > 0; }
    bool hasError() const { return !fractalBuild.ok() || !imgBuild.ok() || cf.parseError(); }
    // Throw away the samples accumulated so far and render again from zero.
    // Anything still queued or running for the old state is cancelled.
    void restartRender()
    {
        generation->fetch_add(1, std::memory_order_relaxed);
        renderSnapshot.reset();
        cf.image.resetStatus();
        cf.status.done = false;
        cf.timings.clear();
        tonemapPending = false;
    }

    std::vector<color> layerImage;
    // layerImage decoded to linear light, refreshed on every readback. The
    // compositor blends these: mixing the display-encoded values would make a
    // 50% blend land at ~21% of the light it should.
    std::vector<color> layerImageLinear;
    std::string name = "Layer 0";
    bool visible = true;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;
    bool needsStartup = true;
    bool pendingRemoval = false;
    bool linkedNavigation = true; // pan/zoom/rotate together with active layer
};
