#pragma once

#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "cl_fractal.h"
#include "cl_core.h"
#include "color.h"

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
    clFractal cf_old;
    clLayerState kernelState;
    std::vector<clFractalContainer> history;
    int historyIndex = -1;
    bool undone = false;
    bool redone = false;
    bool compilingFractalKernel = false;
    std::jthread compileThread;
    std::jthread runThread;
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
