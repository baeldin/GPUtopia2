// Unit tests for multi-entry .cl fragments (Ultra Fractal-style brace blocks),
// multi-entry .clf parameter collections, element browser scanning/substitution,
// CPU preview compositing, clipboard/multi-edit entry tracking, and browser apply.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "app_state.h"
#include "cl_fractal.h"
#include "clipboard_ops.h"
#include "element_browser.h"
#include "fragment_parser.h"
#include "multi_edit.h"
#include "stack_file.h"

namespace fs = std::filesystem;

namespace
{
	int gFailures = 0;

	void check(const bool cond, const char* msg)
	{
		if (!cond)
		{
			std::cerr << "FAIL: " << msg << "\n";
			++gFailures;
		}
	}

	struct TempDir
	{
		fs::path path;
		TempDir()
		{
			path = fs::temp_directory_path() / "gputopia2_multi_formula_test";
			std::error_code ec;
			fs::remove_all(path, ec);
			fs::create_directories(path, ec);
		}
		~TempDir()
		{
			std::error_code ec;
			fs::remove_all(path, ec);
		}
		fs::path writeFile(const std::string& relName, const std::string& content) const
		{
			const fs::path p = path / relName;
			fs::create_directories(p.parent_path());
			std::ofstream out(p, std::ios::binary);
			out << content;
			return p;
		}
	};

	const std::string kMultiFormulaSource = R"(// Multi-formula library
Mandelbrot {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = cpow(z, @exponent) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Burning Ship" {
__parameters:
real parameter power = 2.0;
__init:
    complex z = z0;
__loop:
    if (z.x < (real)0.) { z.x = -z.x; }
    z = cpow(cabs(z), (complex)(@power, 0.)) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__functions:
real helperFn(const real x) {
    return x * x;
}
}

Tricorn Alt
{
__parameters:
int parameter steps = 1;
__init:
    complex z = z0;
__loop:
    for (int k = 0; k < @steps; k++) {
        z = cmul(conj(z), conj(z)) + z0;
    }
__bailout:
    bailedOut = (dot(z, z) > bailout);
}
)";

	const std::string kMultiColoringSource = R"(SmoothA {
__parameters:
real parameter density = 1.5;
__init:
    real acc = 0.;
__loop:
    acc += (real)1.;
__final:
    outColor += getColor(gradient, @density * 0.01 * acc, nColors);
}

"Orbit Trap" {
__parameters:
real parameter scale = 3.0;
__init:
    real m = 1e6;
__loop:
    real d = abs(z);
    if (d < m) { m = d; }
__final:
    outColor += getColor(gradient, @scale * m, nColors);
}
)";

	const std::string kMultiMappingSource = R"(PowerMap {
__parameters:
complex parameter pow = (2., 0.);
__mapping:
    z = cpow(z, @pow);
}

