#include "history.h"

#include <algorithm>

#include "layer_manager.h"
#include "layer_scheduler.h"
#include "log.h"

namespace
{
	// Make `fractal` the layer's fractal. The change is not recorded as a step
	// of its own, and nothing is propagated to linked layers: each layer the
	// step touched restores its own fractal.
	void restoreFractal(FractalLayer& L, const clFractalContainer& fractal)
	{
		clFractal& cf = L.cf;
		const clFractal previous = cf;
		cf = clFractal(fractal);
		cf.name = previous.name;
		unsigned changes = Change::Render | Change::Tonemap | Change::NoHistory;
		// The kernel only needs rebuilding if the code it is built from differs.
		bool sameMappingsCode = (cf.mappings.size() == previous.mappings.size());
		for (size_t i = 0; sameMappingsCode && i < cf.mappings.size(); ++i)
			sameMappingsCode = (cf.mappings[i].fragmentFile == previous.mappings[i].fragmentFile &&
				cf.mappings[i].fragmentEntry == previous.mappings[i].fragmentEntry &&
				cf.mappings[i].enabled == previous.mappings[i].enabled);
		const bool sameCode =
			cf.fractalCLFragmentFile == previous.fractalCLFragmentFile &&
			cf.fractalCLFragmentEntry == previous.fractalCLFragmentEntry &&
			cf.outsideColoringCLFragmentFile == previous.outsideColoringCLFragmentFile &&
			cf.outsideColoringCLFragmentEntry == previous.outsideColoringCLFragmentEntry &&
			cf.insideColoringCLFragmentFile == previous.insideColoringCLFragmentFile &&
			cf.insideColoringCLFragmentEntry == previous.insideColoringCLFragmentEntry &&
			sameMappingsCode &&
			cf.useDouble == previous.useDouble &&
			(cf.mode >= 1) == (previous.mode >= 1);
		if (sameCode)
		{
			cf.fullCLcode = previous.fullCLcode;
			cf.paramsFractalFile = previous.paramsFractalFile;
			cf.paramsFractalEntry = previous.paramsFractalEntry;
			cf.paramsInsideFile = previous.paramsInsideFile;
			cf.paramsInsideEntry = previous.paramsInsideEntry;
			cf.paramsOutsideFile = previous.paramsOutsideFile;
			cf.paramsOutsideEntry = previous.paramsOutsideEntry;
			cf.defaultParams = previous.defaultParams;
			cf.switchSpec = previous.switchSpec;
			for (size_t i = 0; i < cf.mappings.size(); ++i)
			{
				cf.mappings[i].paramsFile = previous.mappings[i].paramsFile;
				cf.mappings[i].paramsEntry = previous.mappings[i].paramsEntry;
				cf.mappings[i].defaultParams = previous.mappings[i].defaultParams;
			}
		}
		else
			changes |= Change::Code; // keeps the parameters restored from history
		if (cf.image.size != previous.image.size)
			changes |= Change::Size;
		L.markChanged(changes);
	}

	void applySnapshot(FractalLayer& L, const LayerSnapshot& snapshot)
	{
		L.recorded = snapshot.fractal;
		L.historyDirty = false;
		L.name = snapshot.name;
		L.visible = snapshot.visible;
		L.opacity = snapshot.opacity;
		L.blend = snapshot.blend;
		L.linkedNavigation = snapshot.linkedNavigation;
		L.groupId = snapshot.groupId;
		L.isMask = snapshot.isMask;
	}
}

