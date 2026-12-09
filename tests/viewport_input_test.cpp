// Unit tests for main-view DPI-exempt sizing, discrete zoom ladder, tab title
// formatting, physical-pixel snapping, and zoom-toward-cursor scroll math
// (needs no GPU).
#include <cmath>
#include <cstdio>
#include <string>

#include "viewport_input.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define CHECK_NEAR(a, b, eps) do { \
	const double _a = (a), _b = (b); \
	if (std::fabs(_a - _b) > (eps)) { \
		std::printf("  FAIL %s:%d  %s (%.6f vs %.6f)\n", __FILE__, __LINE__, #a " == " #b, _a, _b); \
		failures++; \
	} \
} while (0)

int main()
{
	std::printf("A Discrete zoom ladder covers 1/32..1/2, 1, 2..12 and clamps bounds\n");
	{
		CHECK_NEAR(input::viewportZoomFactor(0), 1.0, 1e-12);
		for (int mult = 2; mult <= 12; ++mult)
		{
			const int step = mult - 1;
			CHECK(input::clampViewportZoomStep(step) == step);
			CHECK_NEAR(input::viewportZoomFactor(step), static_cast<double>(mult), 1e-12);
		}
		for (int denom = 2; denom <= 32; ++denom)
		{
			const int step = -(denom - 1);
			CHECK(input::clampViewportZoomStep(step) == step);
			CHECK_NEAR(input::viewportZoomFactor(step), 1.0 / static_cast<double>(denom), 1e-12);
		}
		CHECK(input::clampViewportZoomStep(100) == input::kMaxViewportZoomStep);
		CHECK(input::clampViewportZoomStep(-100) == input::kMinViewportZoomStep);
		CHECK_NEAR(input::viewportZoomFactor(100), 12.0, 1e-12);
		CHECK_NEAR(input::viewportZoomFactor(-100), 1.0 / 32.0, 1e-12);
	}

	std::printf("B Tab descriptor shows scale percentage with 2 decimals and stable ImGui ID\n");
	{
		CHECK(input::formatMainViewTitle("Untitled", 0) == "Untitled (100.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", 1) == "Untitled (200.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", 11) == "Untitled (1200.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", -1) == "Untitled (50.00%)###Main View");
		CHECK(input::formatMainViewTitle("Untitled", -2) == "Untitled (33.33%)###Main View");
		CHECK(input::formatMainViewTitle("My Fractal", -5) == "My Fractal (16.67%)###Main View");
		const std::string minTitle = input::formatMainViewTitle("Untitled", -31);
		CHECK(minTitle == "Untitled (3.12%)###Main View" || minTitle == "Untitled (3.13%)###Main View");
		CHECK(input::formatMainViewTitle("", 0) == "Untitled (100.00%)###Main View");
	}

	std::printf("C Display size exempts main view from OS framebuffer scaling\n");
	{
		const clSize img{ 1000, 800 };
		const ImVec2 scale125(1.25f, 1.25f);

		const ImVec2 s100 = input::computeViewportDisplaySize(img, 0, scale125);
		CHECK_NEAR(s100.x, 800.0, 1e-5);
		CHECK_NEAR(s100.y, 640.0, 1e-5);
		CHECK_NEAR(s100.x * scale125.x, 1000.0, 1e-4);
		CHECK_NEAR(s100.y * scale125.y, 800.0, 1e-4);

		// 300% -> exact 3x physical pixels
		const ImVec2 s300 = input::computeViewportDisplaySize(img, 2, scale125);
		CHECK_NEAR(s300.x * scale125.x, 3000.0, 1e-4);
		CHECK_NEAR(s300.y * scale125.y, 2400.0, 1e-4);

		// 50% -> exact 1/2 physical pixels
		const ImVec2 s50 = input::computeViewportDisplaySize(img, -1, scale125);
		CHECK_NEAR(s50.x * scale125.x, 500.0, 1e-4);
		CHECK_NEAR(s50.y * scale125.y, 400.0, 1e-4);

		// 1/3 -> rounded to integer physical pixels (333 x 267)
		const ImVec2 sThird = input::computeViewportDisplaySize(img, -2, scale125);
		CHECK_NEAR(sThird.x * scale125.x, 333.0, 1e-4);
		CHECK_NEAR(sThird.y * scale125.y, 267.0, 1e-4);

		// Small image at 1/32 stays at least 1 physical pixel
		const ImVec2 tiny = input::computeViewportDisplaySize(clSize{ 8, 4 }, -31, scale125);
		CHECK_NEAR(tiny.x * scale125.x, 1.0, 1e-4);
		CHECK_NEAR(tiny.y * scale125.y, 1.0, 1e-4);

		// Scale (1, 1) and invalid (0, 0) fall back cleanly
		const ImVec2 s1x = input::computeViewportDisplaySize(img, 0, ImVec2(1.0f, 1.0f));
		CHECK_NEAR(s1x.x, 1000.0, 1e-5);
		CHECK_NEAR(s1x.y, 800.0, 1e-5);
		const ImVec2 s0 = input::computeViewportDisplaySize(img, 0, ImVec2(0.0f, -1.0f));
		CHECK_NEAR(s0.x, 1000.0, 1e-5);
		CHECK_NEAR(s0.y, 800.0, 1e-5);
	}

	std::printf("D Physical-pixel snapping aligns image origin to integer framebuffer pixels\n");
	{
		const ImVec2 snapped = input::snapToPhysicalPixel(ImVec2(13.0f, 51.0f), ImVec2(0.0f, 0.0f), ImVec2(1.25f, 1.25f));
		CHECK_NEAR(snapped.x * 1.25f, 16.0, 1e-5);
		CHECK_NEAR(snapped.y * 1.25f, 64.0, 1e-5);

		const ImVec2 vpPos(100.0f, 200.0f);
		const ImVec2 scale15(1.5f, 1.5f);
		const ImVec2 snappedVp = input::snapToPhysicalPixel(ImVec2(113.0f, 221.0f), vpPos, scale15);
		const double physX = (snappedVp.x - vpPos.x) * scale15.x;
		const double physY = (snappedVp.y - vpPos.y) * scale15.y;
		CHECK_NEAR(physX, std::round(physX), 1e-5);
		CHECK_NEAR(physY, std::round(physY), 1e-5);
	}

	std::printf("E Zoom-toward-cursor keeps the hovered image point stationary\n");
	{
		// Window content starts at (10, 50), scroll=(0,0), mouse at (110, 150) -> 100px into image.
		const ImVec2 sIn = input::computeZoomedScroll(
			ImVec2(110.0f, 150.0f), ImVec2(10.0f, 50.0f), ImVec2(0.0f, 0.0f), 1.0, 2.0);
		CHECK_NEAR(sIn.x, 100.0, 1e-5);
		CHECK_NEAR(sIn.y, 100.0, 1e-5);

		// Zooming back out from 2x to 1x with imgOrigin shifted by -scroll restores (0, 0).
		const ImVec2 sOut = input::computeZoomedScroll(
			ImVec2(110.0f, 150.0f), ImVec2(-90.0f, -50.0f), ImVec2(100.0f, 100.0f), 2.0, 1.0);
		CHECK_NEAR(sOut.x, 0.0, 1e-5);
		CHECK_NEAR(sOut.y, 0.0, 1e-5);

		// Never returns negative scroll.
		const ImVec2 sClamped = input::computeZoomedScroll(
			ImVec2(50.0f, 50.0f), ImVec2(10.0f, 10.0f), ImVec2(0.0f, 0.0f), 1.0, 0.5);
		CHECK_NEAR(sClamped.x, 0.0, 1e-5);
		CHECK_NEAR(sClamped.y, 0.0, 1e-5);
	}

	if (failures)
	{
		std::printf("FAILED: %d check(s)\n", failures);
		return 1;
	}
	std::printf("PASS\n");
	return 0;
}
