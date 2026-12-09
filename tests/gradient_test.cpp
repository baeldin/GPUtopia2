#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <vector>

#include "cubic_spline.h"
#include "gradient.h"
#include "test_gradients.h"

namespace
{
	int gFailures = 0;

	void check(bool cond, const char* msg)
	{
		if (!cond)
		{
			std::cerr << "FAIL: " << msg << "\n";
			++gFailures;
		}
	}

	bool near(float a, float b, float eps = 1e-4f)
	{
		return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
	}

	void checkFiniteColor(const color& c, const char* ctx)
	{
		check(std::isfinite(c.r) && c.r >= 0.f && c.r <= 1.f, ctx);
		check(std::isfinite(c.g) && c.g >= 0.f && c.g <= 1.f, ctx);
		check(std::isfinite(c.b) && c.b >= 0.f && c.b <= 1.f, ctx);
		check(std::isfinite(c.a) && c.a >= 0.f && c.a <= 1.f, ctx);
	}

	void checkSortedInvariants(const Gradient& g)
	{
		check(g.nodeCount == static_cast<int>(g.nodeLocations.size()), "nodeCount matches nodeLocations");
		check(g.nodeCount == static_cast<int>(g.nodeColors.size()), "nodeCount matches nodeColors");
		check(g.nodeCount == static_cast<int>(g.nodeIndex.size()), "nodeCount matches nodeIndex");
		check(g.nodeCount == static_cast<int>(g.fillOrder.size()), "nodeCount matches fillOrder");
		check(g.nodeCount == static_cast<int>(g.nodeGroups.size()), "nodeCount matches nodeGroups");
		check(static_cast<int>(g.fineColors.size()) == g.fineLength, "fineColors size matches fineLength");
		check(static_cast<int>(g.fineColorsEnd.size()) == g.fineLength, "fineColorsEnd size matches fineLength");
		for (int i = 0; i < g.nodeCount; ++i)
		{
			check(g.nodeLocations[i] >= 0 && g.nodeLocations[i] < g.length, "location in [0, length)");
			check(g.nodeIndex[i] == i && g.fillOrder[i] == i, "identity index/fillOrder");
			checkFiniteColor(g.nodeColors[i], "node color valid");
			check(g.nodeGroups[i] >= 0, "node group id non-negative");
			if (g.nodeGroups[i] > 0)
				check(g.findGroup(g.nodeGroups[i]) != nullptr, "node group id exists in groups");
			if (i + 1 < g.nodeCount)
				check(g.nodeLocations[i] <= g.nodeLocations[i + 1], "nodeLocations sorted ascending");
		}
		for (const auto& grp : g.groups)
		{
			check(grp.id > 0, "group id positive");
			check(!grp.name.empty(), "group name non-empty");
			check(!g.groupMembers(grp.id).empty(), "group has at least one member");
		}
		for (const color& c : g.fineColors)
			checkFiniteColor(c, "fine color valid");
	}

	void testSplineMatchesLinearSolver()
	{
		const std::vector<float> xs = { 10.f, 50.f, 140.f, 220.f };
		const std::vector<color> cs = {
			color(0.1f, 0.8f, 0.2f),
			color(0.4f, 0.3f, 0.7f),
			color(0.6f, 0.5f, 0.4f),
			color(0.9f, 0.2f, 0.9f)
		};
		const auto cr = calculate_spline_coefficients(xs, { cs[0].r, cs[1].r, cs[2].r, cs[3].r });
		const auto cg = calculate_spline_coefficients(xs, { cs[0].g, cs[1].g, cs[2].g, cs[3].g });
		const auto cb = calculate_spline_coefficients(xs, { cs[0].b, cs[1].b, cs[2].b, cs[3].b });

		for (int i = 0; i <= 20; ++i)
		{
			const float x = xs[1] + (xs[2] - xs[1]) * (static_cast<float>(i) / 20.f);
			const color fast = splined_color(xs, cs, x);
			auto evalPoly = [x](const std::vector<double>& c) {
				double v = ((c[0] * x + c[1]) * x + c[2]) * x + c[3];
				return static_cast<float>(std::clamp(v, 0.0, 1.0));
			};
			check(near(fast.r, evalPoly(cr)), "hermite R matches polynomial solver");
			check(near(fast.g, evalPoly(cg)), "hermite G matches polynomial solver");
			check(near(fast.b, evalPoly(cb)), "hermite B matches polynomial solver");
		}

		// Exact endpoints
		const color atStart = splined_color(xs, cs, xs[1]);
		const color atEnd = splined_color(xs, cs, xs[2]);
		check(near(atStart.r, cs[1].r) && near(atStart.g, cs[1].g) && near(atStart.b, cs[1].b), "exact start endpoint");
		check(near(atEnd.r, cs[2].r) && near(atEnd.g, cs[2].g) && near(atEnd.b, cs[2].b), "exact end endpoint");

		// Degenerate zero-width interval must not produce NaN
		const float degenX[4] = { 100.f, 100.f, 100.f, 100.f };
		const color degenC = splined_color(degenX, cs.data(), 100.f);
		checkFiniteColor(degenC, "degenerate spline interval finite");
	}

	void testAddMoveRemoveNodes()
	{
		// Unsorted constructor input
		Gradient g(400,
			{ color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f) },
			{ 250, 50, 150 });
		checkSortedInvariants(g);
		check(g.nodeLocations[0] == 50 && near(g.nodeColors[0].g, 1.f), "constructor sorted node 0");
		check(g.nodeLocations[1] == 150 && near(g.nodeColors[1].b, 1.f), "constructor sorted node 1");
		check(g.nodeLocations[2] == 250 && near(g.nodeColors[2].r, 1.f), "constructor sorted node 2");

