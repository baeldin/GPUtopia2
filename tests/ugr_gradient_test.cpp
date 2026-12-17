#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "app_state.h"
#include "gradient.h"
#include "gradient_browser.h"
#include "gradient_ugr.h"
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

	bool near(float a, float b, float eps = 1.f / 255.f + 1e-4f)
	{
		return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
	}

	bool colorsNear(const color& a, const color& b, float eps = 1.f / 255.f + 1e-4f)
	{
		return near(a.r, b.r, eps) && near(a.g, b.g, eps) && near(a.b, b.b, eps) && near(a.a, b.a, eps);
	}

	void testColorAndIndexHelpers()
	{
		// Exact 24-bit round-trip for boundary and arbitrary channel values
		const uint32_t samples[] = { 0u, 1u, 255u, 256u, 65535u, 65536u, 8716288u, 16121855u, 46591u, 16777215u };
		for (uint32_t v : samples)
		{
			const color c = ugr::ugrIntToColor(v);
			check(ugr::colorToUgrInt(c) == v, "24-bit UF color integer round-trips exactly");
		}

		// Out-of-range channel clamping
		const color clamped(1.5f, -0.2f, 0.5f, 2.f);
		const uint32_t encoded = ugr::colorToUgrInt(clamped);
		check((encoded & 0xFFu) == 255u, "colorToUgrInt clamps R > 1 to 255");
		check(((encoded >> 8) & 0xFFu) == 0u, "colorToUgrInt clamps G < 0 to 0");
		check(((encoded >> 16) & 0xFFu) == 128u, "colorToUgrInt rounds B=0.5 to 128");

		// Cyclic index wrapping
		check(ugr::wrapUgrIndex(0) == 0, "wrapUgrIndex(0) == 0");
		check(ugr::wrapUgrIndex(399) == 399, "wrapUgrIndex(399) == 399");
		check(ugr::wrapUgrIndex(400) == 0, "wrapUgrIndex(400) == 0");
		check(ugr::wrapUgrIndex(412) == 12, "wrapUgrIndex(412) == 12");
		check(ugr::wrapUgrIndex(-1) == 399, "wrapUgrIndex(-1) == 399");
		check(ugr::wrapUgrIndex(-42) == 358, "wrapUgrIndex(-42) == 358");
		check(ugr::wrapUgrIndex(-800) == 0, "wrapUgrIndex(-800) == 0");
		check(ugr::wrapUgrIndex(-805) == 395, "wrapUgrIndex(-805) == 395");
	}

	void testParseStandardAndMultiUgr()
	{
		const std::string ugrText =
			"\xEF\xBB\xBF" // UTF-8 BOM
			"; Top-level comment line\r\n"
			"comment {\r\n"
			"  Top-level comment block { with nested braces }\r\n"
			"}\r\n"
			"Default { ; inline comment\r\n"
			"gradient:\r\n"
			"  title=\"Default ; Classic\" smooth=yes index=0 color=8716288 index=100\r\n"
			"  color=16121855 index=200 color=46591 index=300 color=156\r\n"
			"opacity:\r\n"
			"  smooth=no index=0 opacity=255\r\n"
			"}\r\n"
			"\r\n"
			"Second Gradient\r\n"
			"{\r\n"
			"comment {\r\n"
			"  Internal comment block ignored\r\n"
			"}\r\n"
			"GRADIENT:\r\n"
			"  TITLE=\"Escaped \\\"Quote\\\" & \\\\Slash\\\\ \\\r\n"
			"Continued\" SMOOTH = NO, INDEX = 10 COLOR = 255, INDEX = 210 COLOR = 16711680\r\n"
			"OPACITY:\r\n"
			"  SMOOTH=no INDEX=0 OPACITY=128\r\n"
			"}\r\n"
			"\r\n"
			"BrokenEntry {\r\n"
			"gradient:\r\n"
			"  title=\"No Nodes Here\" smooth=yes\r\n"
			"}\r\n"
			"\r\n"
			"LegacyUnquoted {\r\n"
			"gradient:\r\n"
			"  title=My Legacy Title smooth=yes,\r\n"
			"  index = 0 color = 0\r\n"
			"  index = 200 color = 16777215\r\n"
			"}\r\n";

		const ugr::UgrParseResult res = ugr::parseUgrText(ugrText);
		check(res.ok(), "multi-gradient UGR parses successfully");
		check(res.entries.size() == 3, "parsed 3 valid gradients and skipped 1 empty entry");
		check(res.warnings.size() == 1, "recorded 1 warning for malformed entry");

		if (res.entries.size() == 3)
		{
			// Entry 0: Default
			const auto& e0 = res.entries[0];
			check(e0.identifier == "Default", "entry 0 identifier");
			check(e0.title == "Default ; Classic", "entry 0 title preserves ';' inside quotes");
			check(e0.smooth, "entry 0 smooth=yes");
			check(!e0.hasOpacity, "entry 0 opaque");
			check(e0.gradient.length == 400, "entry 0 length 400");
			check(e0.gradient.nodeCount == 4, "entry 0 has 4 nodes");
			check(e0.gradient.nodeLocations == std::vector<int>({ 0, 100, 200, 300 }), "entry 0 locations");
			check(ugr::colorToUgrInt(e0.gradient.nodeColors[0]) == 8716288u, "entry 0 node 0 color");
			check(ugr::colorToUgrInt(e0.gradient.nodeColors[1]) == 16121855u, "entry 0 node 1 color");
			check(ugr::colorToUgrInt(e0.gradient.nodeColors[2]) == 46591u, "entry 0 node 2 color");
			check(ugr::colorToUgrInt(e0.gradient.nodeColors[3]) == 156u, "entry 0 node 3 color");
			check(near(e0.gradient.nodeColors[0].a, 1.f), "entry 0 alpha 1.0");

			// Entry 1: Second Gradient with escaped title, line continuation, uniform opacity 128
			const auto& e1 = res.entries[1];
			check(e1.identifier == "Second Gradient", "entry 1 identifier with brace on next line");
			check(e1.title == "Escaped \"Quote\" & \\Slash\\ Continued", "entry 1 unescaped title with line continuation");
			check(!e1.smooth, "entry 1 smooth=no");
			check(e1.hasOpacity, "entry 1 hasOpacity true");
			check(e1.gradient.nodeCount == 2, "entry 1 has 2 nodes");
			check(e1.gradient.nodeLocations == std::vector<int>({ 10, 210 }), "entry 1 locations");
			check(near(e1.gradient.nodeColors[0].r, 1.f) && near(e1.gradient.nodeColors[0].b, 0.f), "entry 1 node 0 red");
			check(near(e1.gradient.nodeColors[1].r, 0.f) && near(e1.gradient.nodeColors[1].b, 1.f), "entry 1 node 1 blue");
			check(near(e1.gradient.nodeColors[0].a, 128.f / 255.f), "entry 1 uniform alpha applied to node 0");
			check(near(e1.gradient.nodeColors[1].a, 128.f / 255.f), "entry 1 uniform alpha applied to node 1");

			// Entry 2: Unquoted title
			const auto& e2 = res.entries[2];
			check(e2.identifier == "LegacyUnquoted", "entry 2 identifier");
			check(e2.title == "My Legacy Title", "entry 2 unquoted title parsed cleanly");
			check(e2.gradient.nodeCount == 2, "entry 2 has 2 nodes");
		}

		// Invalid/empty inputs fail cleanly
		const ugr::UgrParseResult emptyRes = ugr::parseUgrText("; only comments\n");
		check(!emptyRes.ok() && !emptyRes.error.empty(), "comment-only text returns error");
	}

	void testNegativeIndicesRotationAndClosing400()
	{
		// Negative wrapped indices (standard UF rotated gradient)
		const std::string negText =
			"RotatedUF {\n"
			"gradient:\n"
			"  title=\"RotatedUF\" smooth=yes index=-42 color=255 index=58 color=65280\n"
			"  index=158 color=16711680 index=258 color=16777215\n"
			"}\n";
		const ugr::UgrParseResult negRes = ugr::parseUgrText(negText);
		check(negRes.ok() && negRes.entries.size() == 1, "negative-index UF gradient parses");
		if (negRes.ok())
		{
			const Gradient& g = negRes.entries[0].gradient;
			check(g.nodeLocations == std::vector<int>({ 58, 158, 258, 358 }), "negative -42 wraps cleanly to 358");
			check(ugr::colorToUgrInt(g.nodeColors[3]) == 255u, "wrapped node at 358 retains red color");
		}

		// Explicit rotation keyword
		const std::string rotText =
			"WithRotation {\n"
			"gradient:\n"
			"  title=\"WithRotation\" smooth=yes rotation=100 index=0 color=255 index=200 color=16711680\n"
			"}\n";
		const ugr::UgrParseResult rotRes = ugr::parseUgrText(rotText);
		check(rotRes.ok(), "rotation keyword gradient parses");
		if (rotRes.ok())
		{
			check(near(rotRes.entries[0].gradient.shift, 0.25f, 1e-4f), "rotation=100 maps to shift 0.25");
		}

		// Redundant closing index=400 with same color as index=0 is dropped cleanly
		const std::string close400Text =
			"Closed400 {\n"
			"gradient:\n"
			"  title=\"Closed400\" smooth=yes index=0 color=255 index=200 color=16711680 index=400 color=255\n"
			"}\n";
		const ugr::UgrParseResult c400Res = ugr::parseUgrText(close400Text);
		check(c400Res.ok(), "closing 400 gradient parses");
		if (c400Res.ok())
		{
			const Gradient& g = c400Res.entries[0].gradient;
			check(g.nodeCount == 2, "redundant closing index=400 with identical color dropped");
			check(g.nodeLocations == std::vector<int>({ 0, 200 }), "remaining locations are 0 and 200");
		}
	}

	void testOpacityCurveMergingAndSharpCuts()
	{
		// Mismatched color & opacity node locations: opacity dip at 100 between red@0 and blue@200
		const std::string mismatchText =
			"AlphaDip {\n"
			"gradient:\n"
			"  title=\"AlphaDip\" smooth=no index=0 color=255 index=200 color=16711680\n"
			"opacity:\n"
			"  smooth=no index=0 opacity=255 index=100 opacity=0 index=200 opacity=255\n"
			"}\n";
		const ugr::UgrParseResult mmRes = ugr::parseUgrText(mismatchText);
		check(mmRes.ok(), "mismatched opacity curve parses");
		if (mmRes.ok())
		{
			const Gradient& g = mmRes.entries[0].gradient;
			check(mmRes.entries[0].hasOpacity, "mismatched opacity marks hasOpacity");
			check(g.nodeCount == 3, "opacity-only node at 100 inserted into merged gradient");
			check(g.nodeLocations == std::vector<int>({ 0, 100, 200 }), "merged locations are 0, 100, 200");
			check(near(g.nodeColors[0].a, 1.f), "node 0 alpha is 1.0");
			check(near(g.nodeColors[1].a, 0.f), "inserted node 100 alpha is 0.0");
			check(near(g.nodeColors[1].r, 0.5f, 0.02f) && near(g.nodeColors[1].b, 0.5f, 0.02f),
				"inserted node 100 sampled midpoint RGB (purple)");
			check(near(g.nodeColors[2].a, 1.f), "node 200 alpha is 1.0");
		}

		// Sharp cut in BOTH RGB and alpha round-trips cleanly via UGR
		Gradient sharp(400,
			{ color(1.f, 0.f, 0.f, 0.2f), color(0.f, 1.f, 0.f, 0.9f), color(0.f, 0.f, 1.f, 0.5f) },
			{ 100, 100, 300 });
		sharp.name = "Sharp Cut \"Alpha\"";
		const std::string exported = ugr::formatUgrEntry(sharp);
		const ugr::UgrParseResult reloaded = ugr::parseUgrText(exported);
		check(reloaded.ok() && reloaded.entries.size() == 1, "sharp cut alpha gradient round-trips");
		if (reloaded.ok())
		{
			const Gradient& g = reloaded.entries[0].gradient;
			check(reloaded.entries[0].title == sharp.name, "escaped title round-trips");
			check(reloaded.entries[0].hasOpacity, "reloaded sharp alpha marks hasOpacity");
			check(g.nodeCount == 3, "sharp cut preserves 3 nodes");
			check(g.nodeLocations == std::vector<int>({ 100, 100, 300 }), "sharp cut preserves coincident locations");
			check(colorsNear(g.nodeColors[0], sharp.nodeColors[0]), "sharp cut left node RGBA preserved");
			check(colorsNear(g.nodeColors[1], sharp.nodeColors[1]), "sharp cut right node RGBA preserved");
			check(colorsNear(g.nodeColors[2], sharp.nodeColors[2]), "third node RGBA preserved");
			check(near(g.fineColorsEnd[99].r, 1.f) && near(g.fineColors[100].g, 1.f),
				"sharp cut direction preserved after UGR round-trip");
		}
	}

	void testExportRoundTripAndShiftAndScaling()
	{
		// Opaque gradient exports canonical smooth=no index=0 opacity=255
		Gradient g = volcano_under_a_glacier2;
		g.name = "Volcano Under a Glacier";
		const std::string text = ugr::formatUgrEntry(g);
		check(text.find("smooth=no index=0 opacity=255") != std::string::npos,
			"opaque gradient exports canonical UF opacity block");

		const ugr::UgrParseResult parsed = ugr::parseUgrText(text);
		check(parsed.ok(), "Volcano export parses cleanly");
		if (parsed.ok())
		{
			const Gradient& r = parsed.entries[0].gradient;
			check(!parsed.entries[0].hasOpacity, "opaque export reloads as opaque");
			check(r.nodeLocations == g.nodeLocations, "length-400 export preserves exact node locations");
			check(r.nodeCount == g.nodeCount, "nodeCount preserved");
			for (int i = 0; i < g.nodeCount; ++i)
				check(colorsNear(r.nodeColors[i], g.nodeColors[i]), "node color round-trips");
		}

		// Non-400 length presets (Jet=64, CBR_coldhot=11, volcano_under_a_glacier=512) scale cleanly to 400
		const std::vector<const Gradient*> non400 = { &jet, &CBR_coldhot, &volcano_under_a_glacier };
		for (const Gradient* src : non400)
		{
			const ugr::UgrParseResult r = ugr::parseUgrText(ugr::formatUgrEntry(*src, "Scaled"));
			check(r.ok(), "non-400 gradient exports and re-imports cleanly");
			if (r.ok())
			{
				check(r.entries[0].gradient.length == 400, "exported gradient has UF length 400");
				check(r.entries[0].gradient.nodeCount == src->nodeCount, "nodeCount preserved on scale");
			}
		}

		// Shifted gradient bakes visual shift into exported UF indices
		Gradient shifted(400,
			{ color(1.f, 0.f, 0.f), color(0.f, 1.f, 0.f), color(0.f, 0.f, 1.f), color(1.f, 1.f, 1.f) },
			{ 0, 100, 200, 300 });
		shifted.name = "Shifted";
		shifted.setShift(0.25f);
		const ugr::UgrParseResult shiftedParsed = ugr::parseUgrText(ugr::formatUgrEntry(shifted));
		check(shiftedParsed.ok(), "shifted gradient exports and parses");
		if (shiftedParsed.ok())
		{
			const Gradient& r = shiftedParsed.entries[0].gradient;
			check(r.shift == 0.f, "exported shift is baked into indices");
			check(colorsNear(r.get_color(0.00f), shifted.get_color(0.00f), 0.02f), "shifted color matches at 0.00");
			check(colorsNear(r.get_color(0.25f), shifted.get_color(0.25f), 0.02f), "shifted color matches at 0.25");
			check(colorsNear(r.get_color(0.50f), shifted.get_color(0.50f), 0.02f), "shifted color matches at 0.50");
			check(colorsNear(r.get_color(0.75f), shifted.get_color(0.75f), 0.02f), "shifted color matches at 0.75");
		}
	}

	void testFileSaveAndAppend()
	{
		const std::filesystem::path tmpDir = std::filesystem::temp_directory_path();
		const std::filesystem::path tmpFile = tmpDir / "gputopia2_ugr_test_pack.ugr";
		std::error_code ec;
		std::filesystem::remove(tmpFile, ec);

		Gradient g1 = volcano_under_a_glacier2;
		g1.name = "My Pack Grad";
		Gradient g2 = standard_muted;
		g2.name = "My Pack Grad"; // intentional duplicate name to test identifier disambiguation
		Gradient g3(400, { color(1.f, 0.f, 0.f, 0.5f), color(0.f, 0.f, 1.f, 1.f) }, { 0, 200 });
		g3.name = "Translucent Duo";

		std::string err;
		check(ugr::saveUgrFile(tmpFile.string(), g1, "", &err), "saveUgrFile succeeds");
		check(ugr::appendUgrFile(tmpFile.string(), g2, "", &err), "appendUgrFile #1 succeeds");
		check(ugr::appendUgrFile(tmpFile.string(), g3, "", &err), "appendUgrFile #2 succeeds");

		const ugr::UgrParseResult loaded = ugr::loadUgrFile(tmpFile.string());
		check(loaded.ok(), "loadUgrFile reads multi-gradient file");
		check(loaded.entries.size() == 3, "loadUgrFile returns all 3 entries");
		if (loaded.entries.size() == 3)
		{
			check(loaded.entries[0].identifier == "My Pack Grad", "first identifier intact");
			check(loaded.entries[1].identifier == "My Pack Grad_2", "duplicate identifier disambiguated on append");
			check(loaded.entries[1].title == "My Pack Grad", "duplicate entry preserves original title");
			check(loaded.entries[2].title == "Translucent Duo", "third entry title intact");
			check(loaded.entries[2].hasOpacity, "third entry opacity preserved on disk");
		}

		std::filesystem::remove(tmpFile, ec);
	}

	void testBrowserFilterWithoutGpu()
	{
		GradientBrowserState browser;
		Gradient pA = volcano_under_a_glacier2; pA.name = "Aurora Borealis";
		Gradient pB = standard_muted;           pB.name = "Desert Sunset";
		Gradient pC = nice_random;              pC.name = "Ocean Depths";
		const ugr::UgrParseResult parsed = ugr::parseUgrText(ugr::formatUgrFile({ pA, pB, pC }));
		check(parsed.ok() && parsed.entries.size() == 3, "browser filter fixture parsed");
		browser.entries = parsed.entries;

		browser.filterBuf[0] = '\0';
		gradientBrowser::rebuildFilter(browser);
		check(browser.filteredIndices.size() == 3, "empty filter returns all 3 entries");

		std::snprintf(browser.filterBuf, sizeof(browser.filterBuf), "%s", "sunset");
		gradientBrowser::rebuildFilter(browser);
		check(browser.filteredIndices.size() == 1 && browser.filteredIndices[0] == 1,
			"case-insensitive filter matches 'Desert Sunset'");

		std::snprintf(browser.filterBuf, sizeof(browser.filterBuf), "%s", "nonexistent");
		gradientBrowser::rebuildFilter(browser);
		check(browser.filteredIndices.empty(), "non-matching filter yields empty list");
	}

	void testBrowserHeadlessState()
	{
		AppState app;
		auto layer0 = std::make_unique<FractalLayer>();
		layer0->id = 10;
		layer0->cf.gradient = volcano_under_a_glacier2;
		layer0->cf.gradient.name = "Original 0";
		layer0->pendingChanges = Change::None;
		layer0->historyDirty = false;

		auto layer1 = std::make_unique<FractalLayer>();
		layer1->id = 20;
		layer1->cf.gradient = standard_muted;
		layer1->cf.gradient.name = "Original 1";
		layer1->pendingChanges = Change::None;
		layer1->historyDirty = false;

		app.layers.push_back(std::move(layer0));
		app.layers.push_back(std::move(layer1));
		app.activeLayer = 0;
		app.frameLayer = app.layers[0].get();

		// 1. Single-gradient .ugr applies immediately without opening browser
		{
			Gradient solo = nice_random;
			solo.name = "Solo Grad";
			ugr::UgrParseResult singleRes = ugr::parseUgrText(ugr::formatUgrEntry(solo));
			check(gradientBrowser::loadParsedResult(app, "solo.ugr", std::move(singleRes), false, false),
				"single-gradient load succeeds");
			check(!app.gradientBrowser.open, "single-gradient file does not open browser");
			check(app.frameLayer->cf.gradient.name == "Solo Grad", "single gradient applied immediately");
			check((app.frameLayer->pendingChanges & Change::Render) != 0 &&
				(app.frameLayer->pendingChanges & Change::NoHistory) == 0,
				"single gradient marks Change::Render with history");
		}

		// Reset layer 0 state before testing multi-gradient browser
		const Gradient origGrad = app.frameLayer->cf.gradient;
		app.frameLayer->pendingChanges = Change::None;
		app.frameLayer->historyDirty = false;

		// Build a 3-gradient pack
		Gradient pA = volcano_under_a_glacier2; pA.name = "Aurora Borealis";
		Gradient pB = standard_muted;           pB.name = "Desert Sunset";
		Gradient pC = nice_random;              pC.name = "Ocean Depths";
		const std::string packText = ugr::formatUgrFile({ pA, pB, pC });

		// 2. Multi-gradient file opens browser and live-previews entry 0 without recording history
		{
			ugr::UgrParseResult multiRes = ugr::parseUgrText(packText);
			check(gradientBrowser::loadParsedResult(app, "pack.ugr", std::move(multiRes), false, false),
				"multi-gradient load succeeds");
			check(app.gradientBrowser.open, "multi-gradient file opens browser");
			check(app.gradientBrowser.selectedEntry == 0, "first entry selected by default");
			check(app.gradientBrowser.previewApplied, "live preview applied");
			check(app.frameLayer->cf.gradient.name == "Aurora Borealis", "entry 0 live-previewed on active layer");
			check((app.frameLayer->pendingChanges & Change::NoHistory) != 0, "live preview does not record undo step");
			check(!app.frameLayer->historyDirty, "live preview leaves historyDirty false");
		}

		// 3. Filtering matches case-insensitively
		{
			std::snprintf(app.gradientBrowser.filterBuf, sizeof(app.gradientBrowser.filterBuf), "%s", "sunset");
			gradientBrowser::rebuildFilter(app.gradientBrowser);
			check(app.gradientBrowser.filteredIndices.size() == 1 &&
				app.gradientBrowser.filteredIndices[0] == 1,
				"filter matches 'Desert Sunset' case-insensitively");

			app.gradientBrowser.filterBuf[0] = '\0';
			gradientBrowser::rebuildFilter(app.gradientBrowser);
			check(app.gradientBrowser.filteredIndices.size() == 3, "clearing filter restores all 3 entries");
		}

		// 4. Selecting another entry previews it, toggling live preview OFF restores original, Cancel restores cleanly
		{
			gradientBrowser::selectEntry(app, 1);
			check(app.frameLayer->cf.gradient.name == "Desert Sunset", "selecting entry 1 live-previews it");

			gradientBrowser::setLivePreview(app, false);
			check(!app.gradientBrowser.previewApplied, "disabling live preview clears previewApplied");
			check(app.frameLayer->cf.gradient == origGrad && app.frameLayer->cf.gradient.name == origGrad.name,
				"disabling live preview restores original gradient");

			gradientBrowser::setLivePreview(app, true);
			check(app.gradientBrowser.previewApplied && app.frameLayer->cf.gradient.name == "Desert Sunset",
				"re-enabling live preview reapplies selected gradient");

			gradientBrowser::cancelAndClose(app);
			check(!app.gradientBrowser.open, "cancel closes browser");
			check(app.frameLayer->cf.gradient == origGrad && app.frameLayer->cf.gradient.name == origGrad.name,
				"cancel restores original gradient");
			check(!app.frameLayer->historyDirty, "cancel does not dirty undo history");
		}

		// 5. Apply commits undo step without restarting GPU when already live-previewed
		{
			app.frameLayer->pendingChanges = Change::None;
			app.frameLayer->historyDirty = false;
			ugr::UgrParseResult multiRes = ugr::parseUgrText(packText);
			gradientBrowser::loadParsedResult(app, "pack.ugr", std::move(multiRes), false, false);
			gradientBrowser::selectEntry(app, 2);
			app.frameLayer->pendingChanges = Change::None; // simulate frame already consumed preview render

			check(gradientBrowser::applySelection(app), "applySelection succeeds");
			check(!app.gradientBrowser.open, "apply closes browser");
			check(app.frameLayer->cf.gradient.name == "Ocean Depths", "applied gradient kept on layer");
			check(app.frameLayer->historyDirty, "apply records undo step");
			check(app.frameLayer->pendingChanges == Change::None,
				"apply after matching live preview avoids redundant GPU restart");
		}

		// 6. Manual edit underneath a live preview is NOT clobbered by Cancel
		{
			app.frameLayer->pendingChanges = Change::None;
			app.frameLayer->historyDirty = false;
			ugr::UgrParseResult multiRes = ugr::parseUgrText(packText);
			gradientBrowser::loadParsedResult(app, "pack.ugr", std::move(multiRes), false, false);
			check(app.frameLayer->cf.gradient.name == "Aurora Borealis", "previewing entry 0");

			Gradient manualEdit = test;
			manualEdit.name = "Manual Edit";
			app.frameLayer->cf.gradient = manualEdit;

			gradientBrowser::cancelAndClose(app);
			check(app.frameLayer->cf.gradient.name == "Manual Edit" && app.frameLayer->cf.gradient == manualEdit,
				"cancel does not clobber manual gradient edit made while browser was open");
		}
	}
}

int main()
{
	testColorAndIndexHelpers();
	testParseStandardAndMultiUgr();
	testNegativeIndicesRotationAndClosing400();
	testOpacityCurveMergingAndSharpCuts();
	testExportRoundTripAndShiftAndScaling();
	testFileSaveAndAppend();
	testBrowserFilterWithoutGpu();
	try
	{
		testBrowserHeadlessState();
	}
	catch (const std::exception& e)
	{
		// Constructing AppState requires OpenCL (GpuWorker); pure tests above still ran.
		std::cout << "NOTE: skipped AppState browser test (" << e.what() << ")\n";
	}

	if (gFailures > 0)
	{
		std::cerr << gFailures << " check(s) failed\n";
		return 1;
	}
	std::cout << "All UGR gradient tests passed.\n";
	return 0;
}
