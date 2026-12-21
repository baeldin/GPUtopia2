// Headless unit tests for __switch: parsing, validation error reporting,
// parameter mapping, switched fractal building, and multi-document view titles.
// Needs no OpenCL device or OpenGL context; must run in GPUtopia2/ (where
// clFragments/ lives).
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "app_state.h"
#include "cl_fractal.h"
#include "formula_switch.h"
#include "fragment_parser.h"
#include "layer_manager.h"
#include "viewport_input.h"

namespace
{
	int failures = 0;

	void check(const bool cond, const char* expr, const int line)
	{
		if (!cond)
		{
			std::printf("  FAIL %s:%d  %s\n", __FILE__, line, expr);
			failures++;
		}
	}

#define CHECK(expr) check((expr), #expr, __LINE__)

	bool contains(const std::string& haystack, const std::string& needle)
	{
		return haystack.find(needle) != std::string::npos;
	}

	std::string readFile(const std::string& path)
	{
		std::ifstream f(path);
		std::ostringstream ss;
		ss << f.rdbuf();
		return ss.str();
	}

	void testDiskFormulasMandelbrotAndJulia()
	{
		const fragment::Prefixes pfx{ "fPar_", "fVar_", "fFunc_" };

		// Mandelbrot -> Julia
		const std::string mbSrc = readFile("clFragments/fractalFormulas/mandelbrot.cl");
		const fragment::Result mbParsed = fragment::parse(mbSrc, fragment::Kind::Formula, pfx);
		CHECK(mbParsed.status == fragment::Ok);
		CHECK(mbParsed.switchSpec.present);
		CHECK(mbParsed.switchSpec.errors.empty());
		CHECK(mbParsed.switchSpec.targetFormula == "julia.cl");
		CHECK(mbParsed.switchSpec.needsCoordinatePick());
		CHECK(mbParsed.switchSpec.mappings.size() == 2);
		CHECK(mbParsed.switchSpec.mappings[0].targetParam == "exponent");
		CHECK(!mbParsed.switchSpec.mappings[0].usesPickedZ);
		CHECK(mbParsed.switchSpec.mappings[0].sourceParam == "exponent");
		CHECK(mbParsed.switchSpec.mappings[1].targetParam == "seed");
		CHECK(mbParsed.switchSpec.mappings[1].usesPickedZ);

		// Julia -> Mandelbrot
		const std::string juSrc = readFile("clFragments/fractalFormulas/julia.cl");
		const fragment::Result juParsed = fragment::parse(juSrc, fragment::Kind::Formula, pfx);
		CHECK(juParsed.status == fragment::Ok);
		CHECK(juParsed.switchSpec.present);
		CHECK(juParsed.switchSpec.errors.empty());
		CHECK(juParsed.switchSpec.targetFormula == "mandelbrot.cl");
		CHECK(!juParsed.switchSpec.needsCoordinatePick());
		CHECK(juParsed.switchSpec.mappings.size() == 1);
		CHECK(juParsed.switchSpec.mappings[0].targetParam == "exponent");
		CHECK(juParsed.switchSpec.mappings[0].sourceParam == "exponent");

		// Validate via clFractal on disk
		clFractal mb;
		mb.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		CHECK(mb.makeCLCode(NEW_FILES));
		CHECK(mb.switchSpec.present);
		const SwitchValidationResult mbVal = formulaSwitch::validateSwitch(mb);
		CHECK(mbVal.ok);
		CHECK(mbVal.sourceFormulaName == "mandelbrot");
		CHECK(mbVal.targetFormulaName == "julia");
		CHECK(mbVal.spec.needsCoordinatePick());

		clFractal ju;
		ju.fractalCLFragmentFile = "clFragments/fractalFormulas/julia.cl";
		CHECK(ju.makeCLCode(NEW_FILES));
		CHECK(ju.switchSpec.present);
		const SwitchValidationResult juVal = formulaSwitch::validateSwitch(ju);
		CHECK(juVal.ok);
		CHECK(juVal.sourceFormulaName == "julia");
		CHECK(juVal.targetFormulaName == "mandelbrot");
		CHECK(!juVal.spec.needsCoordinatePick());
	}

	void testSwitchSyntaxVariantsAndPlacement()
	{
		const fragment::Prefixes pfx{ "fPar_", "fVar_", "fFunc_" };

		// Unquoted formula name and __switch: placed before __functions:
		const std::string src = R"(
__parameters:
complex parameter p = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = cpow(z, @p) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__switch:
formula = julia.cl; // trailing comment
exponent = @p;
seed = z;
__functions:
float helper(float x) { return x; }
)";
		const fragment::Result r = fragment::parse(src, fragment::Kind::Formula, pfx);
		CHECK(r.status == fragment::Ok);
		CHECK(r.switchSpec.present);
		CHECK(r.switchSpec.errors.empty());
		CHECK(r.switchSpec.targetFormula == "julia.cl");
		CHECK(r.switchSpec.mappings.size() == 2);
		CHECK(r.switchSpec.needsCoordinatePick());

