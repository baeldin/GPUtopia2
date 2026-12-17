#include "selectFile.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <tinyfiledialogs.h>

std::string suggestedSaveFileName(const std::string& baseName,
    const std::string& defaultExt)
{
    std::string sanitized;
    sanitized.reserve(baseName.size());
    for (const char c : baseName)
    {
        if (c == '\'' || c == '"' || c == '`' || c == '\r' || c == '\n')
            continue;
        sanitized.push_back(c);
    }
    if (sanitized.empty())
        sanitized = "Untitled";
    if (defaultExt.empty())
        return sanitized;

    const std::string dotExt = "." + defaultExt;
    if (sanitized.size() >= dotExt.size())
    {
        std::string tail = sanitized.substr(sanitized.size() - dotExt.size());
        std::string lowerDotExt = dotExt;
        std::transform(tail.begin(), tail.end(), tail.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        std::transform(lowerDotExt.begin(), lowerDotExt.end(), lowerDotExt.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (tail == lowerDotExt)
            return sanitized;
    }
    return sanitized + dotExt;
}

void openFileDialog(std::string& fileName,
    bool& success,
    const std::string& defaultExt,
    const std::string& filterDescription,
    const std::string& defaultPath)
{
    success = false;
    std::string pattern = "*." + defaultExt;
    const char* filterPatterns[] = { pattern.c_str() };
    const char* result = tinyfd_openFileDialog(
        "Open File",
        defaultPath.c_str(),
        1,
        filterPatterns,
        filterDescription.c_str(),
        0   // single select
    );
    if (result) {
        fileName = result;
        success = true;
    }
}

void saveFileDialog(std::string& fileName,
    bool& success,
    const std::string& defaultExt,
    const std::string& filterDescription,
    const std::string& defaultName,
    const std::string& defaultDir)
{
    success = false;
    std::string pattern = "*." + defaultExt;
    const char* filterPatterns[] = { pattern.c_str() };
    std::string defaultFile = suggestedSaveFileName(defaultName, defaultExt);
    if (!defaultDir.empty())
        defaultFile = (std::filesystem::path(defaultDir) / defaultFile).string();
    const char* result = tinyfd_saveFileDialog(
        "Save File",
        defaultFile.c_str(),
        1,
        filterPatterns,
        filterDescription.c_str()
    );
    if (result) {
        fileName = result;
        success = true;
    }
}

void showErrorMessage(const std::string& title, const std::string& message)
{
    // tinyfiledialogs rejects quotes in the text it hands to the system dialog
    std::string text = message;
    for (char& c : text)
        if (c == '\'' || c == '"') c = '`';
    tinyfd_messageBox(title.c_str(), text.c_str(), "ok", "error", 1);
}
