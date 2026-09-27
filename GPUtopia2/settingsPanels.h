#pragma once

// The three fragment settings windows (formula / inside coloring / outside
// coloring). They share their layout via helpers in settingsPanels.cpp and
// differ only in which fragment file and parameter set they edit.

class clFractal;

void formulaSettingsWindow(clFractal& cf);
void insideSettingsWindow(clFractal& cf);
void outsideSettingsWindow(clFractal& cf);
