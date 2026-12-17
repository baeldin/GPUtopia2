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

struct AppState;

// Edits go to app.active().cf and are marked as Change:: flags.
// Returns true when the window (or a child) currently has focus.
bool gradientWindow(AppState& app);