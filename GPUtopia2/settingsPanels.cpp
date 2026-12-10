#include "settingsPanels.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"

#include "cl_fractal.h"
#include "clipboard_ops.h"
#include "fractal_layer.h"
#include "multi_edit.h"
#include "param_explorer.h"
#include "selectFile.h"

namespace
{
	// Window header shared by all fragment panels: title, multi-edit banner,
	// "load fragment" dialog, the name of the shared fragment (or "(Multiple)"
	// when layers differ), and the reload button.
	// Returns true when the window is visible/expanded and the caller should
	// draw its body before calling ImGui::End().
	template <typename FileGetter>
	bool beginFragmentPanel(const char* windowTitle, const char* loadButtonLabel,
		const std::vector<FractalLayer*>& selected, FileGetter&& fileGetter, bool& outAllSameFragment)
	{
		outAllSameFragment = false;
		if (!ImGui::Begin(windowTitle))
			return false;

		multiEdit::drawMultiEditBanner(selected.size());

		outAllSameFragment = multiEdit::allSameFragment(selected,
			[&](const FractalLayer& L) -> const std::string& { return fileGetter(const_cast<FractalLayer&>(L)); });

		if (ImGui::Button(loadButtonLabel))
		{
			bool success = false;
			std::string newFragment;
			openFileDialog(newFragment, success, "cl", "GPUtopia CL Fragment (*.cl)");
			if (success)
			{
				for (FractalLayer* lp : selected)
					fileGetter(*lp) = newFragment;
				multiEdit::markChangedAll(selected, Change::Fragments);
				outAllSameFragment = true;
			}
		}
		if (outAllSameFragment)
		{
			const std::string& fragmentFile = fileGetter(*selected[0]);
			const std::string fragmentName = fragmentFile.empty()
				? "(None)"
				: std::filesystem::path(fragmentFile).stem().string();
			ImGui::TextUnformatted(fragmentName.c_str());
		}
		else
		{
			ImGui::TextDisabled("(Multiple)");
		}
		if (ImGui::Button("Reload CL Fragments"))
			multiEdit::markChangedAll(selected, Change::Code);
		return true;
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
		if (multiEdit::sliderFloat("Gradient Shift", sharedShift, shiftEdit, 0.f, 1.f, "%.3f"))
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
		const bool allZero = sharedShift.has_value() && *sharedShift == 0.f;
		ImGui::BeginDisabled(allZero);
		if (ImGui::SmallButton("Reset##col_grad_shift"))
		{
			for (FractalLayer* lp : selected)
				shiftGetter(*lp) = 0.f;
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
		if (multiEdit::combo("Transfer Function", sharedTf, colorTransferFunctionNames,
			static_cast<int>(ColorTransferFunction::Count), current))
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

		const bool allSolid = sharedTf.has_value() &&
			*sharedTf == static_cast<int>(ColorTransferFunction::None);

		if (allSolid)
		{
			const auto sharedColor = multiEdit::sharedValue(selected,
				[&](const FractalLayer& L) { return solidColorGetter(const_cast<FractalLayer&>(L)); });
			color solidEdit;
			const ImGuiColorEditFlags colorFlags =
				ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf;
			if (multiEdit::colorEdit4("Solid Color", sharedColor, solidEdit, colorFlags, colorPopupId))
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
				ImGui::SetTooltip("%s", solidColorTooltip);
		}
		if (colorModified && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
		{
			multiEdit::markHistoryDirtyAll(selected);
			colorModified = false;
		}
		return allSolid;
	}

	// One widget per parameter shared across all selected layers, grouped by
	// type: int, real, complex, enum.
	// In single-layer mode, 1D (int, real) and 2D (complex) parameters pop up a
	// small explorer icon beside them when edited, hovered, or currently explored.
	// Returns true if any parameter was edited.
	template <typename ParamsGetter>
	bool drawParameterWidgets(const std::vector<FractalLayer*>& selected, ParamSection section,
		ParamsGetter&& paramsGetter, ParamExplorerState& explorer, int mappingIndex = -1)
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
			const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused() || edited;
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (edited)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->integerParameters[key].first = newVal;
				changed = true;
			}
			if (single)
			{
				paramExplorer::drawExploreIconButton(explorer, primary,
					ParamRef{ primary.id, section, ParamKind::Int, key, mappingIndex }, rMin, rMax, active);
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
			const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused() || edited;
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (edited)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->realParameters[key].first = newVal;
				changed = true;
			}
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
			const bool activeR = ImGui::IsItemActive() || ImGui::IsItemFocused() || editedR;
			const bool editedI = multiEdit::inputDouble(labelI.c_str(), sharedI, newI);
			const bool activeI = ImGui::IsItemActive() || ImGui::IsItemFocused() || editedI;
			ImGui::EndGroup();
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			if (editedR)
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->complexParameters[key].first.x = newR;
				changed = true;
			}
			if (editedI)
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

