#include "settingsPanels.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include "app_state.h"
#include "cl_fractal.h"
#include "cl_handler.h"
#include "clipboard_ops.h"
#include "element_browser.h"
#include "fractal_layer.h"
#include "multi_edit.h"
#include "param_explorer.h"
#include "selectFile.h"

namespace
{
	void cancelActiveWidgetEdit(const bool closePopups = false)
	{
		multiEdit::clearActiveEdit();
		if (closePopups)
			ImGui::ClosePopupsOverWindow(ImGui::GetCurrentWindow(), false);
	}

	// True when the user left-double-clicked within the bounding rect (widget
	// frame or label) of an enabled item in the currently hovered window.
	// Ctrl+double-click is ignored so Ctrl+click text editing is not stolen.
	bool isItemDoubleClickedForReset(const ImVec2& rMin, const ImVec2& rMax,
		const bool allowBlockedByPopup = false)
	{
		if (!ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			return false;
		if (ImGui::GetIO().KeyCtrl)
			return false;
		if (ImGuiContext* ctx = ImGui::GetCurrentContext();
			ctx && (ctx->CurrentItemFlags & ImGuiItemFlags_Disabled))
		{
			return false;
		}
		ImGuiHoveredFlags winFlags = ImGuiHoveredFlags_AllowWhenBlockedByActiveItem;
		if (allowBlockedByPopup)
			winFlags |= ImGuiHoveredFlags_AllowWhenBlockedByPopup;
		if (!ImGui::IsWindowHovered(winFlags))
			return false;
		return ImGui::IsMouseHoveringRect(rMin, rMax);
	}

	// Button placed right next to "Reload CL Fragments" to reset all parameters
	// in the current fragment panel back to their defaults.
	bool drawResetParametersButton(const bool allAtDefault, const char* tooltip)
	{
		ImGui::SameLine();
		ImGui::BeginDisabled(allAtDefault);
		const bool clicked = ImGui::Button("Reset Parameters");
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", tooltip);
		return clicked;
	}

	// Window header shared by all fragment panels: title, multi-edit banner,
	// "load fragment" dialog, "Browse..." button, the name of the shared
	// fragment (or "(Multiple)" when layers differ), and the reload button.
	// Returns true when the window is visible/expanded and the caller should
	// draw its body before calling ImGui::End().
	template <typename FileGetter, typename EntryGetter>
	bool beginFragmentPanel(const char* windowTitle, const char* loadButtonLabel,
		const BrowserCategory category, AppState* app,
		const std::vector<FractalLayer*>& selected,
		FileGetter&& fileGetter, EntryGetter&& entryGetter, bool& outAllSameFragment)
	{
		outAllSameFragment = false;
		if (!ImGui::Begin(windowTitle))
			return false;

		multiEdit::drawMultiEditBanner(selected.size());

		outAllSameFragment = multiEdit::allSameFragmentRef(selected,
			[&](const FractalLayer& L) -> const std::string& { return fileGetter(const_cast<FractalLayer&>(L)); },
			[&](const FractalLayer& L) -> const std::string& { return entryGetter(const_cast<FractalLayer&>(L)); });

		if (ImGui::Button(loadButtonLabel))
		{
			bool success = false;
			std::string newFragment;
			const std::string defDir = elementBrowser::defaultDirectoryForCategory(category);
			openFileDialog(newFragment, success, "cl", "GPUtopia CL Fragment (*.cl)",
				defDir.empty() ? std::string() : (defDir + "/"));
			if (success)
			{
				const fragment::FileIndex idx = fragment::indexFile(readCLFragmentFromFile(newFragment));
				if (idx.isMultiEntry && idx.entries.size() > 1 && app != nullptr)
				{
					elementBrowser::openOnFile(*app, category, newFragment);
				}
				else
				{
					const std::string resolvedEntry = (idx.isMultiEntry && !idx.entries.empty())
						? idx.entries[0].name
						: std::string();
					for (FractalLayer* lp : selected)
					{
						fileGetter(*lp) = newFragment;
						entryGetter(*lp) = resolvedEntry;
					}
					multiEdit::markChangedAll(selected, Change::Fragments);
					outAllSameFragment = true;
				}
			}
		}
		if (app != nullptr)
		{
			ImGui::SameLine();
			if (ImGui::Button("Browse..."))
				elementBrowser::open(*app, category);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Open the Browser with live preview using the current fractal");
		}
		if (outAllSameFragment)
		{
			const std::string& fragmentFile = fileGetter(*selected[0]);
			const std::string& fragmentEntry = entryGetter(*selected[0]);
			const std::string label = fragment::displayLabel(fragmentFile, fragmentEntry);
			ImGui::TextUnformatted(label.c_str());
		}
		else
		{
			ImGui::TextDisabled("(Multiple)");
		}
		if (ImGui::Button("Reload CL Fragments"))
			multiEdit::markChangedAll(selected, Change::Code);
		return true;
	}

	template <typename DensityGetter>
	void drawColoringColorDensity(const std::vector<FractalLayer*>& selected, const ParamSection section,
		DensityGetter&& densityGetter, ParamExplorerState& explorer, const bool disabled,
		bool& dragModified, const char* tooltip)
	{
		const auto sharedDensity = multiEdit::sharedValue(selected,
			[&](const FractalLayer& L) { return densityGetter(const_cast<FractalLayer&>(L)); });
		float densityEdit = clFractal::defaultColorDensity;
		const bool edited = multiEdit::dragFloat("Color Density", sharedDensity, densityEdit, 0.02f, 0.f, 0.f, "%.5g");
		const ImVec2 rMin = ImGui::GetItemRectMin();
		const ImVec2 rMax = ImGui::GetItemRectMax();
		const bool resetDblClick = isItemDoubleClickedForReset(rMin, rMax);
		if (resetDblClick)
		{
			cancelActiveWidgetEdit();
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (densityGetter(*lp) != clFractal::defaultColorDensity)
				{
					densityGetter(*lp) = clFractal::defaultColorDensity;
					anyChanged = true;
				}
			}
			dragModified = false;
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
		}
		else if (edited)
		{
			densityEdit = sanitizeColorDensity(densityEdit);
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (densityGetter(*lp) != densityEdit)
				{
					densityGetter(*lp) = densityEdit;
					anyChanged = true;
				}
			}
			if (anyChanged)
			{
				dragModified = true;
				multiEdit::markChangedAll(selected, Change::Render | Change::NoHistory);
			}
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && dragModified)
		{
			multiEdit::markHistoryDirtyAll(selected);
			dragModified = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);
		const bool active = !resetDblClick && (ImGui::IsItemActive() || ImGui::IsItemFocused() || edited);
		if (selected.size() == 1 && !disabled)
		{
			FractalLayer& primary = *selected[0];
			paramExplorer::drawExploreIconButton(explorer, primary,
				paramExplorer::colorDensityRef(primary.id, section), rMin, rMax, active);
		}
		if (dragModified && !ImGui::IsAnyItemActive())
		{
			multiEdit::markHistoryDirtyAll(selected);
			dragModified = false;
		}
	}

	template <typename ShiftGetter>
	void drawColoringGradientShift(const std::vector<FractalLayer*>& selected, ShiftGetter&& shiftGetter,
		bool& sliderModified, const char* tooltip)
	{
		const auto sharedShift = multiEdit::sharedValue(selected,
			[&](const FractalLayer& L) { return shiftGetter(const_cast<FractalLayer&>(L)); });
		float shiftEdit = 0.f;
		const float resetW = ImGui::CalcTextSize("Reset").x + ImGui::GetStyle().FramePadding.x * 2.f;
		const float labelW = ImGui::CalcTextSize("Gradient Shift").x;
		const float pad = ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().ItemInnerSpacing.x;
		ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - labelW - resetW - pad));
		const bool edited = multiEdit::sliderFloat("Gradient Shift", sharedShift, shiftEdit, 0.f, 1.f, "%.3f");
		const ImVec2 sliderMin = ImGui::GetItemRectMin();
		const ImVec2 sliderMax = ImGui::GetItemRectMax();
		if (isItemDoubleClickedForReset(sliderMin, sliderMax))
		{
			cancelActiveWidgetEdit();
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (shiftGetter(*lp) != clFractal::defaultGradientShift)
				{
					shiftGetter(*lp) = clFractal::defaultGradientShift;
					anyChanged = true;
				}
			}
			sliderModified = false;
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
		}
		else if (edited)
		{
			shiftEdit = Gradient::normalizeShift(shiftEdit);
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (shiftGetter(*lp) != shiftEdit)
				{
					shiftGetter(*lp) = shiftEdit;
					anyChanged = true;
				}
			}
			if (anyChanged)
			{
				sliderModified = true;
				multiEdit::markChangedAll(selected, Change::Render | Change::NoHistory);
			}
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && sliderModified)
		{
			multiEdit::markHistoryDirtyAll(selected);
			sliderModified = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);
		ImGui::SameLine();
		const bool allZero = sharedShift.has_value() && *sharedShift == clFractal::defaultGradientShift;
		ImGui::BeginDisabled(allZero);
		if (ImGui::SmallButton("Reset##col_grad_shift"))
		{
			for (FractalLayer* lp : selected)
				shiftGetter(*lp) = clFractal::defaultGradientShift;
			sliderModified = false;
			multiEdit::markChangedAll(selected, Change::Render);
		}
		ImGui::EndDisabled();
		if (sliderModified && !ImGui::IsAnyItemActive())
		{
			multiEdit::markHistoryDirtyAll(selected);
			sliderModified = false;
		}
	}

	template <typename SolidColorGetter>
	void drawSolidColorPicker(const std::vector<FractalLayer*>& selected,
		SolidColorGetter&& solidColorGetter, bool& colorModified,
		const char* colorPopupId, const char* tooltip)
	{
		const auto sharedColor = multiEdit::sharedValue(selected,
			[&](const FractalLayer& L) { return solidColorGetter(const_cast<FractalLayer&>(L)); });
		color solidEdit;
		const ImGuiColorEditFlags colorFlags =
			ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf;
		const bool colorEdited = multiEdit::colorEdit4("Solid Color", sharedColor, solidEdit, colorFlags, colorPopupId);
		const ImVec2 colMin = ImGui::GetItemRectMin();
		const ImVec2 colMax = ImGui::GetItemRectMax();
		if (isItemDoubleClickedForReset(colMin, colMax, /*allowBlockedByPopup=*/true))
		{
			cancelActiveWidgetEdit(/*closePopups=*/true);
			const color defCol = clFractal::defaultSolidColor();
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (!(solidColorGetter(*lp) == defCol))
				{
					solidColorGetter(*lp) = defCol;
					anyChanged = true;
				}
			}
			colorModified = false;
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
		}
		else if (colorEdited)
		{
			solidEdit = clamp(solidEdit);
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (!(solidEdit == solidColorGetter(*lp)))
				{
					solidColorGetter(*lp) = solidEdit;
					anyChanged = true;
				}
			}
			if (anyChanged)
			{
				colorModified = true;
				multiEdit::markChangedAll(selected, Change::Render | Change::NoHistory);
			}
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && colorModified)
		{
			multiEdit::markHistoryDirtyAll(selected);
			colorModified = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);
		if (colorModified && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
		{
			multiEdit::markHistoryDirtyAll(selected);
			colorModified = false;
		}
	}

	// Returns true when all selected layers have Transfer Function == None (solid color).
	template <typename TransferGetter, typename SolidColorGetter>
	bool drawColoringTransferFunction(const std::vector<FractalLayer*>& selected,
		TransferGetter&& transferGetter, SolidColorGetter&& solidColorGetter,
		bool& colorModified, const char* colorPopupId,
		const char* transferTooltip, const char* solidColorTooltip)
	{
		auto getSanitizedTf = [&](const FractalLayer& L) {
			return sanitizeColorTransferFunction(transferGetter(const_cast<FractalLayer&>(L)));
		};
		auto sharedTf = multiEdit::sharedValue(selected, getSanitizedTf);
		int current = 0;
		const bool tfEdited = multiEdit::combo("Transfer Function", sharedTf, colorTransferFunctionNames,
			static_cast<int>(ColorTransferFunction::Count), current);
		const ImVec2 tfMin = ImGui::GetItemRectMin();
		const ImVec2 tfMax = ImGui::GetItemRectMax();
		if (isItemDoubleClickedForReset(tfMin, tfMax, /*allowBlockedByPopup=*/true))
		{
			cancelActiveWidgetEdit(/*closePopups=*/true);
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (sanitizeColorTransferFunction(transferGetter(*lp)) != clFractal::defaultTransferFunction)
				{
					transferGetter(*lp) = clFractal::defaultTransferFunction;
					anyChanged = true;
				}
			}
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
			sharedTf = clFractal::defaultTransferFunction;
		}
		else if (tfEdited)
		{
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (transferGetter(*lp) != current)
				{
					transferGetter(*lp) = current;
					anyChanged = true;
				}
			}
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
			sharedTf = current;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", transferTooltip);

		drawSolidColorPicker(selected, solidColorGetter, colorModified, colorPopupId, solidColorTooltip);

		return sharedTf.has_value() &&
			*sharedTf == static_cast<int>(ColorTransferFunction::None);
	}

	// One widget per parameter shared across all selected layers, grouped by
	// type: int, bool, real, complex, enum, func.
	// Double-clicking any parameter widget (or its label) resets it to the
	// default value parsed from the fragment.
	// In single-layer mode, 1D (int, real) and 2D (complex) parameters pop up a
	// small explorer icon beside them when edited, hovered, or currently explored.
	// Returns true if any parameter was edited.
	template <typename ParamsGetter, typename DefaultsGetter>
	bool drawParameterWidgets(const std::vector<FractalLayer*>& selected, ParamSection section,
		ParamsGetter&& paramsGetter, DefaultsGetter&& defaultsGetter,
		ParamExplorerState& explorer, int mappingIndex = -1)
	{
		if (selected.empty())
			return false;
		parameterMaps* firstParams = paramsGetter(*selected[0]);
		if (!firstParams)
			return false;

		const bool single = (selected.size() == 1);
		FractalLayer& primary = *selected[0];
		bool changed = false;

		for (auto& [key, val] : firstParams->integerParameters)
		{
			bool presentInAll = true;
			std::optional<int> shared = val.first;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				parameterMaps* pm = paramsGetter(*selected[i]);
				auto it = pm ? pm->integerParameters.find(key) : firstParams->integerParameters.end();
				if (!pm || it == pm->integerParameters.end()) { presentInAll = false; break; }
				if (shared.has_value() && it->second.first != *shared)
					shared.reset();
			}
			if (!presentInAll) continue;

			int newVal = 0;
			const bool edited = multiEdit::dragInt(key.c_str(), shared, newVal, 1.0f, 1, 10000);
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			const bool resetDblClick = isItemDoubleClickedForReset(rMin, rMax);
			if (resetDblClick)
			{
				cancelActiveWidgetEdit();
				for (FractalLayer* lp : selected)
				{
					const parameterMaps* defPm = defaultsGetter(*lp);
					if (!defPm) continue;
					const auto defIt = defPm->integerParameters.find(key);
					if (defIt != defPm->integerParameters.end())
					{
						int& cur = paramsGetter(*lp)->integerParameters[key].first;
						if (cur != defIt->second.first)
						{
							cur = defIt->second.first;
							changed = true;
						}
					}
				}
			}
			else if (edited)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->integerParameters[key].first = newVal;
				changed = true;
			}
			const bool active = !resetDblClick && (ImGui::IsItemActive() || ImGui::IsItemFocused() || edited);
			if (single)
			{
				paramExplorer::drawExploreIconButton(explorer, primary,
					ParamRef{ primary.id, section, ParamKind::Int, key, mappingIndex }, rMin, rMax, active);
			}
		}

		for (auto& [key, val] : firstParams->boolParameters)
		{
			bool presentInAll = true;
			std::optional<bool> shared = val.first;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				parameterMaps* pm = paramsGetter(*selected[i]);
				auto it = pm ? pm->boolParameters.find(key) : firstParams->boolParameters.end();
				if (!pm || it == pm->boolParameters.end()) { presentInAll = false; break; }
				if (shared.has_value() && it->second.first != *shared)
					shared.reset();
			}
			if (!presentInAll) continue;

			bool newVal = false;
			if (multiEdit::checkbox(key.c_str(), shared, newVal))
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->boolParameters[key].first = newVal;
				changed = true;
			}
		}

		for (auto& [key, val] : firstParams->realParameters)
		{
			bool presentInAll = true;
			std::optional<double> shared = val.first;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				parameterMaps* pm = paramsGetter(*selected[i]);
				auto it = pm ? pm->realParameters.find(key) : firstParams->realParameters.end();
				if (!pm || it == pm->realParameters.end()) { presentInAll = false; break; }
				if (shared.has_value() && it->second.first != *shared)
					shared.reset();
			}
			if (!presentInAll) continue;

			double newVal = 0.0;
			const bool edited = multiEdit::inputDouble(key.c_str(), shared, newVal);
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			const bool resetDblClick = isItemDoubleClickedForReset(rMin, rMax);
			if (resetDblClick)
			{
				cancelActiveWidgetEdit();
				for (FractalLayer* lp : selected)
				{
					const parameterMaps* defPm = defaultsGetter(*lp);
					if (!defPm) continue;
					const auto defIt = defPm->realParameters.find(key);
					if (defIt != defPm->realParameters.end())
					{
						double& cur = paramsGetter(*lp)->realParameters[key].first;
						if (cur != defIt->second.first)
						{
							cur = defIt->second.first;
							changed = true;
						}
					}
				}
			}
			else if (edited)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->realParameters[key].first = newVal;
				changed = true;
			}
			const bool active = !resetDblClick && (ImGui::IsItemActive() || ImGui::IsItemFocused() || edited);
			if (single)
			{
				paramExplorer::drawExploreIconButton(explorer, primary,
					ParamRef{ primary.id, section, ParamKind::Real, key, mappingIndex }, rMin, rMax, active);
			}
		}

		for (auto& [key, val] : firstParams->complexParameters)
		{
			bool presentInAll = true;
			std::optional<double> sharedR = val.first.x;
			std::optional<double> sharedI = val.first.y;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				parameterMaps* pm = paramsGetter(*selected[i]);
				auto it = pm ? pm->complexParameters.find(key) : firstParams->complexParameters.end();
				if (!pm || it == pm->complexParameters.end()) { presentInAll = false; break; }
				if (sharedR.has_value() && it->second.first.x != *sharedR)
					sharedR.reset();
				if (sharedI.has_value() && it->second.first.y != *sharedI)
					sharedI.reset();
			}
			if (!presentInAll) continue;

			const std::string labelR = key + ".R";
			const std::string labelI = key + ".I";
			double newR = 0.0;
			double newI = 0.0;
			ImGui::BeginGroup();
			const bool editedR = multiEdit::inputDouble(labelR.c_str(), sharedR, newR);
			const ImVec2 rMinR = ImGui::GetItemRectMin();
			const ImVec2 rMaxR = ImGui::GetItemRectMax();
			const bool resetR = isItemDoubleClickedForReset(rMinR, rMaxR);
			if (resetR)
				cancelActiveWidgetEdit();
			const bool activeR = !resetR && (ImGui::IsItemActive() || ImGui::IsItemFocused() || editedR);

			const bool editedI = multiEdit::inputDouble(labelI.c_str(), sharedI, newI);
			const ImVec2 rMinI = ImGui::GetItemRectMin();
			const ImVec2 rMaxI = ImGui::GetItemRectMax();
			const bool resetI = isItemDoubleClickedForReset(rMinI, rMaxI);
			if (resetI)
				cancelActiveWidgetEdit();
			const bool activeI = !resetI && (ImGui::IsItemActive() || ImGui::IsItemFocused() || editedI);
			ImGui::EndGroup();
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (resetR)
			{
				for (FractalLayer* lp : selected)
				{
					const parameterMaps* defPm = defaultsGetter(*lp);
					if (!defPm) continue;
					const auto defIt = defPm->complexParameters.find(key);
					if (defIt != defPm->complexParameters.end())
					{
						double& cur = paramsGetter(*lp)->complexParameters[key].first.x;
						if (cur != defIt->second.first.x)
						{
							cur = defIt->second.first.x;
							changed = true;
						}
					}
				}
			}
			else if (editedR)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->complexParameters[key].first.x = newR;
				changed = true;
			}
			if (resetI)
			{
				for (FractalLayer* lp : selected)
				{
					const parameterMaps* defPm = defaultsGetter(*lp);
					if (!defPm) continue;
					const auto defIt = defPm->complexParameters.find(key);
					if (defIt != defPm->complexParameters.end())
					{
						double& cur = paramsGetter(*lp)->complexParameters[key].first.y;
						if (cur != defIt->second.first.y)
						{
							cur = defIt->second.first.y;
							changed = true;
						}
					}
				}
			}
			else if (editedI)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->complexParameters[key].first.y = newI;
				changed = true;
			}
			if (single)
			{
				paramExplorer::drawExploreIconButton(explorer, primary,
					ParamRef{ primary.id, section, ParamKind::Complex, key, mappingIndex }, rMin, rMax, activeR || activeI);
			}
		}

		for (auto& [key, val] : firstParams->colorParameters)
		{
			bool presentInAll = true;
			std::optional<color> shared = val.first;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				parameterMaps* pm = paramsGetter(*selected[i]);
				auto it = pm ? pm->colorParameters.find(key) : firstParams->colorParameters.end();
				if (!pm || it == pm->colorParameters.end()) { presentInAll = false; break; }
				if (shared.has_value() && !(it->second.first == *shared))
					shared.reset();
			}
			if (!presentInAll) continue;

			color newVal;
			const ImGuiColorEditFlags colorFlags =
				ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf;
			const std::string popupId = "##param_mixed_color_" + key;
			const bool edited = multiEdit::colorEdit4(key.c_str(), shared, newVal, colorFlags, popupId.c_str());
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (isItemDoubleClickedForReset(rMin, rMax, /*allowBlockedByPopup=*/true))
			{
				cancelActiveWidgetEdit(/*closePopups=*/true);
				for (FractalLayer* lp : selected)
				{
					const parameterMaps* defPm = defaultsGetter(*lp);
					if (!defPm) continue;
					const auto defIt = defPm->colorParameters.find(key);
					if (defIt != defPm->colorParameters.end())
					{
						color& cur = paramsGetter(*lp)->colorParameters[key].first;
						if (!(cur == defIt->second.first))
						{
							cur = defIt->second.first;
							changed = true;
						}
					}
				}
			}
			else if (edited)
			{
				newVal = clamp(newVal);
				for (FractalLayer* lp : selected)
				{
					color& cur = paramsGetter(*lp)->colorParameters[key].first;
					if (!(cur == newVal))
					{
						cur = newVal;
						changed = true;
					}
				}
			}
		}

		for (auto& [key, val] : firstParams->enumParameters)
		{
			bool presentInAll = true;
			std::optional<int> shared = val.first.value;
			for (size_t i = 1; i < selected.size(); ++i)
			{
				parameterMaps* pm = paramsGetter(*selected[i]);
				auto it = pm ? pm->enumParameters.find(key) : firstParams->enumParameters.end();
				if (!pm || it == pm->enumParameters.end() || it->second.first.labels != val.first.labels)
				{
					presentInAll = false;
					break;
				}
				if (shared.has_value() && it->second.first.value != *shared)
					shared.reset();
			}
			if (!presentInAll) continue;

			int trueIndex = 1;
			if (isBooleanEnumLabels(val.first.labels, trueIndex))
			{
				const std::optional<bool> sharedBool = shared.has_value()
					? std::optional<bool>(*shared == trueIndex)
					: std::nullopt;
				bool newBool = false;
				if (multiEdit::checkbox(key.c_str(), sharedBool, newBool))
				{
					const int mapped = newBool ? trueIndex : (1 - trueIndex);
					for (FractalLayer* lp : selected)
						paramsGetter(*lp)->enumParameters[key].first.value = mapped;
					changed = true;
				}
				continue;
			}

			std::vector<const char*> enumLabels;
			enumLabels.reserve(val.first.labels.size());
			for (const auto& label : val.first.labels)
				enumLabels.push_back(label.c_str());

			int newVal = 0;
			const bool edited = multiEdit::combo(key.c_str(), shared, enumLabels.data(), static_cast<int>(enumLabels.size()), newVal);
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (isItemDoubleClickedForReset(rMin, rMax, /*allowBlockedByPopup=*/true))
			{
				cancelActiveWidgetEdit(/*closePopups=*/true);
				for (FractalLayer* lp : selected)
				{
					const parameterMaps* defPm = defaultsGetter(*lp);
					if (!defPm) continue;
					const auto defIt = defPm->enumParameters.find(key);
					if (defIt != defPm->enumParameters.end())
					{
						enumParameter& cur = paramsGetter(*lp)->enumParameters[key].first;
						const int defVal = defIt->second.first.value;
						if (defVal >= 0 && defVal < static_cast<int>(cur.labels.size()) && cur.value != defVal)
						{
							cur.value = defVal;
							changed = true;
						}
					}
				}
			}
			else if (edited)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->enumParameters[key].first.value = newVal;
				changed = true;
			}
		}

		if (!firstParams->funcParameters.empty())
		{
			const auto& names = fragment::builtinFunctionNames();
			std::vector<const char*> funcLabels;
			funcLabels.reserve(names.size());
			for (const auto& name : names)
				funcLabels.push_back(name.c_str());

			for (auto& [key, val] : firstParams->funcParameters)
			{
				bool presentInAll = true;
				std::optional<int> shared = fragment::sanitizeBuiltinFunction(val.value);
				for (size_t i = 1; i < selected.size(); ++i)
				{
					parameterMaps* pm = paramsGetter(*selected[i]);
					auto it = pm ? pm->funcParameters.find(key) : firstParams->funcParameters.end();
					if (!pm || it == pm->funcParameters.end())
					{
						presentInAll = false;
						break;
					}
					if (shared.has_value() && fragment::sanitizeBuiltinFunction(it->second.value) != *shared)
						shared.reset();
				}
				if (!presentInAll) continue;

				int newVal = 0;
				const bool edited = multiEdit::combo(key.c_str(), shared, funcLabels.data(), static_cast<int>(funcLabels.size()), newVal);
				const ImVec2 rMin = ImGui::GetItemRectMin();
				const ImVec2 rMax = ImGui::GetItemRectMax();
				if (isItemDoubleClickedForReset(rMin, rMax, /*allowBlockedByPopup=*/true))
				{
					cancelActiveWidgetEdit(/*closePopups=*/true);
					for (FractalLayer* lp : selected)
					{
						const parameterMaps* defPm = defaultsGetter(*lp);
						if (!defPm) continue;
						const auto defIt = defPm->funcParameters.find(key);
						if (defIt != defPm->funcParameters.end())
						{
							const int defVal = fragment::sanitizeBuiltinFunction(defIt->second.value);
							int& cur = paramsGetter(*lp)->funcParameters[key].value;
							if (fragment::sanitizeBuiltinFunction(cur) != defVal)
							{
								cur = defVal;
								changed = true;
							}
						}
					}
				}
				else if (edited)
				{
					for (FractalLayer* lp : selected)
						paramsGetter(*lp)->funcParameters[key].value = newVal;
					changed = true;
				}
			}
		}
		return changed;
	}
}

