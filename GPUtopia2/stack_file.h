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
