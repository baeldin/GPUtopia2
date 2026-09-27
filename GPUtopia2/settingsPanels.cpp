#include "settingsPanels.h"

#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"

#include "cl_fractal.h"
#include "fractal_layer.h"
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
	// Returns true if any of them was edited.
	bool drawParameterWidgets(parameterMaps& params)
	{
		bool changed = false;
		for (auto& [key, val] : params.integerParameters)
		{
			changed |= ImGui::DragInt(key.c_str(), &(val.first), 1, 1, 10000);
		}
		for (auto& [key, val] : params.realParameters)
		{
			changed |= ImGui::InputDouble(key.c_str(), &(val.first));
		}
		for (auto& [key, val] : params.complexParameters)
		{
			std::string labelR = key + ".R";
			std::string labelI = key + ".I";
			changed |= ImGui::InputDouble(labelR.c_str(), &(val.first.x));
			changed |= ImGui::InputDouble(labelI.c_str(), &(val.first.y));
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

void formulaSettingsWindow(FractalLayer& L)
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
	if (drawParameterWidgets(cf.params.fractalParameterMaps))
		L.markChanged(Change::Render);
	if (ImGui::Checkbox("Vomit pixel contents", &cf.vomit))
		L.markChanged(Change::Render);
	ImGui::End();
}

void insideSettingsWindow(FractalLayer& L)
{
	clFractal& cf = L.cf;
	beginFragmentPanel("Inside", "Load Coloring Algorithm", cf.insideColoringCLFragmentFile, L);
	ImGui::SameLine();
	ImGui::Text("Parameters");
	if (drawParameterWidgets(cf.params.insideColoringParameterMaps))
		L.markChanged(Change::Render);
	ImGui::End();
}

void outsideSettingsWindow(FractalLayer& L)
{
	clFractal& cf = L.cf;
	beginFragmentPanel("Outside", "Load Coloring Algorithm", cf.outsideColoringCLFragmentFile, L);
	ImGui::SameLine();
	ImGui::Text("Parameters");
	if (drawParameterWidgets(cf.params.outsideColoringParameterMaps))
		L.markChanged(Change::Render);
	if (ImGui::Checkbox("Vomit pixel contents", &cf.vomit))
		L.markChanged(Change::Render);
	ImGui::End();
}
