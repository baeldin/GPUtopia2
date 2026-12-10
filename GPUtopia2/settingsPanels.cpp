#include "settingsPanels.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"

#include "cl_fractal.h"
#include "clipboard_ops.h"
#include "fractal_layer.h"
#include "param_explorer.h"
#include "selectFile.h"

namespace
{
	// Window header shared by all fragment panels: title, "load fragment" dialog,
	// the name of the fragment currently in use, and the reload button.
	// Returns true when the window is visible/expanded and the caller should
	// draw its body before calling ImGui::End().
	bool beginFragmentPanel(const char* windowTitle, const char* loadButtonLabel,
		std::string& fragmentFile, FractalLayer& L)
	{
		if (!ImGui::Begin(windowTitle))
			return false;
		std::string fragmentName = fragmentFile.empty()
			? "(None)"
			: std::filesystem::path(fragmentFile).stem().string();
		if (ImGui::Button(loadButtonLabel))
		{
			bool success = false;
			std::string newFragment;
			openFileDialog(newFragment, success, "cl", "GPUtopia CL Fragment (*.cl)");
			if (success)
			{
				fragmentFile = newFragment;
				L.markChanged(Change::Fragments);
			}
		}
		ImGui::TextUnformatted(fragmentName.c_str());
		if (ImGui::Button("Reload CL Fragments"))
			L.markChanged(Change::Code);
		return true;
	}

