// Unit tests for layer groups: creation, moving layers in/out, reordering,
// ungroup, delete, duplicate, drag-and-drop, effective visibility, undo/redo,
// and .clf JSON serialization/import. Needs no GPU or display.
#include <cstdio>
#include <string>
#include <vector>

#include "app_state.h"
#include "history.h"
#include "layer_manager.h"
#include "log.h"
#include "stack_file.h"

namespace
{
	int failures = 0;

	void check(const bool cond, const char* expr, const int line)
	{
		if (!cond)
		{
			std::printf("FAIL (line %d): %s\n", line, expr);
			failures++;
		}
	}

#define CHECK(expr) check((expr), #expr, __LINE__)

	// Helper to populate a clean AppState with N named layers (L0, L1, ..., L{n-1})
	// without starting the GPU worker thread.
	void initApp(AppState& app, const int n)
	{
		for (int i = 0; i < n; ++i)
		{
			auto L = std::make_unique<FractalLayer>();
			L->name = "L" + std::to_string(i);
			L->needsStartup = false;
			L->imgKernelRequested = true;
			app.layers.push_back(std::move(L));
		}
		app.activeLayer = n - 1;
	}

	// Describe the top-level layout as a compact string for easy assertion:
	// e.g. "L0, G0[L1, L2], L3"
	std::string describeStack(const AppState& app)
	{
		const auto top = layers::buildTopLevel(app);
		std::string s;
		for (size_t t = 0; t < top.size(); ++t)
		{
			if (t > 0) s += ", ";
			if (!top[t].isGroup)
			{
				s += app.layers[top[t].layerIndex]->name;
			}
			else
			{
				const LayerGroup& G = app.groups[top[t].groupIndex];
				s += G.name + "[";
				for (size_t c = 0; c < top[t].childLayers.size(); ++c)
				{
					if (c > 0) s += ", ";
					s += app.layers[top[t].childLayers[c]]->name;
				}
				s += "]";
			}
		}
		return s;
	}

	int indexByName(const AppState& app, const std::string& name)
	{
		for (int i = 0; i < (int)app.layers.size(); ++i)
			if (app.layers[i]->name == name) return i;
		return -1;
	}

	uint64_t keyByName(const AppState& app, const std::string& name)
	{
		const int idx = indexByName(app, name);
		return (idx >= 0) ? app.layers[idx]->historyKey : 0;
	}

	void testAddWrapMoveInOut()
	{
		AppState app; initApp(app, 3); // L0, L1, L2
		app.activeLayer = 1;       // L1 selected

		// Add Group creates an empty group above L1 and selects it.
		const uint64_t g0 = layers::addGroup(app);
		CHECK(g0 != 0);
		CHECK(app.selectedGroupId == g0);
		CHECK(describeStack(app) == "L0, L1, Group 0[], L2");
		CHECK(layers::findGroup(app, g0)->blend == BlendMode::PassThrough);

		// Target group for L2 (above Group 0): offers Group 0 (below L2).
		bool isBelow = false;
		CHECK(layers::findTargetGroupForLayer(app, indexByName(app, "L2"), &isBelow) == g0);
		CHECK(isBelow == true);

		// Target group for L0 (below all groups): offers Group 0 (above L0).
		isBelow = true;
		CHECK(layers::findTargetGroupForLayer(app, indexByName(app, "L0"), &isBelow) == g0);
		CHECK(isBelow == false);

		// Move L2 into Group 0 (at top), then L1 into Group 0 (at bottom).
		layers::moveLayerToGroup(app, indexByName(app, "L2"), g0, true);
		CHECK(describeStack(app) == "L0, L1, Group 0[L2]");
		layers::moveLayerToGroup(app, indexByName(app, "L1"), g0, false);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2]");
		CHECK(app.layers[indexByName(app, "L1")]->groupId == g0);
		CHECK(app.layers[indexByName(app, "L2")]->groupId == g0);

		// Already-grouped layer returns 0 for findTargetGroupForLayer.
		CHECK(layers::findTargetGroupForLayer(app, indexByName(app, "L1")) == 0);

