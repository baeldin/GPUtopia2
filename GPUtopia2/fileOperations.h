#pragma once

#define _CRT_SECURE_NO_WARNINGS 

#include "cl_fractal.h"
#include "color.h"

std::string getFileFromPath(std::string& fullPath);

// Replace cf with a new or loaded fractal; its kernel is rebuilt by the
// scheduler (cf.buildKernel).
void newCLF(clFractal& cf);
void openCLF(clFractal& cf);
void saveCLF(clFractal& cf);
void savePNG(const std::vector<color>& image_data, const clSize& size);