	void drawColoringGradientShift(float& shift, FractalLayer& L, bool& sliderModified, const char* tooltip)
	{
		float shiftEdit = shift;
		const float resetW = ImGui::CalcTextSize("Reset").x + ImGui::GetStyle().FramePadding.x * 2.f;
		const float labelW = ImGui::CalcTextSize("Gradient Shift").x;
		const float pad = ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().ItemInnerSpacing.x;
		ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - labelW - resetW - pad));
		if (ImGui::SliderFloat("Gradient Shift", &shiftEdit, 0.f, 1.f, "%.3f"))
		{
			shiftEdit = Gradient::normalizeShift(shiftEdit);
			if (shiftEdit != shift)
			{
				shift = shiftEdit;
				sliderModified = true;
				L.markChanged(Change::Render | Change::NoHistory);
			}
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && sliderModified)
		{
			L.historyDirty = true;
			sliderModified = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);
		ImGui::SameLine();
		ImGui::BeginDisabled(shift == 0.f);
		if (ImGui::SmallButton("Reset##col_grad_shift"))
		{
			shift = 0.f;
			sliderModified = false;
			L.markChanged(Change::Render);
		}
		ImGui::EndDisabled();
		if (sliderModified && !ImGui::IsAnyItemActive())
		{
			L.historyDirty = true;
			sliderModified = false;
		}
	}

	void drawColoringTransferFunction(int& transferFunction, color& solidColor, FractalLayer& L,
		bool& colorModified, const char* transferTooltip, const char* solidColorTooltip)
	{
		int current = sanitizeColorTransferFunction(transferFunction);
		if (ImGui::Combo("Transfer Function", &current, colorTransferFunctionNames,
			static_cast<int>(ColorTransferFunction::Count)))
		{
			if (current != transferFunction)
			{
				transferFunction = current;
				L.markChanged(Change::Render);
			}
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", transferTooltip);

		if (sanitizeColorTransferFunction(transferFunction) == static_cast<int>(ColorTransferFunction::None))
		{
			color solidEdit = solidColor;
			const ImGuiColorEditFlags colorFlags =
				ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf;
			if (ImGui::ColorEdit4("Solid Color", &solidEdit.r, colorFlags))
			{
				solidEdit = clamp(solidEdit);
				if (!(solidEdit == solidColor))
				{
					solidColor = solidEdit;
					colorModified = true;
					L.markChanged(Change::Render | Change::NoHistory);
				}
			}
			if (ImGui::IsItemDeactivatedAfterEdit() && colorModified)
			{
				L.historyDirty = true;
				colorModified = false;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", solidColorTooltip);
		}
		if (colorModified && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
		{
			L.historyDirty = true;
			colorModified = false;
		}
	}

	// One widget per parameter, grouped by type: int, real, complex, enum.
	// 1D (int, real) and 2D (complex) parameters pop up a small explorer icon
	// beside them when edited, hovered, or currently explored.
	// Returns true if any of them was edited.
	bool drawParameterWidgets(FractalLayer& L, ParamSection section,
		parameterMaps& params, ParamExplorerState& explorer, int mappingIndex = -1)
	{
		bool changed = false;
		for (auto& [key, val] : params.integerParameters)
		{
			const bool edited = ImGui::DragInt(key.c_str(), &(val.first), 1, 1, 10000);
			const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused() || edited;
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			changed |= edited;
			paramExplorer::drawExploreIconButton(explorer, L,
				ParamRef{ L.id, section, ParamKind::Int, key, mappingIndex }, rMin, rMax, active);
		}
		for (auto& [key, val] : params.realParameters)
		{
			const bool edited = ImGui::InputDouble(key.c_str(), &(val.first));
			const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused() || edited;
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			changed |= edited;
			paramExplorer::drawExploreIconButton(explorer, L,
				ParamRef{ L.id, section, ParamKind::Real, key, mappingIndex }, rMin, rMax, active);
		}
		for (auto& [key, val] : params.complexParameters)
		{
			const std::string labelR = key + ".R";
			const std::string labelI = key + ".I";
			ImGui::BeginGroup();
			const bool editedR = ImGui::InputDouble(labelR.c_str(), &(val.first.x));
			const bool activeR = ImGui::IsItemActive() || ImGui::IsItemFocused() || editedR;
			const bool editedI = ImGui::InputDouble(labelI.c_str(), &(val.first.y));
			const bool activeI = ImGui::IsItemActive() || ImGui::IsItemFocused() || editedI;
			ImGui::EndGroup();
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			changed |= (editedR || editedI);
			paramExplorer::drawExploreIconButton(explorer, L,
				ParamRef{ L.id, section, ParamKind::Complex, key, mappingIndex }, rMin, rMax, activeR || activeI);
		}
		for (auto& [key, val] : params.enumParameters)
		{
			std::vector<const char*> enumLabels;
			for (const auto& label : val.first.labels) {
				enumLabels.push_back(label.c_str());
			}
			changed |= ImGui::Combo(key.c_str(), &val.first.value, enumLabels.data(), static_cast<int>(enumLabels.size()));
		}
		return changed;
	}
}

bool formulaSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	clFractal& cf = L.cf;
	bool focused = false;
	if (beginFragmentPanel("Formulas", "Load Formula", cf.fractalCLFragmentFile, L))
	{
		ImGui::SameLine();
		if (ImGui::Button("Load AA diag"))
		{
			cf.fractalCLFragmentFile = "clFragments/diag_AA.cl";
			cf.insideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
			cf.outsideColoringCLFragmentFile = "clFragments/diag_AA_col.cl";
			L.markChanged(Change::Fragments);
		}
		if (ImGui::Checkbox("Double Precision", &cf.useDouble))
			L.markChanged(Change::Code);
		if (ImGui::DragFloat("Bailout", &cf.bailout, 4., 20000.))
			L.markChanged(Change::Render);
		ImGui::Text("Formula Parameters:");
		if (drawParameterWidgets(L, ParamSection::Formula, cf.params.fractalParameterMaps, explorer))
			L.markChanged(Change::Render);
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	return focused;
}

bool insideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	clFractal& cf = L.cf;
	bool focused = false;
	static bool shiftSliderModified = false;
	static bool solidColorModified = false;
	if (beginFragmentPanel("Inside", "Load Coloring Algorithm", cf.insideColoringCLFragmentFile, L))
	{
		drawColoringTransferFunction(cf.insideTransferFunction, cf.insideSolidColor, L, solidColorModified,
			"Remap the inside coloring index before looking up the gradient, or choose None for a solid color.\nIndependent of outside coloring.",
			"Solid RGBA color used for inside pixels when Transfer Function is None.");
		const bool isSolid = sanitizeColorTransferFunction(cf.insideTransferFunction) ==
			static_cast<int>(ColorTransferFunction::None);
		ImGui::BeginDisabled(isSolid);
		drawColoringGradientShift(cf.insideGradientShift, L, shiftSliderModified,
			"Shift the gradient cyclically (0.0 to 1.0) for inside coloring only.\nIndependent of the Gradient panel's shift.\nCtrl+click to enter an exact value.");
		ImGui::EndDisabled();
		ImGui::Text("Parameters");
		if (drawParameterWidgets(L, ParamSection::Inside, cf.params.insideColoringParameterMaps, explorer))
			L.markChanged(Change::Render);
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	else if ((shiftSliderModified || solidColorModified) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		L.historyDirty = true;
		shiftSliderModified = false;
		solidColorModified = false;
	}
	ImGui::End();
	return focused;
}

bool outsideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	clFractal& cf = L.cf;
	bool focused = false;
	static bool shiftSliderModified = false;
	static bool solidColorModified = false;
	if (beginFragmentPanel("Outside", "Load Coloring Algorithm", cf.outsideColoringCLFragmentFile, L))
	{
		drawColoringTransferFunction(cf.outsideTransferFunction, cf.outsideSolidColor, L, solidColorModified,
			"Remap the outside coloring index before looking up the gradient, or choose None for a solid color.\nIndependent of inside coloring.",
			"Solid RGBA color used for outside pixels when Transfer Function is None.");
		const bool isSolid = sanitizeColorTransferFunction(cf.outsideTransferFunction) ==
			static_cast<int>(ColorTransferFunction::None);
		ImGui::BeginDisabled(isSolid);
		drawColoringGradientShift(cf.outsideGradientShift, L, shiftSliderModified,
			"Shift the gradient cyclically (0.0 to 1.0) for outside coloring only.\nIndependent of the Gradient panel's shift.\nCtrl+click to enter an exact value.");
		ImGui::EndDisabled();
		ImGui::Text("Parameters");
		if (drawParameterWidgets(L, ParamSection::Outside, cf.params.outsideColoringParameterMaps, explorer))
			L.markChanged(Change::Render);
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	else if ((shiftSliderModified || solidColorModified) && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		L.historyDirty = true;
		shiftSliderModified = false;
		solidColorModified = false;
	}
	ImGui::End();
	return focused;
}

bool mappingSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	if (!ImGui::Begin("Mapping"))
	{
		ImGui::End();
		return false;
	}

	clFractal& cf = L.cf;
	auto& mappings = cf.mappings;
	int& selected = L.selectedMapping;
	if (mappings.empty())
		selected = -1;
	else
		selected = std::clamp(selected, 0, static_cast<int>(mappings.size()) - 1);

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
			MappingSlot slot;
			slot.fragmentFile = newFragment;
			slot.enabled = true;
			mappings.push_back(std::move(slot));
			selected = static_cast<int>(mappings.size()) - 1;
			L.markChanged(Change::Fragments);
		}
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a mapping to the end of the sequence");
	ImGui::SameLine();
	ImGui::BeginDisabled(selected < 0);
	if (ImGui::Button("Replace")) { op = MappingOp::Replace; opIndex = selected; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Load a different mapping fragment into the selected slot");
	ImGui::SameLine();
	if (ImGui::Button("Duplicate")) { op = MappingOp::Duplicate; opIndex = selected; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Duplicate the selected mapping and its parameters");
	ImGui::SameLine();
	if (ImGui::Button("Remove")) { op = MappingOp::Remove; opIndex = selected; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove the selected mapping");
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(selected <= 0);
	if (ImGui::ArrowButton("##map_up", ImGuiDir_Up)) { op = MappingOp::MoveUp; opIndex = selected; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Apply the selected mapping earlier in the sequence");
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::BeginDisabled(selected < 0 || selected >= static_cast<int>(mappings.size()) - 1);
	if (ImGui::ArrowButton("##map_down", ImGuiDir_Down)) { op = MappingOp::MoveDown; opIndex = selected; }
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Apply the selected mapping later in the sequence");
	ImGui::EndDisabled();
	if (ImGui::Button("Reload CL Fragments"))
		L.markChanged(Change::Code);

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
				if (ImGui::Selectable(stem.c_str(), i == selected, flags))
					selected = i;
				ImGui::SetItemAllowOverlap();
				if (ImGui::BeginPopupContextItem("##mappingmenu"))
				{
					if (ImGui::IsWindowAppearing())
						cachedClipKind = clipboardOps::inspectClipboard();
					selected = i;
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
				if (ImGui::Checkbox("##en", &slot.enabled))
					L.markChanged(Change::Code);

				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}

	// Apply deferred list mutation after iterating, keeping ParamExplorer's target aligned.
	auto keepExplorerIndex = [&](auto fn) {
		if (explorer.open && explorer.target.layerId == L.id && explorer.target.section == ParamSection::Mapping)
			fn(explorer.target.mappingIndex);
		if (explorer.editingParam.layerId == L.id && explorer.editingParam.section == ParamSection::Mapping)
			fn(explorer.editingParam.mappingIndex);
	};

	if (op == MappingOp::Paste)
	{
		clipboardOps::pasteMapping(L, &explorer, true);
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
				mappings[opIndex].fragmentFile = newFragment;
				mappings[opIndex].enabled = true;
				L.markChanged(Change::Fragments);
			}
			break;
		}
		case MappingOp::Duplicate:
		{
			MappingSlot copy = mappings[opIndex];
			mappings.insert(mappings.begin() + opIndex + 1, std::move(copy));
			selected = opIndex + 1;
			keepExplorerIndex([&](int& idx) { if (idx > opIndex) idx++; });
			L.markChanged(Change::Code);
			break;
		}
		case MappingOp::Remove:
			mappings.erase(mappings.begin() + opIndex);
			if (mappings.empty())
				selected = -1;
			else if (selected >= static_cast<int>(mappings.size()))
				selected = static_cast<int>(mappings.size()) - 1;
			keepExplorerIndex([&](int& idx) {
				if (idx == opIndex) idx = -1;
				else if (idx > opIndex) idx--;
			});
			L.markChanged(Change::Code);
			break;
		case MappingOp::MoveUp:
			if (opIndex > 0)
			{
				std::iter_swap(mappings.begin() + opIndex, mappings.begin() + opIndex - 1);
				selected = opIndex - 1;
				keepExplorerIndex([&](int& idx) {
					if (idx == opIndex) idx = opIndex - 1;
					else if (idx == opIndex - 1) idx = opIndex;
				});
				L.markChanged(Change::Code);
			}
			break;
		case MappingOp::MoveDown:
			if (opIndex + 1 < static_cast<int>(mappings.size()))
			{
				std::iter_swap(mappings.begin() + opIndex, mappings.begin() + opIndex + 1);
				selected = opIndex + 1;
				keepExplorerIndex([&](int& idx) {
					if (idx == opIndex) idx = opIndex + 1;
					else if (idx == opIndex + 1) idx = opIndex;
				});
				L.markChanged(Change::Code);
			}
			break;
		case MappingOp::Paste:
		case MappingOp::None:
			break;
		}
	}

	// --- selected mapping parameters ---
	if (selected >= 0 && selected < static_cast<int>(mappings.size()))
	{
		ImGui::Separator();
		MappingSlot& slot = mappings[selected];
		const std::string stem = slot.fragmentFile.empty()
			? "(None)"
			: std::filesystem::path(slot.fragmentFile).stem().string();
		ImGui::Text("Mapping #%d Parameters (%s):", selected + 1, stem.c_str());
		if (!slot.enabled)
			ImGui::BeginDisabled();
		ImGui::PushID(selected);
		if (drawParameterWidgets(L, ParamSection::Mapping, slot.params, explorer, selected))
			L.markChanged(Change::Render);
		ImGui::PopID();
		if (!slot.enabled)
			ImGui::EndDisabled();
	}

	if (ImGui::BeginPopupContextWindow("##mappingbgmenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
	{
		if (ImGui::IsWindowAppearing())
			cachedClipKind = clipboardOps::inspectClipboard();
		const bool canPaste = (cachedClipKind == clipboardOps::ContentKind::Mapping);
		if (ImGui::MenuItem("Paste Mapping", "Ctrl+V", false, canPaste))
			clipboardOps::pasteMapping(L, &explorer, true);
		ImGui::EndPopup();
	}

	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	ImGui::End();
	return focused;
}
