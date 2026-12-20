#include "layer_manager.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

#include "clipboard_ops.h"
#include "history.h"
#include "layer_scheduler.h"
#include "layer_sync.h"
#include "stack_file.h"
#include "log.h"

namespace layers
{
	namespace
	{
		// Rewrite app.layers and app.groups from a canonical TopLevelItem list,
		// keeping every layer's groupId, every group's insertPos, activeLayer
		// and selectedGroupId consistent.
		void applyTopLevel(AppState& app, const std::vector<TopLevelItem>& items)
		{
			uint64_t activeKey = 0;
			if (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size())
				activeKey = app.layers[app.activeLayer]->historyKey;

			std::vector<std::unique_ptr<FractalLayer>> oldLayers = std::move(app.layers);
			std::vector<LayerGroup> oldGroups = std::move(app.groups);
			app.layers.clear();
			app.groups.clear();

			for (const TopLevelItem& item : items)
			{
				if (!item.isGroup)
				{
					if (item.layerIndex < 0 || item.layerIndex >= (int)oldLayers.size() || !oldLayers[item.layerIndex])
						continue;
					auto L = std::move(oldLayers[item.layerIndex]);
					L->groupId = 0;
					app.layers.push_back(std::move(L));
				}
				else
				{
					if (item.groupIndex < 0 || item.groupIndex >= (int)oldGroups.size())
						continue;
					LayerGroup G = std::move(oldGroups[item.groupIndex]);
					G.insertPos = (int)app.layers.size();
					for (const int childIdx : item.childLayers)
					{
						if (childIdx < 0 || childIdx >= (int)oldLayers.size() || !oldLayers[childIdx])
							continue;
						auto L = std::move(oldLayers[childIdx]);
						L->groupId = G.id;
						app.layers.push_back(std::move(L));
					}
					app.groups.push_back(std::move(G));
				}
			}

			if (!app.layers.empty())
			{
				int newActive = -1;
				if (activeKey != 0)
				{
					for (int i = 0; i < (int)app.layers.size(); ++i)
						if (app.layers[i]->historyKey == activeKey) { newActive = i; break; }
				}
				if (newActive >= 0)
					app.activeLayer = newActive;
				else
					app.activeLayer = std::clamp(app.activeLayer, 0, (int)app.layers.size() - 1);
			}
			else
			{
				app.activeLayer = 0;
			}

			if (app.selectedGroupId != 0 && findGroup(app, app.selectedGroupId) == nullptr)
				app.selectedGroupId = 0;
		}

		// Locate layer `layerIndex` inside a buildTopLevel() result.
		// Sets outTopIdx to the top-level slot, and outChildIdx to the child index
		// inside that group (or -1 if the layer is ungrouped).
		bool locateLayer(const std::vector<TopLevelItem>& top, const int layerIndex, int& outTopIdx, int& outChildIdx)
		{
			for (int t = 0; t < (int)top.size(); ++t)
			{
				if (!top[t].isGroup)
				{
					if (top[t].layerIndex == layerIndex)
					{
						outTopIdx = t;
						outChildIdx = -1;
						return true;
					}
				}
				else
				{
					for (int c = 0; c < (int)top[t].childLayers.size(); ++c)
					{
						if (top[t].childLayers[c] == layerIndex)
						{
							outTopIdx = t;
							outChildIdx = c;
							return true;
						}
					}
				}
			}
			return false;
		}

		int locateGroup(const AppState& app, const std::vector<TopLevelItem>& top, const uint64_t groupId)
		{
			for (int t = 0; t < (int)top.size(); ++t)
				if (top[t].isGroup && app.groups[top[t].groupIndex].id == groupId)
					return t;
			return -1;
		}

		std::unique_ptr<FractalLayer> cloneFractalLayer(const AppState& app, const FractalLayer& src)
		{
			auto nl = std::make_unique<FractalLayer>();
			nl->cf = src.cf;
			nl->layerImageHalf = src.layerImageHalf; // shows the source image until it renders its own
			nl->layerImageLinear = src.layerImageLinear;
			nl->visible = src.visible;
			nl->opacity = src.opacity;
			nl->blend = src.blend;
			nl->linkedNavigation = src.linkedNavigation;
			nl->isMask = src.isMask;
			nl->name = uniqueLayerName(app, src.name + " copy");
			// Everything that refers to the source's GPU work must not come along.
			nl->cf.status = clFractalStatus{};
			nl->cf.image.resetStatus();
			nl->cf.timings.clear();
			nl->needsStartup = true;
			nl->startFromDefaults = false;
			nl->historyDirty = true;
			return nl;
		}
	}

	std::vector<TopLevelItem> buildTopLevel(const AppState& app)
	{
		std::vector<TopLevelItem> items;
		const size_t numGroups = app.groups.size();
		if (numGroups == 0)
		{
			items.reserve(app.layers.size());
			for (int i = 0; i < (int)app.layers.size(); ++i)
				items.push_back({ false, -1, i, {} });
			return items;
		}

		std::unordered_map<uint64_t, int> groupIdxById;
		groupIdxById.reserve(numGroups);
		for (size_t g = 0; g < numGroups; ++g)
			groupIdxById[app.groups[g].id] = (int)g;

		std::vector<bool> groupHasChildren(numGroups, false);
		for (const auto& lp : app.layers)
		{
			if (lp->groupId != 0)
			{
				auto it = groupIdxById.find(lp->groupId);
				if (it != groupIdxById.end())
					groupHasChildren[it->second] = true;
			}
		}

		std::vector<bool> groupEmitted(numGroups, false);
		std::vector<int> groupItemIndex(numGroups, -1);
		size_t nextGroup = 0;

		const int numLayers = (int)app.layers.size();
		for (int i = 0; i < numLayers; )
		{
			while (nextGroup < numGroups)
			{
				if (groupEmitted[nextGroup]) { nextGroup++; continue; }
				if (!groupHasChildren[nextGroup] && app.groups[nextGroup].insertPos <= i)
				{
					groupItemIndex[nextGroup] = (int)items.size();
					items.push_back({ true, (int)nextGroup, -1, {} });
					groupEmitted[nextGroup] = true;
					nextGroup++;
				}
				else
				{
					break;
				}
			}

			const uint64_t gid = app.layers[i]->groupId;
			auto it = (gid != 0) ? groupIdxById.find(gid) : groupIdxById.end();
			if (it == groupIdxById.end())
			{
				items.push_back({ false, -1, i, {} });
				i++;
			}
			else
			{
				const int gIdx = it->second;
				std::vector<int> children;
				while (i < numLayers && app.layers[i]->groupId == gid)
					children.push_back(i++);
				if (!groupEmitted[gIdx])
				{
					groupItemIndex[gIdx] = (int)items.size();
					items.push_back({ true, gIdx, -1, std::move(children) });
					groupEmitted[gIdx] = true;
				}
				else
				{
					auto& existing = items[groupItemIndex[gIdx]].childLayers;
					existing.insert(existing.end(), children.begin(), children.end());
				}
			}
		}

		for (size_t g = 0; g < numGroups; ++g)
		{
			if (!groupEmitted[g])
				items.push_back({ true, (int)g, -1, {} });
		}
		return items;
	}

	LayerGroup* findGroup(AppState& app, const uint64_t groupId)
	{
		if (groupId == 0) return nullptr;
		for (LayerGroup& g : app.groups)
			if (g.id == groupId) return &g;
		return nullptr;
	}

	const LayerGroup* findGroup(const AppState& app, const uint64_t groupId)
	{
		if (groupId == 0) return nullptr;
		for (const LayerGroup& g : app.groups)
			if (g.id == groupId) return &g;
		return nullptr;
	}

	bool isEffectivelyVisible(const AppState& app, const FractalLayer& layer)
	{
		if (!layer.visible) return false;
		if (layer.groupId != 0)
		{
			if (const LayerGroup* g = findGroup(app, layer.groupId))
				return g->visible;
		}
		return true;
	}

	void sanitizeSelection(AppState& app)
	{
		if (app.layers.empty())
		{
			app.activeLayer = 0;
			app.selectedLayerKeys.clear();
			app.selectedGroupId = 0;
			return;
		}
		app.activeLayer = std::clamp(app.activeLayer, 0, (int)app.layers.size() - 1);
		if (app.selectedGroupId != 0 && findGroup(app, app.selectedGroupId) == nullptr)
			app.selectedGroupId = 0;

		auto keyExists = [&app](const uint64_t key) -> bool {
			for (const auto& lp : app.layers)
				if (lp->historyKey == key) return true;
			return false;
		};

		std::vector<uint64_t> cleaned;
		cleaned.reserve(app.selectedLayerKeys.size() + 1);
		for (const uint64_t key : app.selectedLayerKeys)
		{
			if (!keyExists(key)) continue;
			if (std::find(cleaned.begin(), cleaned.end(), key) == cleaned.end())
				cleaned.push_back(key);
		}
		const uint64_t activeKey = app.layers[app.activeLayer]->historyKey;
		if (std::find(cleaned.begin(), cleaned.end(), activeKey) == cleaned.end())
			cleaned.push_back(activeKey);
		app.selectedLayerKeys = std::move(cleaned);
	}

