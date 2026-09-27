#pragma once

#define _CRT_SECURE_NO_WARNINGS 

#include "cl_fractal.h"
#include "color.h"
#include "fractal_layer.h"

std::string getFileFromPath(std::string& fullPath);

// Replace the layer's fractal with a new or loaded one.
void newCLF(FractalLayer& L);
void openCLF(FractalLayer& L);
void saveCLF(clFractal& cf);
void savePNG(const std::vector<color>& image_data, const clSize& size);
