#pragma once

#include <string>

void openFileDialog(std::string& fileName,
    bool& success,
    const std::string& defaultExt = "clf",
    const std::string& filterDescription = "GPUtopia Fractal (*.clf)",
    const std::string& defaultPath = "");

// A modal error message box, for failures the user caused and should hear about
// (a file or clipboard that is not a fractal, ...).
void showErrorMessage(const std::string& title, const std::string& message);

void saveFileDialog(std::string& fileName,
    bool& success,
    const std::string& defaultExt = "clf",
    const std::string& filterDescription = "GPUtopia Fractal (*.clf)");