	void selectSingleLayer(AppState& app, const int layerIndex)
	{
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size()) return;
		app.activeLayer = layerIndex;
		app.selectedGroupId = 0;
		app.selectedLayerKeys = { app.layers[layerIndex]->historyKey };
	}

	void toggleLayerSelection(AppState& app, const int layerIndex)
	{
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size()) return;
		sanitizeSelection(app);
		const uint64_t clickedKey = app.layers[layerIndex]->historyKey;

		if (app.selectedGroupId != 0)
		{
			const uint64_t activeKey = app.layers[app.activeLayer]->historyKey;
			app.selectedGroupId = 0;
			app.selectedLayerKeys = { activeKey };
			if (clickedKey != activeKey)
			{
				app.selectedLayerKeys.push_back(clickedKey);
				app.activeLayer = layerIndex;
			}
			return;
		}

		auto it = std::find(app.selectedLayerKeys.begin(), app.selectedLayerKeys.end(), clickedKey);
		if (it != app.selectedLayerKeys.end())
		{
			if (app.selectedLayerKeys.size() <= 1)
				return; // always keep at least one layer selected
			app.selectedLayerKeys.erase(it);
			if (app.activeLayer == layerIndex)
			{
				const uint64_t fallbackKey = app.selectedLayerKeys.back();
				for (int i = 0; i < (int)app.layers.size(); ++i)
				{
					if (app.layers[i]->historyKey == fallbackKey)
					{
						app.activeLayer = i;
						break;
					}
				}
			}
		}
		else
		{
			app.selectedLayerKeys.push_back(clickedKey);
			app.activeLayer = layerIndex;
		}
	}

	bool isLayerSelected(const AppState& app, const int layerIndex)
	{
		if (app.selectedGroupId != 0) return false;
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size()) return false;
		if (app.selectedLayerKeys.empty())
			return layerIndex == app.activeLayer;
		const uint64_t key = app.layers[layerIndex]->historyKey;
		return std::find(app.selectedLayerKeys.begin(), app.selectedLayerKeys.end(), key) != app.selectedLayerKeys.end();
	}

	std::vector<FractalLayer*> resolveSelectedLayers(AppState& app)
	{
		sanitizeSelection(app);
		std::vector<FractalLayer*> out;
		if (app.layers.empty())
			return out;
		FractalLayer* activePtr = app.layers[app.activeLayer].get();
		out.push_back(activePtr);
		if (app.selectedGroupId != 0 || app.selectedLayerKeys.size() <= 1)
			return out;
		for (const auto& lp : app.layers)
		{
			if (lp.get() == activePtr) continue;
			if (std::find(app.selectedLayerKeys.begin(), app.selectedLayerKeys.end(), lp->historyKey) != app.selectedLayerKeys.end())
				out.push_back(lp.get());
		}
		return out;
	}

	void beginFrame(AppState& app)
	{
		// Start with default.clf when present in the working directory,
		// otherwise fall back to a single default layer. Skip if a stack
		// request (e.g., Switch Mode or Open in New Window) is already queued.
		if (app.layers.empty() && app.stackRequest.kind == StackRequest::Kind::None) {
			if (!stackFile::loadStartupFile(app)) {
				app.layers.push_back(std::make_unique<FractalLayer>());
				logErr(LogLevel::Trace) << "[LAYERS] Created default layer 0\n";
			}
		}

		// Deferred layer/group removal (safe: before binding references).
		bool anyRemoval = false;
		for (const auto& lp : app.layers)
			if (lp->pendingRemoval) { anyRemoval = true; break; }
		for (const LayerGroup& g : app.groups)
			if (g.pendingRemoval) { anyRemoval = true; break; }

		if (anyRemoval)
		{
			int removedBelowActive = 0;
			const bool activeRemoved = (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size() &&
				app.layers[app.activeLayer]->pendingRemoval);
			for (int i = 0; i < app.activeLayer && i < (int)app.layers.size(); i++)
				if (app.layers[i]->pendingRemoval) removedBelowActive++;
			for (auto& lp : app.layers)
				if (lp->pendingRemoval) scheduler::releaseLayer(app, *lp);

			std::vector<TopLevelItem> top = buildTopLevel(app);
			std::vector<TopLevelItem> kept;
			kept.reserve(top.size());
			for (TopLevelItem& item : top)
			{
				if (!item.isGroup)
				{
					if (!app.layers[item.layerIndex]->pendingRemoval)
						kept.push_back(std::move(item));
				}
				else
				{
					if (app.groups[item.groupIndex].pendingRemoval)
						continue;
					item.childLayers.erase(
						std::remove_if(item.childLayers.begin(), item.childLayers.end(),
							[&app](const int idx) { return app.layers[idx]->pendingRemoval; }),
						item.childLayers.end());
					kept.push_back(std::move(item));
				}
			}
			applyTopLevel(app, kept);
			if (activeRemoved)
				app.activeLayer = std::clamp(app.activeLayer - removedBelowActive, 0, std::max(0, (int)app.layers.size() - 1));
		}

		// Undo and redo can add and remove layers too, and so can opening a
		// file or pasting layers.
		applyRequestedHistorySteps(app);
		stackFile::applyRequest(app);

		if (app.layers.empty())
			app.layers.push_back(std::make_unique<FractalLayer>());
		sanitizeSelection(app);

		FractalLayer* const previousFrameLayer = app.frameLayer;
		const std::vector<FractalLayer*> previousSelected = app.frameSelectedLayers;
		app.frameLayer = app.layers[app.activeLayer].get();
		app.frameSelectedLayers = resolveSelectedLayers(app);
		app.layerChanged = (previousFrameLayer != app.frameLayer);
		app.selectionChanged = (previousSelected != app.frameSelectedLayers);
		if (app.layerChanged)
		{
			// The gradient window keeps its working copy in statics; this is the
			// flag it already watches for "the gradient underneath you was
			// replaced, drop your edits and resync".
			app.frameLayer->cf.gradient.isNew = true;
			logErr(LogLevel::Trace) << "[LAYERS] active layer is now " << app.frameLayer->name << "\n";
		}
		// Per-layer startup and imgKernel compilation
		for (size_t idx = 0; idx < app.layers.size(); idx++) {
			FractalLayer& li = *app.layers[idx];
			if (!li.imgKernelRequested)
				scheduler::requestImgCompile(app, li);
			if (li.needsStartup)
			{
				logErr(LogLevel::Trace) << "[LAYERS] " << li.name << ": startup\n";
				li.needsStartup = false;
				li.appliedImage = li.cf.image;
				// layerSync::applyChanges generates the code and builds the
				// kernel later this frame. A new layer starts from the
				// fragments' default parameters, which makes adding it a history
				// step. A duplicate (a step of its own) or a layer undo brought
				// back keeps its parameters.
				if (li.startFromDefaults)
					li.markChanged(Change::Fragments);
				else
					li.markChanged(Change::Code | Change::NoHistory);
			}
		}
	}

	std::vector<FractalLayer*> propagateNavigation(AppState& app, const FractalLayer& source, unsigned fields)
	{
		const clFractalImage& src = source.cf.image;
		const clFractalImage& srcOld = source.appliedImage;
		std::vector<FractalLayer*> moved;
		for (auto& lp : app.layers) {
			FractalLayer& li = *lp;
			if (&li == &source || !li.linkedNavigation) continue;
			// Relative, not absolute: copying the source's position snapped every
			// linked layer onto it, discarding any offset the layers were given
			// while they were unlinked.
			if (!applyNavigationDelta(li.cf.image, srcOld, src,
				(fields & Center) != 0, (fields & Zoom) != 0, (fields & Angle) != 0))
			{
				// Nothing moved: leave this layer rendering rather than throwing
				// away the samples it has accumulated.
				continue;
			}
			li.restartRender();
			li.appliedImage = li.cf.image;
			moved.push_back(&li);
		}
		return moved;
	}

	std::string uniqueLayerName(const AppState& app, const std::string& base)
	{
		auto taken = [&app](const std::string& candidate) {
			for (const auto& lp : app.layers)
				if (lp->name == candidate) return true;
			return false;
		};
		if (!taken(base)) return base;
		for (int n = 2; ; n++) {
			std::string candidate = base + " " + std::to_string(n);
			if (!taken(candidate)) return candidate;
		}
	}

	std::string uniqueGroupName(const AppState& app, const std::string& base)
	{
		auto taken = [&app](const std::string& candidate) {
			for (const LayerGroup& g : app.groups)
				if (g.name == candidate) return true;
			return false;
		};
		if (!taken(base)) return base;
		for (int n = 2; ; n++) {
			std::string candidate = base + " " + std::to_string(n);
			if (!taken(candidate)) return candidate;
		}
	}

	int addLayer(AppState& app, int index)
	{
		std::vector<TopLevelItem> top = buildTopLevel(app);
		auto nl = std::make_unique<FractalLayer>();
		nl->name = uniqueLayerName(app, "Layer " + std::to_string(app.layers.size()));
		// Copy navigation and document name from the layer the new one is placed on
		nl->cf.image = app.layers[index]->cf.image;
		nl->cf.name = app.layers[index]->cf.name;
		const uint64_t newKey = nl->historyKey;
		const int appendedIdx = (int)app.layers.size();
		app.layers.push_back(std::move(nl));

		int topIdx = -1, childIdx = -1;
		if (locateLayer(top, index, topIdx, childIdx))
		{
			if (childIdx >= 0)
				top[topIdx].childLayers.insert(top[topIdx].childLayers.begin() + childIdx + 1, appendedIdx);
			else
				top.insert(top.begin() + topIdx + 1, { false, -1, appendedIdx, {} });
		}
		else
		{
			top.push_back({ false, -1, appendedIdx, {} });
		}
		applyTopLevel(app, top);
		app.selectedGroupId = 0;
		app.compositeDirty = true;

		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->historyKey == newKey)
				return i;
		return (int)app.layers.size() - 1;
	}

	int addLayerToGroup(AppState& app, const uint64_t groupId)
	{
		std::vector<TopLevelItem> top = buildTopLevel(app);
		const int gTopIdx = locateGroup(app, top, groupId);
		if (gTopIdx < 0) return -1;

		auto nl = std::make_unique<FractalLayer>();
		nl->name = uniqueLayerName(app, "Layer " + std::to_string(app.layers.size()));
		const int refIdx = (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size()) ? app.activeLayer : 0;
		if (!app.layers.empty())
		{
			nl->cf.image = app.layers[refIdx]->cf.image;
			nl->cf.name = app.layers[refIdx]->cf.name;
		}
		const uint64_t newKey = nl->historyKey;
		const int appendedIdx = (int)app.layers.size();
		app.layers.push_back(std::move(nl));

		top[gTopIdx].childLayers.push_back(appendedIdx);
		app.groups[top[gTopIdx].groupIndex].expanded = true;
		applyTopLevel(app, top);

		int finalIdx = (int)app.layers.size() - 1;
		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->historyKey == newKey) { finalIdx = i; break; }
		selectSingleLayer(app, finalIdx);
		app.compositeDirty = true;
		return finalIdx;
	}

	int duplicateLayer(AppState& app, int index)
	{
		// Apply what the source was changed to this frame first. Otherwise the
		// copy would have the change without its history step, and a pending
		// navigation would move the copy twice: it already has the new
		// position, and the source then replays the move on it.
		if (app.layers[index]->pendingChanges != Change::None)
			layerSync::applyChanges(app);

		std::vector<TopLevelItem> top = buildTopLevel(app);
		const FractalLayer& src = *app.layers[index];
		const std::string srcName = src.name;
		auto nl = cloneFractalLayer(app, src);
		const uint64_t newKey = nl->historyKey;
		const std::string copyName = nl->name;
		const int appendedIdx = (int)app.layers.size();
		app.layers.push_back(std::move(nl));

		int topIdx = -1, childIdx = -1;
		if (locateLayer(top, index, topIdx, childIdx))
		{
			if (childIdx >= 0)
				top[topIdx].childLayers.insert(top[topIdx].childLayers.begin() + childIdx + 1, appendedIdx);
			else
				top.insert(top.begin() + topIdx + 1, { false, -1, appendedIdx, {} });
		}
		else
		{
			top.push_back({ false, -1, appendedIdx, {} });
		}
		applyTopLevel(app, top);

		int newIndex = (int)app.layers.size() - 1;
		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->historyKey == newKey) { newIndex = i; break; }
		selectSingleLayer(app, newIndex);   // select the copy
		app.compositeDirty = true;
		app.history.recordRequested = true;
		logErr(LogLevel::Trace) << "[LAYERS] duplicated " << srcName << " as "
			<< copyName << "\n";
		return newIndex;
	}

	void requestRemoveLayer(AppState& app, int index)
	{
		if (app.layers.size() < 2) return;
		app.layers[index]->pendingRemoval = true;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	void moveLayer(AppState& app, int index, int delta)
	{
		if (delta == 0 || index < 0 || index >= (int)app.layers.size()) return;
		std::vector<TopLevelItem> top = buildTopLevel(app);
		int topIdx = -1, childIdx = -1;
		if (!locateLayer(top, index, topIdx, childIdx)) return;

		if (childIdx >= 0)
		{
			auto& children = top[topIdx].childLayers;
			const int target = childIdx + delta;
			if (target < 0 || target >= (int)children.size()) return;
			std::swap(children[childIdx], children[target]);
		}
		else
		{
			const int target = topIdx + delta;
			if (target < 0 || target >= (int)top.size()) return;
			std::swap(top[topIdx], top[target]);
		}

		applyTopLevel(app, top);
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	namespace
	{
		bool hasMaskTargetInTop(const AppState& app, const std::vector<TopLevelItem>& top,
			const int topIdx, const int childIdx)
		{
			if (topIdx < 0 || topIdx >= (int)top.size()) return false;
			if (childIdx >= 0)
			{
				const auto& children = top[topIdx].childLayers;
				for (int k = childIdx + 1; k < (int)children.size(); ++k)
				{
					if (!app.layers[children[k]]->isMask)
						return true;
				}
				return false;
			}
			for (int k = topIdx + 1; k < (int)top.size(); ++k)
			{
				if (top[k].isGroup || !app.layers[top[k].layerIndex]->isMask)
					return true;
			}
			return false;
		}
	}

	bool canUseAsMask(const AppState& app, const int index)
	{
		if (index < 0 || index >= (int)app.layers.size()) return false;
		const std::vector<TopLevelItem> top = buildTopLevel(app);
		int topIdx = -1, childIdx = -1;
		if (!locateLayer(top, index, topIdx, childIdx)) return false;
		return hasMaskTargetInTop(app, top, topIdx, childIdx);
	}

	void setLayerMask(AppState& app, const int index, const bool isMask)
	{
		if (index < 0 || index >= (int)app.layers.size()) return;
		FractalLayer& L = *app.layers[index];
		if (L.isMask == isMask) return;
		if (isMask && !canUseAsMask(app, index)) return;
		L.isMask = isMask;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	uint64_t addGroup(AppState& app)
	{
		std::vector<TopLevelItem> top = buildTopLevel(app);
		int insertPos = (int)top.size();
		if (app.selectedGroupId != 0)
		{
			const int gTop = locateGroup(app, top, app.selectedGroupId);
			if (gTop >= 0) insertPos = gTop + 1;
		}
		else if (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size())
		{
			int topIdx = -1, childIdx = -1;
			if (locateLayer(top, app.activeLayer, topIdx, childIdx))
				insertPos = topIdx + 1;
		}

		LayerGroup G;
		G.name = uniqueGroupName(app, "Group " + std::to_string(app.groups.size()));
		const uint64_t newId = G.id;
		const int gIdx = (int)app.groups.size();
		app.groups.push_back(std::move(G));

		top.insert(top.begin() + insertPos, { true, gIdx, -1, {} });
		applyTopLevel(app, top);
		app.selectedGroupId = newId;
		app.history.recordRequested = true;
		logErr(LogLevel::Trace) << "[LAYERS] created group " << findGroup(app, newId)->name << "\n";
		return newId;
	}

	uint64_t wrapLayerInGroup(AppState& app, int layerIndex)
	{
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size()) return 0;
		if (app.layers[layerIndex]->groupId != 0) return app.layers[layerIndex]->groupId;

		std::vector<TopLevelItem> top = buildTopLevel(app);
		int topIdx = -1, childIdx = -1;
		if (!locateLayer(top, layerIndex, topIdx, childIdx) || childIdx >= 0) return 0;

		LayerGroup G;
		G.name = uniqueGroupName(app, "Group " + std::to_string(app.groups.size()));
		const uint64_t newId = G.id;
		const int gIdx = (int)app.groups.size();
		app.groups.push_back(std::move(G));

		top[topIdx] = { true, gIdx, -1, { layerIndex } };
		applyTopLevel(app, top);
		app.selectedGroupId = 0;
		app.compositeDirty = true;
		app.history.recordRequested = true;
		return newId;
	}

	uint64_t duplicateGroup(AppState& app, const uint64_t groupId)
	{
		bool anyPending = false;
		for (const auto& lp : app.layers)
			if (lp->groupId == groupId && lp->pendingChanges != Change::None) { anyPending = true; break; }
		if (anyPending)
			layerSync::applyChanges(app);

		std::vector<TopLevelItem> top = buildTopLevel(app);
		const int srcTopIdx = locateGroup(app, top, groupId);
		if (srcTopIdx < 0) return 0;

		const LayerGroup srcG = app.groups[top[srcTopIdx].groupIndex];
		LayerGroup newG;
		newG.name = uniqueGroupName(app, srcG.name + " copy");
		newG.visible = srcG.visible;
		newG.opacity = srcG.opacity;
		newG.blend = srcG.blend;
		newG.expanded = srcG.expanded;
		const uint64_t newId = newG.id;
		const int newGroupIdx = (int)app.groups.size();
		app.groups.push_back(std::move(newG));

		std::vector<int> newChildren;
		newChildren.reserve(top[srcTopIdx].childLayers.size());
		for (const int childIdx : top[srcTopIdx].childLayers)
		{
			auto nl = cloneFractalLayer(app, *app.layers[childIdx]);
			const int appendedIdx = (int)app.layers.size();
			app.layers.push_back(std::move(nl));
			newChildren.push_back(appendedIdx);
		}

		top.insert(top.begin() + srcTopIdx + 1, { true, newGroupIdx, -1, std::move(newChildren) });
		applyTopLevel(app, top);
		app.selectedGroupId = newId;
		app.compositeDirty = true;
		app.history.recordRequested = true;
		return newId;
	}

	void requestRemoveGroup(AppState& app, const uint64_t groupId)
	{
		LayerGroup* g = findGroup(app, groupId);
		if (!g) return;
		int totalAlive = 0;
		int groupAlive = 0;
		for (const auto& lp : app.layers)
		{
			if (lp->pendingRemoval) continue;
			totalAlive++;
			if (lp->groupId == groupId) groupAlive++;
		}
		if (totalAlive - groupAlive < 1) return;

		g->pendingRemoval = true;
		for (auto& lp : app.layers)
			if (lp->groupId == groupId)
				lp->pendingRemoval = true;
		if (app.selectedGroupId == groupId)
			app.selectedGroupId = 0;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	void ungroup(AppState& app, const uint64_t groupId)
	{
		std::vector<TopLevelItem> top = buildTopLevel(app);
		const int srcTopIdx = locateGroup(app, top, groupId);
		if (srcTopIdx < 0) return;

		std::vector<int> children = std::move(top[srcTopIdx].childLayers);
		top.erase(top.begin() + srcTopIdx);
		for (int c = 0; c < (int)children.size(); ++c)
			top.insert(top.begin() + srcTopIdx + c, { false, -1, children[c], {} });

		applyTopLevel(app, top);
		if (app.selectedGroupId == groupId)
			app.selectedGroupId = 0;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	void moveGroup(AppState& app, const uint64_t groupId, int delta)
	{
		if (delta == 0) return;
		std::vector<TopLevelItem> top = buildTopLevel(app);
		const int srcTopIdx = locateGroup(app, top, groupId);
		if (srcTopIdx < 0) return;
		const int target = srcTopIdx + delta;
		if (target < 0 || target >= (int)top.size()) return;
		std::swap(top[srcTopIdx], top[target]);
		applyTopLevel(app, top);
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	void removeLayerFromGroup(AppState& app, int layerIndex)
	{
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size()) return;
		std::vector<TopLevelItem> top = buildTopLevel(app);
		int topIdx = -1, childIdx = -1;
		if (!locateLayer(top, layerIndex, topIdx, childIdx) || childIdx < 0) return;

		top[topIdx].childLayers.erase(top[topIdx].childLayers.begin() + childIdx);
		top.insert(top.begin() + topIdx + 1, { false, -1, layerIndex, {} });
		applyTopLevel(app, top);
		app.selectedGroupId = 0;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	uint64_t findTargetGroupForLayer(const AppState& app, int layerIndex, bool* targetIsBelow)
	{
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size()) return 0;
		if (app.layers[layerIndex]->groupId != 0) return 0;

		const std::vector<TopLevelItem> top = buildTopLevel(app);
		int topIdx = -1, childIdx = -1;
		if (!locateLayer(top, layerIndex, topIdx, childIdx) || childIdx >= 0) return 0;

		for (int k = topIdx - 1; k >= 0; --k)
		{
			if (top[k].isGroup)
			{
				if (targetIsBelow) *targetIsBelow = true;
				return app.groups[top[k].groupIndex].id;
			}
		}
		for (int k = topIdx + 1; k < (int)top.size(); ++k)
		{
			if (top[k].isGroup)
			{
				if (targetIsBelow) *targetIsBelow = false;
				return app.groups[top[k].groupIndex].id;
			}
		}
		return 0;
	}

	void moveLayerToGroup(AppState& app, int layerIndex, const uint64_t groupId, const bool atTop)
	{
		if (layerIndex < 0 || layerIndex >= (int)app.layers.size() || groupId == 0) return;
		std::vector<TopLevelItem> top = buildTopLevel(app);
		int srcTopIdx = -1, srcChildIdx = -1;
		if (!locateLayer(top, layerIndex, srcTopIdx, srcChildIdx)) return;
		if (locateGroup(app, top, groupId) < 0) return;

		if (srcChildIdx >= 0)
			top[srcTopIdx].childLayers.erase(top[srcTopIdx].childLayers.begin() + srcChildIdx);
		else
			top.erase(top.begin() + srcTopIdx);

		const int dstTopIdx = locateGroup(app, top, groupId);
		if (dstTopIdx < 0) return;
		if (atTop)
			top[dstTopIdx].childLayers.push_back(layerIndex);
		else
			top[dstTopIdx].childLayers.insert(top[dstTopIdx].childLayers.begin(), layerIndex);
		app.groups[top[dstTopIdx].groupIndex].expanded = true;

		applyTopLevel(app, top);
		app.selectedGroupId = 0;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	void dropLayer(AppState& app, const uint64_t layerKey, const uint64_t targetGroupId, int insertPos)
	{
		int layerIndex = -1;
		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->historyKey == layerKey) { layerIndex = i; break; }
		if (layerIndex < 0) return;

		std::vector<TopLevelItem> top = buildTopLevel(app);
		int srcTopIdx = -1, srcChildIdx = -1;
		if (!locateLayer(top, layerIndex, srcTopIdx, srcChildIdx)) return;

		const uint64_t srcGroupId = (srcChildIdx >= 0) ? app.groups[top[srcTopIdx].groupIndex].id : 0;
		if (targetGroupId != 0 && locateGroup(app, top, targetGroupId) < 0) return;

		if (srcGroupId == targetGroupId)
		{
			if (targetGroupId == 0)
			{
				insertPos = std::clamp(insertPos, 0, (int)top.size());
				if (insertPos == srcTopIdx || insertPos == srcTopIdx + 1) return;
				top.erase(top.begin() + srcTopIdx);
				if (srcTopIdx < insertPos) insertPos--;
				top.insert(top.begin() + insertPos, { false, -1, layerIndex, {} });
			}
			else
			{
				auto& children = top[srcTopIdx].childLayers;
				insertPos = std::clamp(insertPos, 0, (int)children.size());
				if (insertPos == srcChildIdx || insertPos == srcChildIdx + 1) return;
				children.erase(children.begin() + srcChildIdx);
				if (srcChildIdx < insertPos) insertPos--;
				children.insert(children.begin() + insertPos, layerIndex);
			}
		}
		else
		{
			if (srcChildIdx >= 0)
				top[srcTopIdx].childLayers.erase(top[srcTopIdx].childLayers.begin() + srcChildIdx);
			else
				top.erase(top.begin() + srcTopIdx);

			if (targetGroupId == 0)
			{
				insertPos = std::clamp(insertPos, 0, (int)top.size());
				top.insert(top.begin() + insertPos, { false, -1, layerIndex, {} });
			}
			else
			{
				const int dstTopIdx = locateGroup(app, top, targetGroupId);
				if (dstTopIdx < 0) return;
				auto& children = top[dstTopIdx].childLayers;
				insertPos = std::clamp(insertPos, 0, (int)children.size());
				children.insert(children.begin() + insertPos, layerIndex);
				app.groups[top[dstTopIdx].groupIndex].expanded = true;
			}
		}

		applyTopLevel(app, top);
		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->historyKey == layerKey) { selectSingleLayer(app, i); break; }
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	void dropGroup(AppState& app, const uint64_t groupId, int topInsertPos)
	{
		std::vector<TopLevelItem> top = buildTopLevel(app);
		const int srcTopIdx = locateGroup(app, top, groupId);
		if (srcTopIdx < 0) return;
		topInsertPos = std::clamp(topInsertPos, 0, (int)top.size());
		if (topInsertPos == srcTopIdx || topInsertPos == srcTopIdx + 1) return;

		TopLevelItem moved = std::move(top[srcTopIdx]);
		top.erase(top.begin() + srcTopIdx);
		if (srcTopIdx < topInsertPos) topInsertPos--;
		top.insert(top.begin() + topInsertPos, std::move(moved));

		applyTopLevel(app, top);
		app.selectedGroupId = groupId;
		app.compositeDirty = true;
		app.history.recordRequested = true;
	}

	int insertLayerSnapshot(AppState& app, const LayerSnapshot& snapshot)
	{
		const clSize size = app.layers.empty()
			? (snapshot.fractal ? snapshot.fractal->image.size : clSize(1280, 720))
			: app.layers[0]->cf.image.size;
		const std::string fractalName = app.layers.empty() ? std::string("Untitled") : app.layers[0]->cf.name;

		std::vector<TopLevelItem> top = buildTopLevel(app);

		auto nl = std::make_unique<FractalLayer>();
		if (snapshot.fractal)
			nl->cf = clFractal(*snapshot.fractal);
		nl->cf.name = fractalName;
		nl->cf.image.size = size;
		nl->cf.image.updateComplexSubplane();
		nl->cf.status = clFractalStatus{};
		nl->cf.image.resetStatus();
		nl->cf.timings.clear();
		nl->visible = snapshot.visible;
		nl->opacity = snapshot.opacity;
		nl->blend = snapshot.blend;
		nl->linkedNavigation = snapshot.linkedNavigation;
		nl->isMask = snapshot.isMask;
		nl->name = uniqueLayerName(app, snapshot.name);
		nl->needsStartup = true;
		nl->startFromDefaults = false;
		nl->historyDirty = true;

		const uint64_t newKey = nl->historyKey;
		const int appendedIdx = (int)app.layers.size();
		app.layers.push_back(std::move(nl));

		if (app.selectedGroupId != 0)
		{
			const int gTopIdx = locateGroup(app, top, app.selectedGroupId);
			if (gTopIdx >= 0)
			{
				top[gTopIdx].childLayers.push_back(appendedIdx);
				app.groups[top[gTopIdx].groupIndex].expanded = true;
			}
			else
			{
				top.push_back({ false, -1, appendedIdx, {} });
			}
		}
		else if (app.activeLayer >= 0 && app.activeLayer < appendedIdx)
		{
			int topIdx = -1, childIdx = -1;
			if (locateLayer(top, app.activeLayer, topIdx, childIdx))
			{
				if (childIdx >= 0)
					top[topIdx].childLayers.insert(top[topIdx].childLayers.begin() + childIdx + 1, appendedIdx);
				else
					top.insert(top.begin() + topIdx + 1, { false, -1, appendedIdx, {} });
			}
			else
			{
				top.push_back({ false, -1, appendedIdx, {} });
			}
		}
		else
		{
			top.push_back({ false, -1, appendedIdx, {} });
		}

		applyTopLevel(app, top);

		int newIndex = (int)app.layers.size() - 1;
		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->historyKey == newKey) { newIndex = i; break; }
		selectSingleLayer(app, newIndex);
		app.compositeDirty = true;
		app.history.recordRequested = true;
		logErr(LogLevel::Trace) << "[LAYERS] pasted layer " << app.layers[newIndex]->name << "\n";
		return newIndex;
	}

	uint64_t insertGroupSnapshot(AppState& app, const GroupSnapshot& groupSnap,
		const std::vector<LayerSnapshot>& childSnaps)
	{
		const clSize size = app.layers.empty() ? clSize(1280, 720) : app.layers[0]->cf.image.size;
		const std::string fractalName = app.layers.empty() ? std::string("Untitled") : app.layers[0]->cf.name;

		std::vector<TopLevelItem> top = buildTopLevel(app);
		int insertPos = (int)top.size();
		if (app.selectedGroupId != 0)
		{
			const int gTop = locateGroup(app, top, app.selectedGroupId);
			if (gTop >= 0) insertPos = gTop + 1;
		}
		else if (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size())
		{
			int topIdx = -1, childIdx = -1;
			if (locateLayer(top, app.activeLayer, topIdx, childIdx))
				insertPos = topIdx + 1;
		}

		LayerGroup newG;
		newG.name = uniqueGroupName(app, groupSnap.name);
		newG.visible = groupSnap.visible;
		newG.opacity = groupSnap.opacity;
		newG.blend = groupSnap.blend;
		newG.expanded = groupSnap.expanded;
		const uint64_t newId = newG.id;
		const int newGroupIdx = (int)app.groups.size();
		app.groups.push_back(std::move(newG));

		std::vector<int> newChildren;
		newChildren.reserve(childSnaps.size());
		for (const LayerSnapshot& cs : childSnaps)
		{
			auto nl = std::make_unique<FractalLayer>();
			if (cs.fractal)
				nl->cf = clFractal(*cs.fractal);
			nl->cf.name = fractalName;
			nl->cf.image.size = size;
			nl->cf.image.updateComplexSubplane();
			nl->cf.status = clFractalStatus{};
			nl->cf.image.resetStatus();
			nl->cf.timings.clear();
			nl->visible = cs.visible;
			nl->opacity = cs.opacity;
			nl->blend = cs.blend;
			nl->linkedNavigation = cs.linkedNavigation;
			nl->isMask = cs.isMask;
			nl->name = uniqueLayerName(app, cs.name);
			nl->needsStartup = true;
			nl->startFromDefaults = false;
			nl->historyDirty = true;
			const int appendedIdx = (int)app.layers.size();
			app.layers.push_back(std::move(nl));
			newChildren.push_back(appendedIdx);
		}

		top.insert(top.begin() + insertPos, { true, newGroupIdx, -1, std::move(newChildren) });
		applyTopLevel(app, top);
		app.selectedGroupId = newId;
		app.compositeDirty = true;
		app.history.recordRequested = true;
		logErr(LogLevel::Trace) << "[LAYERS] pasted group " << findGroup(app, newId)->name
			<< " with " << childSnaps.size() << " layer(s)\n";
		return newId;
	}

	namespace
	{
		enum class RowOp
		{
			None,
			AddLayerToGroup,
			DuplicateLayer,
			RemoveLayer,
			MoveLayerUp,
			MoveLayerDown,
			ToggleMask,
			WrapInGroup,
			RemoveFromGroup,
			MoveIntoGroup,
			DuplicateGroup,
			RemoveGroup,
			Ungroup,
			MoveGroupUp,
			MoveGroupDown,
			DropLayer,
			DropGroup,
			Paste
		};

		struct PendingOp
		{
			RowOp kind = RowOp::None;
			int layerIndex = -1;
			uint64_t groupId = 0;
			uint64_t layerKey = 0;
			int insertPos = 0;
			bool atTop = true;
		};

		struct DragPayload
		{
			bool isGroup = false;
			uint64_t id = 0; // historyKey for layer, id for group
		};

		constexpr const char* kDragPayloadType = "GPUTOPIA_LAYER_ITEM";
		constexpr float kChildIndent = 20.f;

		void headerWithTooltip(int column, const char* label, const char* tooltip)
		{
			ImGui::TableSetColumnIndex(column);
			ImGui::TableHeader(label);
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
		}
	}

	bool drawLayerWindow(AppState& app)
	{
		if (!ImGui::Begin("Layers"))
		{
			ImGui::End();
			return false;
		}

		auto& layerVec = app.layers;
		int& activeLayer = app.activeLayer;

		// Which item is being renamed, identified by stable key/id.
		static bool renamingIsGroup = false;
		static uint64_t renamingId = 0;
		static char renameBuffer[64] = {};
		static bool renameFocus = false;
		static clipboardOps::ContentKind cachedClipKind = clipboardOps::ContentKind::None;

		PendingOp op;

		std::vector<TopLevelItem> topLevel = buildTopLevel(app);

		// Compute toolbar enabled states for the current selection (group or layer).
		bool canRemove = false;
		bool canMoveUp = false;
		bool canMoveDown = false;
		if (app.selectedGroupId != 0)
		{
			const int gTop = locateGroup(app, topLevel, app.selectedGroupId);
			if (gTop >= 0)
			{
				const size_t childCount = topLevel[gTop].childLayers.size();
				canRemove = (layerVec.size() - childCount >= 1);
				canMoveUp = (gTop < (int)topLevel.size() - 1);
				canMoveDown = (gTop > 0);
			}
		}
		else if (activeLayer >= 0 && activeLayer < (int)layerVec.size())
		{
			canRemove = (layerVec.size() >= 2);
			int topIdx = -1, childIdx = -1;
			if (locateLayer(topLevel, activeLayer, topIdx, childIdx))
			{
				if (childIdx >= 0)
				{
					canMoveUp = (childIdx < (int)topLevel[topIdx].childLayers.size() - 1);
					canMoveDown = (childIdx > 0);
				}
				else
				{
					canMoveUp = (topIdx < (int)topLevel.size() - 1);
					canMoveDown = (topIdx > 0);
				}
			}
		}

		bool topLevelMutated = false;

		// --- toolbar -------------------------------------------------------
		if (ImGui::Button("Add"))
		{
			if (app.selectedGroupId != 0)
			{
				op.kind = RowOp::AddLayerToGroup;
				op.groupId = app.selectedGroupId;
			}
			else
			{
				selectSingleLayer(app, addLayer(app, activeLayer));
				topLevelMutated = true;
			}
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Add an empty layer above the selected layer\n(or inside the selected group)");
		ImGui::SameLine();
		if (ImGui::Button("Add Group"))
		{
			addGroup(app);
			renamingId = 0;
			topLevelMutated = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Add an empty layer group above the selected item");
		ImGui::SameLine();
		if (ImGui::Button("Duplicate"))
		{
			if (app.selectedGroupId != 0)
			{
				op.kind = RowOp::DuplicateGroup;
				op.groupId = app.selectedGroupId;
			}
			else
			{
				op.kind = RowOp::DuplicateLayer;
				op.layerIndex = activeLayer;
			}
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Copy the selected layer or group, settings and all");
		ImGui::SameLine();
		ImGui::BeginDisabled(!canRemove);
		if (ImGui::Button("Remove"))
		{
			if (app.selectedGroupId != 0)
			{
				op.kind = RowOp::RemoveGroup;
				op.groupId = app.selectedGroupId;
			}
			else
			{
				op.kind = RowOp::RemoveLayer;
				op.layerIndex = activeLayer;
			}
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Delete the selected layer or group (and its layers)");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!canMoveUp);
		if (ImGui::ArrowButton("##up", ImGuiDir_Up))
		{
			if (app.selectedGroupId != 0)
			{
				op.kind = RowOp::MoveGroupUp;
				op.groupId = app.selectedGroupId;
			}
			else
			{
				op.kind = RowOp::MoveLayerUp;
				op.layerIndex = activeLayer;
			}
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Move the selected layer or group towards the front");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!canMoveDown);
		if (ImGui::ArrowButton("##down", ImGuiDir_Down))
		{
			if (app.selectedGroupId != 0)
			{
				op.kind = RowOp::MoveGroupDown;
				op.groupId = app.selectedGroupId;
			}
			else
			{
				op.kind = RowOp::MoveLayerDown;
				op.layerIndex = activeLayer;
			}
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Move the selected layer or group towards the back");
		ImGui::EndDisabled();

		// Re-query topLevel only when Add / Add Group mutated it above.
		if (topLevelMutated)
			topLevel = buildTopLevel(app);
		const std::vector<TopLevelItem>& drawTop = topLevel;

		// Visual bounds for full-row drag-and-drop insertion lines.
		const float tableMinX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
		const float tableMaxX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
		const ImU32 dropLineColor = ImGui::GetColorU32(ImGuiCol_DragDropTarget);
		const ImU32 guideLineColor = ImGui::GetColorU32(ImGuiCol_Border);
		const float rowHeight = ImGui::GetFrameHeight();

		auto drawLayerRow = [&](const int layerIdx, const int topIdx, const int childIdx, const LayerGroup* parentGroup)
		{
			FractalLayer& li = *layerVec[layerIdx];
			const bool inGroup = (parentGroup != nullptr);
			const bool parentHidden = (inGroup && !parentGroup->visible);
			const bool isSelected = isLayerSelected(app, layerIdx);
			const bool isRenaming = (!renamingIsGroup && renamingId == li.historyKey);
			const bool hasTargetAbove = hasMaskTargetInTop(app, drawTop, topIdx, childIdx);
			constexpr float kMaskIndent = 14.f;
			constexpr float kMaskIconSpan = 16.f;

			ImGui::PushID((int)(li.historyKey & 0x7fffffff));
			ImGui::TableNextRow();
			if (li.isMask)
				ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(115, 95, 145, 38));
			if (parentHidden)
				ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.55f);

			ImGui::TableSetColumnIndex(0);
			const ImVec2 cellStart = ImGui::GetCursorScreenPos();
			const float nameCellRightEdge = cellStart.x + ImGui::GetContentRegionAvail().x;
			const float baseIndent = inGroup ? kChildIndent : 4.f;
			const float textIndent = baseIndent + (li.isMask ? (kMaskIndent + kMaskIconSpan) : 0.f);

			if (inGroup)
			{
				const float guideX = cellStart.x + kChildIndent * 0.45f;
				ImGui::GetWindowDrawList()->AddLine(
					ImVec2(guideX, cellStart.y - 2.f),
					ImVec2(guideX, cellStart.y + rowHeight + 2.f),
					guideLineColor, 1.0f);
			}

			if (li.isMask)
			{
				ImDrawList* dl = ImGui::GetWindowDrawList();
				const float midY = cellStart.y + rowHeight * 0.5f;
				const float connX = cellStart.x + baseIndent + 4.f;
				const float iconX = cellStart.x + baseIndent + kMaskIndent;
				const ImU32 connCol = hasTargetAbove
					? IM_COL32(185, 165, 225, li.visible ? 190 : 95)
					: IM_COL32(160, 120, 120, 130);
				// Upward corner connector visually linking the mask to the layer above it.
				if (hasTargetAbove)
				{
					dl->AddLine(ImVec2(connX, cellStart.y - 2.f), ImVec2(connX, midY), connCol, 1.25f);
					dl->AddLine(ImVec2(connX, midY), ImVec2(iconX - 2.f, midY), connCol, 1.25f);
				}
				// Small mask icon (light rectangle with dark circle cut-out).
				const float iconS = 11.f;
				const ImVec2 iMin(iconX, std::floor(midY - iconS * 0.5f));
				const ImVec2 iMax(iMin.x + iconS, iMin.y + iconS);
				const ImU32 fillCol = (li.visible && hasTargetAbove)
					? IM_COL32(215, 205, 235, 230)
					: IM_COL32(140, 135, 150, 160);
				dl->AddRectFilled(iMin, iMax, fillCol, 1.5f);
				dl->AddCircleFilled(ImVec2(iMin.x + iconS * 0.5f, iMin.y + iconS * 0.5f), 2.8f, IM_COL32(30, 28, 36, 240));
				dl->AddRect(iMin, iMax, IM_COL32(25, 25, 30, 220), 1.5f);
			}

			if (isRenaming)
			{
				if (inGroup || li.isMask)
					ImGui::SetCursorScreenPos(ImVec2(cellStart.x + textIndent, cellStart.y));
				if (renameFocus)
				{
					ImGui::SetKeyboardFocusHere();
					renameFocus = false;
				}
				ImGui::SetNextItemWidth(-FLT_MIN);
				const bool committed = ImGui::InputText("##rename", renameBuffer, sizeof(renameBuffer),
					ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
				if (committed || ImGui::IsItemDeactivated())
				{
					std::string wanted(renameBuffer);
					if (!wanted.empty() && wanted != li.name)
					{
						li.name = uniqueLayerName(app, wanted);
						app.history.recordRequested = true;
					}
					renamingId = 0;
				}
			}
			else
			{
				const ImGuiSelectableFlags flags = ImGuiSelectableFlags_SpanAllColumns |
					ImGuiSelectableFlags_AllowItemOverlap;
				if (ImGui::Selectable("##row", isSelected, flags, ImVec2(0.f, rowHeight)))
				{
					if (ImGui::GetIO().KeyShift)
						toggleLayerSelection(app, layerIdx);
					else
						selectSingleLayer(app, layerIdx);
				}
				ImGui::SetItemAllowOverlap();

				const ImVec2 rectMin = ImGui::GetItemRectMin();
				const ImVec2 rectMax = ImGui::GetItemRectMax();

				if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
					ImGui::GetIO().MousePos.x < nameCellRightEdge)
				{
					renamingIsGroup = false;
					renamingId = li.historyKey;
					renameFocus = true;
					std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", li.name.c_str());
				}

				if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
				{
					DragPayload payload{ false, li.historyKey };
					ImGui::SetDragDropPayload(kDragPayloadType, &payload, sizeof(payload));
					ImGui::TextUnformatted(li.name.c_str());
					ImGui::EndDragDropSource();
				}

				if (ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragPayloadType,
						ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
					{
						DragPayload dp{};
						std::memcpy(&dp, p->Data, sizeof(dp));
						const float midY = 0.5f * (rectMin.y + rectMax.y);
						const bool upperHalf = (ImGui::GetIO().MousePos.y < midY);

						if (!dp.isGroup)
						{
							if (dp.id != li.historyKey)
							{
								const float lineY = upperHalf ? rectMin.y : rectMax.y;
								const float lineLeft = inGroup ? (tableMinX + kChildIndent) : tableMinX;
								ImGui::GetWindowDrawList()->AddLine(
									ImVec2(lineLeft, lineY), ImVec2(tableMaxX, lineY), dropLineColor, 2.5f);
								if (p->IsDelivery())
								{
									op.kind = RowOp::DropLayer;
									op.layerKey = dp.id;
									op.groupId = inGroup ? parentGroup->id : 0;
									op.insertPos = inGroup ? (upperHalf ? childIdx + 1 : childIdx)
										: (upperHalf ? topIdx + 1 : topIdx);
								}
							}
						}
						else if (!inGroup)
						{
							const float lineY = upperHalf ? rectMin.y : rectMax.y;
							ImGui::GetWindowDrawList()->AddLine(
								ImVec2(tableMinX, lineY), ImVec2(tableMaxX, lineY), dropLineColor, 2.5f);
							if (p->IsDelivery())
							{
								op.kind = RowOp::DropGroup;
								op.groupId = dp.id;
								op.insertPos = upperHalf ? topIdx + 1 : topIdx;
							}
						}
						else if (dp.id != parentGroup->id && childIdx == 0 && !upperHalf)
						{
							// Dragging another group over the bottom half of a group's
							// bottom-most child drops it directly below that group.
							const float lineY = rectMax.y;
							ImGui::GetWindowDrawList()->AddLine(
								ImVec2(tableMinX, lineY), ImVec2(tableMaxX, lineY), dropLineColor, 2.5f);
							if (p->IsDelivery())
							{
								op.kind = RowOp::DropGroup;
								op.groupId = dp.id;
								op.insertPos = topIdx;
							}
						}
					}
					ImGui::EndDragDropTarget();
				}

				if (ImGui::BeginPopupContextItem("##layermenu"))
				{
					if (ImGui::IsWindowAppearing())
					{
						cachedClipKind = clipboardOps::inspectClipboard();
						selectSingleLayer(app, layerIdx);
					}
					const bool rowCanUp = inGroup ? (childIdx < (int)drawTop[topIdx].childLayers.size() - 1)
						: (topIdx < (int)drawTop.size() - 1);
					const bool rowCanDown = inGroup ? (childIdx > 0) : (topIdx > 0);
					if (ImGui::MenuItem("Copy Layer", "Ctrl+C"))
						clipboardOps::copyLayer(li);
					const bool canPaste = clipboardOps::canPasteKindIntoPanel(cachedClipKind, FocusPanel::Layers);
					if (ImGui::MenuItem(clipboardOps::pasteLabel(cachedClipKind), "Ctrl+V", false, canPaste))
						op.kind = RowOp::Paste;
					ImGui::Separator();
					if (ImGui::MenuItem("Duplicate"))
					{
						op.kind = RowOp::DuplicateLayer;
						op.layerIndex = layerIdx;
					}
					if (ImGui::MenuItem("Rename"))
					{
						renamingIsGroup = false;
						renamingId = li.historyKey;
						renameFocus = true;
						std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", li.name.c_str());
					}
					if (ImGui::MenuItem("Move up", nullptr, false, rowCanUp))
					{
						op.kind = RowOp::MoveLayerUp;
						op.layerIndex = layerIdx;
					}
					if (ImGui::MenuItem("Move down", nullptr, false, rowCanDown))
					{
						op.kind = RowOp::MoveLayerDown;
						op.layerIndex = layerIdx;
					}
					ImGui::Separator();
					const bool canToggleMask = li.isMask || hasTargetAbove;
					if (ImGui::MenuItem("Use as Mask", nullptr, li.isMask, canToggleMask))
					{
						op.kind = RowOp::ToggleMask;
						op.layerIndex = layerIdx;
					}
					if (!canToggleMask && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("Place a layer or group above this layer to use it as a mask.");
					ImGui::Separator();
					if (inGroup)
					{
						const std::string label = "Remove from group \"" + parentGroup->name + "\"";
						if (ImGui::MenuItem(label.c_str()))
						{
							op.kind = RowOp::RemoveFromGroup;
							op.layerIndex = layerIdx;
						}
					}
					else
					{
						if (ImGui::MenuItem("Wrap in new group"))
						{
							op.kind = RowOp::WrapInGroup;
							op.layerIndex = layerIdx;
						}
						bool targetIsBelow = true;
						const uint64_t targetGroupId = findTargetGroupForLayer(app, layerIdx, &targetIsBelow);
						if (targetGroupId != 0)
						{
							const LayerGroup* targetG = findGroup(app, targetGroupId);
							const std::string label = "Move into \"" + targetG->name + "\"";
							if (ImGui::MenuItem(label.c_str()))
							{
								op.kind = RowOp::MoveIntoGroup;
								op.layerIndex = layerIdx;
								op.groupId = targetGroupId;
								op.atTop = targetIsBelow;
							}
						}
					}
					ImGui::Separator();
					if (ImGui::MenuItem("Delete", nullptr, false, layerVec.size() > 1))
					{
						op.kind = RowOp::RemoveLayer;
						op.layerIndex = layerIdx;
					}
					ImGui::EndPopup();
				}

				// Draw the layer name on top of the Selectable.
				ImGui::SetCursorScreenPos(ImVec2(cellStart.x + textIndent, cellStart.y));
				ImGui::AlignTextToFramePadding();
				if (app.selectedGroupId != 0 && layerIdx == activeLayer)
				{
					// Subtle indicator that this is still the active fractal edited by settings panels.
					ImGui::Text("%s *", li.name.c_str());
				}
				else
				{
					ImGui::TextUnformatted(li.name.c_str());
				}
				if (li.isMask && !hasTargetAbove)
				{
					ImGui::SameLine(0.f, 4.f);
					ImGui::TextDisabled("(no target)");
				}
			}

			ImGui::TableSetColumnIndex(1);
			if (ImGui::Checkbox("##vis", &li.visible))
			{
				app.compositeDirty = true;
				app.history.recordRequested = true;
			}
			if (ImGui::IsItemHovered())
			{
				if (li.isMask)
					ImGui::SetTooltip("Enable or disable this mask. Hidden masks\ndo not affect the layer above and stop rendering.");
				else
					ImGui::SetTooltip("Visible. Hidden layers are left out of the\nimage and stop rendering.");
			}

			ImGui::TableSetColumnIndex(2);
			if (ImGui::Checkbox("##nav", &li.linkedNavigation))
				app.history.recordRequested = true;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Linked navigation: pan, zoom and rotate\nfollow the selected layer.");

			ImGui::TableSetColumnIndex(3);
			if (li.isMask)
			{
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("Mask");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Mask layer: its alpha channel masks the layer above it.\nRight-click -> Use as Mask to restore as a normal layer.");
			}
			else
			{
				ImGui::SetNextItemWidth(-FLT_MIN);
				int blendIndex = (int)li.blend;
				if (ImGui::Combo("##blend", &blendIndex, blendModeNames, (int)BlendMode::Count))
				{
					li.blend = (BlendMode)blendIndex;
					app.compositeDirty = true;
					app.history.recordRequested = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("How the layer is combined with the layers\nbehind it. Normal just covers them.");
			}

			ImGui::TableSetColumnIndex(4);
			if (li.isMask)
			{
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("Alpha");
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Mask layers use their alpha channel directly.");
			}
			else
			{
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::SliderFloat("##opacity", &li.opacity, 0.f, 1.f, "%.2f"))
					app.compositeDirty = true;
				if (ImGui::IsItemDeactivatedAfterEdit())
					app.history.recordRequested = true;
			}

			if (parentHidden)
				ImGui::PopStyleVar();
			ImGui::PopID();
		};

		// --- layer table ---------------------------------------------------
		const ImGuiTableFlags tableFlags = ImGuiTableFlags_RowBg |
			ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
		if (ImGui::BeginTable("##layers", 5, tableFlags))
		{
			ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Show", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("Link", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("Blend", ImGuiTableColumnFlags_WidthFixed, 115.f);
			ImGui::TableSetupColumn("Opacity", ImGuiTableColumnFlags_WidthFixed, 120.f);
			// Drawn by hand rather than with TableHeadersRow() so every header
			// can explain what its column does.
			ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
			headerWithTooltip(0, "Layer", "Click to select, Shift+click to multi-select,\ndouble-click to rename, drag to reorder or group.\nRight-click for more.");
			headerWithTooltip(1, "Show", "Visible. Hidden layers and groups are left out\nof the image and stop rendering.");
			headerWithTooltip(2, "Link", "Linked navigation: pan, zoom and rotate\nfollow the selected layer.");
			headerWithTooltip(3, "Blend", "How the layer or group is combined with the\nlayers behind it. Pass Through composites\ngrouped layers directly onto the outer stack.");
			headerWithTooltip(4, "Opacity", "How strongly the layer or group covers\nthe ones behind it.");

			// Front-most item first: the stack is stored back-to-front.
			for (int t = (int)drawTop.size() - 1; t >= 0; --t)
			{
				const TopLevelItem& item = drawTop[t];
				if (!item.isGroup)
				{
					drawLayerRow(item.layerIndex, t, -1, nullptr);
					continue;
				}

				LayerGroup& G = app.groups[item.groupIndex];
				const bool isSelected = (app.selectedGroupId == G.id);
				const bool isRenaming = (renamingIsGroup && renamingId == G.id);

				ImGui::PushID((int)(G.id & 0x7fffffff));
				ImGui::TableNextRow();
				ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(70, 95, 130, 40));

				ImGui::TableSetColumnIndex(0);
				const ImVec2 cellStart = ImGui::GetCursorScreenPos();
				const float nameCellRightEdge = cellStart.x + ImGui::GetContentRegionAvail().x;
				const float arrowWidth = rowHeight;

				if (isRenaming)
				{
					ImGui::SetCursorScreenPos(ImVec2(cellStart.x + arrowWidth + 2.f, cellStart.y));
					if (renameFocus)
					{
						ImGui::SetKeyboardFocusHere();
						renameFocus = false;
					}
					ImGui::SetNextItemWidth(-FLT_MIN);
					const bool committed = ImGui::InputText("##rename", renameBuffer, sizeof(renameBuffer),
						ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
					if (committed || ImGui::IsItemDeactivated())
					{
						std::string wanted(renameBuffer);
						if (!wanted.empty() && wanted != G.name)
						{
							G.name = uniqueGroupName(app, wanted);
							app.history.recordRequested = true;
						}
						renamingId = 0;
					}
				}
				else
				{
					const ImGuiSelectableFlags flags = ImGuiSelectableFlags_SpanAllColumns |
						ImGuiSelectableFlags_AllowItemOverlap;
					if (ImGui::Selectable("##row", isSelected, flags, ImVec2(0.f, rowHeight)))
					{
						app.selectedGroupId = G.id;
						if (activeLayer >= 0 && activeLayer < (int)layerVec.size())
							app.selectedLayerKeys = { layerVec[activeLayer]->historyKey };
					}
					ImGui::SetItemAllowOverlap();

					const ImVec2 rectMin = ImGui::GetItemRectMin();
					const ImVec2 rectMax = ImGui::GetItemRectMax();

					if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
						ImGui::GetIO().MousePos.x >= cellStart.x + arrowWidth &&
						ImGui::GetIO().MousePos.x < nameCellRightEdge)
					{
						renamingIsGroup = true;
						renamingId = G.id;
						renameFocus = true;
						std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", G.name.c_str());
					}

					if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
					{
						DragPayload payload{ true, G.id };
						ImGui::SetDragDropPayload(kDragPayloadType, &payload, sizeof(payload));
						ImGui::Text("[Group] %s", G.name.c_str());
						ImGui::EndDragDropSource();
					}

					if (ImGui::BeginDragDropTarget())
					{
						if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragPayloadType,
							ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
						{
							DragPayload dp{};
							std::memcpy(&dp, p->Data, sizeof(dp));
							const float h = std::max(1.f, rectMax.y - rectMin.y);
							const float relY = (ImGui::GetIO().MousePos.y - rectMin.y) / h;

							if (!dp.isGroup)
							{
								const bool hasVisibleChildren = (G.expanded && !item.childLayers.empty());
								if (relY < 0.25f)
								{
									// Drop ungrouped above this group.
									ImGui::GetWindowDrawList()->AddLine(
										ImVec2(tableMinX, rectMin.y), ImVec2(tableMaxX, rectMin.y), dropLineColor, 2.5f);
									if (p->IsDelivery())
									{
										op.kind = RowOp::DropLayer;
										op.layerKey = dp.id;
										op.groupId = 0;
										op.insertPos = t + 1;
									}
								}
								else if (relY > 0.75f && !hasVisibleChildren)
								{
									// Drop ungrouped below this collapsed/empty group.
									ImGui::GetWindowDrawList()->AddLine(
										ImVec2(tableMinX, rectMax.y), ImVec2(tableMaxX, rectMax.y), dropLineColor, 2.5f);
									if (p->IsDelivery())
									{
										op.kind = RowOp::DropLayer;
										op.layerKey = dp.id;
										op.groupId = 0;
										op.insertPos = t;
									}
								}
								else
								{
									// Drop into this group (at the top of its children).
									if (relY > 0.75f && hasVisibleChildren)
									{
										ImGui::GetWindowDrawList()->AddLine(
											ImVec2(tableMinX + kChildIndent, rectMax.y), ImVec2(tableMaxX, rectMax.y), dropLineColor, 2.5f);
									}
									else
									{
										ImGui::GetWindowDrawList()->AddRect(
											ImVec2(tableMinX, rectMin.y), ImVec2(tableMaxX, rectMax.y), dropLineColor, 0.f, 0, 2.0f);
									}
									if (p->IsDelivery())
									{
										op.kind = RowOp::DropLayer;
										op.layerKey = dp.id;
										op.groupId = G.id;
										op.insertPos = (int)item.childLayers.size();
									}
								}
							}
							else if (dp.id != G.id)
							{
								const bool hasVisibleChildren = (G.expanded && !item.childLayers.empty());
								const bool dropAbove = hasVisibleChildren || (relY < 0.5f);
								const float lineY = dropAbove ? rectMin.y : rectMax.y;
								ImGui::GetWindowDrawList()->AddLine(
									ImVec2(tableMinX, lineY), ImVec2(tableMaxX, lineY), dropLineColor, 2.5f);
								if (p->IsDelivery())
								{
									op.kind = RowOp::DropGroup;
									op.groupId = dp.id;
									op.insertPos = dropAbove ? t + 1 : t;
								}
							}
						}
						ImGui::EndDragDropTarget();
					}

					if (ImGui::BeginPopupContextItem("##groupmenu"))
					{
						if (ImGui::IsWindowAppearing())
							cachedClipKind = clipboardOps::inspectClipboard();
						app.selectedGroupId = G.id;
						const bool groupCanRemove = (layerVec.size() - item.childLayers.size() >= 1);
						if (ImGui::MenuItem("Copy Layer Group", "Ctrl+C"))
							clipboardOps::copyGroup(app, G.id);
						const bool canPaste = clipboardOps::canPasteKindIntoPanel(cachedClipKind, FocusPanel::Layers);
						if (ImGui::MenuItem(clipboardOps::pasteLabel(cachedClipKind), "Ctrl+V", false, canPaste))
							op.kind = RowOp::Paste;
						ImGui::Separator();
						if (ImGui::MenuItem("Add layer"))
						{
							op.kind = RowOp::AddLayerToGroup;
							op.groupId = G.id;
						}
						if (ImGui::MenuItem("Duplicate"))
						{
							op.kind = RowOp::DuplicateGroup;
							op.groupId = G.id;
						}
						if (ImGui::MenuItem("Rename"))
						{
							renamingIsGroup = true;
							renamingId = G.id;
							renameFocus = true;
							std::snprintf(renameBuffer, sizeof(renameBuffer), "%s", G.name.c_str());
						}
						if (ImGui::MenuItem("Move up", nullptr, false, t < (int)drawTop.size() - 1))
						{
							op.kind = RowOp::MoveGroupUp;
							op.groupId = G.id;
						}
						if (ImGui::MenuItem("Move down", nullptr, false, t > 0))
						{
							op.kind = RowOp::MoveGroupDown;
							op.groupId = G.id;
						}
						ImGui::Separator();
						if (ImGui::MenuItem("Ungroup", nullptr, false, !item.childLayers.empty()))
						{
							op.kind = RowOp::Ungroup;
							op.groupId = G.id;
						}
						if (ImGui::MenuItem("Delete", nullptr, false, groupCanRemove))
						{
							op.kind = RowOp::RemoveGroup;
							op.groupId = G.id;
						}
						ImGui::EndPopup();
					}

					// Collapse/expand arrow + group label overlaid on column 0.
					ImGui::SetCursorScreenPos(cellStart);
					ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
					if (ImGui::ArrowButton("##exp", G.expanded ? ImGuiDir_Down : ImGuiDir_Right))
						G.expanded = !G.expanded;
					ImGui::PopStyleColor();
					ImGui::SameLine(0.f, 4.f);
					ImGui::AlignTextToFramePadding();
					ImGui::TextUnformatted(G.name.c_str());
					if (!G.expanded || item.childLayers.empty())
					{
						ImGui::SameLine(0.f, 4.f);
						ImGui::TextDisabled("(%zu)", item.childLayers.size());
					}
				}

				ImGui::TableSetColumnIndex(1);
				if (ImGui::Checkbox("##vis", &G.visible))
				{
					app.compositeDirty = true;
					app.history.recordRequested = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Visible. Hidden groups leave all of their\nlayers out of the image and stop them rendering.");

				ImGui::TableSetColumnIndex(2);
				ImGui::BeginDisabled(item.childLayers.empty());
				bool allLinked = !item.childLayers.empty();
				for (const int childIdx : item.childLayers)
					if (!layerVec[childIdx]->linkedNavigation) { allLinked = false; break; }
				if (ImGui::Checkbox("##nav", &allLinked))
				{
					for (const int childIdx : item.childLayers)
						layerVec[childIdx]->linkedNavigation = allLinked;
					app.history.recordRequested = true;
				}
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip("Toggle linked navigation for all layers in this group.");
				ImGui::EndDisabled();

				ImGui::TableSetColumnIndex(3);
				ImGui::SetNextItemWidth(-FLT_MIN);
				int blendIndex = groupBlendToComboIndex(G.blend);
				if (ImGui::Combo("##blend", &blendIndex, groupBlendModeNames, groupBlendModeCount))
				{
					G.blend = comboIndexToGroupBlend(blendIndex);
					app.compositeDirty = true;
					app.history.recordRequested = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Pass Through blends each layer in the group directly\nonto the layers behind it. Any other mode composites\nthe group first, then blends the result as one layer.");

				ImGui::TableSetColumnIndex(4);
				ImGui::SetNextItemWidth(-FLT_MIN);
				if (ImGui::SliderFloat("##opacity", &G.opacity, 0.f, 1.f, "%.2f"))
					app.compositeDirty = true;
				if (ImGui::IsItemDeactivatedAfterEdit())
					app.history.recordRequested = true;

				ImGui::PopID();

				if (G.expanded)
				{
					for (int c = (int)item.childLayers.size() - 1; c >= 0; --c)
						drawLayerRow(item.childLayers[c], t, c, &G);
				}
			}
			ImGui::EndTable();
		}

		// Bottom-of-stack drop zone (active while dragging) so a layer or group
		// can always be dropped outside and below the bottom-most group.
		if (const ImGuiPayload* activeDrag = ImGui::GetDragDropPayload())
		{
			if (activeDrag->IsDataType(kDragPayloadType))
			{
				const float dropH = std::max(24.f, ImGui::GetContentRegionAvail().y);
				const ImVec2 zonePos = ImGui::GetCursorScreenPos();
				ImGui::InvisibleButton("##drop_bottom", ImVec2(-FLT_MIN, dropH));
				if (ImGui::BeginDragDropTarget())
				{
					if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kDragPayloadType,
						ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
					{
						DragPayload dp{};
						std::memcpy(&dp, p->Data, sizeof(dp));
						ImGui::GetWindowDrawList()->AddLine(
							ImVec2(tableMinX, zonePos.y), ImVec2(tableMaxX, zonePos.y), dropLineColor, 2.5f);
						if (p->IsDelivery())
						{
							if (!dp.isGroup)
							{
								op.kind = RowOp::DropLayer;
								op.layerKey = dp.id;
								op.groupId = 0;
								op.insertPos = 0;
							}
							else
							{
								op.kind = RowOp::DropGroup;
								op.groupId = dp.id;
								op.insertPos = 0;
							}
						}
					}
					ImGui::EndDragDropTarget();
				}
			}
		}

		if (ImGui::BeginPopupContextWindow("##layersbgmenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
		{
			if (ImGui::IsWindowAppearing())
				cachedClipKind = clipboardOps::inspectClipboard();
			const bool canPaste = clipboardOps::canPasteKindIntoPanel(cachedClipKind, FocusPanel::Layers);
			if (ImGui::MenuItem(clipboardOps::pasteLabel(cachedClipKind), "Ctrl+V", false, canPaste))
				op.kind = RowOp::Paste;
			ImGui::EndPopup();
		}

		const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		ImGui::End();

		// Applied after the loop: mutations would invalidate the table iteration.
		switch (op.kind)
		{
		case RowOp::AddLayerToGroup: addLayerToGroup(app, op.groupId); renamingId = 0; break;
		case RowOp::DuplicateLayer:  duplicateLayer(app, op.layerIndex); renamingId = 0; break;
		case RowOp::RemoveLayer:     requestRemoveLayer(app, op.layerIndex); renamingId = 0; break;
		case RowOp::MoveLayerUp:     moveLayer(app, op.layerIndex, +1); break;
		case RowOp::MoveLayerDown:   moveLayer(app, op.layerIndex, -1); break;
		case RowOp::ToggleMask:
			if (op.layerIndex >= 0 && op.layerIndex < (int)app.layers.size())
				setLayerMask(app, op.layerIndex, !app.layers[op.layerIndex]->isMask);
			break;
		case RowOp::WrapInGroup:     wrapLayerInGroup(app, op.layerIndex); renamingId = 0; break;
		case RowOp::RemoveFromGroup: removeLayerFromGroup(app, op.layerIndex); break;
		case RowOp::MoveIntoGroup:   moveLayerToGroup(app, op.layerIndex, op.groupId, op.atTop); break;
		case RowOp::DuplicateGroup:  duplicateGroup(app, op.groupId); renamingId = 0; break;
		case RowOp::RemoveGroup:     requestRemoveGroup(app, op.groupId); renamingId = 0; break;
		case RowOp::Ungroup:         ungroup(app, op.groupId); renamingId = 0; break;
		case RowOp::MoveGroupUp:     moveGroup(app, op.groupId, +1); break;
		case RowOp::MoveGroupDown:   moveGroup(app, op.groupId, -1); break;
		case RowOp::DropLayer:       dropLayer(app, op.layerKey, op.groupId, op.insertPos); renamingId = 0; break;
		case RowOp::DropGroup:       dropGroup(app, op.groupId, op.insertPos); renamingId = 0; break;
		case RowOp::Paste:           clipboardOps::pasteIntoPanel(app, FocusPanel::Layers, true); renamingId = 0; break;
		case RowOp::None:            break;
		}
		return focused;
	}
}
