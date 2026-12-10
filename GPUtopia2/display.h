#pragma once

#include <functional>

#include "frame_pacer.h"
#include "imgui.h"

struct AppState;

// The application's per-frame entry point, called once per frame from main().
// The frame is assembled from the units in app_menu.h, layer_manager.h,
// layer_scheduler.h, layer_sync.h, compositor.h and viewport_input.h; the
// application state itself lives in app_state.h.
namespace mainView
{
	// Register (or clear with an empty function) a thread-safe callback invoked
	// by GpuWorker whenever a background GPU job finishes, so an event-driven
	// main loop wakes immediately.
	void setGpuWakeCallback(std::function<void()> cb);

	// Decide whether `app` may close immediately. Returns true if there are no
	// unsaved changes (marking `app.exitRequested`), or false after opening
	// the unsaved-changes confirmation prompt (`app.closePromptOpen`).
	bool requestAppClose(AppState& app);

	// Entry points for main(): requestClose() handles an OS window-close event
	// for the live AppState; shouldExit() becomes true once the user confirms
	// Discard or completes Save from the close prompt.
	bool requestClose();
	bool shouldExit();

	FrameRefreshHint mainViewPort(ImFont* font_mono);
};