		// Add node in middle
		const int idxMid = g.addNode(100, color(0.5f, 0.5f, 0.5f));
		check(idxMid == 1, "addNode returns sorted index");
		check(g.nodeCount == 4, "addNode increments nodeCount");
		checkSortedInvariants(g);

		// Add node with out-of-range location and color -> clamped
		const int idxClamp = g.addNode(999, color(2.f, -1.f, 0.5f));
		check(idxClamp == 4, "addNode clamped to end");
		check(g.nodeLocations[idxClamp] == 399, "location clamped to length-1");
		check(near(g.nodeColors[idxClamp].r, 1.f) && near(g.nodeColors[idxClamp].g, 0.f), "color clamped to [0,1]");
		checkSortedInvariants(g);

		// Move node past multiple neighbors to the left
		g.nodeHighlight = idxClamp;
		const int movedLeft = g.moveNode(idxClamp, 10, color(0.2f, 0.4f, 0.6f));
		check(movedLeft == 0, "moveNode tracks index moving left across nodes");
		check(g.nodeHighlight == 0, "nodeHighlight follows moved node left");
		check(g.nodeLocations[0] == 10 && near(g.nodeColors[0].b, 0.6f), "moved node kept its color");
		checkSortedInvariants(g);

		// Move node past multiple neighbors to the right
		const int movedRight = g.moveNode(movedLeft, 300, color(0.2f, 0.4f, 0.6f));
		check(movedRight == 4, "moveNode tracks index moving right across nodes");
		check(g.nodeHighlight == 4, "nodeHighlight follows moved node right");
		check(g.nodeLocations[4] == 300 && near(g.nodeColors[4].b, 0.6f), "moved node right kept its color");
		checkSortedInvariants(g);