void setLayerStack(AppState& app, const StackSnapshot& stack, uint64_t selectKey)
{
	const std::string stackName = stack.fractalName.empty() ? std::string("Untitled") : stack.fractalName;
	std::vector<std::unique_ptr<FractalLayer>> old = std::move(app.layers);
	std::vector<LayerGroup> oldGroups = std::move(app.groups);
	app.layers.clear();
	app.groups.clear();
	for (const LayerSnapshot& snapshot : stack.layers)
	{
		std::unique_ptr<FractalLayer> L;
		for (auto& lp : old)
			if (lp && lp->historyKey == snapshot.key) {
				L = std::move(lp);
				break;
			}
		if (L)
		{
			if (L->recorded != snapshot.fractal)
				restoreFractal(*L, *snapshot.fractal);
		}
		else
		{
			// Removed since, or from a file: a new layer with its own GPU
			// state, keeping the parameters it comes with.
			L = std::make_unique<FractalLayer>();
			L->historyKey = snapshot.key;
			L->cf = clFractal(*snapshot.fractal);
			L->startFromDefaults = false;
			logErr(LogLevel::Trace) << "[HISTORY] creating " << snapshot.name << "\n";
		}
		L->cf.name = stackName;
		applySnapshot(*L, snapshot);
		app.layers.push_back(std::move(L));
	}
	for (const GroupSnapshot& gs : stack.groups)
	{
		LayerGroup G;
		G.id = gs.id;
		G.name = gs.name;
		G.visible = gs.visible;
		G.opacity = gs.opacity;
		G.blend = gs.blend;
		G.expanded = gs.expanded;
		G.insertPos = gs.insertPos;
		// Preserve current UI fold state when an existing group survives undo/redo.
		for (const LayerGroup& og : oldGroups)
			if (og.id == gs.id) {
				G.expanded = og.expanded;
				break;
			}
		app.groups.push_back(std::move(G));
	}
	for (auto& lp : old)
		if (lp) {
			logErr(LogLevel::Trace) << "[HISTORY] removing " << lp->name << "\n";
			scheduler::releaseLayer(app, *lp);
		}
	app.activeLayer = 0;
	for (int i = 0; i < (int)app.layers.size(); i++)
		if (app.layers[i]->historyKey == selectKey)
			app.activeLayer = i;
	app.selectedGroupId = 0;
	if (stack.selectedGroupId != 0 && layers::findGroup(app, stack.selectedGroupId) != nullptr)
		app.selectedGroupId = stack.selectedGroupId;
	if (!app.layers.empty())
	{
		const uint64_t activeKey = app.layers[app.activeLayer]->historyKey;
		const bool keepMulti = (app.selectedGroupId == 0 && app.selectedLayerKeys.size() > 1 &&
			std::find(app.selectedLayerKeys.begin(), app.selectedLayerKeys.end(), activeKey) != app.selectedLayerKeys.end());
		if (!keepMulti)
			app.selectedLayerKeys = { activeKey };
		layers::sanitizeSelection(app);
	}
	else
	{
		app.selectedLayerKeys.clear();
	}
	app.blueNoiseDither = stack.blueNoiseDither;
	app.compositeDirty = true;
}

namespace
{
	// Make the layer stack what history step `target` holds.
	void restoreStep(AppState& app, int target, uint64_t selectKey)
	{
		StackHistory& h = app.history;
		h.index = target;
		setLayerStack(app, h.steps[target], selectKey);
		logOut(LogLevel::Trace) << "[HISTORY] at step " << h.index << " of " << h.steps.size() << "\n";
	}
}

void undo(AppState& app)
{
	app.history.requestedSteps--;
}

void redo(AppState& app)
{
	app.history.requestedSteps++;
}

void applyRequestedHistorySteps(AppState& app)
{
	StackHistory& h = app.history;
	const int requested = h.requestedSteps;
	h.requestedSteps = 0;
	if (requested == 0 || h.index < 0)
		return;
	const int target = std::clamp(h.index + requested, 0, (int)h.steps.size() - 1);
	if (target == h.index)
	{
		logOut(LogLevel::Trace) << "[HISTORY] nothing to " << (requested < 0 ? "undo" : "redo") << "\n";
		return;
	}
	// Select the layer the undone (or redone) step was made on, so what
	// changed is what the panels show. Undo selects a layer it brings back,
	// or the undone step's layer, unless it just removed that one (undoing a
	// duplicate): then the layer selected before.
	uint64_t selectKey = h.steps[target].activeKey;
	bool broughtBack = false;
	if (requested < 0)
	{
		auto exists = [&app](uint64_t key) {
			for (const auto& lp : app.layers)
				if (lp->historyKey == key) return true;
			return false;
		};
		for (const LayerSnapshot& layer : h.steps[target].layers)
		{
			if (!broughtBack && !exists(layer.key)) {
				selectKey = layer.key;
				broughtBack = true;
			}
			else if (!broughtBack && layer.key == h.steps[h.index].activeKey)
				selectKey = layer.key;
		}
	}
	restoreStep(app, target, selectKey);
	if (broughtBack)
		app.selectedGroupId = 0;
}

