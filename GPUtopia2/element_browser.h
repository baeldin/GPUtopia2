#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glad/glad.h>

#include "cl_fractal.h"
#include "color.h"
#include "fragment_parser.h"
#include "gpu_worker.h"

struct AppState;
struct StackSnapshot;
struct LayerSnapshot;
struct GroupSnapshot;

enum class BrowserCategory : int
{
	Formula = 0,
	OutsideColoring = 1,
	InsideColoring = 2,
	Mapping = 3,
	Parameters = 4,
	Count
};

enum class BrowserMappingAction : int
{
	Add = 0,
	Replace = 1
};

enum class BrowserParameterAction : int
{
	Open = 0,
	ImportAsLayer = 1
};

enum class BrowserViewMode : int
{
	List = 0,
	Thumbnails = 1
};

struct BrowserFileItem
{
	std::string name;
	std::string fullPath;
	bool isDirectory = false;
	bool isMultiEntry = false;
	int entryCount = 0;
	int compatibleCount = 0;
	bool hasError = false;
	std::vector<std::string> entryNames; // for cross-file filter matching
};

struct BrowserEntryItem
{
	std::string name;          // display name (block name or file stem / parameter entry name)
	std::string filePath;      // source file for this entry (same across entries when viewing a multi-entry file, per-file when listing single-entry files)
	std::string fragmentEntry; // empty for plain single-entry .cl files; exact block name for multi-entry .cl
	fragment::DetectedKind detectedKind = fragment::DetectedKind::Unknown;
	bool compatible = true;
	int layerCount = 1;
	// Populated for BrowserCategory::Parameters entries.
	std::shared_ptr<StackSnapshot> parameterStack;
};

struct BrowserCategoryView
{
	bool initialized = false;
	std::string currentDir;
	char dirBuf[512] = {};
	char filterBuf[128] = {};
	bool showAllKinds = false;
	bool dirDirty = true;

	std::vector<BrowserFileItem> files;
	// Path of the selected multi-entry file when viewing its entries,
	// or empty when displaying all single-entry files in `currentDir`.
	std::string selectedMultiFilePath;
	// Path of the currently selected file (either `selectedMultiFilePath` or the
	// file of the currently selected single-entry item).
	std::string selectedFilePath;

	std::vector<BrowserEntryItem> entries;
	std::vector<std::string> entryWarnings;
	std::string entryError;
	int selectedEntryIndex = -1;

	bool scrollToSelectedFile = false;
	bool scrollToSelectedEntry = false;
};

struct BrowserPreviewLayerPlan
{
	std::shared_ptr<const clFractal> cf;
	std::string specFlags;
	uint32_t currentSamples = 0;
	uint32_t targetSamples = 1;
	uint32_t nextUpdateSample = 1;
	std::vector<HalfColor> imageHalf;
	// Original layer index in the StackSnapshot (for multi-layer compositing).
	int stackLayerIndex = 0;
};

struct BrowserThumbnailEntry
{
	std::string key;
	clSize size = { 0, 0 };
	std::vector<uint8_t> rgba8;
	bool hasImage = false;
	bool textureDirty = false;
	bool hasError = false;
	std::string errorMessage;
	GLuint texture = 0;
	int texW = 0;
	int texH = 0;
	uint64_t lastUsedSeq = 0;
};

// Persistent UI and GPU-preview state for the multi-formula / parameter browser.
// Lives in AppState.
struct ElementBrowserState
{
	static constexpr int kThumbMaxSide = 224;
	static constexpr size_t kMaxThumbnailCache = 96;

	enum class PreviewPhase
	{
		Idle,
		NeedImgKernel,
		Compiling,
		Rendering
	};

	bool open = false;
	bool focusWindow = false;
	bool keepOpenAfterApply = true;
	BrowserViewMode viewMode = BrowserViewMode::Thumbnails;
	float thumbnailCardWidth = 176.f;

	BrowserCategory category = BrowserCategory::Formula;
	BrowserMappingAction mappingAction = BrowserMappingAction::Add;
	BrowserParameterAction parameterAction = BrowserParameterAction::Open;
	BrowserCategoryView views[static_cast<int>(BrowserCategory::Count)];

	// Per-frame UI hints used by `stepPreview` to prioritize which thumbnail to render next.
	int hoveredEntryIndex = -1;
	std::vector<int> visibleEntryIndices;
	std::vector<int> allFilteredEntryIndices;

	// Parameter collection save/append modal popup state.
	bool collectionModalOpen = false;
	bool collectionModalAppend = true; // true = Append to Parameter File, false = Save to Collection
	char collectionEntryNameBuf[256] = {};

	// Dedicated GPU preview state (isolated on its own previewLayerId).
	uint64_t previewLayerId = 0;
	bool imgKernelRequested = false;
	bool imgKernelReady = false;
	bool hasReleasedGpu = true;
	std::shared_ptr<std::atomic<uint64_t>> generation = std::make_shared<std::atomic<uint64_t>>(0);
	uint64_t compileSeq = 0;
	int jobsInFlight = 0;
	uint64_t refreshEpoch = 0;

