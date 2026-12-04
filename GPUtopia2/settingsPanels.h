#pragma once

// The fragment settings windows (formula / inside coloring / outside coloring /
// mapping). They share their layout via helpers in settingsPanels.cpp and
// differ only in which fragment file and parameter set they edit.

struct FractalLayer;
struct ParamExplorerState;

// Each returns true when its window (or a child) currently has focus.
bool formulaSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
bool insideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
bool outsideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
bool mappingSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