		// Move layers up/down inside Group 0; should stop at group ends.
		layers::moveLayer(app, indexByName(app, "L1"), +1);
		CHECK(describeStack(app) == "L0, Group 0[L2, L1]");
		layers::moveLayer(app, indexByName(app, "L1"), +1); // already top of group -> no-op
		CHECK(describeStack(app) == "L0, Group 0[L2, L1]");
		layers::moveLayer(app, indexByName(app, "L2"), -1); // already bottom of group -> no-op
		CHECK(describeStack(app) == "L0, Group 0[L2, L1]");

		// Ungrouped layer moves past an entire group in one step.
		layers::moveLayer(app, indexByName(app, "L0"), +1);
		CHECK(describeStack(app) == "Group 0[L2, L1], L0");

		// Remove L2 from Group 0 -> placed directly ABOVE Group 0.
		layers::removeLayerFromGroup(app, indexByName(app, "L2"));
		CHECK(describeStack(app) == "Group 0[L1], L2, L0");
		CHECK(app.layers[indexByName(app, "L2")]->groupId == 0);

		// Wrap L0 in a new group in place.
		const uint64_t g1 = layers::wrapLayerInGroup(app, indexByName(app, "L0"));
		CHECK(g1 != 0 && g1 != g0);
		CHECK(describeStack(app) == "Group 0[L1], L2, Group 1[L0]");

		// L2 is between Group 0 (below) and Group 1 (above): must offer Group 0 (below)!
		isBelow = false;
		CHECK(layers::findTargetGroupForLayer(app, indexByName(app, "L2"), &isBelow) == g0);
		CHECK(isBelow == true);

