
#include "imageSettings.h"

#include <algorithm>

#include "app_state.h"
#include "fractal_layer.h"

bool imageSettingsWindow(AppState& app)
{
	FractalLayer& L = app.active();
	clFractal& cf = L.cf;
	bool focused = false;
	if (ImGui::Begin("Image"))
	{
		static double xmin = -5.f;
		static double xmax = 5.f;
		static double ymin = -5.f;
		static double ymax = 5.f;
		// static float xCenter = cf.image.center.x;
		// static float yCenter = cf.image.center.y;
		if (ImGui::InputInt("Iterations", &cf.maxIter, 1, 100))
			L.markChanged(Change::Render);
		if (ImGui::InputDouble("Zoom", &cf.image.zoom, 0.1f, 10.f))
			L.markChanged(Change::Navigation);
		if (ImGui::InputFloat("Rotation", &cf.image.angle, 0.1f, 45.f))
			L.markChanged(Change::Navigation);
		// static cl_float2 center = { cf.image.complexSubplane.x, cf.image.complexSubplane.y };
		if (ImGui::SliderScalar("Center Real", ImGuiDataType_Double , &cf.image.center.x, &xmin, &xmax))
			L.markChanged(Change::Navigation);
		if (ImGui::SliderScalar("Center Imag", ImGuiDataType_Double , &cf.image.center.y, &ymin, &ymax))
			L.markChanged(Change::Navigation);
		if (!ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			xmin = cf.image.center.x - 2.f / cf.image.zoom;
			xmax = cf.image.center.x + 2.f / cf.image.zoom;
			ymin = cf.image.center.y - 2.f / cf.image.zoom / cf.image.aspectRatio;
			ymax = cf.image.center.y + 2.f / cf.image.zoom / cf.image.aspectRatio;
		}
		if (ImGui::SliderInt("Target Quality", &cf.image.targetQuality, 1, 30))
			L.markChanged(Change::Render);
		if (ImGui::Checkbox("Blue Noise Dithering", &app.blueNoiseDither))
		{
			app.compositeDirty = true;
			app.history.recordRequested = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Add subtle blue-noise dithering before 8-bit quantization to reduce color banding");
		// 16384 is the largest texture most GPUs take; 0 or less would leave
		// the buffers empty.
		constexpr int maxImageSide = 16384;
		if (ImGui::InputInt("Width", &cf.image.size.x))
		{
			cf.image.size.x = std::clamp(cf.image.size.x, 1, maxImageSide);
			L.markChanged(Change::Size);
		}
		if (ImGui::InputInt("Height", &cf.image.size.y))
		{
			cf.image.size.y = std::clamp(cf.image.size.y, 1, maxImageSide);
			L.markChanged(Change::Size);
		}
		const char* tonemappingItems[] = { "Escape Time", "Flame", "Flame (Gaussian)" };
		const int previousMode = cf.mode;
		if (ImGui::Combo("Tonemapping Mode", &cf.mode, tonemappingItems, IM_ARRAYSIZE(tonemappingItems)))
		{
			// Escape time and flame are compiled differently (FLAME define); the
			// two flame modes only differ in a kernel argument.
			const bool flameChanged = (previousMode >= 1) != (cf.mode >= 1);
			L.markChanged(flameChanged ? Change::Code : Change::Render);
		}
		static char outName[256] = "out.png";
		ImGui::InputText("File Name:", outName, sizeof(outName));
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	return focused;
}