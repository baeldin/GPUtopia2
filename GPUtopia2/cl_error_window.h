#pragma once

#include <CL/opencl.h>
#include <imgui.h>

#include "cl_fractal.h"
#include "gpu_worker.h"

void showErrorLogWindow(clFractal& cf, const KernelBuildStatus& fractalBuild,
	const KernelBuildStatus& imgBuild, ImFont* font_mono, bool hasError);
