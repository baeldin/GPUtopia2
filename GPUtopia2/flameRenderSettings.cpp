#include "flameRenderSettings.h"

#include "fractal_layer.h"

bool flameRenderSettingsWindow(FractalLayer& L)
{
	clFractal& cf = L.cf;
	ImGui::Begin("Render Settings");
	// tonemapping only: the accumulated samples stay valid
	if (ImGui::InputFloat("Brightness", &cf.frs.brightness, 0.1f, 10.f))
		L.markChanged(Change::Tonemap);
	if (ImGui::InputFloat("Gamma", &cf.frs.gamma, 0.1f, 10.f))
		L.markChanged(Change::Tonemap);
	if (ImGui::InputFloat("Vibrancy", &cf.frs.vibrancy, 0.1f, 10.f))
		L.markChanged(Change::Tonemap);
	static char* pointSelection[] = { (char*)"All", (char*)"Outside", (char*)"Inside" };
	if (ImGui::Combo("Point Selection", &cf.flamePointSelection, pointSelection, IM_ARRAYSIZE(pointSelection)))
		L.markChanged(Change::Render);
	if (ImGui::InputInt("Warmup", &cf.flameWarmup, 0, 2))
		L.markChanged(Change::Render);
	// read when the next batch is submitted, no restart needed
	ImGui::DragInt("Samples per kernel call", &cf.samples_per_kernel_run, 1, 1, cf.image.target_sample_count);
	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	ImGui::End();
	return focused;
}