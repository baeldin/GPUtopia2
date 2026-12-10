#include "imageSettings.h"

#include <algorithm>
#include <vector>

#include "app_state.h"
#include "fractal_layer.h"
#include "multi_edit.h"

bool imageSettingsWindow(AppState& app)
{
	std::vector<FractalLayer*> fallback;
	const std::vector<FractalLayer*>& selected = app.frameSelectedLayers.empty()
		? (fallback.push_back(&app.active()), fallback)
		: app.frameSelectedLayers;
	const bool multi = selected.size() > 1;
	const unsigned navChange = multi ? Change::Render : Change::Navigation;

	bool focused = false;
	if (ImGui::Begin("Image"))
	{
		multiEdit::drawMultiEditBanner(selected.size());

		static double xmin = -5.0;
		static double xmax = 5.0;
		static double ymin = -5.0;
		static double ymax = 5.0;

		{
			int val = 0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.maxIter; });
			if (multiEdit::inputInt("Iterations", shared, val, 1, 100))
			{
				for (FractalLayer* lp : selected)
					lp->cf.maxIter = val;
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		{
			double val = 0.0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.zoom; });
			if (multiEdit::inputDouble("Zoom", shared, val, 0.1, 10.0))
			{
				for (FractalLayer* lp : selected)
					lp->cf.image.zoom = val;
				multiEdit::markChangedAll(selected, navChange);
			}
		}
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.angle; });
			if (multiEdit::inputFloat("Rotation", shared, val, 0.1f, 45.f))
			{
				for (FractalLayer* lp : selected)
					lp->cf.image.angle = val;
				multiEdit::markChangedAll(selected, navChange);
			}
		}
		{
			double val = 0.0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.center.x; });
			if (multiEdit::sliderDouble("Center Real", shared, val, xmin, xmax))
			{
				for (FractalLayer* lp : selected)
					lp->cf.image.center.x = val;
				multiEdit::markChangedAll(selected, navChange);
			}
		}
		{
			double val = 0.0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.center.y; });
			if (multiEdit::sliderDouble("Center Imag", shared, val, ymin, ymax))
			{
				for (FractalLayer* lp : selected)
					lp->cf.image.center.y = val;
				multiEdit::markChangedAll(selected, navChange);
			}
		}
		if (!ImGui::IsMouseDragging(ImGuiMouseButton_Left))
		{
			const clFractalImage& firstImg = selected[0]->cf.image;
			xmin = firstImg.center.x - 2.0 / firstImg.zoom;
			xmax = firstImg.center.x + 2.0 / firstImg.zoom;
			ymin = firstImg.center.y - 2.0 / firstImg.zoom / firstImg.aspectRatio;
			ymax = firstImg.center.y + 2.0 / firstImg.zoom / firstImg.aspectRatio;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				const clFractalImage& img = selected[i]->cf.image;
				xmin = std::min(xmin, img.center.x - 2.0 / img.zoom);
				xmax = std::max(xmax, img.center.x + 2.0 / img.zoom);
				ymin = std::min(ymin, img.center.y - 2.0 / img.zoom / img.aspectRatio);
				ymax = std::max(ymax, img.center.y + 2.0 / img.zoom / img.aspectRatio);
			}
		}
		{
			int val = 1;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.targetQuality; });
			if (multiEdit::sliderInt("Target Quality", shared, val, 1, 30))
			{
				for (FractalLayer* lp : selected)
					lp->cf.image.targetQuality = val;
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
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
		{
			int val = 0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.size.x; });
			if (multiEdit::inputInt("Width", shared, val))
			{
				val = std::clamp(val, 1, maxImageSide);
				for (FractalLayer* lp : selected)
					lp->cf.image.size.x = val;
				selected[0]->markChanged(Change::Size);
			}
		}
		{
			int val = 0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.image.size.y; });
			if (multiEdit::inputInt("Height", shared, val))
			{
				val = std::clamp(val, 1, maxImageSide);
				for (FractalLayer* lp : selected)
					lp->cf.image.size.y = val;
				selected[0]->markChanged(Change::Size);
			}
		}
		{
			const char* tonemappingItems[] = { "Escape Time", "Flame", "Flame (Gaussian)" };
			int newMode = 0;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.mode; });
			if (multiEdit::combo("Tonemapping Mode", shared, tonemappingItems, IM_ARRAYSIZE(tonemappingItems), newMode))
			{
				// Escape time and flame are compiled differently (FLAME define); the
				// two flame modes only differ in a kernel argument.
				for (FractalLayer* lp : selected)
				{
					const bool flameChanged = (lp->cf.mode >= 1) != (newMode >= 1);
					lp->cf.mode = newMode;
					lp->markChanged(flameChanged ? Change::Code : Change::Render);
				}
			}
		}
		static char outName[256] = "out.png";
		ImGui::InputText("File Name:", outName, sizeof(outName));
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	return focused;
}