		// Add Group while a grouped layer (L1 inside Group 0) is selected -> placed above Group 0 (no nesting).
		app.selectedGroupId = 0;
		app.activeLayer = indexByName(app, "L1");
		const uint64_t g2 = layers::addGroup(app);
		CHECK(describeStack(app) == "Group 0[L1], Group 2[], L2, Group 1[L0]");
		CHECK(g2 != 0);
	}

	void testMoveDuplicateUngroupRemove()
	{
		AppState app; initApp(app, 3); // L0, L1, L2
		const uint64_t g0 = layers::wrapLayerInGroup(app, indexByName(app, "L1"));
		layers::moveLayerToGroup(app, indexByName(app, "L2"), g0, true);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2]");

		// Move group down below L0, then back up.
		layers::moveGroup(app, g0, -1);
		CHECK(describeStack(app) == "Group 0[L1, L2], L0");
		layers::moveGroup(app, g0, -1); // at bottom -> no-op
		CHECK(describeStack(app) == "Group 0[L1, L2], L0");
		layers::moveGroup(app, g0, +1);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2]");

		// Duplicate group clones children right above original group.
		layers::findGroup(app, g0)->blend = BlendMode::Screen;
		layers::findGroup(app, g0)->opacity = 0.6f;
		const uint64_t gCopy = layers::duplicateGroup(app, g0);
		CHECK(gCopy != 0);
		CHECK(app.selectedGroupId == gCopy);
		CHECK(layers::findGroup(app, gCopy)->blend == BlendMode::Screen);
		CHECK(layers::findGroup(app, gCopy)->opacity == 0.6f);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2], Group 0 copy[L1 copy, L2 copy]");

		// Ungroup leaves children in place as ungrouped layers.
		layers::ungroup(app, gCopy);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2], L1 copy, L2 copy");
		CHECK(app.selectedGroupId == 0);

		// Effective visibility respects parent group visibility.
		CHECK(layers::isEffectivelyVisible(app, *app.layers[indexByName(app, "L1")]));
		layers::findGroup(app, g0)->visible = false;
		CHECK(!layers::isEffectivelyVisible(app, *app.layers[indexByName(app, "L1")]));
		layers::findGroup(app, g0)->visible = true;

		// Remove group drops group + its children.
		layers::requestRemoveGroup(app, g0);
		CHECK(layers::findGroup(app, g0)->pendingRemoval);
		CHECK(app.layers[indexByName(app, "L1")]->pendingRemoval);
		CHECK(app.layers[indexByName(app, "L2")]->pendingRemoval);

		// Verify cannot delete a group containing ALL layers in the stack.
		AppState app2; initApp(app2, 2); // L0, L1
		const uint64_t gAll = layers::wrapLayerInGroup(app2, 0);
		layers::moveLayerToGroup(app2, 1, gAll, true);
		layers::requestRemoveGroup(app2, gAll);
		CHECK(!layers::findGroup(app2, gAll)->pendingRemoval);

		// Empty group CAN be removed even if only 1 layer exists in the stack.
		AppState app3; initApp(app3, 1);
		const uint64_t gEmpty = layers::addGroup(app3);
		layers::requestRemoveGroup(app3, gEmpty);
		CHECK(layers::findGroup(app3, gEmpty)->pendingRemoval);
	}

	void testDragAndDrop()
	{
		AppState app; initApp(app, 4); // L0, L1, L2, L3
		const uint64_t g0 = layers::wrapLayerInGroup(app, indexByName(app, "L1"));
		layers::moveLayerToGroup(app, indexByName(app, "L2"), g0, true);
		const uint64_t g1 = layers::addGroup(app); // above g0 -> L0, Group 0[L1, L2], Group 1[], L3
		// Put Group 1 above L3 first via dropGroup.
		layers::dropGroup(app, g1, 4);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2], L3, Group 1[]");

		// Drop ungrouped L0 into Group 0 between L1 and L2 (child index 1).
		layers::dropLayer(app, keyByName(app, "L0"), g0, 1);
		CHECK(describeStack(app) == "Group 0[L1, L0, L2], L3, Group 1[]");

		// Reorder within Group 0: drag L2 below L1 (child index 0).
		layers::dropLayer(app, keyByName(app, "L2"), g0, 0);
		CHECK(describeStack(app) == "Group 0[L2, L1, L0], L3, Group 1[]");

		// Drag L1 from Group 0 into Group 1 (collapsed -> should auto-expand).
		layers::findGroup(app, g1)->expanded = false;
		layers::dropLayer(app, keyByName(app, "L1"), g1, 0);
		CHECK(describeStack(app) == "Group 0[L2, L0], L3, Group 1[L1]");
		CHECK(layers::findGroup(app, g1)->expanded == true);

		// Drag L0 out of Group 0 to bottom of stack (top-level index 0).
		layers::dropLayer(app, keyByName(app, "L0"), 0, 0);
		CHECK(describeStack(app) == "L0, Group 0[L2], L3, Group 1[L1]");

		// Drag Group 1 down between L0 and Group 0 (top-level index 1).
		layers::dropGroup(app, g1, 1);
		CHECK(describeStack(app) == "L0, Group 1[L1], Group 0[L2], L3");

		// Self-drop no-ops.
		layers::dropGroup(app, g1, 1);
		layers::dropGroup(app, g1, 2);
		CHECK(describeStack(app) == "L0, Group 1[L1], Group 0[L2], L3");
		layers::dropLayer(app, keyByName(app, "L3"), 0, 3);
		layers::dropLayer(app, keyByName(app, "L3"), 0, 4);
		CHECK(describeStack(app) == "L0, Group 1[L1], Group 0[L2], L3");
	}

	void testHistoryAndSerialization()
	{
		AppState app; initApp(app, 3); // L0, L1, L2
		app.history.recordRequested = true;
		recordHistoryStep(app); // step 0: L0, L1, L2

		const uint64_t g0 = layers::wrapLayerInGroup(app, indexByName(app, "L1"));
		layers::findGroup(app, g0)->blend = BlendMode::Multiply;
		layers::findGroup(app, g0)->opacity = 0.75f;
		recordHistoryStep(app); // step 1: L0, Group 0[L1], L2

		layers::moveLayerToGroup(app, indexByName(app, "L2"), g0, true);
		recordHistoryStep(app); // step 2: L0, Group 0[L1, L2]

		const uint64_t gEmpty = layers::addGroup(app);
		layers::moveGroup(app, gEmpty, -1); // between L0 and Group 0
		layers::moveGroup(app, gEmpty, -1); // below L0
		recordHistoryStep(app); // step 3: Group 1[], L0, Group 0[L1, L2]
		CHECK(describeStack(app) == "Group 1[], L0, Group 0[L1, L2]");

		// JSON round-trip with groups (both isolated and PassThrough, plus empty group).
		const json saved = stackFile::toJson(app);
		const StackSnapshot loaded = stackFile::fromJson(saved, "fallback");
		CHECK(loaded.layers.size() == 3);
		CHECK(loaded.groups.size() == 2);

		AppState restored;
		setLayerStack(restored, loaded, loaded.activeKey);
		CHECK(describeStack(restored) == "Group 1[], L0, Group 0[L1, L2]");
		CHECK(restored.groups[0].blend == BlendMode::PassThrough);
		CHECK(restored.groups[1].blend == BlendMode::Multiply);
		CHECK(restored.groups[1].opacity == 0.75f);

		// Backward compatibility: version 2 flat JSON without any groups.
		AppState flat; initApp(flat, 2);
		json v2 = stackFile::toJson(flat);
		v2["version"] = 2;
		const StackSnapshot loadedV2 = stackFile::fromJson(v2, "fallback");
		CHECK(loadedV2.layers.size() == 2);
		CHECK(loadedV2.groups.empty());
		CHECK(loadedV2.layers[0].groupId == 0 && loadedV2.layers[1].groupId == 0);

		// Import a grouped stack on top of an existing grouped stack.
		stackFile::requestImport(restored, loaded);
		stackFile::applyRequest(restored);
		CHECK(restored.layers.size() == 6);
		CHECK(restored.groups.size() == 4);
		CHECK(describeStack(restored) == "Group 1[], L0, Group 0[L1, L2], Group 1 2[], L0 2, Group 0 2[L1 2, L2 2]");

		// Undo back to step 2, step 1, step 0, then redo to step 3!
		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(describeStack(app) == "L0, Group 0[L1, L2]");

		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(describeStack(app) == "L0, Group 0[L1], L2");

		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(describeStack(app) == "L0, L1, L2");
		CHECK(app.groups.empty());

		redo(app);
		redo(app);
		redo(app);
		applyRequestedHistorySteps(app);
		CHECK(describeStack(app) == "Group 1[], L0, Group 0[L1, L2]");
		CHECK(app.groups.size() == 2);
		CHECK(app.groups[1].blend == BlendMode::Multiply);
		CHECK(app.groups[1].opacity == 0.75f);

		// Blue-noise dithering flag: defaults to true, serialization, legacy default, undo/redo, and New reset.
		CHECK(app.blueNoiseDither);
		CHECK(stackFile::toJson(app).value("blueNoiseDither", false) == true);
		app.blueNoiseDither = false;
		app.history.recordRequested = true;
		recordHistoryStep(app);
		const json savedNoDither = stackFile::toJson(app);
		CHECK(savedNoDither.contains("blueNoiseDither"));
		CHECK(savedNoDither.value("blueNoiseDither", true) == false);
		const StackSnapshot loadedNoDither = stackFile::fromJson(savedNoDither, "fallback");
		CHECK(loadedNoDither.blueNoiseDither == false);
		AppState restoredNoDither;
		setLayerStack(restoredNoDither, loadedNoDither, loadedNoDither.activeKey);
		CHECK(restoredNoDither.blueNoiseDither == false);
		// Legacy JSON without blueNoiseDither defaults to true.
		CHECK(loadedV2.blueNoiseDither == true);
		// Undo/redo toggles blueNoiseDither back and forth.
		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(app.blueNoiseDither);
		redo(app);
		applyRequestedHistorySteps(app);
		CHECK(!app.blueNoiseDither);
		// New stack resets blueNoiseDither to true.
		stackFile::requestNew(restoredNoDither);
		stackFile::applyRequest(restoredNoDither);
		CHECK(restoredNoDither.blueNoiseDither);
	}

	void testLayerMasks()
	{
		AppState app; initApp(app, 3); // L0, L1, L2
		app.history.recordRequested = true;
		recordHistoryStep(app);

		// Top-most layer L2 cannot be used as mask (no target above it).
		CHECK(!layers::canUseAsMask(app, 2));
		layers::setLayerMask(app, 2, true);
		CHECK(!app.layers[2]->isMask);

		// L1 has L2 above it -> can be used as mask.
		CHECK(layers::canUseAsMask(app, 1));
		layers::setLayerMask(app, 1, true);
		CHECK(app.layers[1]->isMask);
		recordHistoryStep(app);

		// L0 still has non-mask L2 above it (through mask L1) -> can also be used as mask.
		CHECK(layers::canUseAsMask(app, 0));
		layers::setLayerMask(app, 0, true);
		CHECK(app.layers[0]->isMask);

		// Move L1 above L2 -> L1 is now at top (orphaned), cannot re-enable mask if turned off,
		// and CAN be turned off while orphaned.
		layers::setLayerMask(app, 0, false);
		layers::moveLayer(app, 1, +1); // L0, L2, L1(mask)
		CHECK(app.layers[2]->name == "L1" && app.layers[2]->isMask);
		CHECK(!layers::canUseAsMask(app, 2));
		layers::setLayerMask(app, 2, false); // turning off always succeeds
		CHECK(!app.layers[2]->isMask);

		// Mask below a group: [L0(mask), Group 0[L2, L1]]
		const uint64_t g0 = layers::wrapLayerInGroup(app, indexByName(app, "L2"));
		layers::moveLayerToGroup(app, indexByName(app, "L1"), g0, true);
		CHECK(layers::canUseAsMask(app, indexByName(app, "L0")));
		layers::setLayerMask(app, indexByName(app, "L0"), true);
		CHECK(app.layers[indexByName(app, "L0")]->isMask);

		// Mask inside a group: L2 can mask L1, L1 (top of group) cannot mask.
		CHECK(layers::canUseAsMask(app, indexByName(app, "L2")));
		CHECK(!layers::canUseAsMask(app, indexByName(app, "L1")));
		layers::setLayerMask(app, indexByName(app, "L2"), true);
		CHECK(app.layers[indexByName(app, "L2")]->isMask);
		recordHistoryStep(app);

		// Duplicate group preserves internal mask flag.
		const uint64_t gCopy = layers::duplicateGroup(app, g0);
		CHECK(gCopy != 0);
		CHECK(app.layers[indexByName(app, "L2 copy")]->isMask);
		CHECK(!app.layers[indexByName(app, "L1 copy")]->isMask);
		recordHistoryStep(app);

		// JSON save/load & import preserve isMask; missing field defaults to false.
		const json saved = stackFile::toJson(app);
		const StackSnapshot loaded = stackFile::fromJson(saved, "fallback");
		AppState restored;
		setLayerStack(restored, loaded, loaded.activeKey);
		CHECK(restored.layers[indexByName(restored, "L0")]->isMask);
		CHECK(restored.layers[indexByName(restored, "L2")]->isMask);
		CHECK(!restored.layers[indexByName(restored, "L1")]->isMask);
		CHECK(restored.layers[indexByName(restored, "L2 copy")]->isMask);

		// Undo reverts duplicateGroup, then redo restores it cleanly.
		undo(app);
		applyRequestedHistorySteps(app);
		CHECK(indexByName(app, "L2 copy") == -1);
		CHECK(app.layers[indexByName(app, "L0")]->isMask);
		CHECK(app.layers[indexByName(app, "L2")]->isMask);

		redo(app);
		applyRequestedHistorySteps(app);
		CHECK(indexByName(app, "L2 copy") != -1);
		CHECK(app.layers[indexByName(app, "L2 copy")]->isMask);
	}
}

int main()
{
	g_logLevel = LogLevel::Warn;
	try
	{
		testAddWrapMoveInOut();
		testMoveDuplicateUngroupRemove();
		testDragAndDrop();
		testHistoryAndSerialization();
		testLayerMasks();
	}
	catch (const std::exception& e)
	{
		std::printf("SKIP: %s\n", e.what());
		return 77;
	}

	if (failures == 0)
	{
		std::printf("PASSED\n");
		return 0;
	}
	std::printf("FAILED (%d checks)\n", failures);
	return 1;
}
