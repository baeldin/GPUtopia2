#include <chrono>
#include <cmath>
#include <iostream>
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
	}

	void checkSortedInvariants(const Gradient& g)
	{
		check(g.nodeCount == static_cast<int>(g.nodeLocations.size()), "nodeCount matches nodeLocations");
		check(g.nodeCount == static_cast<int>(g.nodeColors.size()), "nodeCount matches nodeColors");
		check(g.nodeCount == static_cast<int>(g.nodeIndex.size()), "nodeCount matches nodeIndex");
		check(g.nodeCount == static_cast<int>(g.fillOrder.size()), "nodeCount matches fillOrder");
		check(static_cast<int>(g.fineColors.size()) == g.fineLength, "fineColors size matches fineLength");
		for (int i = 0; i < g.nodeCount; ++i)
		{
			check(g.nodeLocations[i] >= 0 && g.nodeLocations[i] < g.length, "location in [0, length)");
			check(g.nodeIndex[i] == i && g.fillOrder[i] == i, "identity index/fillOrder");
			checkFiniteColor(g.nodeColors[i], "node color valid");
			if (i + 1 < g.nodeCount)
				check(g.nodeLocations[i] <= g.nodeLocations[i + 1], "nodeLocations sorted ascending");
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
}

int main()
{
	testSplineMatchesLinearSolver();
	testAddMoveRemoveNodes();
	testDuplicateLocationsAndSmallCounts();
	testBuiltInPresetsAndExportRoundTrip();
	testInvertAndReverse();
	testPerformance();

	if (gFailures > 0)
	{
		std::cerr << gFailures << " check(s) failed\n";
		return 1;
	}
	std::cout << "All gradient tests passed.\n";
	return 0;
}
