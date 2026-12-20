#pragma once

#define _CRT_SECURE_NO_WARNINGS 

#include "cl_fractal.h"
#include "color.h"
#include "fractal_layer.h"
#include "stack_file.h"

std::string getFileFromPath(const std::string& fullPath);

// Update the fractal name on all layers in the current stack (and the
// contiguous undo history steps belonging to the current document).
void setFractalName(AppState& app, const std::string& name);

// Write the current stack to `path` and, on success, update the fractal name
// from `path` (without any .clf extension). Returns false if writing failed.
bool saveCLFToPath(AppState& app, const std::string& path);

// .clf files hold the whole layer stack (stack_file.h). New and Open replace
// the stack, Import adds the file's layers on top; each is one undo step.
void newCLF(AppState& app);
void openCLF(AppState& app);
// Ask for a .clf file and parse it into `outStack` without modifying an existing document.
bool openCLFToStack(StackSnapshot& outStack);
void importCLF(AppState& app);
// Ask for a path and save the current stack as a .clf file.
// Returns true if the file was written successfully, false if cancelled or failed.
bool saveCLF(AppState& app);
// Save 8-bit RGBA pixels (rows top first) as an RGB PNG, asking for the file name.
void savePNG(const std::vector<uint8_t>& rgba, const clSize& size, const std::string& defaultName = "Untitled");
