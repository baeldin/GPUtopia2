#pragma once

#define _CRT_SECURE_NO_WARNINGS 

#include "cl_fractal.h"
#include "color.h"
#include "fractal_layer.h"
#include "stack_file.h"

std::string getFileFromPath(std::string& fullPath);

// .clf files hold the whole layer stack (stack_file.h). New and Open replace
// the stack, Import adds the file's layers on top; each is one undo step.
void newCLF(AppState& app);
void openCLF(AppState& app);
void importCLF(AppState& app);
void saveCLF(AppState& app);
// Save 8-bit RGBA pixels (rows top first) as an RGB PNG, asking for the file name.
void savePNG(const std::vector<uint8_t>& rgba, const clSize& size);
