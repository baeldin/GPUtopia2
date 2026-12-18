#pragma once

#include <vector>

// The fragment settings windows (formula / inside coloring / outside coloring /
// mapping). They share their layout via helpers in settingsPanels.cpp and
// differ only in which fragment file and parameter set they edit.
// When `selected` holds more than one layer, shared elements show common values
// (or blank/indeterminate when they differ), fragment-specific parameters are
// only displayed when all selected layers share the same fragment, and edits
// apply to every selected layer.

struct AppState;
struct FractalLayer;
struct ParamExplorerState;

// Each returns true when its window (or a child) currently has focus.
bool formulaSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
bool insideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
bool outsideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
bool mappingSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
