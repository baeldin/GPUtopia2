#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "app_state.h"

namespace layers
{
	// Which navigation values a layer copies from the layer being navigated.
	enum NavField : unsigned
	{
		Center = 1u,
		Zoom = 2u,
		Angle = 4u
	};

	// One top-level slot in the stack, back-to-front: either an ungrouped
	// FractalLayer or a LayerGroup with its child layers (also back-to-front).
	struct TopLevelItem
	{
		bool isGroup = false;
		int groupIndex = -1; // index into app.groups when isGroup
		int layerIndex = -1; // index into app.layers when !isGroup
		std::vector<int> childLayers; // indices into app.layers when isGroup
	};

	// Canonical back-to-front top-level view of app.layers and app.groups.
	std::vector<TopLevelItem> buildTopLevel(const AppState& app);

	// Find a group by id, or nullptr if none matches.
	LayerGroup* findGroup(AppState& app, uint64_t groupId);
	const LayerGroup* findGroup(const AppState& app, uint64_t groupId);

	// True if the layer is visible and, when in a group, its group is visible too.
	bool isEffectivelyVisible(const AppState& app, const FractalLayer& layer);

	// Layer multi-selection helpers (operate on app.selectedLayerKeys / activeLayer).
	// Select a single fractal layer, clearing any multi-selection and group selection.
	void selectSingleLayer(AppState& app, int layerIndex);
	// Shift+click behavior: toggle `layerIndex` in the multi-layer selection.
	// Keeps at least one layer selected and updates activeLayer when needed.
	void toggleLayerSelection(AppState& app, int layerIndex);
	// True if `layerIndex` is currently highlighted as selected in the Layers window.
	bool isLayerSelected(const AppState& app, int layerIndex);
	// Drop stale/duplicate keys from app.selectedLayerKeys and guarantee that
	// app.layers[app.activeLayer]->historyKey is included when layers exist.
	void sanitizeSelection(AppState& app);
	// Resolve the current frame's selected layer pointers (stack order, non-empty
	// whenever app.layers is non-empty; single {frameLayer} when a group is selected).
	std::vector<FractalLayer*> resolveSelectedLayers(AppState& app);

	// Create the default layer on the first frame, drop layers/groups flagged
	// for removal, clamp the active index and run per-layer startup (imgKernel
	// compilation and the initial CL code generation).
	void beginFrame(AppState& app);

	// Replay the navigation step `source` just made (from its appliedImage to
	// its cf.image) on every other layer with linked navigation, and restart
	// those layers' renders. Returns the layers that moved.
	std::vector<FractalLayer*> propagateNavigation(AppState& app, const FractalLayer& source, unsigned fields);

	// `base`, or `base 2`, `base 3`, ... - whichever no layer/group is called yet.
	std::string uniqueLayerName(const AppState& app, const std::string& base);
	std::string uniqueGroupName(const AppState& app, const std::string& base);

	// Insert a fresh default layer directly above `index`, inheriting only the
	// navigation of the layer it is placed on (and staying in its group if
	// grouped). Returns the new layer's index.
	int addLayer(AppState& app, int index);

	// Insert a fresh default layer at the top of `groupId`, expanding the group
	// and selecting the new layer. Returns the new layer's index (or -1 if
	// `groupId` does not exist).
	int addLayerToGroup(AppState& app, uint64_t groupId);

	// Insert a copy of layer `index` directly above it (staying in its group
	// if grouped). The copy gets its own kernels and buffers; only the fractal
	// definition is shared by value. Returns the new layer's index.
	int duplicateLayer(AppState& app, int index);

	// Flag layer `index` for removal in the next layers::beginFrame(). Does
	// nothing if it is the only layer left.
	void requestRemoveLayer(AppState& app, int index);

	// Move layer `index` one step through its container: within its group if
	// grouped, or across top-level items if ungrouped. delta +1 towards the
	// front, -1 towards the back. Does nothing at the ends.
	void moveLayer(AppState& app, int index, int delta);

	// True if layer `index` has a non-mask target (layer or group) above it
	// in its container (top-level or within its group) that it can mask.
	bool canUseAsMask(const AppState& app, int index);

	// Turn layer `index` into a mask for the item above it (`isMask == true`,
	// requires canUseAsMask), or restore it to a normal layer (`isMask == false`).
	void setLayerMask(AppState& app, int index, bool isMask);

	// Create an empty group directly above the current selection (or above the
	// parent group when a grouped layer is selected), select it, and return its id.
	uint64_t addGroup(AppState& app);

	// Wrap ungrouped layer `layerIndex` into a new group in place. Returns the
	// new group's id (or the layer's existing groupId if already grouped).
	uint64_t wrapLayerInGroup(AppState& app, int layerIndex);

	// Duplicate `groupId` and all of its children directly above it. Selects
	// the new group and returns its id (or 0 if not found).
	uint64_t duplicateGroup(AppState& app, uint64_t groupId);

	// Flag `groupId` and its children for removal on the next beginFrame().
	// Does nothing if removing its children would leave zero fractal layers.
	void requestRemoveGroup(AppState& app, uint64_t groupId);

	// Remove `groupId` while leaving its children in place as ungrouped layers.
	void ungroup(AppState& app, uint64_t groupId);

	// Move group `groupId` one top-level step: delta +1 towards the front,
	// -1 towards the back. Does nothing at the ends.
	void moveGroup(AppState& app, uint64_t groupId, int delta);

	// Remove `layerIndex` from its group and place it directly above that group.
	void removeLayerFromGroup(AppState& app, int layerIndex);

	// For an ungrouped layer `layerIndex`, return the nearest group below it
	// in the stack, or if none is below it, the nearest group above it (0 if
	// no groups exist or the layer is already grouped). Sets `targetIsBelow`
	// when non-null.
	uint64_t findTargetGroupForLayer(const AppState& app, int layerIndex, bool* targetIsBelow = nullptr);

	// Move layer `layerIndex` into `groupId` (at the top/front of the group
	// when `atTop` is true, else at the bottom/back) and expand the group.
	void moveLayerToGroup(AppState& app, int layerIndex, uint64_t groupId, bool atTop = true);

	// Drag-and-drop moves (indices in coordinates of buildTopLevel() BEFORE
	// the moved item is removed).
	// `targetGroupId == 0` places the layer ungrouped at top-level `insertPos`;
	// `targetGroupId != 0` places it inside that group at child index `insertPos`.
	void dropLayer(AppState& app, uint64_t layerKey, uint64_t targetGroupId, int insertPos);
	void dropGroup(AppState& app, uint64_t groupId, int topInsertPos);

	// Insert a layer from a snapshot (e.g. clipboard paste) directly above the
	// selected layer, or at the top of the selected group if a group is selected.
	// Matches the stack's image size, selects the inserted layer, and returns its index.
	int insertLayerSnapshot(AppState& app, const LayerSnapshot& snapshot);

	// Insert a layer group and its child layers from snapshots directly above
	// the current selection (or above the parent group when a grouped layer is
	// selected). Selects the inserted group and returns its id.
	uint64_t insertGroupSnapshot(AppState& app, const GroupSnapshot& groupSnap,
		const std::vector<LayerSnapshot>& childSnaps);

	// The "Layers" window: add/group/duplicate/remove/reorder/rename, select,
	// visibility, navigation link, blend mode, opacity, context menu, drag & drop.
	// Returns true when the window (or a child) is focused.
	bool drawLayerWindow(AppState& app);
}