		// __switch: in a coloring fragment is rejected
		const std::string col = R"(
__parameters:
real parameter d = 1.;
__init:
__loop:
__final:
    outColor += getColor(gradient, @d, nColors);
__switch:
formula = "julia.cl";
)";
		const fragment::Result cr = fragment::parse(col, fragment::Kind::Coloring, pfx);
		CHECK(cr.status == fragment::MisplacedSection);

		// __switch: in a mapping fragment is rejected
		const std::string map = R"(
__parameters:
real parameter d = 1.;
__mapping:
    z = z * @d;
__switch:
formula = "julia.cl";
)";
		const fragment::Result mr = fragment::parse(map, fragment::Kind::Mapping, pfx);
		CHECK(mr.status == fragment::MisplacedSection);

		// Syntax errors inside __switch: do NOT block compiling the formula itself
		const std::string badSwitch = R"(
__parameters:
complex parameter p = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = cpow(z, @p) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__switch:
seed = not_a_valid_rhs;
)";
		const fragment::Result br = fragment::parse(badSwitch, fragment::Kind::Formula, pfx);
		CHECK(br.status == fragment::Ok);
		CHECK(br.switchSpec.present);
		CHECK(!br.switchSpec.errors.empty());
	}

	void testValidationErrorsAndTypeAlignment()
	{
		// Mismatch: target expects float/real, source hands complex
		const std::string srcMismatch = R"(
__parameters:
complex parameter p1 = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = z + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__switch:
formula = "target.cl";
param1 = @p1;
)";
		const std::string dstReal = R"(
__parameters:
float parameter param1 = 2.;
__init:
    complex z = z0;
__loop:
    z = z + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
)";
		const SwitchValidationResult mismatch = formulaSwitch::validateSwitchFromSources(
			"current_formula", srcMismatch, "target_formula", dstReal);
		CHECK(!mismatch.ok);
		const std::string mismatchMsg = mismatch.formattedErrors();
		CHECK(contains(mismatchMsg, "target_formula"));
		CHECK(contains(mismatchMsg, "param1"));
		CHECK(contains(mismatchMsg, "real"));
		CHECK(contains(mismatchMsg, "current_formula"));
		CHECK(contains(mismatchMsg, "complex"));

		// Mismatch: target expects real for z (picked coordinate is complex)
		const std::string srcBadZ = R"(
__parameters:
__init:
    complex z = z0;
__loop:
    z = z + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__switch:
formula = "target.cl";
param1 = z;
)";
		const SwitchValidationResult badZ = formulaSwitch::validateSwitchFromSources(
			"mb_custom", srcBadZ, "julia_bad", dstReal);
		CHECK(!badZ.ok);
		CHECK(contains(badZ.formattedErrors(), "julia_bad"));
		CHECK(contains(badZ.formattedErrors(), "param1"));
		CHECK(contains(badZ.formattedErrors(), "real"));
		CHECK(contains(badZ.formattedErrors(), "complex"));

		// Missing parameter in target formula AND missing parameter in source formula
		const std::string srcMissing = R"(
__parameters:
complex parameter a = (1., 0.);
__init:
    complex z = z0;
__loop:
    z = z + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__switch:
formula = "target.cl";
missing_in_target = @a;
param1 = @missing_in_source;
)";
		const SwitchValidationResult missing = formulaSwitch::validateSwitchFromSources(
			"src_f", srcMissing, "dst_f", dstReal);
		CHECK(!missing.ok);
		CHECK(missing.errors.size() == 2);
		CHECK(contains(missing.errors[0], "missing_in_target"));
		CHECK(contains(missing.errors[0], "dst_f"));
		CHECK(contains(missing.errors[1], "missing_in_source"));
		CHECK(contains(missing.errors[1], "src_f"));

		// float / double / real all align, plus int, enum, func, complex
		const std::string srcAllTypes = R"(
__parameters:
float parameter r = 1.5;
int parameter n = 3;
complex parameter c = (2., -1.);
enum parameter mode = 1 {A, B};
func parameter fn = sin;
__init:
    complex z = z0;
__loop:
    z = @fn(z) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__switch:
formula = "dst.cl";
r_dst = @r;
n_dst = @n;
c_dst = @c;
m_dst = @mode;
f_dst = @fn;
seed = z;
)";
		const std::string dstAllTypes = R"(
__parameters:
double parameter r_dst = 0.;
int parameter n_dst = 0;
complex parameter c_dst = (0., 0.);
enum parameter m_dst = 0 {X, Y};
func parameter f_dst = ident;
complex parameter seed = (0., 0.);
__init:
    complex z = z0;