"Invert Plane" {
__parameters:
complex parameter offset = (0., 0.);
__mapping:
    z = cdiv((complex)(1., 0.), z + @offset);
}
)";

	void testMultiEntryFragmentIndexAndParse()
	{
		const fragment::Prefixes fPre{ "fPar_", "fVar_", "fFunc_" };
		const fragment::Prefixes cPre{ "coPar_", "coVar_", "coFunc_" };
		const fragment::Prefixes mPre{ "m0Par_", "m0Var_", "m0Func_" };

		// 1. Multi-entry formula indexing
		const fragment::FileIndex idx = fragment::indexFile(kMultiFormulaSource);
		check(idx.status == fragment::Ok, "multi-formula file indexes cleanly");
		check(idx.isMultiEntry, "multi-formula file marked isMultiEntry");
		check(idx.entries.size() == 3, "multi-formula file has 3 entries");
		if (idx.entries.size() == 3)
		{
			check(idx.entries[0].name == "Mandelbrot", "entry 0 name is Mandelbrot");
			check(idx.entries[1].name == "Burning Ship", "entry 1 unquoted name is Burning Ship");
			check(idx.entries[2].name == "Tricorn Alt", "entry 2 Allman-brace multi-word name is Tricorn Alt");
			check(idx.entries[0].detectedKind == fragment::DetectedKind::Formula, "entry 0 detected as Formula");
			check(idx.entries[1].detectedKind == fragment::DetectedKind::Formula, "entry 1 detected as Formula");
			check(idx.entries[2].detectedKind == fragment::DetectedKind::Formula, "entry 2 detected as Formula");
		}

		// 2. Parsing each entry by name
		const fragment::Result r0 = fragment::parse(kMultiFormulaSource, fragment::Kind::Formula, fPre, "Mandelbrot");
		check(r0.status == fragment::Ok, "parse Mandelbrot succeeds");
		check(r0.resolvedEntry == "Mandelbrot", "resolvedEntry matches Mandelbrot");
		check(r0.parameters.size() == 1 && r0.parameters[0].name == "exponent", "Mandelbrot has exponent param");

		const fragment::Result r1 = fragment::parse(kMultiFormulaSource, fragment::Kind::Formula, fPre, "Burning Ship");
		check(r1.status == fragment::Ok, "parse Burning Ship succeeds");
		check(r1.parameters.size() == 1 && r1.parameters[0].name == "power", "Burning Ship has power param");
		check(r1.sections.at("functions").find("fFunc_helperFn") != std::string::npos,
			"Burning Ship helper function renamed cleanly");

		const fragment::Result r2 = fragment::parse(kMultiFormulaSource, fragment::Kind::Formula, fPre, "Tricorn Alt");
		check(r2.status == fragment::Ok, "parse Tricorn Alt succeeds");
		check(r2.parameters.size() == 1 && r2.parameters[0].name == "steps", "Tricorn Alt has steps param");

		// Empty entry name defaults to first matching entry
		const fragment::Result rDef = fragment::parse(kMultiFormulaSource, fragment::Kind::Formula, fPre, "");
		check(rDef.status == fragment::Ok && rDef.resolvedEntry == "Mandelbrot",
			"empty entryName resolves to first entry");

		// Missing entry name returns EntryNotFound
		const fragment::Result rMissing = fragment::parse(kMultiFormulaSource, fragment::Kind::Formula, fPre, "NoSuchEntry");
		check(rMissing.status == fragment::EntryNotFound, "missing entry returns EntryNotFound");

		// 3. Multi-entry coloring & mapping
		const fragment::FileIndex cIdx = fragment::indexFile(kMultiColoringSource);
		check(cIdx.isMultiEntry && cIdx.entries.size() == 2, "multi-coloring has 2 entries");
		check(cIdx.entries[0].detectedKind == fragment::DetectedKind::Coloring, "coloring detected as Coloring");
		const fragment::Result cr = fragment::parse(kMultiColoringSource, fragment::Kind::Coloring, cPre, "Orbit Trap");
		check(cr.status == fragment::Ok && cr.parameters.size() == 1 && cr.parameters[0].name == "scale",
			"parse Orbit Trap coloring succeeds");

		const fragment::FileIndex mIdx = fragment::indexFile(kMultiMappingSource);
		check(mIdx.isMultiEntry && mIdx.entries.size() == 2, "multi-mapping has 2 entries");
		check(mIdx.entries[1].detectedKind == fragment::DetectedKind::Mapping, "mapping detected as Mapping");
		const fragment::Result mr = fragment::parse(kMultiMappingSource, fragment::Kind::Mapping, mPre, "Invert Plane");
		check(mr.status == fragment::Ok && mr.parameters.size() == 1 && mr.parameters[0].name == "offset",
			"parse Invert Plane mapping succeeds");

		// 4. Plain single-entry file backwards compatibility
		const std::string plainSrc =
			"__parameters:\nreal parameter k = 1.;\n__init:\ncomplex z = z0;\n__loop:\nz = z + z0;\n__bailout:\nbailedOut = (dot(z, z) > bailout);\n";
		const fragment::FileIndex plainIdx = fragment::indexFile(plainSrc);
		check(!plainIdx.isMultiEntry && plainIdx.entries.size() == 1 && plainIdx.entries[0].name.empty(),
			"plain fragment stays single-entry");
		const fragment::Result pr = fragment::parse(plainSrc, fragment::Kind::Formula, fPre, "");
		check(pr.status == fragment::Ok && pr.resolvedEntry.empty(), "plain fragment parses with empty resolvedEntry");
		const fragment::Result prBad = fragment::parse(plainSrc, fragment::Kind::Formula, fPre, "SomeEntry");
		check(prBad.status == fragment::EntryNotFound, "named entry on plain file fails with EntryNotFound");

		// 5. Accurate line numbers inside multi-entry parse errors
		const std::string errSrc =
			"First {\n"
			"__parameters:\n"
			"real parameter a = 1.;\n"
			"__init:\n"
			"complex z = z0;\n"
			"__loop:\n"
			"z = z + z0;\n"
			"__bailout:\n"
			"bailedOut = (dot(z, z) > bailout);\n"
			"}\n"
			"Second {\n"
			"__parameters:\n"
			"real parameter b = 1.;\n"
			"__init:\n"
			"complex z = z0;\n"
			"__loop:\n"
			"z = z + @typo;\n" // line 17!
			"__bailout:\n"
			"bailedOut = (dot(z, z) > bailout);\n"
			"}\n";
		const fragment::Result er = fragment::parse(errSrc, fragment::Kind::Formula, fPre, "Second");
		check(er.status == fragment::InvalidCode, "unknown parameter inside second entry fails");
		check(er.message.find("line 17:") == 0, "error line number matches original file line (17)");

		// 6. Unclosed brace and duplicate name warnings
		const std::string unclosedSrc = "Broken {\n__parameters:\nreal parameter a = 1.;\n";
		const fragment::FileIndex uIdx = fragment::indexFile(unclosedSrc);
		check(uIdx.status == fragment::UnbalancedBrackets, "unclosed entry block reports UnbalancedBrackets");

		const std::string dupSrc =
			"Same {\n__parameters:\nreal parameter a = 1.;\n__init:\ncomplex z = z0;\n__loop:\nz = z;\n__bailout:\nbailedOut = false;\n}\n"
			"Same {\n__parameters:\nreal parameter b = 2.;\n__init:\ncomplex z = z0;\n__loop:\nz = z;\n__bailout:\nbailedOut = false;\n}\n";
		const fragment::FileIndex dupIdx = fragment::indexFile(dupSrc);
		check(dupIdx.status == fragment::Ok && dupIdx.entries.size() == 1 && dupIdx.warnings.size() == 1,
			"duplicate entry name emits warning and keeps first");

		// 7. Mixed-kind file picks first matching kind when entryName is empty
		const std::string mixedSrc = kMultiColoringSource + "\n" + kMultiFormulaSource;
		const fragment::Result mixF = fragment::parse(mixedSrc, fragment::Kind::Formula, fPre, "");
		check(mixF.status == fragment::Ok && mixF.resolvedEntry == "Mandelbrot",
			"mixed file resolves first Formula entry when requesting Formula");

		// 8. Display helpers
		check(fragment::displayName("clFragments/fractalFormulas/mandelbrot.cl", "") == "mandelbrot",
			"displayName uses stem for plain files");
		check(fragment::displayName("clFragments/fractalFormulas/lib.cl", "Burning Ship") == "Burning Ship",
			"displayName uses entry name for multi-entry");
		check(fragment::displayLabel("clFragments/fractalFormulas/lib.cl", "Burning Ship") == "Burning Ship (lib.cl)",
			"displayLabel formats entry + filename");
	}

	void testMakeCLCodeAndSerializationAndClipboard(const TempDir& tmp)
	{
		const fs::path fPath = tmp.writeFile("formulas.cl", kMultiFormulaSource);
		const fs::path cPath = tmp.writeFile("colorings.cl", kMultiColoringSource);
		const fs::path mPath = tmp.writeFile("mappings.cl", kMultiMappingSource);

		clFractal cf;
		cf.fractalCLFragmentFile = fPath.string();
		cf.fractalCLFragmentEntry = "Mandelbrot";
		cf.outsideColoringCLFragmentFile = cPath.string();
		cf.outsideColoringCLFragmentEntry = "SmoothA";
		cf.insideColoringCLFragmentFile = cPath.string();
		cf.insideColoringCLFragmentEntry = "Orbit Trap";
		MappingSlot ms;
		ms.fragmentFile = mPath.string();
		ms.fragmentEntry = "Invert Plane";
		ms.enabled = true;
		cf.mappings.push_back(ms);

		check(cf.makeCLCode(NEW_FILES), "makeCLCode succeeds with all multi-entry fragments");
		check(cf.params.fractalParameterMaps.complexParameters.count("exponent") == 1, "Mandelbrot exponent loaded");
		check(cf.params.outsideColoringParameterMaps.realParameters.count("density") == 1, "SmoothA density loaded");
		check(cf.params.insideColoringParameterMaps.realParameters.count("scale") == 1, "Orbit Trap scale loaded");
		check(cf.mappings[0].params.complexParameters.count("offset") == 1, "Invert Plane offset loaded");

		// Customize outside coloring parameter and switch formula entry within the SAME file:
		// outside coloring parameter MUST be preserved while formula params reset to Burning Ship defaults!
		cf.params.outsideColoringParameterMaps.realParameters["density"].first = 9.25;
		cf.fractalCLFragmentEntry = "Burning Ship";
		check(cf.makeCLCode(NEW_FILES), "switching entry in same multi-formula file succeeds");
		check(cf.params.fractalParameterMaps.realParameters.count("power") == 1, "Burning Ship power param loaded");
		check(cf.params.fractalParameterMaps.complexParameters.count("exponent") == 0, "old Mandelbrot param cleared");
		check(std::fabs(cf.params.outsideColoringParameterMaps.realParameters["density"].first - 9.25) < 1e-9,
			"untouched coloring parameter preserved when switching formula entry");

		// JSON round-trip preserves multi-entry fields and omits them for plain files
		const json exportedMulti = cf.toExport();
		check(exportedMulti.contains("fractalCLfragmentEntry") &&
			exportedMulti["fractalCLfragmentEntry"] == "Burning Ship",
			"toExport writes fractalCLfragmentEntry when non-empty");
		check(exportedMulti["mappings"][0]["fragmentEntry"] == "Invert Plane",
			"toExport writes mapping fragmentEntry when non-empty");

		const clFractal restored(exportedMulti.get<clFractalContainer>());
		check(restored.fractalCLFragmentEntry == "Burning Ship", "clFractalContainer round-trips formula entry");
		check(restored.outsideColoringCLFragmentEntry == "SmoothA", "clFractalContainer round-trips outside entry");
		check(restored.insideColoringCLFragmentEntry == "Orbit Trap", "clFractalContainer round-trips inside entry");
		check(restored.mappings.size() == 1 && restored.mappings[0].fragmentEntry == "Invert Plane",
			"clFractalContainer round-trips mapping entry");

		clFractal plainCf;
		const json exportedPlain = plainCf.toExport();
		check(!exportedPlain.contains("fractalCLfragmentEntry"),
			"toExport omits fractalCLfragmentEntry when empty (backwards-compatible JSON)");

		// Clipboard round-trip preserves fragmentEntry
		const json clipFormula = clipboardOps::serializeFormula(cf);
		check(clipFormula.value("fragmentEntry", std::string()) == "Burning Ship",
			"clipboard serializeFormula preserves fragmentEntry");
		const json clipColoring = clipboardOps::serializeColoring(
			cf.outsideColoringCLFragmentFile, cf.params.outsideColoringParameterMaps,
			cf.outsideGradientShift, cf.outsideTransferFunction, cf.outsideSolidColor,
			cf.outsideColoringCLFragmentEntry);
		check(clipColoring.value("fragmentEntry", std::string()) == "SmoothA",
			"clipboard serializeColoring preserves fragmentEntry");

		FractalLayer targetLayer;
		clipboardOps::applyFormulaJson(targetLayer, clipFormula);
		check(targetLayer.cf.fractalCLFragmentEntry == "Burning Ship", "applyFormulaJson restores fragmentEntry");
		clipboardOps::applyColoringJson(targetLayer, false, clipColoring);
		check(targetLayer.cf.outsideColoringCLFragmentEntry == "SmoothA", "applyColoringJson restores fragmentEntry");
		clipboardOps::applyMappingJson(targetLayer, nullptr, clipboardOps::serializeMapping(cf.mappings[0]));
		check(targetLayer.cf.mappings.size() == 1 && targetLayer.cf.mappings[0].fragmentEntry == "Invert Plane",
			"applyMappingJson restores mapping fragmentEntry");

		// multiEdit comparison distinguishes entries in the same file
		check(multiEdit::sameFragmentRef(fPath.string(), "Mandelbrot", fPath.string(), "Mandelbrot"),
			"sameFragmentRef matches identical file+entry");
		check(!multiEdit::sameFragmentRef(fPath.string(), "Mandelbrot", fPath.string(), "Burning Ship"),
			"sameFragmentRef distinguishes different entries in same file");
	}

	void testParameterCollectionReadWrite(const TempDir& tmp)
	{
		// Build a valid v3 layer stack JSON without needing AppState/OpenCL.
		auto makeStackJson = [](const double cx, const double cy, const double zoom) {
			clFractal cf;
			cf.image.center = Complex<double>(cx, cy);
			cf.image.zoom = zoom;
			cf.image.updateComplexSubplane();
			json layer;
			layer["name"] = "Layer 0";
			layer["visible"] = true;
			layer["opacity"] = 1.0;
			layer["blend"] = "Normal";
			layer["linkedNavigation"] = true;
			layer["fractal"] = cf.toExport();
			json doc;
			doc["format"] = "GPUtopia2 layer stack";
			doc["version"] = 3;
			doc["activeLayer"] = 0;
			doc["blueNoiseDither"] = true;
			doc["layers"] = json::array({ layer });
			return doc;
		};

		// 1. Single-entry .clf
		const fs::path singlePath = tmp.writeFile("single.clf", makeStackJson(-0.5, 0.0, 0.75).dump(2));
		const stackFile::ParameterFileResult singleRes = stackFile::loadParameterFile(singlePath.string());
		check(!singleRes.isCollection, "single .clf is not marked as collection");
		check(singleRes.entries.size() == 1 && singleRes.entries[0].name == "single",
			"single .clf produces 1 entry named from stem");

		// 2. Multi-entry parameter collection with one malformed entry skipped
		json col;
		col["format"] = "GPUtopia2 parameter collection";
		col["version"] = 1;
		col["entries"] = json::array({
			json{ { "name", "Seahorse" }, { "stack", makeStackJson(-0.75, 0.1, 12.0) } },
			json{ { "name", "Broken" }, { "stack", json{ { "layers", json::array() } } } },
			json{ { "name", "Elephant" }, { "stack", makeStackJson(0.28, 0.01, 5.0) } }
		});
		const fs::path colPath = tmp.writeFile("collection.clf", col.dump(2));
		check(stackFile::isCollectionJson(col), "isCollectionJson detects parameter collection");

		const stackFile::ParameterFileResult colRes = stackFile::loadParameterFile(colPath.string());
		check(colRes.isCollection, "collection .clf marked isCollection");
		check(colRes.entries.size() == 2, "2 valid entries loaded from collection");
		check(colRes.warnings.size() == 1, "1 malformed entry recorded as warning");
		if (colRes.entries.size() == 2)
		{
			check(colRes.entries[0].name == "Seahorse", "entry 0 is Seahorse");
			check(std::fabs(colRes.entries[0].stack.layers[0].fractal->image.zoom - 12.0) < 1e-9,
				"Seahorse zoom preserved");
			check(colRes.entries[1].name == "Elephant", "entry 1 is Elephant");
			check(std::fabs(colRes.entries[1].stack.layers[0].fractal->image.center.x - 0.28) < 1e-9,
				"Elephant center preserved");
		}
	}

	void testBrowserSubstitutionAndDirectoryScan(const TempDir& tmp)
	{
		const fs::path fPath = tmp.writeFile("scan_dir/lib_formulas.cl", kMultiFormulaSource);
		const fs::path cPath = tmp.writeFile("scan_dir/lib_colorings.cl", kMultiColoringSource);
		const fs::path mPath = tmp.writeFile("scan_dir/lib_mappings.cl", kMultiMappingSource);
		fs::create_directories(tmp.path / "scan_dir" / "nested_folder");

		// Base fractal with custom location, maxIter, gradient shift, and custom coloring param
		clFractal base;
		base.image.center = Complex<double>(-0.743, 0.131);
		base.image.zoom = 42.0;
		base.image.angle = 17.5f;
		base.image.updateComplexSubplane();
		base.maxIter = 777;
		base.bailout = 256.f;
		base.outsideGradientShift = 0.37f;
		base.insideGradientShift = 0.62f;
		base.outsideColorDensity = 2.25f;
		base.insideColorDensity = 0.5f;
		base.fractalCLFragmentFile = fPath.string();
		base.fractalCLFragmentEntry = "Mandelbrot";
		base.outsideColoringCLFragmentFile = cPath.string();
		base.outsideColoringCLFragmentEntry = "SmoothA";
		base.insideColoringCLFragmentFile = cPath.string();
		base.insideColoringCLFragmentEntry = "Orbit Trap";
		MappingSlot initMap;
		initMap.fragmentFile = mPath.string();
		initMap.fragmentEntry = "PowerMap";
		initMap.enabled = true;
		base.mappings.push_back(initMap);
		check(base.makeCLCode(NEW_FILES), "base fractal makeCLCode succeeds");

		// Set custom non-default parameter values on base
		base.params.fractalParameterMaps.complexParameters["exponent"].first = Complex<double>(3.5, 0.2);
		base.params.outsideColoringParameterMaps.realParameters["density"].first = 4.25;
		base.params.insideColoringParameterMaps.realParameters["scale"].first = 8.5;
		base.mappings[0].params.complexParameters["pow"].first = Complex<double>(4.0, 0.0);

		// 1. Substitute Formula -> ONLY formula changes; coloring, mapping, location, iter stay!
		{
			clFractal sub;
			std::string err;
			check(elementBrowser::buildSubstitutedPreviewFractal(
				base, BrowserCategory::Formula, fPath.string(), "Burning Ship",
				BrowserMappingAction::Add, -1, sub, &err),
				"substitute Formula succeeds");
			check(sub.fractalCLFragmentEntry == "Burning Ship", "substituted formula entry is Burning Ship");
			check(sub.params.fractalParameterMaps.realParameters.count("power") == 1 &&
				std::fabs(sub.params.fractalParameterMaps.realParameters["power"].first - 2.0) < 1e-9,
				"substituted formula starts from its default params");
			check(std::fabs(sub.params.outsideColoringParameterMaps.realParameters["density"].first - 4.25) < 1e-9,
				"outside coloring param preserved during formula preview");
			check(std::fabs(sub.params.insideColoringParameterMaps.realParameters["scale"].first - 8.5) < 1e-9,
				"inside coloring param preserved during formula preview");
			check(sub.mappings.size() == 1 &&
				std::fabs(sub.mappings[0].params.complexParameters["pow"].first.x - 4.0) < 1e-9,
				"mapping and its custom param preserved during formula preview");
			check(sub.maxIter == 777 && sub.bailout == 256.f &&
				std::fabs(sub.image.zoom - 42.0) < 1e-9 &&
				std::fabs(sub.outsideGradientShift - 0.37f) < 1e-6 &&
				std::fabs(sub.outsideColorDensity - 2.25f) < 1e-6 &&
				std::fabs(sub.insideColorDensity - 0.5f) < 1e-6,
				"location, iterations, bailout, color density, and gradient shift preserved during formula preview");
		}

		// 2. Substitute Outside Coloring -> ONLY outside coloring changes; formula custom param stays!
		{
			clFractal sub;
			check(elementBrowser::buildSubstitutedPreviewFractal(
				base, BrowserCategory::OutsideColoring, cPath.string(), "Orbit Trap",
				BrowserMappingAction::Add, -1, sub),
				"substitute OutsideColoring succeeds");
			check(sub.outsideColoringCLFragmentEntry == "Orbit Trap", "outside entry switched to Orbit Trap");
			check(std::fabs(sub.params.outsideColoringParameterMaps.realParameters["scale"].first - 3.0) < 1e-9,
				"substituted outside coloring starts at default scale=3.0");
			check(std::fabs(sub.params.fractalParameterMaps.complexParameters["exponent"].first.x - 3.5) < 1e-9,
				"custom formula exponent preserved during outside coloring preview");
		}

		// 3. Substitute Inside Coloring
		{
			clFractal sub;
			check(elementBrowser::buildSubstitutedPreviewFractal(
				base, BrowserCategory::InsideColoring, cPath.string(), "SmoothA",
				BrowserMappingAction::Add, -1, sub),
				"substitute InsideColoring succeeds");
			check(sub.insideColoringCLFragmentEntry == "SmoothA", "inside entry switched to SmoothA");
			check(std::fabs(sub.params.fractalParameterMaps.complexParameters["exponent"].first.x - 3.5) < 1e-9,
				"custom formula exponent preserved during inside coloring preview");
		}

		// 4. Substitute Mapping (Add vs Replace)
		{
			clFractal subAdd;
			check(elementBrowser::buildSubstitutedPreviewFractal(
				base, BrowserCategory::Mapping, mPath.string(), "Invert Plane",
				BrowserMappingAction::Add, 0, subAdd),
				"substitute Mapping (Add) succeeds");
			check(subAdd.mappings.size() == 2, "Add appends second mapping");
			check(subAdd.mappings[0].fragmentEntry == "PowerMap" &&
				std::fabs(subAdd.mappings[0].params.complexParameters["pow"].first.x - 4.0) < 1e-9,
				"existing mapping #0 and its param preserved on Add");
			check(subAdd.mappings[1].fragmentEntry == "Invert Plane", "added mapping #1 is Invert Plane");

			clFractal subRep;
			check(elementBrowser::buildSubstitutedPreviewFractal(
				base, BrowserCategory::Mapping, mPath.string(), "Invert Plane",
				BrowserMappingAction::Replace, 0, subRep),
				"substitute Mapping (Replace) succeeds");
			check(subRep.mappings.size() == 1 && subRep.mappings[0].fragmentEntry == "Invert Plane",
				"Replace substitutes slot 0 with Invert Plane");
			check(std::fabs(subRep.params.fractalParameterMaps.complexParameters["exponent"].first.x - 3.5) < 1e-9,
				"formula param preserved during mapping replace preview");
		}

		// 5. Directory scan + selectFile (multi-entry vs single-entry folder listing)
		const std::string plainFormulaA =
			"__parameters:\nreal parameter k = 1.;\n__init:\ncomplex z = z0;\n__loop:\nz = cmul(z, z) + z0;\n__bailout:\nbailedOut = (dot(z, z) > bailout);\n";
		const std::string plainFormulaB =
			"__parameters:\nreal parameter m = 2.;\n__init:\ncomplex z = z0;\n__loop:\nz = cpow(z, (complex)(@m, 0.)) + z0;\n__bailout:\nbailedOut = (dot(z, z) > bailout);\n";
		const fs::path singleA = tmp.writeFile("scan_dir/plain_a.cl", plainFormulaA);
		const fs::path singleB = tmp.writeFile("scan_dir/plain_b.cl", plainFormulaB);

		BrowserCategoryView view;
		view.initialized = true;
		view.currentDir = (tmp.path / "scan_dir").generic_string();
		elementBrowser::scanDirectory(BrowserCategory::Formula, view);
		check(view.files.size() == 6 && view.files[0].isDirectory && view.files[0].name == "nested_folder",
			"scanDirectory lists subdirectory first followed by all 5 .cl files");
		bool sawMultiFormula = false;
		for (const BrowserFileItem& fi : view.files)
		{
			if (fi.name == "lib_formulas.cl")
			{
				sawMultiFormula = true;
				check(fi.isMultiEntry && fi.entryCount == 3 && fi.compatibleCount == 3,
					"lib_formulas.cl indexed with 3 compatible Formula entries");
				check(fi.entryNames.size() == 3 && fi.entryNames[1] == "Burning Ship",
					"entryNames populated for cross-file filtering");
			}
			else if (fi.name == "lib_colorings.cl")
			{
				check(fi.isMultiEntry && fi.compatibleCount == 0,
					"lib_colorings.cl has 0 compatible Formula entries");
			}
		}
		check(sawMultiFormula, "found lib_formulas.cl in scanDirectory");

		// When no multi-entry file is selected, right pane lists all single-entry files in folder
		elementBrowser::populateSingleEntryFiles(BrowserCategory::Formula, view);
		check(view.selectedMultiFilePath.empty(), "populateSingleEntryFiles clears selectedMultiFilePath");
		check(view.entries.size() == 2, "populateSingleEntryFiles lists both single-entry files (plain_a, plain_b)");
		if (view.entries.size() == 2)
		{
			check(view.entries[0].name == "plain_a" && view.entries[1].name == "plain_b",
				"single-entry entries sorted alphabetically");
			check(view.entries[0].fragmentEntry.empty() && !view.entries[0].filePath.empty(),
				"single-entry items store their own filePath and empty fragmentEntry");
		}

		// Selecting a single-entry file keeps all single-entry files visible and highlights it
		check(elementBrowser::selectFile(BrowserCategory::Formula, view, singleB.string()),
			"selectFile on single-entry file succeeds");
		check(view.selectedMultiFilePath.empty() && view.entries.size() == 2 && view.selectedEntryIndex == 1,
			"selecting plain_b keeps all single-entry files and selects index 1");

		// Selecting a multi-entry file switches the right pane to its entries
		check(elementBrowser::selectFile(BrowserCategory::Formula, view, fPath.string(), "Tricorn Alt"),
			"selectFile on multi-entry file selects preferred entry");
		check(!view.selectedMultiFilePath.empty() && view.entries.size() == 3 && view.selectedEntryIndex == 2,
			"selectedEntryIndex points to Tricorn Alt inside lib_formulas.cl");
		(void)singleA;
	}

	void testPreviewStackCpuCompositor()
	{
		// Verify 2-layer compositing (opaque red bottom + 50% green top in Normal mode)
		StackSnapshot stack;
		LayerSnapshot l0;
		l0.key = 1; l0.visible = true; l0.opacity = 1.f; l0.blend = BlendMode::Normal;
		LayerSnapshot l1;
		l1.key = 2; l1.visible = true; l1.opacity = 0.5f; l1.blend = BlendMode::Normal;
		stack.layers = { l0, l1 };

		const clSize sz(2, 1);
		constexpr uint16_t kHalfZero = 0x0000u;
		constexpr uint16_t kHalfOne = 0x3C00u;
		BrowserPreviewLayerPlan p0;
		p0.stackLayerIndex = 0;
		p0.imageHalf = { HalfColor{ kHalfOne, kHalfZero, kHalfZero, kHalfOne }, HalfColor{ kHalfOne, kHalfZero, kHalfZero, kHalfOne } };
		BrowserPreviewLayerPlan p1;
		p1.stackLayerIndex = 1;
		p1.imageHalf = { HalfColor{ kHalfZero, kHalfOne, kHalfZero, kHalfOne }, HalfColor{ kHalfZero, kHalfOne, kHalfZero, kHalfOne } };

		const std::vector<uint8_t> rgba = elementBrowser::compositePreviewStackToRgba8(stack, { p0, p1 }, sz);
		check(rgba.size() == 8u, "composited preview RGBA8 has expected byte count");
		// Linear 0.5 -> sRGB ~188
		check(rgba[0] >= 180 && rgba[0] <= 195, "composited red channel matches linear 0.5 -> sRGB");
		check(rgba[1] >= 180 && rgba[1] <= 195, "composited green channel matches linear 0.5 -> sRGB");
		check(rgba[2] == 0 && rgba[3] == 255, "composited blue=0 and alpha=255");
	}

	void testAppStateBrowserApplyAndAppend(const TempDir& tmp)
	{
		AppState app;
		auto l0 = std::make_unique<FractalLayer>();
		auto l1 = std::make_unique<FractalLayer>();
		l0->name = "Layer 0";
		l1->name = "Layer 1";
		app.layers.push_back(std::move(l0));
		app.layers.push_back(std::move(l1));
		app.activeLayer = 0;
		app.frameLayer = app.layers[0].get();
		app.frameSelectedLayers = { app.layers[0].get(), app.layers[1].get() };

		const fs::path fPath = tmp.writeFile("app_formulas.cl", kMultiFormulaSource);
		elementBrowser::openOnFile(app, BrowserCategory::Formula, fPath.string());
		auto& fView = app.elementBrowser.views[static_cast<int>(BrowserCategory::Formula)];
		fView.selectedEntryIndex = 1; // "Burning Ship"

		check(elementBrowser::applySelection(app), "applySelection applies formula to all selected layers");
		check(app.layers[0]->cf.fractalCLFragmentEntry == "Burning Ship" &&
			app.layers[1]->cf.fractalCLFragmentEntry == "Burning Ship",
			"both selected layers updated to Burning Ship");
		check((app.layers[0]->pendingChanges & Change::Fragments) != 0 &&
			(app.layers[1]->pendingChanges & Change::Fragments) != 0,
			"both selected layers marked Change::Fragments");

		// Test saving & appending to .clf parameter files
		const fs::path colPath = tmp.path / "saved_collection.clf";
		std::string err;
		check(stackFile::saveCollectionToPath(app, colPath.string(), "First Shot", &err),
			"saveCollectionToPath succeeds");
		check(stackFile::appendToParameterFile(app, colPath.string(), "Second Shot", &err),
			"appendToParameterFile appends to collection");
		const stackFile::ParameterFileResult loaded = stackFile::loadParameterFile(colPath.string());
		check(loaded.isCollection && loaded.entries.size() == 2 &&
			loaded.entries[0].name == "First Shot" && loaded.entries[1].name == "Second Shot",
			"saved + appended collection round-trips 2 entries");

		// Test upgrading an existing single-entry .clf via appendToParameterFile
		const fs::path upgradePath = tmp.path / "upgrade_me.clf";
		{
			std::ofstream out(upgradePath);
			out << stackFile::toJson(app).dump(2);
		}
		check(stackFile::appendToParameterFile(app, upgradePath.string(), "Appended Entry", &err),
			"appendToParameterFile upgrades single-entry .clf cleanly");
		const stackFile::ParameterFileResult upgraded = stackFile::loadParameterFile(upgradePath.string());
		check(upgraded.isCollection && upgraded.entries.size() == 2 &&
			upgraded.entries[0].name == "upgrade_me" &&
			upgraded.entries[1].name == "Appended Entry",
			"upgraded single .clf preserves original fractal + appended entry");

		// Test Parameters apply queues Replace request
		elementBrowser::openOnFile(app, BrowserCategory::Parameters, colPath.string(),
			BrowserMappingAction::Add, BrowserParameterAction::Open);
		check(elementBrowser::applySelection(app), "applySelection on Parameters entry succeeds");
		check(app.stackRequest.kind == StackRequest::Kind::Replace,
			"Parameters Open queues StackRequest::Replace");
	}
}

int main()
{
	TempDir tmp;
	testMultiEntryFragmentIndexAndParse();
	testMakeCLCodeAndSerializationAndClipboard(tmp);
	testParameterCollectionReadWrite(tmp);
	testBrowserSubstitutionAndDirectoryScan(tmp);
	testPreviewStackCpuCompositor();

	try
	{
		testAppStateBrowserApplyAndAppend(tmp);
	}
	catch (const std::exception& e)
	{
		// Constructing AppState requires OpenCL (GpuWorker); pure tests above still ran.
		std::cout << "NOTE: skipped AppState browser/append test (" << e.what() << ")\n";
	}

	if (gFailures > 0)
	{
		std::cerr << gFailures << " check(s) failed\n";
		return 1;
	}
	std::cout << "All multi-formula & browser tests passed.\n";
	return 0;
}
