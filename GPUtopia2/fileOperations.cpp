#include "fileOperations.h"
#include "selectFile.h"



std::string getFileFromPath(std::string& fullPath) {
	std::filesystem::path p(fullPath);
	if (p.extension() == ".clf")
		return p.stem().string(); // filename without extension
	return p.filename().string(); // return full filename if not .clf}
}

void newCLF(FractalLayer& L)
{
	L.cf = clFractal();
	L.cf.image.size.x = 1280;
	L.cf.image.size.y = 720;
	// Fragments: start from the default fragments' default parameters
	L.markChanged(Change::Fragments | Change::Render | Change::Navigation | Change::Size | Change::Tonemap);
}

void openCLF(FractalLayer& L)
{
	std::string path;
	bool success = false;

	openFileDialog(path, success, "clf", "GPUtopia Fractals (*.clf)");
	if (success)
	{
		std::ifstream inFile(path);
		std::stringstream strStream;
		strStream << inFile.rdbuf();
		clFractal cf_in;
		try {
			cf_in = clFractal(json::parse(strStream.str()).get<clFractalContainer>());
		}
		catch (const json::exception& e) {
			showErrorMessage("Open fractal", "Could not read " + path + ":\n" + e.what());
			return;
		}
		cf_in.name = getFileFromPath(path);
		L.cf = cf_in;
		L.cf.gradient.isNew = true;
		L.markChanged(Change::Replaced);
	}
}

void saveCLF(clFractal& cf)
{
	bool success = false;
	std::string path;
	saveFileDialog(path, success, "clf", "GPUtopia Fractals (*.clf)");
	if (success)
	{
		json json = cf.toExport();
		std::ofstream outFile(path);
		outFile << json.dump(4);
		outFile.close();
		cf.name = getFileFromPath(path);
	}
}

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

void savePNG(const std::vector<color>& image_data, const clSize& size)
{
	bool success = false;
	std::string fileName;
	saveFileDialog(fileName, success, "png", "Portable Network Graphics (*.png)");
	if (success)
	{
		std::vector<uint8_t> image_sRGB(3 * size.x * size.y);
		float fMax = 0.f;
		uint32_t iMax = 0;
		for (unsigned int i = 0; i < 3 * size.x * size.y; i += 3) {
			color col = image_data[i / 3];
			image_sRGB[i] = uint8_t(col.r * 255);
			image_sRGB[i + 1] = uint8_t(col.g * 255);
			image_sRGB[i + 2] = uint8_t(col.b * 255);
			if (col.r > fMax) fMax = col.r;
			if (col.g > fMax) fMax = col.g;
			if (col.b > fMax) fMax = col.b;
			if (image_sRGB[i] > iMax) iMax = image_sRGB[i];
			if (image_sRGB[i + 1] > iMax) iMax = image_sRGB[i + 1];
			if (image_sRGB[i + 2] > iMax) iMax = image_sRGB[i + 2];
		}
		stbi_write_png((char*)fileName.c_str(), size.x, size.y, 3, &image_sRGB[0], size.x * 3);
	}
}
