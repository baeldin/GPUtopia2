#pragma once

#include <string>

#include "json.hpp"

#include "app_state.h"

using json = nlohmann::ordered_json;

// The .clf format: the whole layer stack.
//
//   { "format": "GPUtopia2 layer stack", "version": 2, "activeLayer": 1,
//     "layers": [ { "name", "visible", "opacity", "blend", "linkedNavigation",
//                   "fractal": { ...one fractal, as older .clf files hold it... } },
//                 ... back to front ] }
//
// Files from before layers were saved hold a single fractal; they read as a
// stack of one layer.
namespace stackFile
{
	json toJson(AppState& app);

	// Read either format. The layers get new history keys; `name` names the
	// layer of a single-fractal file. Throws (json::exception or
	// std::runtime_error) if the JSON is neither.
	StackSnapshot fromJson(const json& j, const std::string& name);

	// Replace the whole stack, add layers on top of it, or start over with
	// one default layer. Carried out at the start of the next frame
	// (applyRequest), and undone as one step.
	void requestReplace(AppState& app, StackSnapshot stack);
	void requestImport(AppState& app, StackSnapshot stack);
	void requestNew(AppState& app);

	// Called by layers::beginFrame() before it binds the active layer.
	void applyRequest(AppState& app);
}
