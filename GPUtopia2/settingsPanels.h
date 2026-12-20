#pragma once

#include <string>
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

// Returns true when `labels` is a 2-option case-insensitive {False, True} or
// {True, False} enum (such as from converted Ultra Fractal formulas), setting
// `trueIndex` to the index corresponding to "true" (1 or 0).
bool isBooleanEnumLabels(const std::vector<std::string>& labels, int& trueIndex);

// Each returns true when its window (or a child) currently has focus.
bool formulaSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
bool insideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
bool outsideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
bool mappingSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app = nullptr);