__loop:
    z = @f_dst(z) + @seed;
__bailout:
    bailedOut = (dot(z, z) > bailout);
)";
		const SwitchValidationResult aligned = formulaSwitch::validateSwitchFromSources(
			"src_all", srcAllTypes, "dst_all", dstAllTypes);
		CHECK(aligned.ok);
		CHECK(aligned.errors.empty());
	}

	void testBuildSwitchedFractalPreservesSettingsAndResetsLocation()
	{
		clFractal mb;
		mb.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		mb.insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/gaussian_integer.cl";
		mb.outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/smoothMandelbrot.cl";
		CHECK(mb.makeCLCode(NEW_FILES));

		// Customize Mandelbrot state
		mb.params.fractalParameterMaps.complexParameters["exponent"].first = Complex<double>(3.0, 0.5);
		mb.params.outsideColoringParameterMaps.realParameters["power"].first = 3.25;
		mb.outsideColorDensity = 2.75f;
		mb.insideColorDensity = 1.5f;
		mb.bailout = 256.f;
		mb.maxIter = 750;
		mb.useDouble = true;
		mb.image.size = clSize(800, 600);
		mb.image.targetQuality = 7;
		mb.image.center = Complex<double>(-0.7436, 0.1318);
		mb.image.zoom = 500.0;
		mb.image.angle = 37.0f;
		mb.image.updateComplexSubplane();

		const SwitchValidationResult val = formulaSwitch::validateSwitch(mb);
		CHECK(val.ok);

		const Complex<double> picked(-0.4, 0.6);
		clFractal ju;
		CHECK(formulaSwitch::buildSwitchedFractal(mb, val, &picked, ju));

		CHECK(formulaSwitch::formulaDisplayName(ju.fractalCLFragmentFile) == "julia");
		// Mapped parameters + picked z
		const Complex<double> juExp = ju.params.fractalParameterMaps.complexParameters.at("exponent").first;
		const Complex<double> juSeed = ju.params.fractalParameterMaps.complexParameters.at("seed").first;
		CHECK(std::fabs(juExp.x - 3.0) < 1e-12 && std::fabs(juExp.y - 0.5) < 1e-12);
		CHECK(std::fabs(juSeed.x - (-0.4)) < 1e-12 && std::fabs(juSeed.y - 0.6) < 1e-12);

		// Preserved settings
		CHECK(ju.bailout == 256.f);
		CHECK(ju.maxIter == 750);
		CHECK(ju.useDouble == true);
		CHECK(ju.image.size == clSize(800, 600));
		CHECK(ju.image.targetQuality == 7);
		CHECK(std::fabs(ju.params.outsideColoringParameterMaps.realParameters.at("power").first - 3.25) < 1e-12);
		CHECK(std::fabs(ju.outsideColorDensity - 2.75f) < 1e-6f);
		CHECK(std::fabs(ju.insideColorDensity - 1.5f) < 1e-6f);

		// View location reset to default
		CHECK(ju.image.center.x == 0.0 && ju.image.center.y == 0.0);
		CHECK(std::fabs(ju.image.zoom - 0.75) < 1e-12);
		CHECK(ju.image.angle == 0.0f);

		// Fast coordinate update during hover
		const Complex<double> picked2(0.285, 0.01);
		formulaSwitch::applyPickedCoordinate(ju, val.spec, picked2);
		const Complex<double> juSeed2 = ju.params.fractalParameterMaps.complexParameters.at("seed").first;
		CHECK(std::fabs(juSeed2.x - 0.285) < 1e-12 && std::fabs(juSeed2.y - 0.01) < 1e-12);

		// Round-trip: Julia -> Mandelbrot (no picked z required)
		const SwitchValidationResult juVal = formulaSwitch::validateSwitch(ju);
		CHECK(juVal.ok);
		CHECK(!juVal.spec.needsCoordinatePick());
		clFractal mb2;
		CHECK(formulaSwitch::buildSwitchedFractal(ju, juVal, nullptr, mb2));
		CHECK(formulaSwitch::formulaDisplayName(mb2.fractalCLFragmentFile) == "mandelbrot");
		const Complex<double> mb2Exp = mb2.params.fractalParameterMaps.complexParameters.at("exponent").first;
		CHECK(std::fabs(mb2Exp.x - 3.0) < 1e-12 && std::fabs(mb2Exp.y - 0.5) < 1e-12);
	}

	void testDocumentViewTitles()
	{
		CHECK(input::formatDocumentViewTitle("Untitled", 0, 1, false) == "Untitled (100.00%)###Main View");
		CHECK(input::formatDocumentViewTitle("Untitled", 0, 1, true) == "Untitled* (100.00%)###Main View");
		CHECK(input::formatDocumentViewTitle("julia", 0, 2, false) == "julia (100.00%)###Fractal View 2");
		CHECK(input::formatDocumentViewTitle("julia", 1, 3, true) == "julia* (200.00%)###Fractal View 3");
		CHECK(input::formatDocumentViewTitle("", -1, 4, false) == "Untitled (50.00%)###Fractal View 4");
	}

	void testMultiDocAndSwitchedStacksIfGpuAvailable()
	{
		std::shared_ptr<GpuWorker> sharedGpu;
		try {
			sharedGpu = std::make_shared<GpuWorker>();
		}
		catch (const std::exception&) {
			std::printf("  (skipping GpuWorker-dependent stack tests: no OpenCL device)\n");
			return;
		}

		// Two documents share a single GpuWorker and have distinct documentIds.
		AppState doc1(sharedGpu);
		AppState doc2(sharedGpu);
		CHECK(doc1.documentId != doc2.documentId);
		CHECK(&doc1.gpu == &doc2.gpu);

		// Build a 2-layer stack in doc1: Layer 0 (Mandelbrot), Layer 1 (Mandelbrot, active)
		auto L0 = std::make_unique<FractalLayer>();
		L0->name = "Base";
		L0->cf.name = "MyFractal";
		L0->cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L0->cf.makeCLCode(NEW_FILES);
		L0->cf.image.center = Complex<double>(-0.5, 0.25);
		L0->cf.image.zoom = 12.0;

		auto L1 = std::make_unique<FractalLayer>();
		L1->name = "Overlay";
		L1->cf.name = "MyFractal";
		L1->cf.fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
		L1->cf.makeCLCode(NEW_FILES);
		L1->cf.params.fractalParameterMaps.complexParameters["exponent"].first = Complex<double>(3.0, 0.0);
		L1->opacity = 0.6f;
		L1->blend = BlendMode::Screen;

		doc1.layers.push_back(std::move(L0));
		doc1.layers.push_back(std::move(L1));
		doc1.activeLayer = 1;
		doc1.frameLayer = doc1.layers[1].get();

		const SwitchValidationResult val = formulaSwitch::validateSwitch(doc1.active().cf);
		CHECK(val.ok);
		const Complex<double> picked(-0.7, 0.27);

		// ActiveLayerOnly -> 1 layer, switched to Julia, exponent=3, seed=(-0.7, 0.27), reset view
		const StackSnapshot singleStack = formulaSwitch::buildSwitchedStack(
			doc1, val, &picked, SwitchScope::ActiveLayerOnly);
		CHECK(singleStack.layers.size() == 1);
		CHECK(singleStack.fractalName == "MyFractal - julia");
		CHECK(formulaSwitch::formulaDisplayName(singleStack.layers[0].fractal->fractalCLfragmentFile) == "julia");
		CHECK(singleStack.layers[0].fractal->image.center.x == 0.0);
		CHECK(singleStack.layers[0].fractal->image.zoom == 0.75);
		CHECK(std::fabs(singleStack.layers[0].fractal->params.fractalParameterMaps.complexParameters.at("seed").first.x - (-0.7)) < 1e-12);
		CHECK(std::fabs(singleStack.layers[0].fractal->params.fractalParameterMaps.complexParameters.at("exponent").first.x - 3.0) < 1e-12);

		// FullStack -> 2 layers preserved with blend/opacity, both switched to Julia with reset view
		const StackSnapshot fullStack = formulaSwitch::buildSwitchedStack(
			doc1, val, &picked, SwitchScope::FullStack);
		CHECK(fullStack.layers.size() == 2);
		CHECK(fullStack.layers[0].name == "Base");
		CHECK(fullStack.layers[1].name == "Overlay");
		CHECK(fullStack.layers[1].blend == BlendMode::Screen);
		CHECK(std::fabs(fullStack.layers[1].opacity - 0.6f) < 1e-6f);
		CHECK(formulaSwitch::formulaDisplayName(fullStack.layers[0].fractal->fractalCLfragmentFile) == "julia");
		CHECK(formulaSwitch::formulaDisplayName(fullStack.layers[1].fractal->fractalCLfragmentFile) == "julia");
		CHECK(fullStack.layers[0].fractal->image.center.x == 0.0);
		CHECK(fullStack.layers[0].fractal->image.zoom == 0.75);
	}
}

int main()
{
	testDiskFormulasMandelbrotAndJulia();
	testSwitchSyntaxVariantsAndPlacement();
	testValidationErrorsAndTypeAlignment();
	testBuildSwitchedFractalPreservesSettingsAndResetsLocation();
	testDocumentViewTitles();
	testMultiDocAndSwitchedStacksIfGpuAvailable();

	if (failures == 0)
	{
		std::printf("formula_switch_test: all checks passed\n");
		return 0;
	}
	std::printf("formula_switch_test: %d failure(s)\n", failures);
	return 1;
}