		// Remove nodes down to 1; refusing to remove the last node
		while (g.nodeCount > 1)
		{
			check(g.removeNode(0), "removeNode succeeds while nodeCount > 1");
			checkSortedInvariants(g);
		}
		check(!g.removeNode(0), "removeNode refuses to delete last remaining node");
		check(g.nodeCount == 1, "at least 1 node remains");
		// Single-node gradient is constant color
		for (int i = 0; i < g.fineLength; ++i)
		{
			check(near(g.fineColors[i].r, g.nodeColors[0].r), "1-node gradient constant R");
			check(near(g.fineColors[i].g, g.nodeColors[0].g), "1-node gradient constant G");
			check(near(g.fineColors[i].b, g.nodeColors[0].b), "1-node gradient constant B");
		}
	}

	void testDuplicateLocationsAndSmallCounts()
	{
		// 2 nodes
		Gradient g2(400, { color(1.f, 0.f, 0.f), color(0.f, 0.f, 1.f) }, { 50, 250 });
		checkSortedInvariants(g2);
		check(near(g2.get_color(50.f / 400.f).r, 1.f), "2-node hit node 0");
		check(near(g2.get_color(250.f / 400.f).b, 1.f), "2-node hit node 1");

		// Duplicate node locations
		Gradient gDup(400,
			{ color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f) },
			{ 100, 100, 300 });
		checkSortedInvariants(gDup);

		// All nodes at identical location
		Gradient gSame(400, { color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f) }, { 100, 100 });
		checkSortedInvariants(gSame);

		// Periodic wrapping for negative and > 1 inputs
		checkFiniteColor(g2.get_color(-0.25f), "negative xidx");
		checkFiniteColor(g2.get_color(1.25f), ">1 xidx");
		checkFiniteColor(g2.get_color(0.f), "0 xidx");
		checkFiniteColor(g2.get_color(1.f), "1 xidx");
		const color c0 = g2.get_color(0.f);
		const color c1 = g2.get_color(1.f);
		check(near(c0.r, c1.r) && near(c0.g, c1.g) && near(c0.b, c1.b), "periodic wrap at 0 and 1");
	}

	void testBuiltInPresetsAndExportRoundTrip()
	{
		const std::vector<const Gradient*> presets = {
			&uf_default, &standard_muted, &volcano_under_a_glacier,
			&volcano_under_a_glacier2, &undo_error, &jet,
			&CBR_coldhot, &nice_random, &test
		};
		for (const Gradient* p : presets)
		{
			checkSortedInvariants(*p);
			const gradientContainer exported = p->toExport();
			const Gradient reloaded(exported);
			checkSortedInvariants(reloaded);
			check(reloaded.nodeCount == p->nodeCount, "export/import preserves nodeCount");
			check(reloaded.length == p->length, "export/import preserves length");
			check(reloaded.nodeLocations == p->nodeLocations, "export/import preserves locations");
		}
	}

	void testInvertAndReverse()
	{
		// Invert: colors become 1 - c, fineColors invert symmetrically, double invert restores original.
		const Gradient orig = volcano_under_a_glacier2;
		Gradient g = orig;
		g.invert();
		checkSortedInvariants(g);
		check(g.nodeLocations == orig.nodeLocations, "invert preserves locations");
		for (int i = 0; i < g.nodeCount; ++i)
		{
			check(near(g.nodeColors[i].r, 1.f - orig.nodeColors[i].r), "invert node R");
			check(near(g.nodeColors[i].g, 1.f - orig.nodeColors[i].g), "invert node G");
			check(near(g.nodeColors[i].b, 1.f - orig.nodeColors[i].b), "invert node B");
		}
		for (int i = 0; i < g.fineLength; ++i)
		{
			check(near(g.fineColors[i].r, 1.f - orig.fineColors[i].r, 1e-3f), "invert fine R");
			check(near(g.fineColors[i].g, 1.f - orig.fineColors[i].g, 1e-3f), "invert fine G");
			check(near(g.fineColors[i].b, 1.f - orig.fineColors[i].b, 1e-3f), "invert fine B");
		}
		g.invert();
		check(g.nodeLocations == orig.nodeLocations, "double invert preserves locations");
		for (int i = 0; i < g.nodeCount; ++i)
		{
			check(near(g.nodeColors[i].r, orig.nodeColors[i].r), "double invert restores R");
			check(near(g.nodeColors[i].g, orig.nodeColors[i].g), "double invert restores G");
			check(near(g.nodeColors[i].b, orig.nodeColors[i].b), "double invert restores B");
		}

		// Reverse: mirrors locations across [0, length - 1], reverses color order, preserves spacing, double reverse restores original.
		Gradient r = orig;
		r.nodeHighlight = 1;
		r.reverse();
		checkSortedInvariants(r);
		check(r.nodeCount == orig.nodeCount, "reverse preserves nodeCount");
		check(r.nodeHighlight == orig.nodeCount - 2, "reverse mirrors nodeHighlight");
		for (int i = 0; i < r.nodeCount; ++i)
		{
			const int srcIdx = orig.nodeCount - 1 - i;
			check(r.nodeLocations[i] == (orig.length - 1) - orig.nodeLocations[srcIdx], "reverse mirrors location");
			check(near(r.nodeColors[i].r, orig.nodeColors[srcIdx].r), "reverse mirrors color R");
			check(near(r.nodeColors[i].g, orig.nodeColors[srcIdx].g), "reverse mirrors color G");
			check(near(r.nodeColors[i].b, orig.nodeColors[srcIdx].b), "reverse mirrors color B");
		}
		r.reverse();
		checkSortedInvariants(r);
		check(r.nodeLocations == orig.nodeLocations, "double reverse restores locations");
		check(r.nodeColors == orig.nodeColors, "double reverse restores colors");
		check(r.nodeHighlight == 1, "double reverse restores nodeHighlight");

		// Reverse with duplicate locations
		Gradient dup(400, { color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f) }, { 100, 100, 300 });
		const Gradient dupOrig = dup;
		dup.reverse();
		checkSortedInvariants(dup);
		check(dup.nodeLocations[0] == 99 && dup.nodeLocations[1] == 299 && dup.nodeLocations[2] == 299, "reverse duplicate locs");
		dup.reverse();
		check(dup.nodeLocations == dupOrig.nodeLocations && dup.nodeColors == dupOrig.nodeColors, "double reverse duplicate locs");
	}

	void testPerformance()
	{
		Gradient g = volcano_under_a_glacier2;
		const auto t0 = std::chrono::steady_clock::now();
		int idx = 2;
		for (int i = 0; i < 1000; ++i)
		{
			const int loc = (i * 37) % g.length;
			const float r = static_cast<float>(i % 100) / 99.f;
			idx = g.moveNode(idx, loc, color(r, 0.5f, 0.5f));
		}
		const auto t1 = std::chrono::steady_clock::now();
		const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
		std::cout << "1000 moveNode+fill calls took " << ms << " ms\n";
		check(ms < 500.0, "1000 moveNode+fill calls well under 500ms");
	}

	void testNodeGroups()
	{
		// 6 nodes at locations 20, 60, 110, 170, 230, 300
		const std::vector<color> cols = {
			color(1.f, 0.f, 0.f),
			color(0.f, 1.f, 0.f),
			color(0.f, 0.f, 1.f),
			color(1.f, 1.f, 0.f),
			color(1.f, 0.f, 1.f),
			color(0.f, 1.f, 1.f)
		};
		const std::vector<int> locs = { 20, 60, 110, 170, 230, 300 };
		Gradient g(400, cols, locs);
		checkSortedInvariants(g);

		// Creating a group requires >= 2 distinct valid nodes
		check(g.createGroup({}) == 0, "empty group rejected");
		check(g.createGroup({ 0 }) == 0, "single-node group rejected");
		check(g.createGroup({ 1, 1 }) == 0, "duplicate single node rejected");
		check(g.createGroup({ -1, 99 }) == 0, "out-of-range nodes rejected");
		check(g.groups.empty(), "no groups created on invalid inputs");

		// Create two distinct groups: Group A = {0@20, 2@110}, Group B = {3@170, 5@300}
		const int gA = g.createGroup({ 0, 2 }, "Warm");
		const int gB = g.createGroup({ 3, 5 }, "Cool");
		check(gA > 0 && gB > 0 && gA != gB, "two distinct groups created");
		check(g.groups.size() == 2, "gradient tracks two groups");
		check(g.groupOfNode(0) == gA && g.groupOfNode(2) == gA, "Group A membership");
		check(g.groupOfNode(3) == gB && g.groupOfNode(5) == gB, "Group B membership");
		check(g.groupOfNode(1) == 0 && g.groupOfNode(4) == 0, "ungrouped nodes remain ungrouped");
		checkSortedInvariants(g);

		// Move node 0 (Group A, at 20) to 70 (delta +50) and change ONLY its color.
		// Group A should move to {70, 160} (crossing ungrouped node 1@60!), preserving distance 90.
		// Node 2's color must remain unchanged (independent colors), Group B and ungrouped nodes stay fixed.
		std::vector<int> remap;
		const color newCol0(0.25f, 0.5f, 0.75f);
		const int moved0 = g.moveNode(0, 70, newCol0, &remap);
		checkSortedInvariants(g);
		check(moved0 == 1, "moved node 0 crossed node at 60 into index 1");
		check(remap.size() == 6 && remap[0] == 1 && remap[1] == 0 && remap[2] == 2, "remap matches new positions");
		check(g.nodeLocations[0] == 60 && g.groupOfNode(0) == 0, "ungrouped node at 60 untouched");
		check(g.nodeLocations[1] == 70 && g.groupOfNode(1) == gA, "Group A first member moved to 70");
		check(g.nodeLocations[2] == 160 && g.groupOfNode(2) == gA, "Group A second member moved to 160");
		check(g.nodeLocations[2] - g.nodeLocations[1] == 90, "Group A distance preserved (90)");
		check(near(g.nodeColors[1].r, 0.25f) && near(g.nodeColors[1].g, 0.5f) && near(g.nodeColors[1].b, 0.75f), "moved node color updated");
		check(near(g.nodeColors[2].r, 0.f) && near(g.nodeColors[2].g, 0.f) && near(g.nodeColors[2].b, 1.f), "other grouped node kept independent color");
		check(g.nodeLocations[3] == 170 && g.nodeLocations[5] == 300, "Group B untouched when Group A moved");

		// Boundary clamping at right edge: drag Group A's first member (at 70) to 380.
		// Group A span is 90, maxLoc is 399 -> max allowed start is 309 -> members become {309, 399}!
		const int clampedRight = g.moveNode(1, 380, newCol0, &remap);
		checkSortedInvariants(g);
		const std::vector<int> membersA = g.groupMembers(gA);
		check(membersA.size() == 2, "Group A still has 2 members after boundary clamp");
		check(g.nodeLocations[membersA[0]] == 309 && g.nodeLocations[membersA[1]] == 399, "Group A clamped cleanly at right edge");
		check(g.nodeLocations[membersA[1]] - g.nodeLocations[membersA[0]] == 90, "Group A distance preserved at right edge");
		check(clampedRight == membersA[0], "moveNode returned accurate index after crossing Group B");

		// Boundary clamping at left edge: drag Group A's second member (at 399) to 0.
		// Group A span is 90 -> clamped to {0, 90}!
		const int clampedLeft = g.moveNode(membersA[1], 0, g.nodeColors[membersA[1]]);
		checkSortedInvariants(g);
		const std::vector<int> membersALeft = g.groupMembers(gA);
		check(g.nodeLocations[membersALeft[0]] == 0 && g.nodeLocations[membersALeft[1]] == 90, "Group A clamped cleanly at left edge");
		check(g.nodeLocations[membersALeft[1]] - g.nodeLocations[membersALeft[0]] == 90, "Group A distance preserved at left edge");
		check(clampedLeft == membersALeft[1], "moveNode returned accurate index after moving left across all nodes");

		// setGroupStartLocation & moveGroup on Group B ({170, 300}, span 130)
		check(g.setGroupStartLocation(gB, 200, &remap), "setGroupStartLocation moves Group B");
		checkSortedInvariants(g);
		int minB = 0, maxB = 0;
		check(g.groupBounds(gB, minB, maxB) && minB == 200 && maxB == 330, "Group B moved to [200, 330]");
		check(!g.setGroupStartLocation(gB, 200), "no-op setGroupStartLocation returns false");
		check(g.moveGroup(gB, 500), "moveGroup clamps at right boundary");
		check(g.groupBounds(gB, minB, maxB) && minB == 269 && maxB == 399, "Group B clamped to [269, 399] preserving span 130");

		// Reverse preserves group membership and mirrored spans; double reverse restores exact state
		const Gradient beforeRev = g;
		g.reverse();
		checkSortedInvariants(g);
		int revMinA = 0, revMaxA = 0, revMinB = 0, revMaxB = 0;
		check(g.groupBounds(gA, revMinA, revMaxA) && (revMaxA - revMinA) == 90, "reverse preserves Group A span");
		check(g.groupBounds(gB, revMinB, revMaxB) && (revMaxB - revMinB) == 130, "reverse preserves Group B span");
		g.reverse();
		check(g == beforeRev, "double reverse restores exact gradient including groups");

		// JSON export/import round-trip preserves groups, nodeGroups, and locations
		const json exportedJson = g.toExport();
		const Gradient reloaded(exportedJson.get<gradientContainer>());
		checkSortedInvariants(reloaded);
		check(reloaded.length == g.length, "JSON round-trip preserves length");
		check(reloaded.nodeLocations == g.nodeLocations, "JSON round-trip preserves locations");
		check(reloaded.nodeGroups == g.nodeGroups, "JSON round-trip preserves nodeGroups");
		check(reloaded.groups == g.groups, "JSON round-trip preserves groups");
		check(reloaded == Gradient(g.toExport()), "JSON round-trip matches toExport() gradient");
		check(reloaded.groups.size() == 2 && reloaded.findGroup(gA)->name == "Warm" && reloaded.findGroup(gB)->name == "Cool",
			"JSON round-trip preserves group names and IDs");

		// Legacy JSON without nodeGroups / groups fields loads cleanly
		json legacyJson;
		legacyJson["name"] = "Legacy";
		legacyJson["length"] = 400;
		legacyJson["colors"] = exportedJson["colors"];
		legacyJson["indices"] = exportedJson["indices"];
		const Gradient fromLegacy(legacyJson.get<gradientContainer>());
		checkSortedInvariants(fromLegacy);
		check(fromLegacy.groups.empty(), "legacy JSON loads with no groups");

		// Rename, addNodesToGroup, addNode (ungrouped), ungroupNodes, removeNode pruning, deleteGroup
		check(g.renameGroup(gA, "Fire"), "renameGroup updates name");
		check(g.findGroup(gA)->name == "Fire", "renamed group name persisted");
		check(g.renameGroup(gA, ""), "empty rename falls back to default name");
		check(g.findGroup(gA)->name == ("Group " + std::to_string(gA)), "fallback group name applied");

		const int inserted = g.addNode(150, color(0.5f, 0.5f, 0.5f));
		check(g.groupOfNode(inserted) == 0, "newly added node is ungrouped");
		check(g.addNodesToGroup(gA, { inserted }), "addNodesToGroup adds node to Group A");
		check(g.groupOfNode(inserted) == gA, "node now belongs to Group A");

		check(g.ungroupNodes({ inserted }), "ungroupNodes removes node from Group A");
		check(g.groupOfNode(inserted) == 0, "ungrouped node has group 0");

		// Deleting all members of Group B via removeNode prunes Group B
		while (!g.groupMembers(gB).empty())
			check(g.removeNode(g.groupMembers(gB).front()), "removeNode succeeds for Group B member");
		checkSortedInvariants(g);
		check(g.findGroup(gB) == nullptr, "empty group pruned after all its members are removed");
		check(g.groups.size() == 1 && g.findGroup(gA) != nullptr, "Group A still intact");

		check(g.deleteGroup(gA), "deleteGroup removes Group A");
		check(g.groups.empty(), "all groups cleared after deleteGroup");
		checkSortedInvariants(g);
	}

	void testSharpSeparation()
	{
		const color black(0.f, 0.f, 0.f);
		const color white(1.f, 1.f, 1.f);

		// User scenario: two nodes at 10 (black) and 12 (white)
		Gradient g(400, { black, white }, { 10, 12 });
		checkSortedInvariants(g);

		// 10 -> 11: still interpolated from black (11) to white (12)
		int idx = g.moveNode(0, 11, black);
		check(idx == 0, "moving 10->11 keeps index 0");
		check(g.nodeLocations[0] == 11 && g.nodeLocations[1] == 12, "locations are 11, 12");
		const color mid11_12 = g.get_color(11.5f / 400.f);
		check(near(mid11_12.r, 0.5f, 1e-2f), "11, 12 is interpolated at 11.5");
		check(near(g.get_color(11.f / 400.f).r, 0.f), "11, 12 is black at 11");
		check(near(g.get_color(12.f / 400.f).r, 1.f), "11, 12 is white at 12");

		// 11 -> 12: sharp cut at 12 from black (left) to white (right)
		idx = g.moveNode(idx, 12, black);
		check(idx == 0, "moving 11->12 retains index 0 (black stays before white)");
		check(g.nodeLocations[0] == 12 && g.nodeLocations[1] == 12, "locations are 12, 12");
		check(near(g.nodeColors[0].r, 0.f) && near(g.nodeColors[1].r, 1.f), "order retained: black then white");
		check(near(g.fineColorsEnd[11].r, 0.f), "12- end of segment 11 is exact black");
		check(near(g.fineColors[12].r, 1.f), "12+ start of segment 12 is exact white");
		check(near(g.get_color(11.999f / 400.f).r, 0.f, 1e-2f), "just left of 12 is black");
		check(near(g.get_color(12.000f / 400.f).r, 1.f, 1e-2f), "at 12 is white");
		check(near(g.get_color_cubic_at(12.f, true).r, 0.f), "cubic left limit at 12 is black");
		check(near(g.get_color_cubic_at(12.f, false).r, 1.f), "cubic right limit at 12 is white");

		// 12 -> 13: order swaps -> interpolation from white (12) to black (13)
		idx = g.moveNode(idx, 13, black);
		check(idx == 1, "moving 12->13 swaps order to index 1");
		check(g.nodeLocations[0] == 12 && g.nodeLocations[1] == 13, "locations are 12, 13");
		check(near(g.nodeColors[0].r, 1.f) && near(g.nodeColors[1].r, 0.f), "order swapped: white then black");
		check(near(g.get_color(12.f / 400.f).r, 1.f), "12, 13 is white at 12");
		check(near(g.get_color(12.5f / 400.f).r, 0.5f, 1e-2f), "12, 13 interpolates at 12.5");
		check(near(g.get_color(13.f / 400.f).r, 0.f), "12, 13 is black at 13");

		// 13 -> 12 (from the other side): sharp cut at 12 from white (left) to black (right)
		idx = g.moveNode(idx, 12, black);
		check(idx == 1, "moving 13->12 retains index 1 (white stays before black)");
		check(g.nodeLocations[0] == 12 && g.nodeLocations[1] == 12, "locations are 12, 12");
		check(near(g.nodeColors[0].r, 1.f) && near(g.nodeColors[1].r, 0.f), "order retained: white then black");
		check(near(g.fineColorsEnd[11].r, 1.f), "12- end of segment 11 is exact white");
		check(near(g.fineColors[12].r, 0.f), "12+ start of segment 12 is exact black");
		check(near(g.get_color(11.999f / 400.f).r, 1.f, 1e-2f), "just left of 12 is white");
		check(near(g.get_color(12.000f / 400.f).r, 0.f, 1e-2f), "at 12 is black");

		// 12 -> 11: swaps back to black (11) -> white (12)
		idx = g.moveNode(idx, 11, black);
		check(idx == 0, "moving 12->11 swaps back to index 0");
		check(near(g.nodeColors[0].r, 0.f) && near(g.nodeColors[1].r, 1.f), "order swapped back: black then white");

		// Moving the right node left onto the left node and past it works symmetrically
		int rIdx = g.moveNode(1, 11, white);
		check(rIdx == 1 && near(g.fineColorsEnd[10].r, 0.f) && near(g.fineColors[11].r, 1.f),
			"right node onto left node keeps black->white sharp cut");
		rIdx = g.moveNode(rIdx, 10, white);
		check(rIdx == 0 && near(g.nodeColors[0].r, 1.f) && near(g.nodeColors[1].r, 0.f),
			"right node past left node swaps to white->black");
		rIdx = g.moveNode(rIdx, 11, white);
		check(rIdx == 0 && near(g.fineColorsEnd[10].r, 1.f) && near(g.fineColors[11].r, 0.f),
			"moving back onto 11 keeps white->black sharp cut");

		// Adjacent node 1 unit away from a sharp cut: left node color of the cut must NOT vanish
		Gradient tight(400, { white, black, white }, { 11, 12, 12 });
		checkSortedInvariants(tight);
		check(near(tight.get_color(11.0f / 400.f).r, 1.f), "tight cut: 11 is white");
		check(near(tight.get_color(11.5f / 400.f).r, 0.5f, 1e-2f), "tight cut: 11.5 interpolates white->black");
		check(near(tight.get_color(11.999f / 400.f).r, 0.f, 1e-2f), "tight cut: 11.999 reaches black");
		check(near(tight.get_color(12.0f / 400.f).r, 1.f), "tight cut: 12.0 jumps sharply to white");

		// Sharp cut at wrap seam x = 0
		Gradient seam(400, { black, white }, { 0, 0 });
		checkSortedInvariants(seam);
		check(near(seam.fineColorsEnd[399].r, 0.f), "seam cut: 400- (0-) is black");
		check(near(seam.fineColors[0].r, 1.f), "seam cut: 0+ is white");
		check(near(seam.get_color(399.999f / 400.f).r, 0.f, 1e-2f), "seam cut: just before wrap is black");
		check(near(seam.get_color(0.0f).r, 1.f, 1e-2f), "seam cut: at 0 is white");

		// Tangents do not leak across a sharp cut: changing right-side color must not change left-side curve
		Gradient t1(400,
			{ color(0.f, 0.f, 0.f), color(0.4f, 0.4f, 0.4f), color(0.6f, 0.6f, 0.6f), color(1.f, 1.f, 1.f) },
			{ 0, 100, 100, 200 });
		Gradient t2(400,
			{ color(0.f, 0.f, 0.f), color(0.4f, 0.4f, 0.4f), color(0.95f, 0.95f, 0.95f), color(1.f, 1.f, 1.f) },
			{ 0, 100, 100, 200 });
		for (int x = 0; x < 100; ++x)
		{
			check(near(t1.fineColors[x].r, t2.fineColors[x].r, 1e-5f), "left side of sharp cut unaffected by right side color");
			check(near(t1.fineColorsEnd[x].r, t2.fineColorsEnd[x].r, 1e-5f), "left side end of sharp cut unaffected by right side color");
		}

		// Grouped sharp cut moves together across other nodes preserving cut order
		Gradient gCut(400, { black, white, color(0.5f, 0.f, 0.f) }, { 20, 20, 100 });
		const int cutGrp = gCut.createGroup({ 0, 1 }, "Cut");
		check(cutGrp > 0, "coincident nodes can be grouped");
		check(gCut.setGroupStartLocation(cutGrp, 150), "grouped sharp cut moved past node at 100");
		checkSortedInvariants(gCut);
		check(gCut.nodeLocations[0] == 100 && gCut.nodeLocations[1] == 150 && gCut.nodeLocations[2] == 150,
			"grouped sharp cut relocated to 150");
		check(near(gCut.fineColorsEnd[149].r, 0.f) && near(gCut.fineColors[150].r, 1.f),
			"grouped sharp cut preserved black->white order after crossing node");
	}

	void testAlphaChannel()
	{
		// Spline interpolation of alpha matches polynomial solver.
		const std::vector<float> xs = { 10.f, 50.f, 140.f, 220.f };
		const std::vector<color> cs = {
			color(0.2f, 0.3f, 0.4f, 0.1f),
			color(0.5f, 0.6f, 0.7f, 0.35f),
			color(0.8f, 0.4f, 0.2f, 0.85f),
			color(0.1f, 0.9f, 0.5f, 0.95f)
		};
		const auto ca = calculate_spline_coefficients(xs, { cs[0].a, cs[1].a, cs[2].a, cs[3].a });
		for (int i = 0; i <= 20; ++i)
		{
			const float x = xs[1] + (xs[2] - xs[1]) * (static_cast<float>(i) / 20.f);
			const color fast = splined_color(xs, cs, x);
			const double v = ((ca[0] * x + ca[1]) * x + ca[2]) * x + ca[3];
			check(near(fast.a, static_cast<float>(std::clamp(v, 0.0, 1.0))), "hermite A matches polynomial solver");
		}

		// Gradient with varying alpha: add, move, clamp, operator==
		Gradient g(400,
			{ color(1.f, 0.f, 0.f, 0.f), color(0.f, 1.f, 0.f, 0.5f), color(0.f, 0.f, 1.f, 1.f) },
			{ 0, 150, 300 });
		checkSortedInvariants(g);
		check(near(g.get_color(0.f).a, 0.f), "alpha at node 0 is 0");
		check(near(g.get_color(150.f / 400.f).a, 0.5f), "alpha at node 1 is 0.5");
		check(near(g.get_color(300.f / 400.f).a, 1.f), "alpha at node 2 is 1");

		// Adding node clamps alpha to [0, 1]
		const int clampedIdx = g.addNode(200, color(0.5f, 0.5f, 0.5f, -0.5f));
		check(near(g.nodeColors[clampedIdx].a, 0.f), "negative alpha clamped to 0");
		const int movedIdx = g.moveNode(clampedIdx, 220, color(0.5f, 0.5f, 0.5f, 1.7f));
		check(near(g.nodeColors[movedIdx].a, 1.f), "alpha > 1 clamped to 1");
		check(g.removeNode(movedIdx), "removed temp alpha node");

		// Sharp cut in alpha at coincident nodes
		Gradient cut(400, { color(1.f, 1.f, 1.f, 0.f), color(1.f, 1.f, 1.f, 1.f) }, { 100, 100 });
		checkSortedInvariants(cut);
		check(near(cut.fineColorsEnd[99].a, 0.f), "alpha sharp cut left limit is 0");
		check(near(cut.fineColors[100].a, 1.f), "alpha sharp cut right limit is 1");
		check(near(cut.get_color(99.999f / 400.f).a, 0.f, 1e-2f), "alpha just left of cut is 0");
		check(near(cut.get_color(100.f / 400.f).a, 1.f, 1e-2f), "alpha at cut is 1");

		// invert() preserves alpha; invertAlpha() inverts alpha and preserves RGB; resetAlpha() resets to 1
		const Gradient orig = g;
		g.invert();
		for (int i = 0; i < g.nodeCount; ++i)
		{
			check(near(g.nodeColors[i].r, 1.f - orig.nodeColors[i].r), "invert flips R");
			check(near(g.nodeColors[i].a, orig.nodeColors[i].a), "invert preserves alpha");
		}
		g.invert();
		check(g == orig, "double invert restores gradient with alpha");

		g.invertAlpha();
		check(g != orig, "operator!= detects alpha-only difference");
		for (int i = 0; i < g.nodeCount; ++i)
		{
			check(near(g.nodeColors[i].r, orig.nodeColors[i].r), "invertAlpha preserves R");
			check(near(g.nodeColors[i].a, 1.f - orig.nodeColors[i].a), "invertAlpha flips alpha");
		}
		g.invertAlpha();
		check(g == orig, "double invertAlpha restores exact alpha");

		// reverse() mirrors alpha along with RGB
		g.reverse();
		checkSortedInvariants(g);
		check(near(g.nodeColors[0].a, 1.f) && near(g.nodeColors[1].a, 0.5f) && near(g.nodeColors[2].a, 0.f),
			"reverse mirrors alpha");
		g.reverse();
		check(g == orig, "double reverse restores gradient with alpha");

		// JSON export/import round-trip preserves alpha
		const json exportedJson = g.toExport();
		check(exportedJson.contains("alphas") && exportedJson["alphas"].size() == 3, "non-opaque gradient exports alphas");
		const Gradient reloaded(exportedJson.get<gradientContainer>());
		checkSortedInvariants(reloaded);
		for (int i = 0; i < g.nodeCount; ++i)
			check(near(reloaded.nodeColors[i].a, g.nodeColors[i].a), "JSON round-trip preserves alpha");

		// resetAlpha(1.f) makes all nodes opaque and omits alphas array on export
		g.resetAlpha(1.f);
		for (int i = 0; i < g.nodeCount; ++i)
			check(near(g.nodeColors[i].a, 1.f), "resetAlpha sets all node alphas to 1");
		const gradientContainer opaqueExport = g.toExport();
		check(opaqueExport.alphas.empty(), "opaque gradient omits alphas in export");

		// Legacy JSON without alphas defaults all node alphas to 1.0
		json legacyJson;
		legacyJson["name"] = "LegacyNoAlpha";
		legacyJson["length"] = 400;
		legacyJson["colors"] = exportedJson["colors"];
		legacyJson["indices"] = exportedJson["indices"];
		const Gradient fromLegacy(legacyJson.get<gradientContainer>());
		checkSortedInvariants(fromLegacy);
		for (int i = 0; i < fromLegacy.nodeCount; ++i)
			check(near(fromLegacy.nodeColors[i].a, 1.f), "legacy JSON defaults alpha to 1.0");
	}

	void testShift()
	{
		// normalizeShift / wrapShift edge cases
		check(near(Gradient::normalizeShift(0.f), 0.f), "normalizeShift(0) == 0");
		check(near(Gradient::normalizeShift(-0.f), 0.f), "normalizeShift(-0) == 0");
		check(near(Gradient::normalizeShift(0.25f), 0.25f), "normalizeShift(0.25) == 0.25");
		check(near(Gradient::normalizeShift(1.f), 1.f), "normalizeShift(1) preserves 1.0");
		check(near(Gradient::normalizeShift(-0.25f), 0.75f), "normalizeShift(-0.25) wraps to 0.75");
		check(near(Gradient::normalizeShift(1.25f), 0.25f), "normalizeShift(1.25) wraps to 0.25");
		check(near(Gradient::normalizeShift(std::numeric_limits<float>::quiet_NaN()), 0.f), "normalizeShift(NaN) == 0");
		check(near(Gradient::normalizeShift(std::numeric_limits<float>::infinity()), 0.f), "normalizeShift(Inf) == 0");
		check(near(Gradient::wrapShift(1.f), 0.f), "wrapShift(1) == 0");
		check(near(Gradient::wrapShift(-0.25f), 0.75f), "wrapShift(-0.25) == 0.75");

		// 4-color gradient: red@0, green@100, blue@200, white@300
		Gradient g(400,
			{ color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f), color(1.f, 1.f, 1.f) },
			{ 0, 100, 200, 300 });
		const int grp = g.createGroup({ 0, 1 }, "RG");
		check(grp > 0, "group created before shift");
		const Gradient orig = g;

		// Non-destructive shift by +0.25: shifts colors right by 0.25 without altering nodes or groups.
		g.setShift(0.25f);
		checkSortedInvariants(g);
		check(g != orig, "operator!= detects shift-only difference");
		check(g.nodeLocations == orig.nodeLocations, "shift preserves authored nodeLocations");
		check(g.nodeColors == orig.nodeColors, "shift preserves authored nodeColors");
		check(g.nodeGroups == orig.nodeGroups && g.groups == orig.groups, "shift preserves node groups");
		check(g.fineColors == orig.fineColors && g.fineColorsEnd == orig.fineColorsEnd, "shift keeps unshifted fine tables");

		// Lookup at x evaluates orig at x - 0.25 (wrapping):
		// x=0.25 -> red, x=0.50 -> green, x=0.75 -> blue, x=0.0 -> white
		check(near(g.get_color(0.25f).r, 1.f) && near(g.get_color(0.25f).g, 0.f), "shift 0.25: red moved to 0.25");
		check(near(g.get_color(0.50f).g, 1.f) && near(g.get_color(0.50f).r, 0.f), "shift 0.25: green moved to 0.50");
		check(near(g.get_color(0.75f).b, 1.f) && near(g.get_color(0.75f).g, 0.f), "shift 0.25: blue moved to 0.75");
		check(near(g.get_color(0.00f).r, 1.f) && near(g.get_color(0.00f).g, 1.f) && near(g.get_color(0.00f).b, 1.f),
			"shift 0.25: white wrapped to 0.00");

		// get_color and get_color_cubic match orig(x - shift) across arbitrary fractional shifts
		g.setShift(0.137f);
		for (int i = 0; i < 20; ++i)
		{
			const float x = static_cast<float>(i) / 20.f;
			const color shifted = g.get_color(x);
			const color expected = orig.get_color(x - 0.137f);
			check(near(shifted.r, expected.r, 1e-4f) &&
				near(shifted.g, expected.g, 1e-4f) &&
				near(shifted.b, expected.b, 1e-4f), "get_color matches unshifted(x - shift)");
			const color shiftedCubic = g.get_color_cubic(x);
			const color expectedCubic = orig.get_color_cubic(x - 0.137f);
			check(near(shiftedCubic.r, expectedCubic.r, 1e-4f) &&
				near(shiftedCubic.g, expectedCubic.g, 1e-4f) &&
				near(shiftedCubic.b, expectedCubic.b, 1e-4f), "get_color_cubic matches unshifted(x - shift)");
		}

		// Sharp cut stays exact under an arbitrary non-integer fractional shift!
		Gradient cut(400, { color(0.f, 0.f, 0.f), color(1.f, 1.f, 1.f) }, { 12, 12 });
		cut.setShift(0.253f); // 101.2 gradient units -> cut moves to 12/400 + 0.253 = 0.283
		check(near(cut.get_color(0.283f - 1e-4f).r, 0.f, 1e-2f), "shifted sharp cut left side is black");
		check(near(cut.get_color(0.283f + 1e-4f).r, 1.f, 1e-2f), "shifted sharp cut right side is white");

		// reverse() mirrors shift (0.25 -> 0.75) and double reverse restores exact gradient & shift
		g.setShift(0.25f);
		const Gradient beforeRev = g;
		g.reverse();
		check(near(g.shift, 0.75f), "reverse mirrors shift 0.25 -> 0.75");
		g.reverse();
		check(g == beforeRev, "double reverse restores exact gradient including shift");

		// JSON export/import round-trip preserves shift; legacy JSON without shift defaults to 0.0
		g.setShift(0.375f);
		const json exportedJson = g.toExport();
		check(exportedJson.contains("shift") && near(exportedJson["shift"].get<float>(), 0.375f), "export includes shift");
		const Gradient reloaded(exportedJson.get<gradientContainer>());
		checkSortedInvariants(reloaded);
		check(near(reloaded.shift, 0.375f), "JSON round-trip preserves shift");
		check(reloaded == Gradient(g.toExport()), "JSON round-trip matches exported gradient");

		json legacyJson = exportedJson;
		legacyJson.erase("shift");
		const Gradient fromLegacy(legacyJson.get<gradientContainer>());
		check(fromLegacy.shift == 0.f, "legacy JSON without shift defaults to 0.0");
	}
}

int main()
{
	testSplineMatchesLinearSolver();
	testAddMoveRemoveNodes();
	testDuplicateLocationsAndSmallCounts();
	testBuiltInPresetsAndExportRoundTrip();
	testInvertAndReverse();
	testNodeGroups();
	testSharpSeparation();
	testAlphaChannel();
	testShift();
	testPerformance();

	if (gFailures > 0)
	{
		std::cerr << gFailures << " check(s) failed\n";
		return 1;
	}
	std::cout << "All gradient tests passed.\n";
	return 0;
}
