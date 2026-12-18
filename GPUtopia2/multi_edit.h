#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"

#include "cl_fractal.h"
#include "color.h"
#include "fractal_layer.h"

namespace multiEdit
{
	// --- Pure comparison, aggregation and parsing helpers (unit-testable) ---

	// Compare two fragment file paths, treating canonical/equivalent paths
	// (e.g. relative "clFragments/..." vs absolute from openFileDialog) as equal.
	bool sameFragmentFile(const std::string& a, const std::string& b);

	// Compare two (fragmentFile, fragmentEntry) pairs.
	bool sameFragmentRef(const std::string& fileA, const std::string& entryA,
		const std::string& fileB, const std::string& entryB);

	// True if all layers have the exact same mapping sequence (same count and
	// matching fragment files and entries at every slot in order).
	bool allSameMappingSequence(const std::vector<FractalLayer*>& layers);

	// Return the shared value across `layers` if every layer agrees, else nullopt.
	template <typename Getter>
	auto sharedValue(const std::vector<FractalLayer*>& layers, Getter&& getter)
		-> std::optional<std::decay_t<decltype(getter(*layers.front()))>>
	{
		using T = std::decay_t<decltype(getter(*layers.front()))>;
		if (layers.empty())
			return std::nullopt;
		const T first = getter(*layers[0]);
		for (size_t i = 1; i < layers.size(); ++i)
		{
			if (!(getter(*layers[i]) == first))
				return std::nullopt;
		}
		return first;
	}

	template <typename Getter>
	bool allSameFragment(const std::vector<FractalLayer*>& layers, Getter&& getter)
	{
		if (layers.size() <= 1)
			return true;
		const std::string& first = getter(*layers[0]);
		for (size_t i = 1; i < layers.size(); ++i)
		{
			if (!sameFragmentFile(first, getter(*layers[i])))
				return false;
		}
		return true;
	}

	template <typename FileGetter, typename EntryGetter>
	bool allSameFragmentRef(const std::vector<FractalLayer*>& layers, FileGetter&& fileGetter, EntryGetter&& entryGetter)
	{
		if (layers.size() <= 1)
			return true;
		const std::string& firstFile = fileGetter(*layers[0]);
		const std::string& firstEntry = entryGetter(*layers[0]);
		for (size_t i = 1; i < layers.size(); ++i)
		{
			if (!sameFragmentRef(firstFile, firstEntry, fileGetter(*layers[i]), entryGetter(*layers[i])))
				return false;
		}
		return true;
	}

	void markChangedAll(const std::vector<FractalLayer*>& layers, unsigned changes);
	void markHistoryDirtyAll(const std::vector<FractalLayer*>& layers);

	// Cancel any active ImGui widget edit (including Drag/Slider TempInputText
	// and the mixed-value numeric text buffer) so programmatic resets display
	// immediately without stale text remaining active.
	void clearActiveEdit();

	// Strict numeric parsers for empty/mixed input boxes. Return false on empty
	// input, trailing non-whitespace characters, NaN/Inf, or int overflow.
	bool parseIntText(const char* text, int& out);
	bool parseFloatText(const char* text, float& out);
	bool parseDoubleText(const char* text, double& out);

	// --- ImGui multi-edit widgets -------------------------------------------
	// When `shared` holds a value, these render the standard ImGui widget.
	// When `shared` is empty (selected layers differ), values are left empty /
	// indeterminate; committing a new value writes it to `outValue` and returns true.

	void drawMultiEditBanner(size_t selectedCount);

	bool checkbox(const char* label, const std::optional<bool>& shared, bool& outValue);

	bool combo(const char* label, const std::optional<int>& shared,
		const char* const* items, int itemCount, int& outValue);

	bool inputInt(const char* label, const std::optional<int>& shared, int& outValue,
		int step = 1, int stepFast = 100);

	bool inputFloat(const char* label, const std::optional<float>& shared, float& outValue,
		float step = 0.0f, float stepFast = 0.0f, const char* format = "%.3f");

	bool inputDouble(const char* label, const std::optional<double>& shared, double& outValue,
		double step = 0.0, double stepFast = 0.0, const char* format = "%.6f");

	bool dragInt(const char* label, const std::optional<int>& shared, int& outValue,
		float vSpeed = 1.0f, int vMin = 0, int vMax = 0);

	bool dragFloat(const char* label, const std::optional<float>& shared, float& outValue,
		float vSpeed = 1.0f, float vMin = 0.0f, float vMax = 0.0f, const char* format = "%.3f");

	bool sliderInt(const char* label, const std::optional<int>& shared, int& outValue,
		int vMin, int vMax);

	bool sliderFloat(const char* label, const std::optional<float>& shared, float& outValue,
		float vMin, float vMax, const char* format = "%.3f");

	bool sliderDouble(const char* label, const std::optional<double>& shared, double& outValue,
		double vMin, double vMax, const char* format = "%.6f");

	// ColorEdit4 wrapper that shows a neutral empty swatch + ColorPicker popup when
	// colors differ across selected layers, keeping the popup open smoothly while picking.
	bool colorEdit4(const char* label, const std::optional<color>& shared, color& outValue,
		ImGuiColorEditFlags flags, const char* popupId);
}
