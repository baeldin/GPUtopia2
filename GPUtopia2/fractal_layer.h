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
#include "render_timer.h"

// What an edit to a layer's fractal requires. Whoever makes the edit (a panel
// widget, the mouse, a menu) marks it on the layer with markChanged(), and
// layerSync::applyChanges() acts on it once per frame.
namespace Change
{
    enum : unsigned
    {
        None       = 0,
        Fragments  = 1u << 0, // different fragment files: the new ones start from their default parameters, rebuild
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
// functions, evaluated per channel. PassThrough is group-only: the group's
// children blend directly onto the outer stack instead of into an isolated
// buffer first.
enum class BlendMode : int
{
    Normal = 0, Multiply, Screen, Overlay, Darken, Lighten,
    ColorDodge, ColorBurn, HardLight, SoftLight,
    Difference, Exclusion, Add, Subtract,
    Count,
    PassThrough = Count
};

inline const char* const blendModeNames[] = {
    "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten",
    "Color Dodge", "Color Burn", "Hard Light", "Soft Light",
    "Difference", "Exclusion", "Add", "Subtract"
};
static_assert(sizeof(blendModeNames) / sizeof(blendModeNames[0]) == (size_t)BlendMode::Count,
    "blendModeNames must stay in step with BlendMode");

// Blend mode dropdown names for layer groups: Pass Through first, then the
// regular layer modes in BlendMode order.
inline const char* const groupBlendModeNames[] = {
    "Pass Through",
    "Normal", "Multiply", "Screen", "Overlay", "Darken", "Lighten",
    "Color Dodge", "Color Burn", "Hard Light", "Soft Light",
    "Difference", "Exclusion", "Add", "Subtract"
};
inline constexpr int groupBlendModeCount = (int)BlendMode::Count + 1;
static_assert(sizeof(groupBlendModeNames) / sizeof(groupBlendModeNames[0]) == (size_t)groupBlendModeCount,
    "groupBlendModeNames must stay in step with BlendMode");

inline const char* blendModeName(const BlendMode mode)
{
    if (mode == BlendMode::PassThrough) return "Pass Through";
    const int idx = (int)mode;
    if (idx >= 0 && idx < (int)BlendMode::Count) return blendModeNames[idx];
    return "Normal";
}

inline int groupBlendToComboIndex(const BlendMode mode)
{
    return (mode == BlendMode::PassThrough) ? 0 : ((int)mode + 1);
}

inline BlendMode comboIndexToGroupBlend(const int index)
{
    if (index <= 0) return BlendMode::PassThrough;
    if (index - 1 < (int)BlendMode::Count) return (BlendMode)(index - 1);
    return BlendMode::Normal;
}

// A single-level container of FractalLayers. Its children live contiguously
// in AppState::layers with matching FractalLayer::groupId. Empty groups keep
// their stack position via insertPos (index into AppState::layers where the
// group sits, with ties broken by order in AppState::groups).
struct LayerGroup {
    uint64_t id = newLayerId();
    std::string name = "Group 0";
    bool visible = true;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::PassThrough;
    bool expanded = true;
    int insertPos = 0;
    bool pendingRemoval = false;
};

struct FractalLayer {
    clFractal cf;
    // Change:: flags marked since the last layerSync::applyChanges()
    unsigned pendingChanges = Change::None;
    void markChanged(const unsigned changes) { pendingChanges |= changes; }
    // cf.image as of the last applyChanges(); the navigation step a change
    // made is measured from here and replayed on linked layers.
    clFractalImage appliedImage;
    // Undo bookkeeping (history.cpp). The stack history identifies the layer
    // by historyKey, which undo keeps when it brings a removed layer back.
    uint64_t historyKey = newLayerId();
    // The fractal as the current history step holds it. Steps the layer did
    // not change in share it.
    std::shared_ptr<const clFractalContainer> recorded;
    // Changed since the last recorded step: the next step saves it anew.
    bool historyDirty = false;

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
    RenderTimer renderTimer;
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
        renderTimer.reset();
        tonemapPending = false;
    }

    // The layer's latest image in linear light. GPU renders deliver RGBA16F
    // (layerImageHalf, 8 bytes/pixel) to halve PCIe/VRAM bandwidth; CPU/test
    // callers may still populate layerImageLinear (RGBA32F).
    std::vector<HalfColor> layerImageHalf;
    std::vector<color> layerImageLinear;
    uint64_t imageVersion = 0; // bumped with every new image

    // Convert whichever image buffer is populated to float RGBA for inspection/tests.
    std::vector<color> layerImageToFloat() const
    {
        if (!layerImageHalf.empty())
        {
            std::vector<color> out(layerImageHalf.size());
            for (size_t i = 0; i < layerImageHalf.size(); ++i)
                out[i] = halfToColor(layerImageHalf[i]);
            return out;
        }
        return layerImageLinear;
    }
    std::string name = "Layer 0";
    bool visible = true;
    float opacity = 1.0f;
    BlendMode blend = BlendMode::Normal;
    bool isMask = false; // when true, this layer's alpha masks the layer/group directly above it
    bool needsStartup = true;
    // A new layer starts from its fragments' default parameters; a duplicate,
    // or a layer undo brings back, keeps the parameters it has.
    bool startFromDefaults = true;
    bool pendingRemoval = false;
    bool linkedNavigation = true; // pan/zoom/rotate together with active layer
    int selectedMapping = 0;      // UI selection index into cf.mappings
    uint64_t groupId = 0;         // 0 = ungrouped; otherwise LayerGroup::id
};
