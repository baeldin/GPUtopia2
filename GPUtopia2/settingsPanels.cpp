#include "settingsPanels.h"

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"

#include "cl_fractal.h"
#include "fractal_layer.h"
#include "param_explorer.h"
#include "selectFile.h"

namespace
{
	// Window header shared by all three panels: title, "load fragment" dialog,
	// the name of the fragment currently in use, and the reload button.
	// The caller continues drawing into the window and closes it with End().
	void beginFragmentPanel(const char* windowTitle, const char* loadButtonLabel,
		std::string& fragmentFile, FractalLayer& L)
	{
		ImGui::Begin(windowTitle);
		std::string fragmentName = std::filesystem::path(fragmentFile).stem().string();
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
	}

	// One widget per parameter, grouped by type: int, real, complex, enum.
	// 1D (int, real) and 2D (complex) parameters pop up a small explorer icon
	// beside them when edited, hovered, or currently explored.
	// Returns true if any of them was edited.
	bool drawParameterWidgets(FractalLayer& L, ParamSection section,
		parameterMaps& params, ParamExplorerState& explorer)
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
				ParamRef{ L.id, section, ParamKind::Int, key }, rMin, rMax, active);
		}
		for (auto& [key, val] : params.realParameters)
		{
			const bool edited = ImGui::InputDouble(key.c_str(), &(val.first));
			const bool active = ImGui::IsItemActive() || ImGui::IsItemFocused() || edited;
			const ImVec2 rMin = ImGui::GetItemRectMin();
			const ImVec2 rMax = ImGui::GetItemRectMax();
			changed |= edited;
			paramExplorer::drawExploreIconButton(explorer, L,
				ParamRef{ L.id, section, ParamKind::Real, key }, rMin, rMax, active);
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
				ParamRef{ L.id, section, ParamKind::Complex, key }, rMin, rMax, activeR || activeI);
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

void formulaSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	clFractal& cf = L.cf;
	beginFragmentPanel("Formulas", "Load Formula", cf.fractalCLFragmentFile, L);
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
	if (ImGui::Checkbox("Vomit pixel contents", &cf.vomit))
		L.markChanged(Change::Render);
	ImGui::End();
}

void insideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	clFractal& cf = L.cf;
	beginFragmentPanel("Inside", "Load Coloring Algorithm", cf.insideColoringCLFragmentFile, L);
	ImGui::SameLine();
	ImGui::Text("Parameters");
	if (drawParameterWidgets(L, ParamSection::Inside, cf.params.insideColoringParameterMaps, explorer))
		L.markChanged(Change::Render);
	ImGui::End();
}

void outsideSettingsWindow(FractalLayer& L, ParamExplorerState& explorer)
{
	clFractal& cf = L.cf;
	beginFragmentPanel("Outside", "Load Coloring Algorithm", cf.outsideColoringCLFragmentFile, L);
	ImGui::SameLine();
	ImGui::Text("Parameters");
	if (drawParameterWidgets(L, ParamSection::Outside, cf.params.outsideColoringParameterMaps, explorer))
		L.markChanged(Change::Render);
	if (ImGui::Checkbox("Vomit pixel contents", &cf.vomit))
		L.markChanged(Change::Render);
	ImGui::End();
}
