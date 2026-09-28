#include "fileOperations.h"
#include "selectFile.h"



std::string getFileFromPath(std::string& fullPath) {
	std::filesystem::path p(fullPath);
	if (p.extension() == ".clf")
		return p.stem().string(); // filename without extension
	return p.filename().string(); // return full filename if not .clf}
}

namespace
{
	// Ask for a .clf and read it as a layer stack; false if cancelled or
	// unreadable (the user has been told why).
	bool readCLF(StackSnapshot& stack, const char* what)
	{
		std::string path;
		bool success = false;
		openFileDialog(path, success, "clf", "GPUtopia Fractals (*.clf)");
		if (!success)
			return false;
		std::ifstream inFile(path);
		std::stringstream strStream;
		strStream << inFile.rdbuf();
		try {
			stack = stackFile::fromJson(json::parse(strStream.str()), getFileFromPath(path));
		}
		catch (const std::exception& e) {
			showErrorMessage(what, "Could not read " + path + ":\n" + e.what());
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
	StackSnapshot stack;
	if (readCLF(stack, "Open fractal"))
		stackFile::requestReplace(app, std::move(stack));
}

void importCLF(AppState& app)
{
	StackSnapshot stack;
	if (readCLF(stack, "Import as layer"))
		stackFile::requestImport(app, std::move(stack));
}

void saveCLF(AppState& app)
{
	bool success = false;
	std::string path;
	saveFileDialog(path, success, "clf", "GPUtopia Fractals (*.clf)");
	if (success)
	{
		std::ofstream outFile(path);
		outFile << stackFile::toJson(app).dump(4);
		if (!outFile)
			showErrorMessage("Save fractal", "Could not write " + path);
	}
}

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

void savePNG(const std::vector<uint8_t>& rgba, const clSize& size)
{
	const size_t pixels = static_cast<size_t>(size.x) * size.y;
	if (rgba.size() != 4 * pixels)
		return; // nothing composited yet
	bool success = false;
	std::string fileName;
	saveFileDialog(fileName, success, "png", "Portable Network Graphics (*.png)");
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
