// Headless unit tests for the parameter explorer's math, coordinate transforms,
// parameter read/write helpers, formatting, and preview size calculations.
#include <cmath>
#include <cstdio>
#include <string>

#include "cl_fractal.h"
#include "formula_switch.h"
#include "fractal_layer.h"
#include "param_explorer.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

int main()
{
	using namespace paramExplorer;

	std::printf("1 niceGridStep and minorSubdivisionsForStep\n");
	{
		CHECK_NEAR(niceGridStep(0.08), 0.1, 1e-12);
		CHECK_NEAR(niceGridStep(0.14), 0.1, 1e-12);
		CHECK_NEAR(niceGridStep(0.16), 0.2, 1e-12);
		CHECK_NEAR(niceGridStep(0.34), 0.2, 1e-12);
		CHECK_NEAR(niceGridStep(0.36), 0.5, 1e-12);
		CHECK_NEAR(niceGridStep(0.74), 0.5, 1e-12);
		CHECK_NEAR(niceGridStep(0.76), 1.0, 1e-12);
		CHECK_NEAR(niceGridStep(12.0), 10.0, 1e-12);
		CHECK_NEAR(niceGridStep(0.0), 1.0, 1e-12);

		CHECK(minorSubdivisionsForStep(1.0, true) == 10);
		CHECK(minorSubdivisionsForStep(2.0, true) == 4);
		CHECK(minorSubdivisionsForStep(5.0, true) == 5);
		CHECK(minorSubdivisionsForStep(1.0, false) == 5);
		CHECK(minorSubdivisionsForStep(2.0, false) == 4);
		CHECK(minorSubdivisionsForStep(5.0, false) == 5);
	}

	std::printf("2 niceInitialSpan\n");
	{
		CHECK_NEAR(niceInitialSpan(0.0, false), 4.0, 1e-12);
		CHECK_NEAR(niceInitialSpan(2.0, false), 5.0, 1e-12);
		CHECK_NEAR(niceInitialSpan(0.01, false), 0.02, 1e-12);
		CHECK_NEAR(niceInitialSpan(1.0, false), 2.0, 1e-12);
		CHECK_NEAR(niceInitialSpan(5.0, false), 10.0, 1e-12);
		CHECK(niceInitialSpan(1.0, true) >= 20.0);
		CHECK(niceInitialSpan(100.0, true) >= 200.0);
	}

	std::printf("3 2D complex plane screen <-> complex roundtrip and zoom anchor\n");
	{
		const ImVec2 center(200.f, 150.f);
		Complex<double> viewCenter(1.5, -0.75);
		double upp = 0.01;

		const Complex<double> pt(2.25, 0.35);
		const ImVec2 scr = complexToScreen(pt, center, viewCenter, upp);
		// +Re moves right, +Im moves up (smaller screen Y)
		CHECK(scr.x > center.x);
		CHECK(scr.y < center.y);
		const Complex<double> rt = screenToComplex(scr, center, viewCenter, upp);
		CHECK_NEAR(rt.x, pt.x, 1e-5);
		CHECK_NEAR(rt.y, pt.y, 1e-5);

		// Cursor-anchored zoom keeps value under anchorScreen fixed.
		const ImVec2 anchor(260.f, 110.f);
		const Complex<double> before = screenToComplex(anchor, center, viewCenter, upp);
		zoomViewAt(viewCenter, upp, anchor, center, 0.5, true, false);
		const Complex<double> after = screenToComplex(anchor, center, viewCenter, upp);
		CHECK_NEAR(upp, 0.005, 1e-12);
		CHECK_NEAR(before.x, after.x, 1e-9);
		CHECK_NEAR(before.y, after.y, 1e-9);
	}

	std::printf("4 1D scalar ruler screen <-> scalar roundtrip and zoom anchor\n");
	{
		const float cx = 250.f;
		Complex<double> viewCenter(3.0, 0.0);
		double upp = 0.02;

		const double x = 4.2;
		const float sx = scalarToScreen(x, cx, viewCenter.x, upp);
		CHECK(sx > cx);
		CHECK_NEAR(screenToScalar(sx, cx, viewCenter.x, upp), x, 1e-5);

		const ImVec2 anchor(310.f, 50.f);
		const double before = screenToScalar(anchor.x, cx, viewCenter.x, upp);
		zoomViewAt(viewCenter, upp, anchor, ImVec2(cx, 50.f), 0.5, false, false);
		const double after = screenToScalar(anchor.x, cx, viewCenter.x, upp);
		CHECK_NEAR(upp, 0.01, 1e-12);
		CHECK_NEAR(before, after, 1e-9);
	}

	std::printf("5 readParamValue and writeParamValue across sections and kinds\n");
	{
		clFractal cf;
		cf.params.fractalParameterMaps.complexParameters["exponent"] = { Complex<double>(2.0, 0.5), 0 };
		cf.params.outsideColoringParameterMaps.realParameters["colorDensity"] = { 1.5, 1 };
		cf.params.insideColoringParameterMaps.realParameters["colorDensity"] = { 3.5, 2 };
		cf.params.fractalParameterMaps.integerParameters["steps"] = { 7, 3 };
		MappingSlot m0;
		m0.fragmentFile = "clFragments/mappings/power.cl";
		m0.params.complexParameters["pow"] = { Complex<double>(2.0, 0.0), 4 };
		MappingSlot m1;
		m1.fragmentFile = "clFragments/mappings/mandeljulia.cl";
		m1.params.complexParameters["power"] = { Complex<double>(3.0, 0.0), 5 };
		m1.params.complexParameters["seed"] = { Complex<double>(-0.5, 0.25), 6 };
		m1.params.integerParameters["iterations"] = { 2, 7 };
		cf.mappings.push_back(m0);
		cf.mappings.push_back(m1);

		ParamRef refComplex{ 1, ParamSection::Formula, ParamKind::Complex, "exponent" };
		ParamRef refOutReal{ 1, ParamSection::Outside, ParamKind::Real, "colorDensity" };
		ParamRef refInReal{ 1, ParamSection::Inside, ParamKind::Real, "colorDensity" };
		ParamRef refInt{ 1, ParamSection::Formula, ParamKind::Int, "steps" };
		ParamRef refMapping0{ 1, ParamSection::Mapping, ParamKind::Complex, "pow", 0 };
		ParamRef refMapping1Seed{ 1, ParamSection::Mapping, ParamKind::Complex, "seed", 1 };
		ParamRef refMapping1Iters{ 1, ParamSection::Mapping, ParamKind::Int, "iterations", 1 };
		ParamRef refMappingOob{ 1, ParamSection::Mapping, ParamKind::Complex, "pow", 5 };
		ParamRef refMissing{ 1, ParamSection::Formula, ParamKind::Real, "nope" };

		Complex<double> v;
		CHECK(readParamValue(cf, refComplex, v) && v.x == 2.0 && v.y == 0.5);
		CHECK(readParamValue(cf, refOutReal, v) && v.x == 1.5 && v.y == 0.0);
		CHECK(readParamValue(cf, refInReal, v) && v.x == 3.5 && v.y == 0.0);
		CHECK(readParamValue(cf, refInt, v) && v.x == 7.0 && v.y == 0.0);
		CHECK(readParamValue(cf, refMapping0, v) && v.x == 2.0 && v.y == 0.0);
		CHECK(readParamValue(cf, refMapping1Seed, v) && v.x == -0.5 && v.y == 0.25);
		CHECK(readParamValue(cf, refMapping1Iters, v) && v.x == 2.0 && v.y == 0.0);
		CHECK(!readParamValue(cf, refMappingOob, v));
		CHECK(!readParamValue(cf, refMissing, v));

		// Writing Mapping slot 0 and slot 1 updates each independently without touching Formula.
		CHECK(writeParamValue(cf, refMapping0, Complex<double>(3.0, -0.5)));
		CHECK(writeParamValue(cf, refMapping1Seed, Complex<double>(0.1, -0.8)));
		CHECK(writeParamValue(cf, refMapping1Iters, Complex<double>(4.2, 0.0)));
		CHECK(!writeParamValue(cf, refMappingOob, Complex<double>(1.0, 0.0)));
		CHECK(cf.mappings[0].params.complexParameters["pow"].first == Complex<double>(3.0, -0.5));
		CHECK(cf.mappings[1].params.complexParameters["seed"].first == Complex<double>(0.1, -0.8));
		CHECK(cf.mappings[1].params.integerParameters["iterations"].first == 4);
		CHECK(cf.params.fractalParameterMaps.complexParameters["exponent"].first == Complex<double>(2.0, 0.5));

		// Writing Outside colorDensity must not touch Inside colorDensity.
		CHECK(writeParamValue(cf, refOutReal, Complex<double>(9.25, 0.0)));
		CHECK(readParamValue(cf, refOutReal, v) && v.x == 9.25);
		CHECK(readParamValue(cf, refInReal, v) && v.x == 3.5);

		// Writing Int rounds cleanly.
		CHECK(writeParamValue(cf, refInt, Complex<double>(11.6, 0.0)));
		CHECK(cf.params.fractalParameterMaps.integerParameters["steps"].first == 12);

		// Writing Complex updates both real and imag parts.
		CHECK(writeParamValue(cf, refComplex, Complex<double>(-0.75, 1.25)));
		CHECK(cf.params.fractalParameterMaps.complexParameters["exponent"].first == Complex<double>(-0.75, 1.25));

		// Built-in Color Density (Inside and Outside) read/write independently without
		// colliding with fragment realParameters.
		cf.insideColorDensity = 1.25f;
		cf.outsideColorDensity = 2.5f;
		const ParamRef refOutDens = colorDensityRef(1, ParamSection::Outside);
		const ParamRef refInDens = colorDensityRef(1, ParamSection::Inside);
		const ParamRef refBadDens = colorDensityRef(1, ParamSection::Formula);
		CHECK(readParamValue(cf, refOutDens, v) && std::fabs(v.x - 2.5) < 1e-6 && v.y == 0.0);
		CHECK(readParamValue(cf, refInDens, v) && std::fabs(v.x - 1.25) < 1e-6 && v.y == 0.0);
		CHECK(!readParamValue(cf, refBadDens, v));

		CHECK(writeParamValue(cf, refOutDens, Complex<double>(6.75, 99.0)));
		CHECK(std::fabs(cf.outsideColorDensity - 6.75f) < 1e-6f);
		CHECK(std::fabs(cf.insideColorDensity - 1.25f) < 1e-6f);
		CHECK(std::fabs(cf.params.outsideColoringParameterMaps.realParameters["colorDensity"].first - 9.25) < 1e-12);

		CHECK(writeParamValue(cf, refInDens, Complex<double>(-3.5, 0.0)));
		CHECK(std::fabs(cf.insideColorDensity - (-3.5f)) < 1e-6f);
		CHECK(std::fabs(cf.outsideColorDensity - 6.75f) < 1e-6f);
		CHECK(!writeParamValue(cf, refBadDens, Complex<double>(4.0, 0.0)));
	}

	std::printf("6 computePreviewSize aspect ratio and bounds\n");
	{
		const clSize wide = computePreviewSize(clSize(1280, 720), 600.f, 500.f, 400);
		CHECK(wide.x <= 400 && wide.y <= 400);
		CHECK(wide.x % 8 == 0 && wide.y % 8 == 0);
		const double ratioWide = static_cast<double>(wide.x) / static_cast<double>(wide.y);
		CHECK_NEAR(ratioWide, 1280.0 / 720.0, 0.1);

		const clSize square = computePreviewSize(clSize(800, 800), 300.f, 500.f, 400);
		CHECK(square.x == square.y);
		CHECK(square.x <= 304 && square.x >= 288);
	}

	std::printf("7 tick and value formatting\n");
	{
		CHECK(formatTickLabel(-1e-12, 0.5) == "0.0");
		CHECK(formatTickLabel(2.0, 1.0) == "2");
		CHECK(formatTickLabel(0.25, 0.25) == "0.25");
		CHECK(formatParamValue(Complex<double>(5.4, 0.0), ParamKind::Int, 0.1) == "5");
		const std::string cStr = formatParamValue(Complex<double>(2.0, -0.5), ParamKind::Complex, 0.01);
		CHECK(cStr.find("2.000") != std::string::npos);
		CHECK(cStr.find("- 0.500i") != std::string::npos);
	}

	std::printf("8 complex axis lock toggling and constraint application\n");
	{
		ComplexAxisLock lock = ComplexAxisLock::None;

		// Clicking unchecked Re locks Re.
		lock = toggleComplexAxisLock(lock, ComplexAxisLock::Real);
		CHECK(lock == ComplexAxisLock::Real);

		// Clicking checked Re unlocks it.
		lock = toggleComplexAxisLock(lock, ComplexAxisLock::Real);
		CHECK(lock == ComplexAxisLock::None);

		// Clicking unchecked Im locks Im.
		lock = toggleComplexAxisLock(lock, ComplexAxisLock::Imag);
		CHECK(lock == ComplexAxisLock::Imag);

		// Clicking unchecked Re while Im is locked switches directly to Re.
		lock = toggleComplexAxisLock(lock, ComplexAxisLock::Real);
		CHECK(lock == ComplexAxisLock::Real);

		// Clicking unchecked Im while Re is locked switches directly to Im.
		lock = toggleComplexAxisLock(lock, ComplexAxisLock::Imag);
		CHECK(lock == ComplexAxisLock::Imag);

		// Clicking checked Im unlocks it.
		lock = toggleComplexAxisLock(lock, ComplexAxisLock::Imag);
		CHECK(lock == ComplexAxisLock::None);

		// Constrain candidate coordinates against locked reference.
		const Complex<double> cand(3.25, -4.5);
		const Complex<double> ref(1.5, 0.75);
		const Complex<double> freeVal = applyComplexAxisLock(cand, ref, ComplexAxisLock::None);
		CHECK(freeVal.x == 3.25 && freeVal.y == -4.5);
		const Complex<double> lockedRe = applyComplexAxisLock(cand, ref, ComplexAxisLock::Real);
		CHECK(lockedRe.x == 1.5 && lockedRe.y == -4.5);
		const Complex<double> lockedIm = applyComplexAxisLock(cand, ref, ComplexAxisLock::Imag);
		CHECK(lockedIm.x == 3.25 && lockedIm.y == 0.75);
	}

	std::printf("9 Use main view global persistence via ImGui ini settings and open() behavior\n");
	{
		// Clean starting preference.
		setUseMainViewPreference(false);
		CHECK(!useMainViewPreference());

		ImGuiContext* ctx = ImGui::CreateContext();
		ImGui::SetCurrentContext(ctx);
		ImGui::GetIO().IniFilename = nullptr; // do not read/write disk in unit test
		registerSettingsHandler();

		// Loading ini with UseMainView=1 updates the global preference and new states inherit it.
		ImGui::LoadIniSettingsFromMemory("[ParamExplorer][Settings]\nUseMainView=1\n");
		CHECK(useMainViewPreference());
		{
			ParamExplorerState ex;
			CHECK(ex.useMainView);

			FractalLayer layer;
			layer.cf.params.fractalParameterMaps.complexParameters["exponent"] = { Complex<double>(2.0, 0.0), 0 };
			const ParamRef ref{ layer.id, ParamSection::Formula, ParamKind::Complex, "exponent" };
			open(ex, layer, ref);
			CHECK(ex.open);
			// Small preview window stays hidden when Use main view is enabled.
			CHECK(!ex.previewOpen);
			CHECK(!ex.focusPreview);
		}

		// Saving ini writes UseMainView=1.
		size_t outLen = 0;
		const char* savedOn = ImGui::SaveIniSettingsToMemory(&outLen);
		CHECK(savedOn != nullptr && std::string(savedOn, outLen).find("[ParamExplorer][Settings]\nUseMainView=1") != std::string::npos);

		// Toggling off updates preference and serializes UseMainView=0.
		setUseMainViewPreference(false);
		CHECK(!useMainViewPreference());
		const char* savedOff = ImGui::SaveIniSettingsToMemory(&outLen);
		CHECK(savedOff != nullptr && std::string(savedOff, outLen).find("[ParamExplorer][Settings]\nUseMainView=0") != std::string::npos);

		// Reloading UseMainView=0 keeps it disabled and open() opens the small preview window.
		ImGui::LoadIniSettingsFromMemory("[ParamExplorer][Settings]\nUseMainView=0\n");
		CHECK(!useMainViewPreference());
		{
			ParamExplorerState ex;
			CHECK(!ex.useMainView);
			FractalLayer layer;
			layer.cf.params.fractalParameterMaps.complexParameters["exponent"] = { Complex<double>(2.0, 0.0), 0 };
			const ParamRef ref{ layer.id, ParamSection::Formula, ParamKind::Complex, "exponent" };
			open(ex, layer, ref);
			CHECK(ex.open);
			CHECK(ex.previewOpen);
		}

		ImGui::DestroyContext(ctx);
		setUseMainViewPreference(false);
	}

	std::printf("10 Fractal-viewport coordinate projection for Complex, Real, and Int parameters\n");
	{
		const Complex<double> picked(-3.0, 4.0); // |z| = 5.0
		const Complex<double> current(1.25, -0.75);

		// Complex with no lock -> exact z
		const Complex<double> cNone = projectPickedComplex(picked, ParamKind::Complex,
			ScalarPickComponent::Real, current, ComplexAxisLock::None);
		CHECK_NEAR(cNone.x, -3.0, 1e-12);
		CHECK_NEAR(cNone.y, 4.0, 1e-12);

		// Complex with Re lock -> keeps current Re, takes picked Im
		const Complex<double> cLockRe = projectPickedComplex(picked, ParamKind::Complex,
			ScalarPickComponent::Real, current, ComplexAxisLock::Real);
		CHECK_NEAR(cLockRe.x, 1.25, 1e-12);
		CHECK_NEAR(cLockRe.y, 4.0, 1e-12);

		// Complex with Im lock -> takes picked Re, keeps current Im
		const Complex<double> cLockIm = projectPickedComplex(picked, ParamKind::Complex,
			ScalarPickComponent::Real, current, ComplexAxisLock::Imag);
		CHECK_NEAR(cLockIm.x, -3.0, 1e-12);
		CHECK_NEAR(cLockIm.y, -0.75, 1e-12);

		// Real projections: Re(z), Im(z), |z|
		const Complex<double> rRe = projectPickedComplex(picked, ParamKind::Real,
			ScalarPickComponent::Real, current, ComplexAxisLock::None);
		const Complex<double> rIm = projectPickedComplex(picked, ParamKind::Real,
			ScalarPickComponent::Imag, current, ComplexAxisLock::None);
		const Complex<double> rMag = projectPickedComplex(picked, ParamKind::Real,
			ScalarPickComponent::Magnitude, current, ComplexAxisLock::None);
		CHECK_NEAR(rRe.x, -3.0, 1e-12);
		CHECK_NEAR(rRe.y, 0.0, 1e-12);
		CHECK_NEAR(rIm.x, 4.0, 1e-12);
		CHECK_NEAR(rIm.y, 0.0, 1e-12);
		CHECK_NEAR(rMag.x, 5.0, 1e-12);
		CHECK_NEAR(rMag.y, 0.0, 1e-12);

		// Int projections round to nearest integer
		const Complex<double> pickedFrac(-2.6, 3.4);
		const Complex<double> iRe = projectPickedComplex(pickedFrac, ParamKind::Int,
			ScalarPickComponent::Real, current, ComplexAxisLock::None);
		const Complex<double> iIm = projectPickedComplex(pickedFrac, ParamKind::Int,
			ScalarPickComponent::Imag, current, ComplexAxisLock::None);
		const Complex<double> iMag = projectPickedComplex(pickedFrac, ParamKind::Int,
			ScalarPickComponent::Magnitude, current, ComplexAxisLock::None);
		CHECK_NEAR(iRe.x, -3.0, 1e-12);
		CHECK_NEAR(iRe.y, 0.0, 1e-12);
		CHECK_NEAR(iIm.x, 3.0, 1e-12);
		CHECK_NEAR(iIm.y, 0.0, 1e-12);
		CHECK_NEAR(iMag.x, 4.0, 1e-12); // hypot(-2.6, 3.4) ~= 4.28 -> 4
		CHECK_NEAR(iMag.y, 0.0, 1e-12);
	}

	std::printf("11 openFractalPicker() direct picking, toggle-off, and Grid Explorer transition\n");
	{
		FractalLayer layer;
		layer.cf.params.fractalParameterMaps.complexParameters["seed"] = { Complex<double>(-0.6, 0.4), 0 };
		layer.cf.params.fractalParameterMaps.realParameters["scale"] = { 1.5, 1 };
		const ParamRef seedRef{ layer.id, ParamSection::Formula, ParamKind::Complex, "seed" };
		const ParamRef scaleRef{ layer.id, ParamSection::Formula, ParamKind::Real, "scale" };

		// Direct fractal picking without Use main view opens preview, NOT grid window
		ParamExplorerState ex;
		ex.useMainView = false;
		openFractalPicker(ex, layer, seedRef);
		CHECK(ex.open);
		CHECK(ex.pickFromFractal);
		CHECK(!ex.explorerWindowOpen);
		CHECK(ex.previewOpen);
		CHECK(ex.target == seedRef);

		// Clicking crosshair again on same param closes direct picking session
		openFractalPicker(ex, layer, seedRef);
		CHECK(!ex.open);
		CHECK(!ex.pickFromFractal);
		CHECK(!ex.previewOpen);

		// With Use main view enabled, direct fractal picking keeps small preview closed
		ex.useMainView = true;
		openFractalPicker(ex, layer, scaleRef);
		CHECK(ex.open);
		CHECK(ex.pickFromFractal);
		CHECK(!ex.explorerWindowOpen);
		CHECK(!ex.previewOpen);
		CHECK(ex.target == scaleRef);

		// Opening Grid Explorer on the same param keeps pickFromFractal active and shows grid
		open(ex, layer, scaleRef);
		CHECK(ex.open);
		CHECK(ex.explorerWindowOpen);
		CHECK(ex.pickFromFractal);

		// Clicking crosshair again while Grid Explorer is open turns off pickFromFractal but keeps Grid Explorer open
		openFractalPicker(ex, layer, scaleRef);
		CHECK(ex.open);
		CHECK(ex.explorerWindowOpen);
		CHECK(!ex.pickFromFractal);
	}

	std::printf("12 Preview rendering state reporting for main-render pausing\n");
	{
		ParamExplorerState ex;
		CHECK(!isPreviewRendering(ex));

		ex.open = true;
		ex.previewOpen = true;
		ex.useMainView = false;
		CHECK(!isPreviewRendering(ex));

		ex.jobsInFlight = 1;
		CHECK(isPreviewRendering(ex));

		ex.jobsInFlight = 0;
		ex.hasRenderedState = true;
		ex.currentSamples = 2;
		ex.targetSamples = 13;
		CHECK(isPreviewRendering(ex));

		ex.currentSamples = 13;
		CHECK(!isPreviewRendering(ex));

		// SwitchModeState reporting
		SwitchModeState sw;
		CHECK(!formulaSwitch::isPreviewRendering(sw));
		sw.active = true;
		CHECK(!formulaSwitch::isPreviewRendering(sw));
		sw.compilesInFlight = 1;
		CHECK(formulaSwitch::isPreviewRendering(sw));
		sw.compilesInFlight = 0;
		sw.jobsInFlight = 1;
		CHECK(formulaSwitch::isPreviewRendering(sw));
		sw.jobsInFlight = 0;
		sw.hasRenderedState = true;
		sw.currentSamples = 1;
		sw.targetSamples = 13;
		CHECK(formulaSwitch::isPreviewRendering(sw));
		sw.currentSamples = 13;
		CHECK(!formulaSwitch::isPreviewRendering(sw));
	}

	std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