			std::vector<const char*> enumLabels;
			enumLabels.reserve(val.first.labels.size());
			for (const auto& label : val.first.labels)
				enumLabels.push_back(label.c_str());

			int newVal = 0;
			if (multiEdit::combo(key.c_str(), shared, enumLabels.data(), static_cast<int>(enumLabels.size()), newVal))
			{
				for (FractalLayer* lp : selected)
					paramsGetter(*lp)->enumParameters[key].first.value = newVal;
				changed = true;
			}
		}
		return changed;
	}
}

bool formulaSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer)
{
	if (selected.empty())
		return false;
	bool focused = false;
	bool allSameFormula = false;
	if (beginFragmentPanel("Formulas", "Load Formula", selected,
		[](FractalLayer& L) -> std::string& { return L.cf.fractalCLFragmentFile; }, allSameFormula))
	{
		ImGui::SameLine();
		if (ImGui::Button("Load AA diag"))
		{
			for (FractalLayer* lp : selected)
			{
				lp->cf.fractalCLFragmentFile = "clFragments/diag_AA.cl";
				lp->cf.insideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
				lp->cf.outsideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
			}
			multiEdit::markChangedAll(selected, Change::Fragments);
			allSameFormula = true;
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
			if (multiEdit::dragFloat("Bailout", shared, val, 4.f, 20000.f))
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
				[](FractalLayer& L) { return &L.cf.params.fractalParameterMaps; }, explorer))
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

bool insideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer)
{
	if (selected.empty())
		return false;
	bool focused = false;
	static bool shiftSliderModified = false;
	static bool solidColorModified = false;
	bool allSameColoring = false;
	if (beginFragmentPanel("Inside", "Load Coloring Algorithm", selected,
		[](FractalLayer& L) -> std::string& { return L.cf.insideColoringCLFragmentFile; }, allSameColoring))
	{
		const bool allSolid = drawColoringTransferFunction(selected,
			[](FractalLayer& L) -> int& { return L.cf.insideTransferFunction; },
			[](FractalLayer& L) -> color& { return L.cf.insideSolidColor; },
			solidColorModified, "##inside_mixed_solid_color",
			"Remap the inside coloring index before looking up the gradient, or choose None for a solid color.\nIndependent of outside coloring.",
			"Solid RGBA color used for inside pixels when Transfer Function is None.");
		ImGui::BeginDisabled(allSolid);
		drawColoringGradientShift(selected,
			[](FractalLayer& L) -> float& { return L.cf.insideGradientShift; },
			shiftSliderModified,
			"Shift the gradient cyclically (0.0 to 1.0) for inside coloring only.\nIndependent of the Gradient panel's shift.\nCtrl+click to enter an exact value.");
		ImGui::EndDisabled();
		if (allSameColoring)
		{
			ImGui::Text("Parameters");
			if (drawParameterWidgets(selected, ParamSection::Inside,
				[](FractalLayer& L) { return &L.cf.params.insideColoringParameterMaps; }, explorer))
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
	else if ((shiftSliderModified || solidColorModified) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		multiEdit::markHistoryDirtyAll(selected);
		shiftSliderModified = false;
		solidColorModified = false;
	}
	ImGui::End();
	return focused;
}

bool outsideSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer)
{
	if (selected.empty())
		return false;
	bool focused = false;
	static bool shiftSliderModified = false;
	static bool solidColorModified = false;
	bool allSameColoring = false;
	if (beginFragmentPanel("Outside", "Load Coloring Algorithm", selected,
		[](FractalLayer& L) -> std::string& { return L.cf.outsideColoringCLFragmentFile; }, allSameColoring))
	{
		const bool allSolid = drawColoringTransferFunction(selected,
			[](FractalLayer& L) -> int& { return L.cf.outsideTransferFunction; },
			[](FractalLayer& L) -> color& { return L.cf.outsideSolidColor; },
			solidColorModified, "##outside_mixed_solid_color",
			"Remap the outside coloring index before looking up the gradient, or choose None for a solid color.\nIndependent of inside coloring.",
			"Solid RGBA color used for outside pixels when Transfer Function is None.");
		ImGui::BeginDisabled(allSolid);
		drawColoringGradientShift(selected,
			[](FractalLayer& L) -> float& { return L.cf.outsideGradientShift; },
			shiftSliderModified,
			"Shift the gradient cyclically (0.0 to 1.0) for outside coloring only.\nIndependent of the Gradient panel's shift.\nCtrl+click to enter an exact value.");
		ImGui::EndDisabled();
		if (allSameColoring)
		{
			ImGui::Text("Parameters");
			if (drawParameterWidgets(selected, ParamSection::Outside,
				[](FractalLayer& L) { return &L.cf.params.outsideColoringParameterMaps; }, explorer))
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
	else if ((shiftSliderModified || solidColorModified) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		multiEdit::markHistoryDirtyAll(selected);
		shiftSliderModified = false;
		solidColorModified = false;
	}
	ImGui::End();
	return focused;
}

bool mappingSettingsWindow(const std::vector<FractalLayer*>& selected, ParamExplorerState& explorer)
{
	if (selected.empty())
		return false;
	if (!ImGui::Begin("Mapping"))
	{
		ImGui::End();
		return false;
	}

	multiEdit::drawMultiEditBanner(selected.size());

	if (!multiEdit::allSameMappingSequence(selected))
	{
		if (ImGui::Button("Reload CL Fragments"))
			multiEdit::markChangedAll(selected, Change::Code);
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

	enum class MappingOp { None, Replace, Duplicate, Remove, MoveUp, MoveDown, Paste };
	MappingOp op = MappingOp::None;
	int opIndex = -1;
	static clipboardOps::ContentKind cachedClipKind = clipboardOps::ContentKind::None;

	// --- toolbar (mirrors the Layers panel) ---
	if (ImGui::Button("Add"))
	{
		std::string newFragment;
		if (pickMappingFile(newFragment))
		{
			for (FractalLayer* lp : selected)
			{
				MappingSlot slot;
				slot.fragmentFile = newFragment;
				slot.enabled = true;
				lp->cf.mappings.push_back(std::move(slot));
				lp->selectedMapping = static_cast<int>(lp->cf.mappings.size()) - 1;
			}
			selectedSlot = primary.selectedMapping;
			multiEdit::markChangedAll(selected, Change::Fragments);
		}
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a mapping to the end of the sequence");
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
				const std::string stem = slot.fragmentFile.empty()
					? "(None)"
					: std::filesystem::path(slot.fragmentFile).stem().string();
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
				for (FractalLayer* lp : selected)
				{
					lp->cf.mappings[opIndex].fragmentFile = newFragment;
					lp->cf.mappings[opIndex].enabled = true;
				}
				multiEdit::markChangedAll(selected, Change::Fragments);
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
		const std::string stem = slot.fragmentFile.empty()
			? "(None)"
			: std::filesystem::path(slot.fragmentFile).stem().string();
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
