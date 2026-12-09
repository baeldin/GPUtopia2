#pragma once

#define CL_USE_DEPRECATED_OPENCL_2_2_APIS

#include <glad/glad.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "GLFW/glfw3.h"
#include "cl_handler.h"
#include "gradient.h"
#include "display.h"

struct AppState;

// Edits go to app.active().cf (marked as Change:: flags) or stack-level image
// settings on app.
bool imageSettingsWindow(AppState& app);