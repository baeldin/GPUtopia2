#pragma once

#include <glad/glad.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "GLFW/glfw3.h"
#include <vector>

#include "cl_fractal.h"
#include "gradient.h"
#include "display.h"
#include "clipboard.h"

struct FractalLayer;

// Edits go to L.cf and are marked on L as Change:: flags.
// Returns true when the window (or a child) currently has focus.
bool gradientWindow(FractalLayer& L);