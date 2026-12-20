#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "app_state.h"

namespace menu
{
	struct OpenWindowEntry
	{
		uint64_t documentId = 0;
		std::string title;
		bool active = false;
		bool unsaved = false;
	};

	struct WorkspaceHooks
	{
		std::function<void()> newWindow;
		std::function<void()> openInNewWindow;
		std::function<void()> closeActiveWindow;
		std::function<void(uint64_t)> focusWindow;
		std::vector<OpenWindowEntry> openWindows;
		bool canCloseActiveWindow = false;
	};

	// File / Edit / Fractal / Window menus. Acts on the active document.
	void drawMainMenuBar(AppState& app, const WorkspaceHooks* workspace = nullptr);
}
