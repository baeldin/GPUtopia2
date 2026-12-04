#pragma once

#include <cstdint>
#include <string>
#include <vector>

bool CopyStringToClipboard(const std::string& text);
std::string ReadStringFromClipboard();

// Encode an 8-bit RGBA image (rows top-to-bottom) and place it on the system
// clipboard as an image (image/png + image/bmp on X11, PNG + CF_DIB on Windows,
// or via wl-copy on Wayland). Returns true on success.
bool CopyImageToClipboard(const std::vector<uint8_t>& rgba, int width, int height);

// Pure image-encoding helpers (exposed for unit testing).
std::vector<uint8_t> encodeRgbaToPng(const std::vector<uint8_t>& rgba, int width, int height);
std::vector<uint8_t> encodeRgbaToDib(const std::vector<uint8_t>& rgba, int width, int height);
std::vector<uint8_t> encodeRgbaToBmp(const std::vector<uint8_t>& rgba, int width, int height);
