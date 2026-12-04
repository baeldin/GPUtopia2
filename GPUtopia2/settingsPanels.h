#pragma once

// The fragment settings windows (formula / inside coloring / outside coloring /
// mapping). They share their layout via helpers in settingsPanels.cpp and
// differ only in which fragment file and parameter set they edit.

struct FractalLayer;
struct ParamExplorerState;

void formulaSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
void insideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
void outsideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
void mappingSettingsWindow(FractalLayer& L, ParamExplorerState& explorer);
