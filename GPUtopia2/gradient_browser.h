#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glad/glad.h>

#include "gradient.h"
#include "gradient_ugr.h"

struct AppState;

// Persistent state for the Ultra Fractal (.ugr) gradient import preview browser.
// Lives in AppState so both the Gradient panel and the File menu can open it.
struct GradientBrowserState
{
	static constexpr int kStripWidth = 256;
	static constexpr int kRowsPerAtlas = 2048;

	bool open = false;
	bool focusWindow = false;
	bool scrollToSelected = false;

	std::string filePath;
	std::string lastDirectory;
	std::vector<ugr::UgrGradientEntry> entries;
	std::vector<std::string> warnings;

	char filterBuf[128] = {};
	std::string appliedFilter;
	std::vector<int> filteredIndices;
	bool filterDirty = true;

	// Index into `entries` (-1 if none).
	int selectedEntry = -1;

	// Live preview & undo-safe cancellation state.
	bool livePreview = true;
	bool previewApplied = false;
	uint64_t backupLayerId = 0;
	Gradient backupGradient;
	Gradient lastPreviewedGradient;

	// Packed 2D RGBA8 preview strip atlases (kStripWidth x rows each) and
	// 2x2 repeating alpha checkerboard texture.
	std::vector<GLuint> atlasTextures;
	std::vector<int> atlasRowCounts;
	GLuint checkerTex = 0;
	bool texturesDirty = false;
};

namespace gradientBrowser
{
	// Open a native file dialog to import gradient(s) from a .ugr file.
	// Single-gradient files apply immediately (unless the browser is already open
	// or `alwaysShowBrowser` is true); multi-gradient files open the preview browser.
	void openImportDialog(AppState& app, bool alwaysShowBrowser = false);

	// Open a native save dialog to export the active layer's gradient as a .ugr file.
	bool exportGradientDialog(AppState& app);

	// Open a native file dialog to append the active layer's gradient to an existing .ugr file.
	bool appendGradientDialog(AppState& app);

	// Load a parsed UGR result into the active layer / browser state (also callable from tests).
	// Returns true if valid gradients were loaded.
	bool loadParsedResult(AppState& app,
		const std::string& filePath,
		ugr::UgrParseResult result,
		bool alwaysShowBrowser = false,
		bool showErrors = true);

	// Headless-testable state transitions for the browser:
	void rebuildFilter(GradientBrowserState& browser);
	void selectEntry(AppState& app, int entryIndex);
	void setLivePreview(AppState& app, bool enabled);
	bool applySelection(AppState& app);
	void cancelAndClose(AppState& app);

	// Draw the non-blocking "Import Gradient" preview browser window when open.
	// Returns true when the window (or a child) currently has focus.
	bool drawBrowserWindow(AppState& app);

	// Release OpenGL textures owned by the browser (safe to call even if none exist).
	void releaseTextures(GradientBrowserState& browser);
}
