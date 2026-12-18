#include "cl_error_window.h"

#include <filesystem>

const std::vector<std::string> parseErrorMessages =
{
	"Fragment Sanity check OK.",
	"Parameter block not found, missing indicator \"__parameters:\"",
	"Init block not found, missing indicator \"__init:\"",
	"Loop block not found, missing indicator \"__loop:\"",
	"Function block not found, missing indicator \"__functions:\"",
	"Bailout block not found, missing indicator \"__bailout:\"\nConfirm that this is a fractal and not a coloring fragment file!",
	"Final block not found, missing indicator \"__final:\"\nConfirm that this is a coloring and not a fractal fragment file!",
	"Unbalanced brackets.",
	"Invalid parameter line; see clFragments/README.md for the format.",
	"Section missing, repeated or in the wrong place.",
	"Invalid code: see the message below.",
	"Mapping block not found, missing indicator \"__mapping:\"\nConfirm that this is a mapping fragment file!",
	"Requested entry was not found in the fragment file."
};

namespace
{
	// Parse status of one fragment: OK, or the error and the parser's message.
	void fragmentStatus(const char* title, const int status, const std::string& message,
		const ImVec4& colorOk, const ImVec4& colorErr)
	{
		ImGui::Text("%s", title);
		if (status == 0)
		{
			ImGui::TextColored(colorOk, "%s", parseErrorMessages[0].c_str());
			return;
		}
		ImGui::TextColored(colorErr, "Error %d: %s", status,
			status < (int)parseErrorMessages.size() ? parseErrorMessages[status].c_str() : "");
		if (!message.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, colorErr);
			ImGui::TextWrapped("%s", message.c_str());
			ImGui::PopStyleColor();
		}
	}
}

ImVec4 operator*(const float lhs, const ImVec4 rhs)
{
	return ImVec4(lhs * rhs.x, lhs * rhs.y, lhs * rhs.z, lhs * rhs.w);
}

bool showErrorLogWindow(clFractal& cf, const KernelBuildStatus& fractalBuild,
	const KernelBuildStatus& imgBuild, ImFont* font_mono, bool hasError)
{
	static bool undoStyleChange = false;
	// Base colors
	ImVec4 colorErr = { 0.9f, 0.5f, 0.4f, 1.0f }; // red
	ImVec4 colorOk = { 0.3f, 0.8f, 0.5f, 1.0f }; // green
	ImVec4 colorTab;

	if (hasError) {
		// Flash intensity, oscillates between 0 and 1
		const float time = static_cast<float>(ImGui::GetTime());
		const float flashIntensity = 0.5f * (std::sin(time * 5.0f) + 1.0f);
		// Interpolate between colorOk and colorErr
		colorTab.x = colorOk.x * (1.0f - flashIntensity) + colorErr.x * flashIntensity;
		colorTab.y = colorOk.y * (1.0f - flashIntensity) + colorErr.y * flashIntensity;
		colorTab.z = colorOk.z * (1.0f - flashIntensity) + colorErr.z * flashIntensity;
		colorTab.w = 1.0f;
	}
	else {
		colorTab = colorOk;
	}

	// Apply flashing color to tab states (kept outside Begin so docked inactive tabs flash too).
	ImGui::PushStyleColor(ImGuiCol_Tab, 0.8f * colorTab);
	ImGui::PushStyleColor(ImGuiCol_TabActive, 0.9f * colorTab);
	ImGui::PushStyleColor(ImGuiCol_TabUnfocused, 0.7f * colorTab);
	ImGui::PushStyleColor(ImGuiCol_TabHovered, colorTab);
	bool focused = false;
	if (ImGui::Begin("Error Log"))
	{
		ImGui::PushFont(font_mono);
		static std::istringstream issImgKernelBuildLog;
		ImGui::Text("Img Kernel:");
		if (imgBuild.errors.compileError != CL_SUCCESS)
			issImgKernelBuildLog = std::istringstream(imgBuild.buildLog);
		else
			ImGui::TextColored(colorOk, "Img Kernel Build sucessful.");
		if (imgBuild.errors.compileError != CL_SUCCESS)
		{
			ImGui::TextColored(colorErr, "imgBuild.errors.compileError = %d", imgBuild.errors.compileError);
			ImGui::Text("Img Kernel Build Log:");
		}
		if (imgBuild.errors.kernelError != CL_SUCCESS)
			ImGui::TextColored(colorErr, "imgBuild.errors.kernelError = %d", imgBuild.errors.kernelError);
		if (imgBuild.errors.programError != CL_SUCCESS)
			ImGui::TextColored(colorErr, "imgBuild.errors.programError = %d", imgBuild.errors.programError);
		for (std::string line; std::getline(issImgKernelBuildLog, line); )
		{
			ImGui::TextUnformatted(line.c_str());
		}
		fragmentStatus("Fractal fragment file parsing:", cf.status.fractalFragmentStatus,
			cf.status.fractalFragmentMessage, colorOk, colorErr);
		fragmentStatus("Inside coloring fragment file parsing:", cf.status.insideColoringFragmentStatus,
			cf.status.insideColoringFragmentMessage, colorOk, colorErr);
		fragmentStatus("Outside coloring fragment file parsing:", cf.status.outsideColoringFragmentStatus,
			cf.status.outsideColoringFragmentMessage, colorOk, colorErr);
		for (size_t i = 0; i < cf.status.mappingFragmentStatuses.size(); ++i)
		{
			std::string label = "Mapping #" + std::to_string(i + 1);
			if (i < cf.mappings.size() && !cf.mappings[i].fragmentFile.empty())
				label += " (" + fragment::displayLabel(cf.mappings[i].fragmentFile, cf.mappings[i].fragmentEntry) + ")";
			label += " parsing:";
			const std::string msg = i < cf.status.mappingFragmentMessages.size()
				? cf.status.mappingFragmentMessages[i]
				: std::string();
			fragmentStatus(label.c_str(), cf.status.mappingFragmentStatuses[i], msg, colorOk, colorErr);
		}
		if (fractalBuild.errors.compileError != CL_SUCCESS)
			ImGui::TextColored(colorErr, "fractalBuild.errors.compileError = %d", fractalBuild.errors.compileError);
		if (fractalBuild.errors.kernelError != CL_SUCCESS)
			ImGui::TextColored(colorErr, "fractalBuild.errors.kernelError = %d", fractalBuild.errors.kernelError);
		if (fractalBuild.errors.programError != CL_SUCCESS)
			ImGui::TextColored(colorErr, "fractalBuild.errors.programError = %d", fractalBuild.errors.programError);
		if (fractalBuild.errors.parseError != CL_SUCCESS)
			ImGui::TextColored(colorErr, "Error parsing CL code, no build was attempted. Please see above.");
		static std::istringstream issFractalKernelBuildLog;
		ImGui::Text("Fractal Kernel:");
		if (fractalBuild.errors.compileError != CL_SUCCESS)
		{
			issFractalKernelBuildLog = std::istringstream(fractalBuild.buildLog);
			ImGui::Text("Fractal Kernel Build Log:");
		}
		if (fractalBuild.errors.sum() == 0)
			ImGui::TextColored(colorOk, "Fractal Kernel Build sucessful.");
		for (std::string line; std::getline(issFractalKernelBuildLog, line); )
		{
			ImGui::TextUnformatted(line.c_str());
		}
		ImGui::PopFont();
		focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	}
	ImGui::End();
	ImGui::PopStyleColor(4);
	return focused;
}