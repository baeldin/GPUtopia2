#pragma once

#include <string>

#include "json.hpp"

#include "app_state.h"

using json = nlohmann::ordered_json;

// The .clf format: the whole layer stack.
//
//   { "format": "GPUtopia2 layer stack", "version": 3, "activeLayer": 1,
//     "layers": [
//       { "name", "visible", "opacity", "blend", "linkedNavigation",
//         "fractal": { ...one fractal, as older .clf files hold it... } },
//       { "type": "group", "name", "visible", "opacity", "blend", "expanded",
//         "layers": [ ...child layers back to front... ] },
//       ... back to front ] }
//
// Version 2 files (without groups) and older single-fractal files are both
// still read cleanly.
namespace stackFile
{
	// Serialize / deserialize individual layers and layer groups in the same
	// schema used inside .clf stack files (shared with clipboard copy/paste).
	json layerToJson(FractalLayer& L);
	LayerSnapshot layerFromJson(const json& l, const std::string& fallbackName, uint64_t groupId = 0);
	json groupToJson(AppState& app, uint64_t groupId);
	void groupFromJson(const json& g, GroupSnapshot& outGroup, std::vector<LayerSnapshot>& outChildren);

	json toJson(AppState& app);

	// Read either format. The layers get new history keys; `name` names the
	// layer of a single-fractal file. Throws (json::exception or
	// std::runtime_error) if the JSON is neither.
	StackSnapshot fromJson(const json& j, const std::string& name);

	// One named fractal stack inside a .clf parameter file (either a single-fractal
	// .clf or a multi-entry "GPUtopia2 parameter collection" .clf).
	struct ParameterEntry
	{
		std::string name;
		StackSnapshot stack;
	};

	struct ParameterFileResult
	{
		bool isCollection = false;
		std::vector<ParameterEntry> entries;
		std::vector<std::string> warnings;
	};

	// True when `j` is a multi-entry "GPUtopia2 parameter collection" document.
	bool isCollectionJson(const json& j);

	// Parse either a single-fractal/layer-stack .clf or a multi-entry parameter
	// collection .clf. Malformed entries inside a collection are skipped with
	// warnings; throws if the document cannot be read or yields zero valid entries.
	ParameterFileResult loadParameterFileJson(const json& j, const std::string& fallbackName);
	ParameterFileResult loadParameterFile(const std::string& path);

	// Build a single collection entry JSON object for the current stack.
	json toCollectionEntryJson(AppState& app, const std::string& entryName);

	// Create a new multi-entry collection .clf file containing the current stack
	// as its first entry.
	bool saveCollectionToPath(AppState& app, const std::string& path, const std::string& entryName,
		std::string* outError = nullptr);

	// Append the current stack (under `entryName`) to `path`.
	// - If `path` is an existing collection .clf, appends the entry.
	// - If `path` is an existing single-fractal .clf, upgrades it to a collection
	//   preserving its existing fractal as the first entry.
	// - If `path` does not exist yet, creates a new collection .clf.
	bool appendToParameterFile(AppState& app, const std::string& path, const std::string& entryName,
		std::string* outError = nullptr);

	// Replace the whole stack, add layers on top of it, or start over with
	// one default layer. Carried out at the start of the next frame
	// (applyRequest), and undone as one step.
	// Pass markClean = true when replacing from a saved file on disk (Open),
	// and false when replacing with unsaved content (e.g. clipboard paste).
	void requestReplace(AppState& app, StackSnapshot stack, bool markClean = false);
	void requestImport(AppState& app, StackSnapshot stack);
	void requestNew(AppState& app);

	// Called by layers::beginFrame() before it binds the active layer.
	void applyRequest(AppState& app);

	// Load `path` (default: "default.clf" in the working directory) into `app`
	// as the initial startup stack named "Untitled", recording step 0.
	// Returns false if missing or unreadable so callers can fall back to a
	// fresh default FractalLayer.
	bool loadStartupFile(AppState& app, const std::string& path = "default.clf");
}