bool isBooleanEnumLabels(const std::vector<std::string>& labels, int& trueIndex)
{
	if (labels.size() != 2)
		return false;
	auto toLower = [](std::string s) {
		for (char& c : s)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return s;
	};
	const std::string a = toLower(labels[0]);
	const std::string b = toLower(labels[1]);
	if (a == "false" && b == "true")
	{
		trueIndex = 1;
		return true;
	}
	if (a == "true" && b == "false")
	{
		trueIndex = 0;
		return true;
	}
	return false;
}

bool formulaSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app)
{
	if (selected.empty())
		return false;
	bool focused = false;
	bool allSameFormula = false;
	if (beginFragmentPanel("Formulas", "Load Formula", BrowserCategory::Formula, app, selected,
		[](FractalLayer& L) -> std::string& { return L.cf.fractalCLFragmentFile; },
		[](FractalLayer& L) -> std::string& { return L.cf.fractalCLFragmentEntry; },
		allSameFormula))
	{
		bool allFormulaDefault = true;
		for (const FractalLayer* lp : selected)
		{
			if (lp->cf.bailout != clFractal::defaultBailout ||
				!parametersMatchDefaults(lp->cf.params.fractalParameterMaps, lp->cf.defaultParams.fractalParameterMaps))
			{
				allFormulaDefault = false;
				break;
			}
		}
		if (drawResetParametersButton(allFormulaDefault,
			"Reset bailout and all formula parameters to their default values"))
		{
			cancelActiveWidgetEdit();
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (lp->cf.bailout != clFractal::defaultBailout)
				{
					lp->cf.bailout = clFractal::defaultBailout;
					anyChanged = true;
				}
				if (resetParametersToDefaults(lp->cf.params.fractalParameterMaps, lp->cf.defaultParams.fractalParameterMaps))
					anyChanged = true;
			}
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
		}
		ImGui::SameLine();
		if (ImGui::Button("Load AA diag"))
		{
			for (FractalLayer* lp : selected)
			{
				lp->cf.fractalCLFragmentFile = "clFragments/diag_AA.cl";
				lp->cf.fractalCLFragmentEntry.clear();
				lp->cf.insideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
				lp->cf.insideColoringCLFragmentEntry.clear();
				lp->cf.outsideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
				lp->cf.outsideColoringCLFragmentEntry.clear();
			}
			multiEdit::markChangedAll(selected, Change::Fragments);
			allSameFormula = true;
		}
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
			bool val = false;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.useDouble; });
			if (multiEdit::checkbox("Double Precision", shared, val))
			{
				for (FractalLayer* lp : selected)
					lp->cf.useDouble = val;
				multiEdit::markChangedAll(selected, Change::Code);
			}
		}
		{
			float val = 0.f;
			const auto shared = multiEdit::sharedValue(selected, [](const FractalLayer& L) { return L.cf.bailout; });
			const bool edited = multiEdit::dragFloat("Bailout", shared, val, 4.f, 20000.f);
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (isItemDoubleClickedForReset(rMin, rMax))
			{
				cancelActiveWidgetEdit();
				bool anyChanged = false;
				for (FractalLayer* lp : selected)
				{
					if (lp->cf.bailout != clFractal::defaultBailout)
					{
						lp->cf.bailout = clFractal::defaultBailout;
						anyChanged = true;
					}
				}
				if (anyChanged)
					multiEdit::markChangedAll(selected, Change::Render);
			}
			else if (edited)
			{
				for (FractalLayer* lp : selected)
					lp->cf.bailout = val;
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		if (allSameFormula)
		{
			ImGui::Text("Formula Parameters:");
			if (drawParameterWidgets(selected, ParamSection::Formula,
				[](FractalLayer& L) { return &L.cf.params.fractalParameterMaps; },
				[](const FractalLayer& L) { return &L.cf.defaultParams.fractalParameterMaps; }, explorer))
			{
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		else
		{
			ImGui::TextDisabled("Different formulas selected.");
		}
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	return focused;
}

bool insideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app)
{
	if (selected.empty())
		return false;
	bool focused = false;
	static bool densityDragModified = false;
	static bool shiftSliderModified = false;
	static bool solidColorModified = false;
	bool allSameColoring = false;
	if (beginFragmentPanel("Inside", "Load Coloring Algorithm", BrowserCategory::InsideColoring, app, selected,
		[](FractalLayer& L) -> std::string& { return L.cf.insideColoringCLFragmentFile; },
		[](FractalLayer& L) -> std::string& { return L.cf.insideColoringCLFragmentEntry; },
		allSameColoring))
	{
		const color defSolid = clFractal::defaultSolidColor();
		bool allInsideDefault = true;
		for (const FractalLayer* lp : selected)
		{
			if (sanitizeColorTransferFunction(lp->cf.insideTransferFunction) != clFractal::defaultTransferFunction ||
				!(lp->cf.insideSolidColor == defSolid) ||
				lp->cf.insideColorDensity != clFractal::defaultColorDensity ||
				lp->cf.insideGradientShift != clFractal::defaultGradientShift ||
				!parametersMatchDefaults(lp->cf.params.insideColoringParameterMaps, lp->cf.defaultParams.insideColoringParameterMaps))
			{
				allInsideDefault = false;
				break;
			}
		}
		if (drawResetParametersButton(allInsideDefault,
			"Reset all inside coloring parameters to their default values"))
		{
			cancelActiveWidgetEdit(/*closePopups=*/true);
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (sanitizeColorTransferFunction(lp->cf.insideTransferFunction) != clFractal::defaultTransferFunction)
				{
					lp->cf.insideTransferFunction = clFractal::defaultTransferFunction;
					anyChanged = true;
				}
				if (!(lp->cf.insideSolidColor == defSolid))
				{
					lp->cf.insideSolidColor = defSolid;
					anyChanged = true;
				}
				if (lp->cf.insideColorDensity != clFractal::defaultColorDensity)
				{
					lp->cf.insideColorDensity = clFractal::defaultColorDensity;
					anyChanged = true;
				}
				if (lp->cf.insideGradientShift != clFractal::defaultGradientShift)
				{
					lp->cf.insideGradientShift = clFractal::defaultGradientShift;
					anyChanged = true;
				}
				if (resetParametersToDefaults(lp->cf.params.insideColoringParameterMaps,
					lp->cf.defaultParams.insideColoringParameterMaps))
				{
					anyChanged = true;
				}
			}
			densityDragModified = false;
			shiftSliderModified = false;
			solidColorModified = false;
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
		}
		const bool allSolid = drawColoringTransferFunction(selected,
			[](FractalLayer& L) -> int& { return L.cf.insideTransferFunction; },
			[](FractalLayer& L) -> color& { return L.cf.insideSolidColor; },
			solidColorModified, "##inside_mixed_solid_color",
			"Remap the inside coloring index before looking up the gradient, or choose None for a solid color.\nIndependent of outside coloring.\nDouble-click to reset to default.",
			"Solid RGBA color used for inside pixels when Transfer Function is None or when a coloring masks a pixel as solid.\nDouble-click to reset to default.");
		ImGui::BeginDisabled(allSolid);
		drawColoringColorDensity(selected, ParamSection::Inside,
			[](FractalLayer& L) -> float& { return L.cf.insideColorDensity; },
			explorer, allSolid, densityDragModified,
			"Scale how fast the gradient repeats for inside coloring only.\nIndependent of outside coloring.\nCtrl+click to enter an exact value. Double-click to reset.");
		drawColoringGradientShift(selected,
			[](FractalLayer& L) -> float& { return L.cf.insideGradientShift; },
			shiftSliderModified,
			"Shift the gradient cyclically (0.0 to 1.0) for inside coloring only.\nIndependent of the Gradient panel's shift.\nCtrl+click to enter an exact value. Double-click to reset.");
		ImGui::EndDisabled();
		if (allSameColoring)
		{
			ImGui::Text("Parameters");
			if (drawParameterWidgets(selected, ParamSection::Inside,
				[](FractalLayer& L) { return &L.cf.params.insideColoringParameterMaps; },
				[](const FractalLayer& L) { return &L.cf.defaultParams.insideColoringParameterMaps; }, explorer))
			{
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		else
		{
			ImGui::TextDisabled("Different coloring algorithms selected.");
		}
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	else if ((densityDragModified || shiftSliderModified || solidColorModified) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		multiEdit::markHistoryDirtyAll(selected);
		densityDragModified = false;
		shiftSliderModified = false;
		solidColorModified = false;
	}
	ImGui::End();
	return focused;
}

bool outsideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app)
{
	if (selected.empty())
		return false;
	bool focused = false;
	static bool densityDragModified = false;
	static bool shiftSliderModified = false;
	static bool solidColorModified = false;
	bool allSameColoring = false;
	if (beginFragmentPanel("Outside", "Load Coloring Algorithm", BrowserCategory::OutsideColoring, app, selected,
		[](FractalLayer& L) -> std::string& { return L.cf.outsideColoringCLFragmentFile; },
		[](FractalLayer& L) -> std::string& { return L.cf.outsideColoringCLFragmentEntry; },
		allSameColoring))
	{
		const color defSolid = clFractal::defaultSolidColor();
		bool allOutsideDefault = true;
		for (const FractalLayer* lp : selected)
		{
			if (sanitizeColorTransferFunction(lp->cf.outsideTransferFunction) != clFractal::defaultTransferFunction ||
				!(lp->cf.outsideSolidColor == defSolid) ||
				lp->cf.outsideColorDensity != clFractal::defaultColorDensity ||
				lp->cf.outsideGradientShift != clFractal::defaultGradientShift ||
				!parametersMatchDefaults(lp->cf.params.outsideColoringParameterMaps, lp->cf.defaultParams.outsideColoringParameterMaps))
			{
				allOutsideDefault = false;
				break;
			}
		}
		if (drawResetParametersButton(allOutsideDefault,
			"Reset all outside coloring parameters to their default values"))
		{
			cancelActiveWidgetEdit(/*closePopups=*/true);
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				if (sanitizeColorTransferFunction(lp->cf.outsideTransferFunction) != clFractal::defaultTransferFunction)
				{
					lp->cf.outsideTransferFunction = clFractal::defaultTransferFunction;
					anyChanged = true;
				}
				if (!(lp->cf.outsideSolidColor == defSolid))
				{
					lp->cf.outsideSolidColor = defSolid;
					anyChanged = true;
				}
				if (lp->cf.outsideColorDensity != clFractal::defaultColorDensity)
				{
					lp->cf.outsideColorDensity = clFractal::defaultColorDensity;
					anyChanged = true;
				}
				if (lp->cf.outsideGradientShift != clFractal::defaultGradientShift)
				{
					lp->cf.outsideGradientShift = clFractal::defaultGradientShift;
					anyChanged = true;
				}
				if (resetParametersToDefaults(lp->cf.params.outsideColoringParameterMaps,
					lp->cf.defaultParams.outsideColoringParameterMaps))
				{
					anyChanged = true;
				}
			}
			densityDragModified = false;
			shiftSliderModified = false;
			solidColorModified = false;
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
		}
		const bool allSolid = drawColoringTransferFunction(selected,
			[](FractalLayer& L) -> int& { return L.cf.outsideTransferFunction; },
			[](FractalLayer& L) -> color& { return L.cf.outsideSolidColor; },
			solidColorModified, "##outside_mixed_solid_color",
			"Remap the outside coloring index before looking up the gradient, or choose None for a solid color.\nIndependent of inside coloring.\nDouble-click to reset to default.",
			"Solid RGBA color used for outside pixels when Transfer Function is None or when a coloring masks a pixel as solid.\nDouble-click to reset to default.");
		ImGui::BeginDisabled(allSolid);
		drawColoringColorDensity(selected, ParamSection::Outside,
			[](FractalLayer& L) -> float& { return L.cf.outsideColorDensity; },
			explorer, allSolid, densityDragModified,
			"Scale how fast the gradient repeats for outside coloring only.\nIndependent of inside coloring.\nCtrl+click to enter an exact value. Double-click to reset.");
		drawColoringGradientShift(selected,
			[](FractalLayer& L) -> float& { return L.cf.outsideGradientShift; },
			shiftSliderModified,
			"Shift the gradient cyclically (0.0 to 1.0) for outside coloring only.\nIndependent of the Gradient panel's shift.\nCtrl+click to enter an exact value. Double-click to reset.");
		ImGui::EndDisabled();
		if (allSameColoring)
		{
			ImGui::Text("Parameters");
			if (drawParameterWidgets(selected, ParamSection::Outside,
				[](FractalLayer& L) { return &L.cf.params.outsideColoringParameterMaps; },
				[](const FractalLayer& L) { return &L.cf.defaultParams.outsideColoringParameterMaps; }, explorer))
			{
				multiEdit::markChangedAll(selected, Change::Render);
			}
		}
		else
		{
			ImGui::TextDisabled("Different coloring algorithms selected.");
		}
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	else if ((densityDragModified || shiftSliderModified || solidColorModified) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		multiEdit::markHistoryDirtyAll(selected);
		densityDragModified = false;
		shiftSliderModified = false;
		solidColorModified = false;
	}
	ImGui::End();
	return focused;
}

bool mappingSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer, AppState* app)
{
	if (selected.empty())
		return false;
	static bool solidColorModified = false;
	if (!ImGui::Begin("Mapping"))
	{
		if (solidColorModified && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			multiEdit::markHistoryDirtyAll(selected);
			solidColorModified = false;
		}
		ImGui::End();
		return false;
	}

	multiEdit::drawMultiEditBanner(selected.size());

	if (!multiEdit::allSameMappingSequence(selected))
	{
		if (ImGui::Button("Reload CL Fragments"))
			multiEdit::markChangedAll(selected, Change::Code);
		drawResetParametersButton(/*allAtDefault=*/true,
			"Select layers with matching mappings to reset mapping parameters");
		drawSolidColorPicker(selected,
			[](FractalLayer& L) -> color& { return L.cf.mappingSolidColor; },
			solidColorModified, "##mapping_mixed_solid_color",
			"Solid RGBA color used for pixels masked as solid by a mapping (escape-time mode).\nDouble-click to reset to default.");
		ImGui::TextDisabled("Selected layers have different mappings.");
		const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		ImGui::End();
		return focused;
	}

	FractalLayer& primary = *selected[0];
	auto& mappings = primary.cf.mappings;
	int selectedSlot = mappings.empty()
		? -1
		: std::clamp(primary.selectedMapping, 0, static_cast<int>(mappings.size()) - 1);
	for (FractalLayer* lp : selected)
		lp->selectedMapping = selectedSlot;

	auto pickMappingFile = [](std::string& outPath) -> bool {
		bool success = false;
		std::string defaultDir;
		if (std::filesystem::exists("clFragments/mappings"))
			defaultDir = (std::filesystem::current_path() / "clFragments" / "mappings").string() + "/";
		openFileDialog(outPath, success, "cl", "GPUtopia CL Fragment (*.cl)", defaultDir);
		return success;
	};

	enum class MappingOp { None, Replace, Duplicate, ResetParams, Remove, MoveUp, MoveDown, Paste };
	MappingOp op = MappingOp::None;
	int opIndex = -1;
	static clipboardOps::ContentKind cachedClipKind = clipboardOps::ContentKind::None;

	// --- toolbar (mirrors the Layers panel) ---
	if (ImGui::Button("Add"))
	{
		std::string newFragment;
		if (pickMappingFile(newFragment))
		{
			const fragment::FileIndex idx = fragment::indexFile(readCLFragmentFromFile(newFragment));
			if (idx.isMultiEntry && idx.entries.size() > 1 && app != nullptr)
			{
				elementBrowser::openOnFile(*app, BrowserCategory::Mapping, newFragment, BrowserMappingAction::Add);
			}
			else
			{
				const std::string resolvedEntry = (idx.isMultiEntry && !idx.entries.empty())
					? idx.entries[0].name
					: std::string();
				for (FractalLayer* lp : selected)
				{
					MappingSlot slot;
					slot.fragmentFile = newFragment;
					slot.fragmentEntry = resolvedEntry;
					slot.enabled = true;
					lp->cf.mappings.push_back(std::move(slot));
					lp->selectedMapping = static_cast<int>(lp->cf.mappings.size()) - 1;
				}
				selectedSlot = primary.selectedMapping;
				multiEdit::markChangedAll(selected, Change::Fragments);
			}
		}
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a mapping to the end of the sequence");
	if (app != nullptr)
	{
		ImGui::SameLine();
		if (ImGui::Button("Browse..."))
			elementBrowser::open(*app, BrowserCategory::Mapping, BrowserMappingAction::Add);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Open the Browser to preview and add or replace mappings");
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(selectedSlot < 0);
	if (ImGui::Button("Replace")) { op = MappingOp::Replace; opIndex = selectedSlot; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load a different mapping fragment into the selected slot");
	ImGui::SameLine();
	if (ImGui::Button("Duplicate")) { op = MappingOp::Duplicate; opIndex = selectedSlot; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Duplicate the selected mapping and its parameters");
	ImGui::SameLine();
	if (ImGui::Button("Remove")) { op = MappingOp::Remove; opIndex = selectedSlot; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove the selected mapping");
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(selectedSlot <= 0);
	if (ImGui::ArrowButton("##map_up", ImGuiDir_Up)) { op = MappingOp::MoveUp; opIndex = selectedSlot; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Apply the selected mapping earlier in the sequence");
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(selectedSlot < 0 || selectedSlot >= static_cast<int>(mappings.size()) - 1);
	if (ImGui::ArrowButton("##map_down", ImGuiDir_Down)) { op = MappingOp::MoveDown; opIndex = selectedSlot; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Apply the selected mapping later in the sequence");
	ImGui::EndDisabled();
	if (ImGui::Button("Reload CL Fragments"))
		multiEdit::markChangedAll(selected, Change::Code);
	{
		bool slotAtDefault = (selectedSlot < 0);
		if (selectedSlot >= 0)
		{
			slotAtDefault = true;
			for (const FractalLayer* lp : selected)
			{
				const MappingSlot& s = lp->cf.mappings[selectedSlot];
				if (!parametersMatchDefaults(s.params, s.defaultParams))
				{
					slotAtDefault = false;
					break;
				}
			}
		}
		if (drawResetParametersButton(slotAtDefault,
			"Reset all parameters of the selected mapping to their default values"))
		{
			op = MappingOp::ResetParams;
			opIndex = selectedSlot;
		}
	}
	drawSolidColorPicker(selected,
		[](FractalLayer& L) -> color& { return L.cf.mappingSolidColor; },
		solidColorModified, "##mapping_mixed_solid_color",
		"Solid RGBA color used for pixels masked as solid by a mapping (escape-time mode).\nDouble-click to reset to default.");

	// --- mapping sequence list ---
	if (mappings.empty())
	{
		ImGui::TextDisabled("No mappings. Click Add to load one.");
	}
	else
	{
		const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg |
			ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
		if (ImGui::BeginTable("##mappings", 3, tableFlags))
		{
			ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 24.f);
			ImGui::TableSetupColumn("Mapping", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
			ImGui::TableSetColumnIndex(0);
			ImGui::TableHeader("#");
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Application order (1 is applied first)");
			ImGui::TableSetColumnIndex(1);
			ImGui::TableHeader("Mapping");
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to select and edit parameters.\nRight-click for more.");
			ImGui::TableSetColumnIndex(2);
			ImGui::TableHeader("On");
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Enable or disable this mapping");

			for (int i = 0; i < static_cast<int>(mappings.size()); ++i)
			{
				MappingSlot& slot = mappings[i];
				ImGui::PushID(i);
				ImGui::TableNextRow();

				ImGui::TableSetColumnIndex(0);
				ImGui::Text("%d", i + 1);

				ImGui::TableSetColumnIndex(1);
				const std::string stem = fragment::displayLabel(slot.fragmentFile, slot.fragmentEntry);
				const ImGuiSelectableFlags flags = ImGuiSelectableFlags_SpanAllColumns |
					ImGuiSelectableFlags_AllowItemOverlap;
				if (ImGui::Selectable(stem.c_str(), i == selectedSlot, flags))
				{
					selectedSlot = i;
					for (FractalLayer* lp : selected)
						lp->selectedMapping = i;
				}
				ImGui::SetItemAllowOverlap();
				if (ImGui::BeginPopupContextItem("##mappingmenu"))
				{
					if (ImGui::IsWindowAppearing())
						cachedClipKind = clipboardOps::inspectClipboard();
					selectedSlot = i;
					for (FractalLayer* lp : selected)
						lp->selectedMapping = i;
					if (ImGui::MenuItem("Copy", "Ctrl+C"))
						clipboardOps::copyMapping(slot);
					const bool canPaste = (cachedClipKind == clipboardOps::ContentKind::Mapping);
					if (ImGui::MenuItem("Paste", "Ctrl+V", false, canPaste))
						op = MappingOp::Paste;
					ImGui::Separator();
					if (ImGui::MenuItem("Replace...")) { op = MappingOp::Replace; opIndex = i; }
					if (ImGui::MenuItem("Duplicate")) { op = MappingOp::Duplicate; opIndex = i; }
					if (ImGui::MenuItem("Move up", nullptr, false, i > 0))
					{
						op = MappingOp::MoveUp; opIndex = i;
					}
					if (ImGui::MenuItem("Move down", nullptr, false, i < static_cast<int>(mappings.size()) - 1))
					{
						op = MappingOp::MoveDown; opIndex = i;
					}
					ImGui::Separator();
					bool rowAtDefault = true;
					for (const FractalLayer* lp : selected)
					{
						const MappingSlot& s = lp->cf.mappings[i];
						if (!parametersMatchDefaults(s.params, s.defaultParams))
						{
							rowAtDefault = false;
							break;
						}
					}
					if (ImGui::MenuItem("Reset Parameters", nullptr, false, !rowAtDefault))
					{
						op = MappingOp::ResetParams; opIndex = i;
					}
					if (ImGui::MenuItem("Remove")) { op = MappingOp::Remove; opIndex = i; }
					ImGui::EndPopup();
				}

				ImGui::TableSetColumnIndex(2);
				{
					const auto sharedEn = multiEdit::sharedValue(selected,
						[i](const FractalLayer& L) { return L.cf.mappings[i].enabled; });
					bool newEn = false;
					if (multiEdit::checkbox("##en", sharedEn, newEn))
					{
						for (FractalLayer* lp : selected)
							lp->cf.mappings[i].enabled = newEn;
						multiEdit::markChangedAll(selected, Change::Code);
					}
				}

				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}

	// Apply deferred list mutation after iterating, keeping ParamExplorer's target aligned.
	auto keepExplorerIndex = [&](FractalLayer& L, auto fn) {
		if (explorer.open && explorer.target.layerId == L.id && explorer.target.section == ParamSection::Mapping)
			fn(explorer.target.mappingIndex);
		if (explorer.editingParam.layerId == L.id && explorer.editingParam.section == ParamSection::Mapping)
			fn(explorer.editingParam.mappingIndex);
	};

	if (op == MappingOp::Paste)
	{
		for (size_t k = 0; k < selected.size(); ++k)
			clipboardOps::pasteMapping(*selected[k], &explorer, k == 0);
		selectedSlot = primary.selectedMapping;
	}
	else if (opIndex >= 0 && opIndex < static_cast<int>(mappings.size()))
	{
		switch (op)
		{
		case MappingOp::Replace:
		{
			std::string newFragment;
			if (pickMappingFile(newFragment))
			{
				const fragment::FileIndex idx = fragment::indexFile(readCLFragmentFromFile(newFragment));
				if (idx.isMultiEntry && idx.entries.size() > 1 && app != nullptr)
				{
					elementBrowser::openOnFile(*app, BrowserCategory::Mapping, newFragment, BrowserMappingAction::Replace);
				}
				else
				{
					const std::string resolvedEntry = (idx.isMultiEntry && !idx.entries.empty())
						? idx.entries[0].name
						: std::string();
					for (FractalLayer* lp : selected)
					{
						lp->cf.mappings[opIndex].fragmentFile = newFragment;
						lp->cf.mappings[opIndex].fragmentEntry = resolvedEntry;
						lp->cf.mappings[opIndex].enabled = true;
					}
					multiEdit::markChangedAll(selected, Change::Fragments);
				}
			}
			break;
		}
		case MappingOp::Duplicate:
		{
			for (FractalLayer* lp : selected)
			{
				MappingSlot copy = lp->cf.mappings[opIndex];
				lp->cf.mappings.insert(lp->cf.mappings.begin() + opIndex + 1, std::move(copy));
				lp->selectedMapping = opIndex + 1;
				keepExplorerIndex(*lp, [&](int& idx) { if (idx > opIndex) idx++; });
			}
			selectedSlot = opIndex + 1;
			multiEdit::markChangedAll(selected, Change::Code);
			break;
		}
		case MappingOp::ResetParams:
		{
			cancelActiveWidgetEdit();
			bool anyChanged = false;
			for (FractalLayer* lp : selected)
			{
				MappingSlot& s = lp->cf.mappings[opIndex];
				if (resetParametersToDefaults(s.params, s.defaultParams))
					anyChanged = true;
			}
			if (anyChanged)
				multiEdit::markChangedAll(selected, Change::Render);
			break;
		}
		case MappingOp::Remove:
			for (FractalLayer* lp : selected)
			{
				auto& m = lp->cf.mappings;
				m.erase(m.begin() + opIndex);
				if (m.empty())
					lp->selectedMapping = -1;
				else if (lp->selectedMapping >= static_cast<int>(m.size()))
					lp->selectedMapping = static_cast<int>(m.size()) - 1;
				keepExplorerIndex(*lp, [&](int& idx) {
					if (idx == opIndex) idx = -1;
					else if (idx > opIndex) idx--;
				});
			}
			selectedSlot = primary.selectedMapping;
			multiEdit::markChangedAll(selected, Change::Code);
			break;
		case MappingOp::MoveUp:
			if (opIndex > 0)
			{
				for (FractalLayer* lp : selected)
				{
					auto& m = lp->cf.mappings;
					std::iter_swap(m.begin() + opIndex, m.begin() + opIndex - 1);
					lp->selectedMapping = opIndex - 1;
					keepExplorerIndex(*lp, [&](int& idx) {
						if (idx == opIndex) idx = opIndex - 1;
						else if (idx == opIndex - 1) idx = opIndex;
					});
				}
				selectedSlot = opIndex - 1;
				multiEdit::markChangedAll(selected, Change::Code);
			}
			break;
		case MappingOp::MoveDown:
			if (opIndex + 1 < static_cast<int>(mappings.size()))
			{
				for (FractalLayer* lp : selected)
				{
					auto& m = lp->cf.mappings;
					std::iter_swap(m.begin() + opIndex, m.begin() + opIndex + 1);
					lp->selectedMapping = opIndex + 1;
					keepExplorerIndex(*lp, [&](int& idx) {
						if (idx == opIndex) idx = opIndex + 1;
						else if (idx == opIndex + 1) idx = opIndex;
					});
				}
				selectedSlot = opIndex + 1;
				multiEdit::markChangedAll(selected, Change::Code);
			}
			break;
		case MappingOp::Paste:
		case MappingOp::None:
			break;
		}
	}

	// --- selected mapping parameters ---
	if (selectedSlot >= 0 && selectedSlot < static_cast<int>(mappings.size()))
	{
		ImGui::Separator();
		const MappingSlot& slot = mappings[selectedSlot];
		const std::string stem = fragment::displayLabel(slot.fragmentFile, slot.fragmentEntry);
		ImGui::Text("Mapping #%d Parameters (%s):", selectedSlot + 1, stem.c_str());
		bool allDisabled = true;
		for (const FractalLayer* lp : selected)
		{
			if (lp->cf.mappings[selectedSlot].enabled)
			{
				allDisabled = false;
				break;
			}
		}
		if (allDisabled)
			ImGui::BeginDisabled();
		ImGui::PushID(selectedSlot);
		if (drawParameterWidgets(selected, ParamSection::Mapping,
			[selectedSlot](FractalLayer& L) { return &L.cf.mappings[selectedSlot].params; },
			[selectedSlot](const FractalLayer& L) { return &L.cf.mappings[selectedSlot].defaultParams; },
			explorer, selectedSlot))
		{
			multiEdit::markChangedAll(selected, Change::Render);
		}
		ImGui::PopID();
		if (allDisabled)
			ImGui::EndDisabled();
	}

	if (ImGui::BeginPopupContextWindow("##mappingbgmenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
	{
		if (ImGui::IsWindowAppearing())
			cachedClipKind = clipboardOps::inspectClipboard();
		const bool canPaste = (cachedClipKind == clipboardOps::ContentKind::Mapping);
		if (ImGui::MenuItem("Paste Mapping", "Ctrl+V", false, canPaste))
		{
			for (size_t k = 0; k < selected.size(); ++k)
				clipboardOps::pasteMapping(*selected[k], &explorer, k == 0);
		}
		ImGui::EndPopup();
	}

	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	ImGui::End();
	return focused;
}
