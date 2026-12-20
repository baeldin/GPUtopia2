#include "fileOperations.h"
#include "element_browser.h"
#include "history.h"
#include "selectFile.h"

#include <algorithm>
#include <cctype>

std::string getFileFromPath(const std::string& fullPath) {
	std::filesystem::path p(fullPath);
	std::string ext = p.extension().string();
	std::transform(ext.begin(), ext.end(), ext.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	std::string name = (ext == ".clf") ? p.stem().string() : p.filename().string();
	return name.empty() ? std::string("Untitled") : name;
}

void setFractalName(AppState& app, const std::string& name)
{
	const std::string effective = name.empty() ? std::string("Untitled") : name;
	std::string previous = "Untitled";
	if (app.frameLayer != nullptr)
		previous = app.frameLayer->cf.name;
	else if (app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()))
		previous = app.layers[app.activeLayer]->cf.name;
	else if (!app.layers.empty())
		previous = app.layers[0]->cf.name;

	for (auto& lp : app.layers)
		lp->cf.name = effective;

	// Keep the current document's undo/redo history aligned with the saved name
	// so undoing a prior edit does not revert a saved file back to "Untitled",
	// while still letting undo across an earlier Open/New restore that file's name.
	auto& steps = app.history.steps;
	const int idx = app.history.index;
	if (idx >= 0 && idx < static_cast<int>(steps.size()) && steps[idx].fractalName == previous)
	{
		for (int i = idx; i >= 0 && steps[i].fractalName == previous; --i)
			steps[i].fractalName = effective;
		for (int i = idx + 1; i < static_cast<int>(steps.size()) && steps[i].fractalName == previous; ++i)
			steps[i].fractalName = effective;
	}
	app.viewportNeedsRefresh = true;
}

bool saveCLFToPath(AppState& app, const std::string& path)
{
	std::ofstream outFile(path);
	outFile << stackFile::toJson(app).dump(4);
	outFile.flush();
	if (!outFile)
		return false;
	setFractalName(app, getFileFromPath(path));
	markHistorySaved(app);
	return true;
}

namespace
{
	// Ask for a .clf and read it as either a single layer stack or a multi-entry
	// parameter collection; returns false if cancelled or unreadable.
	bool readCLFFile(std::string& outPath, stackFile::ParameterFileResult& outResult, const char* what)
	{
		bool success = false;
		openFileDialog(outPath, success, "clf", "GPUtopia Fractals (*.clf)");
		if (!success)
			return false;
		try {
			outResult = stackFile::loadParameterFile(outPath);
		}
		catch (const std::exception& e) {
			showErrorMessage(what, "Could not read " + outPath + ":\n" + e.what());
			return false;
		}
		return true;
	}
}

void newCLF(AppState& app)
{
	stackFile::requestNew(app);
}

void openCLF(AppState& app)
{
	std::string path;
	stackFile::ParameterFileResult res;
	if (!readCLFFile(path, res, "Open fractal"))
		return;
	if (res.isCollection && res.entries.size() > 1)
	{
		elementBrowser::openOnFile(app, BrowserCategory::Parameters, path,
			BrowserMappingAction::Add, BrowserParameterAction::Open);
	}
	else if (!res.entries.empty())
	{
		stackFile::requestReplace(app, std::move(res.entries[0].stack), true);
	}
}

bool openCLFToStack(StackSnapshot& outStack)
{
	std::string path;
	stackFile::ParameterFileResult res;
	if (!readCLFFile(path, res, "Open fractal in new window"))
		return false;
	if (res.entries.empty())
		return false;
	outStack = std::move(res.entries[0].stack);
	return true;
}

void importCLF(AppState& app)
{
	std::string path;
	stackFile::ParameterFileResult res;
	if (!readCLFFile(path, res, "Import as layer"))
		return;
	if (res.isCollection && res.entries.size() > 1)
	{
		elementBrowser::openOnFile(app, BrowserCategory::Parameters, path,
			BrowserMappingAction::Add, BrowserParameterAction::ImportAsLayer);
	}
	else if (!res.entries.empty())
	{
		stackFile::requestImport(app, std::move(res.entries[0].stack));
	}
}

bool saveCLF(AppState& app)
{
	std::string currentName = "Untitled";
	if (app.frameLayer != nullptr)
		currentName = app.frameLayer->cf.name;
	else if (app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()))
		currentName = app.layers[app.activeLayer]->cf.name;
	else if (!app.layers.empty())
		currentName = app.layers[0]->cf.name;

	bool success = false;
	std::string path;
	saveFileDialog(path, success, "clf", "GPUtopia Fractals (*.clf)", currentName);
	if (!success)
		return false;
	if (!saveCLFToPath(app, path))
	{
		showErrorMessage("Save fractal", "Could not write " + path);
		return false;
	}
	return true;
}

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

void savePNG(const std::vector<uint8_t>& rgba, const clSize& size, const std::string& defaultName)
{
	const size_t pixels = static_cast<size_t>(size.x) * size.y;
	if (rgba.size() != 4 * pixels)
		return; // nothing composited yet
	bool success = false;
	std::string fileName;
	saveFileDialog(fileName, success, "png", "Portable Network Graphics (*.png)", defaultName);
	if (success)
	{
		std::vector<uint8_t> rgb(3 * pixels);
		for (size_t i = 0; i < pixels; i++)
		{
			rgb[3 * i] = rgba[4 * i];
			rgb[3 * i + 1] = rgba[4 * i + 1];
			rgb[3 * i + 2] = rgba[4 * i + 2];
		}
		stbi_write_png(fileName.c_str(), size.x, size.y, 3, rgb.data(), size.x * 3);
	}
}