void recordHistoryStep(AppState& app)
{
	StackHistory& h = app.history;
	bool changed = h.recordRequested;
	for (const auto& lp : app.layers)
		changed = changed || (lp->historyDirty && !lp->pendingRemoval);
	if (!changed)
		return;
	h.recordRequested = false;
	StackSnapshot step;
	const std::vector<layers::TopLevelItem> topLevel = layers::buildTopLevel(app);
	for (const layers::TopLevelItem& item : topLevel)
	{
		if (!item.isGroup)
		{
			FractalLayer& L = *app.layers[item.layerIndex];
			if (L.pendingRemoval)
				continue;
			if (L.historyDirty || !L.recorded)
				L.recorded = std::make_shared<const clFractalContainer>(L.cf.toExport());
			L.historyDirty = false;
			step.layers.push_back({ L.historyKey, L.recorded, L.name, L.visible, L.opacity, L.blend, L.linkedNavigation, 0, L.isMask });
		}
		else
		{
			const LayerGroup& G = app.groups[item.groupIndex];
			if (G.pendingRemoval)
				continue;
			GroupSnapshot gs;
			gs.id = G.id;
			gs.name = G.name;
			gs.visible = G.visible;
			gs.opacity = G.opacity;
			gs.blend = G.blend;
			gs.expanded = G.expanded;
			gs.insertPos = (int)step.layers.size();
			for (const int childIdx : item.childLayers)
			{
				FractalLayer& L = *app.layers[childIdx];
				if (L.pendingRemoval)
					continue;
				if (L.historyDirty || !L.recorded)
					L.recorded = std::make_shared<const clFractalContainer>(L.cf.toExport());
				L.historyDirty = false;
				step.layers.push_back({ L.historyKey, L.recorded, L.name, L.visible, L.opacity, L.blend, L.linkedNavigation, G.id, L.isMask });
			}
			step.groups.push_back(std::move(gs));
		}
	}
	if (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size() && !app.layers[app.activeLayer]->pendingRemoval)
		step.activeKey = app.layers[app.activeLayer]->historyKey;
	else if (!step.layers.empty())
		step.activeKey = step.layers.back().key;
	if (app.selectedGroupId != 0)
	{
		for (const GroupSnapshot& gs : step.groups)
			if (gs.id == app.selectedGroupId)
				step.selectedGroupId = app.selectedGroupId;
	}
	step.blueNoiseDither = app.blueNoiseDither;
	if (app.activeLayer >= 0 && app.activeLayer < (int)app.layers.size() && !app.layers[app.activeLayer]->pendingRemoval)
		step.fractalName = app.layers[app.activeLayer]->cf.name;
	else if (!app.layers.empty())
		step.fractalName = app.layers[0]->cf.name;
	if (step.fractalName.empty())
		step.fractalName = "Untitled";
	// A change after an undo drops the steps that could have been redone.
	step.revision = h.nextRevision++;
	h.steps.resize(h.index + 1);
	h.steps.push_back(std::move(step));
	h.index++;
	if (h.markNextStepSaved)
	{
		h.savedRevision = h.steps[h.index].revision;
		h.markNextStepSaved = false;
	}
	logOut(LogLevel::Trace) << "[HISTORY] recorded step " << h.index << "\n";
}

namespace
{
	bool hasPendingHistoryChanges(const AppState& app)
	{
		if (app.history.recordRequested)
			return true;
		for (const auto& lp : app.layers)
		{
			if (!lp || lp->pendingRemoval)
				continue;
			if (lp->historyDirty)
				return true;
			if (lp->pendingChanges != Change::None && !(lp->pendingChanges & Change::NoHistory))
				return true;
			if (lp->needsStartup && lp->startFromDefaults)
				return true;
		}
		return false;
	}
}

void markHistorySaved(AppState& app)
{
	StackHistory& h = app.history;
	const bool hasCurrentStep = (h.index >= 0 && h.index < static_cast<int>(h.steps.size()));
	if (hasCurrentStep)
		h.savedRevision = h.steps[h.index].revision;
	h.markNextStepSaved = (!hasCurrentStep || hasPendingHistoryChanges(app));
}

bool hasUnsavedChanges(const AppState& app)
{
	const StackHistory& h = app.history;
	if (h.index < 0 || h.index >= static_cast<int>(h.steps.size()))
		return false;

	if (app.stackRequest.kind == StackRequest::Kind::Import)
		return true;
	if (app.stackRequest.kind == StackRequest::Kind::Replace && !app.stackRequest.markClean)
		return true;
	if (app.stackRequest.kind == StackRequest::Kind::New ||
		(app.stackRequest.kind == StackRequest::Kind::Replace && app.stackRequest.markClean))
	{
		return false;
	}

	if (h.steps[h.index].revision != h.savedRevision)
		return true;

	if (!h.markNextStepSaved && hasPendingHistoryChanges(app))
		return true;

	return false;
}
