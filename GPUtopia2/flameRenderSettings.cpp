#include "flameRenderSettings.h"

#include <algorithm>
#include <cstdint>

#include "fractal_layer.h"
#include "multi_edit.h"

bool flameRenderSettingsWindow(const std::vector<FractalLayer*>& selected)
{
	if (selected.empty())
		return false;
	bool focused = false;
	if (ImGui::Begin("Render Settings"))
	{
		multiEdit::drawMultiEditBanner(selected.size());

		// tonemapping only: the accumulated samples stay valid
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.frs.brightness; });
			if (multiEdit::inputFloat("Brightness", shared, val, 0.1f, 10.f))
			{
				val = std::max(val, 0.f);
				for (FractalLayer* lp : selected)
					lp->cf.frs.brightness = val;
				multiEdit::markChangedAll(selected, Change::Tonemap);
			}
		}
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.frs.gamma; });
			if (multiEdit::inputFloat("Gamma", shared, val, 0.1f, 10.f))
			{
				val = std::max(val, 0.01f);
				for (FractalLayer* lp : selected)
					lp->cf.frs.gamma = val;
				multiEdit::markChangedAll(selected, Change::Tonemap);
			}
		}
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.frs.vibrancy; });
			if (multiEdit::inputFloat("Vibrancy", shared, val, 0.1f, 10.f))
			{
				for (FractalLayer* lp : selected)
					lp->cf.frs.vibrancy = val;
				multiEdit::markChangedAll(selected, Change::Tonemap);
			}
		}
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.frs.gammaThreshold; });
			if (multiEdit::inputFloat("Gamma Threshold", shared, val, 0.005f, 0.05f, "%.4f"))
			{
				val = std::max(val, 0.f);
				for (FractalLayer* lp : selected)
					lp->cf.frs.gammaThreshold = val;
				multiEdit::markChangedAll(selected, Change::Tonemap);
			}
		}
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.frs.highlightPower; });
			if (multiEdit::inputFloat("Highlight Power", shared, val, 0.1f, 1.f))
			{
				for (FractalLayer* lp : selected)
					lp->cf.frs.highlightPower = val;
				multiEdit::markChangedAll(selected, Change::Tonemap);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("-1: legacy channel clip\n 0: hue-preserving clamp\n>0: smooth roll-off toward white");
		}
		{
			const char* const pointSelection[] = { "All", "Outside", "Inside" };
			int val = 0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return static_cast<int>(L.cf.flamePointSelection); });
			if (multiEdit::combo("Point Selection", shared, pointSelection, IM_ARRAYSIZE(pointSelection), val))
			{
				for (FractalLayer* lp : selected)
					lp->cf.flamePointSelection = val;
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		{
			int val = 0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return static_cast<int>(L.cf.flameWarmup); });
			if (multiEdit::inputInt("Warmup", shared, val, 0, 2))
			{
				for (FractalLayer* lp : selected)
					lp->cf.flameWarmup = val;
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		// read when the next batch is submitted, no restart needed
		{
			uint32_t minTargetSamples = selected[0]->cf.image.target_sample_count;
			for (size_t i = 1; i < selected.size(); ++i)
				minTargetSamples = std::min(minTargetSamples, selected[i]->cf.image.target_sample_count);
			const int maxSamples = std::max(1, static_cast<int>(minTargetSamples));
			int val = 1;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.samples_per_kernel_run; });
			if (multiEdit::dragInt("Samples per kernel call", shared, val, 1.0f, 1, maxSamples))
			{
				for (FractalLayer* lp : selected)
					lp->cf.samples_per_kernel_run = val;
			}
		}
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	return focused;
}