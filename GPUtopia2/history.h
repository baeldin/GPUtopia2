#pragma once

#include "cl_fractal.h"
#include "fractal_layer.h"

#include "json.hpp"
using json = nlohmann::ordered_json;

// Step the layer's fractal one entry back / forward through its history.
void undo(FractalLayer& L);
void redo(FractalLayer& L);

void popHistory(std::vector<clFractalContainer>& history, int* historyIndex);
