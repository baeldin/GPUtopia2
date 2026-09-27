#pragma once

// The three fragment settings windows (formula / inside coloring / outside
// coloring). They share their layout via helpers in settingsPanels.cpp and
// differ only in which fragment file and parameter set they edit.

struct FractalLayer;

void formulaSettingsWindow(FractalLayer& L);
void insideSettingsWindow(FractalLayer& L);
void outsideSettingsWindow(FractalLayer& L);
