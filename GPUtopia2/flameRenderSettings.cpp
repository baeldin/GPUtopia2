#include "flameRenderSettings.h"

#include <algorithm>

#include "fractal_layer.h"

bool flameRenderSettingsWindow(FractalLayer& L)
{
	clFractal& cf = L.cf;
	bool focused = false;
	if (ImGui::Begin("Render Settings"))
	{
		// tonemapping only: the accumulated samples stay valid
		if (ImGui::InputFloat("Brightness", &cf.frs.brightness, 0.1f, 10.f))
		{
			cf.frs.brightness = std::max(cf.frs.brightness, 0.f);
			L.markChanged(Change::Tonemap);
		}
		if (ImGui::InputFloat("Gamma", &cf.frs.gamma, 0.1f, 10.f))
		{
			cf.frs.gamma = std::max(cf.frs.gamma, 0.01f);
			L.markChanged(Change::Tonemap);
		}
		if (ImGui::InputFloat("Vibrancy", &cf.frs.vibrancy, 0.1f, 10.f))
			L.markChanged(Change::Tonemap);
		if (ImGui::InputFloat("Gamma Threshold", &cf.frs.gammaThreshold, 0.005f, 0.05f, "%.4f"))
		{
			cf.frs.gammaThreshold = std::max(cf.frs.gammaThreshold, 0.f);
			L.markChanged(Change::Tonemap);
		}
		if (ImGui::InputFloat("Highlight Power", &cf.frs.highlightPower, 0.1f, 1.f))
			L.markChanged(Change::Tonemap);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("-1: legacy channel clip\n 0: hue-preserving clamp\n>0: smooth roll-off toward white");
		static char* pointSelection[] = { (char*)"All", (char*)"Outside", (char*)"Inside" };
		if (ImGui::Combo("Point Selection", &cf.flamePointSelection, pointSelection, IM_ARRAYSIZE(pointSelection)))
			L.markChanged(Change::Render);
		if (ImGui::InputInt("Warmup", &cf.flameWarmup, 0, 2))
			L.markChanged(Change::Render);
		// read when the next batch is submitted, no restart needed
		ImGui::DragInt("Samples per kernel call", &cf.samples_per_kernel_run, 1, 1, cf.image.target_sample_count);
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	return focused;
}