	// Currently compiled kernel signature on `previewLayerId`.
	std::string compiledCode;
	std::string compiledSpecFlags;
	bool compiledUseDouble = false;

	// Active thumbnail job state (at most one thumbnail compiling/rendering at a time).
	PreviewPhase phase = PreviewPhase::Idle;
	std::string activeRenderKey;
	clSize activeRenderSize = { 0, 0 };
	std::vector<BrowserPreviewLayerPlan> layerPlans;
	std::shared_ptr<StackSnapshot> previewStack;
	int currentPlanIndex = 0;

	// Per-thumbnail LRU cache (RGBA8 + lazily uploaded GL textures).
	std::unordered_map<std::string, BrowserThumbnailEntry> thumbnails;
	std::vector<GLuint> texturesToDelete;
	uint64_t lruCounter = 0;
	bool anyTextureDirty = false;
	bool hasPendingThumbnails = false;
};

namespace elementBrowser
{
	// --- Pure helpers (unit-testable without GPU / ImGui) ------------------

	const char* categoryLabel(BrowserCategory cat);
	fragment::Kind categoryToFragmentKind(BrowserCategory cat);
	std::string defaultDirectoryForCategory(BrowserCategory cat);

	// Substitute one element (formula, inside coloring, outside coloring, or mapping)
	// into a copy of `base` while preserving all other fragments, parameters, location,
	// gradient, and render settings. Calls `makeCLCode(NEW_FILES)`.
	bool buildSubstitutedPreviewFractal(const clFractal& base,
		BrowserCategory category,
		const std::string& filePath,
		const std::string& fragmentEntry,
		BrowserMappingAction mappingAction,
		int mappingSlotIndex,
		clFractal& out,
		std::string* outError = nullptr);

	// Composite rendered layer HalfColor buffers for a StackSnapshot on the CPU
	// using the same linear-light blend modes, groups, and masks as compositor.cpp,
	// returning sRGB-encoded RGBA8 pixels (rows top-to-bottom).
	std::vector<uint8_t> compositePreviewStackToRgba8(const StackSnapshot& stack,
		const std::vector<BrowserPreviewLayerPlan>& plans,
		const clSize& size);

	// Convert a single HalfColor linear-light image to sRGB-encoded RGBA8.
	std::vector<uint8_t> halfImageToSrgbRgba8(const std::vector<HalfColor>& src);

	// Scan a directory for a given category and populate `view.files`.
	void scanDirectory(BrowserCategory cat, BrowserCategoryView& view);

	// Populate `view.entries` with all single-entry files from `view.files`
	// (clearing `selectedMultiFilePath`). Optionally selects `preferredFilePath`.
	void populateSingleEntryFiles(BrowserCategory cat, BrowserCategoryView& view,
		const std::string& preferredFilePath = "");

	// Select a file:
	// - If `filePath` is a multi-entry file, switches the right pane to its entries
	//   and selects `preferredEntry` (or the first compatible entry).
	// - If `filePath` is a single-entry file, shows all single-entry files in the
	//   current directory (if scanned; otherwise just `filePath`) with `filePath` selected.
	bool selectFile(BrowserCategory cat, BrowserCategoryView& view, const std::string& filePath,
		const std::string& preferredEntry = "");

	// Apply the currently selected browser entry to the current window / selected layer(s).
	bool applySelection(AppState& app);

	// --- High-level UI entry points ----------------------------------------

	// Open and focus the Browser window on `cat` (preserving its remembered folder).
	void open(AppState& app, BrowserCategory cat,
		BrowserMappingAction mappingAction = BrowserMappingAction::Add,
		BrowserParameterAction paramAction = BrowserParameterAction::Open);

	// Open the Browser directly on a specific file (e.g. when a native file dialog
	// selects a multi-entry .cl or .clf file).
	void openOnFile(AppState& app, BrowserCategory cat, const std::string& filePath,
		BrowserMappingAction mappingAction = BrowserMappingAction::Add,
		BrowserParameterAction paramAction = BrowserParameterAction::Open);

	// Close the Browser and release preview GPU resources.
	void close(AppState& app);

	// Open the entry-name modal for File -> Append to Parameter File... or Save to Collection...
	void openAppendParameterModal(AppState& app);
	void openSaveCollectionModal(AppState& app);

	// Draw the Browser window (and any collection save modal).
	// Returns true when the Browser window currently has focus.
	bool drawBrowserWindow(AppState& app);

	// GPU lifecycle hooks (called from layer_scheduler.cpp).
	void applyGpuResult(AppState& app, GpuResult& r);
	void stepPreview(AppState& app);

	// Release all OpenGL textures owned by the browser.
	void releaseTextures(ElementBrowserState& browser);
}
