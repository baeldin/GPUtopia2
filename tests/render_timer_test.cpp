// Unit tests for RenderTimer and formatDuration (needs no GPU).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

#include "render_timer.h"

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)
#define CHECK_NEAR(a, b, eps) do { \
	const double _a = (a), _b = (b); \
	if (std::fabs(_a - _b) > (eps)) { \
		std::printf("  FAIL %s:%d  %s (%.6f vs %.6f)\n", __FILE__, __LINE__, #a " == " #b, _a, _b); \
		failures++; \
	} \
} while (0)

static RenderTimer::TimePoint atSeconds(const double s)
{
	return RenderTimer::TimePoint(
		std::chrono::duration_cast<RenderTimer::Clock::duration>(std::chrono::duration<double>(s)));
}

int main()
{
	std::printf("A formatDuration\n");
	{
		CHECK(formatDuration(0.0) == "0.00 s");
		CHECK(formatDuration(-2.5) == "0.00 s");
		CHECK(formatDuration(0.034) == "0.03 s");
		CHECK(formatDuration(1.234) == "1.23 s");
		CHECK(formatDuration(9.994) == "9.99 s");
		CHECK(formatDuration(9.995) == "10.0 s");
		CHECK(formatDuration(12.34) == "12.3 s");
		CHECK(formatDuration(59.94) == "59.9 s");
		CHECK(formatDuration(59.96) == "1m 00s");
		CHECK(formatDuration(65.2) == "1m 05s");
		CHECK(formatDuration(3599.4) == "59m 59s");
		CHECK(formatDuration(3599.6) == "1h 00m 00s");
		CHECK(formatDuration(3661.0) == "1h 01m 01s");
		CHECK(formatDuration(std::numeric_limits<double>::quiet_NaN()) == "--");
		CHECK(formatDuration(std::numeric_limits<double>::infinity()) == "--");
	}

	std::printf("B RenderTimer steady-state estimation ignores first-sample setup spike\n");
	{
		RenderTimer t;
		CHECK(!t.started && !t.running && !t.finished);
		CHECK_NEAR(t.elapsed(atSeconds(5.0)), 0.0, 1e-9);
		CHECK(!t.estimatedTotal(atSeconds(5.0)).has_value());

		// Start render for 20 samples at t = 10.0s.
		t.start(20, atSeconds(10.0));
		CHECK(t.started && t.running && !t.finished);
		CHECK_NEAR(t.elapsed(atSeconds(10.25)), 0.25, 1e-6);
		// Before any sample completes, no estimate is available.
		CHECK(!t.estimatedTotal(atSeconds(10.25)).has_value());

		// Sample 1 takes 0.60s (0.50s one-time setup + 0.10s compute).
		t.onSamplesCompleted(1, 20, atSeconds(10.60));
		CHECK(!t.finished);
		CHECK_NEAR(t.elapsed(atSeconds(10.60)), 0.60, 1e-6);
		const auto est1 = t.estimatedTotal(atSeconds(10.60));
		CHECK(est1.has_value());
		CHECK_NEAR(*est1, 12.0, 1e-4);

		// Samples 2..6 (5 samples) take 0.50s (0.10s/sample steady rate).
		t.onSamplesCompleted(6, 20, atSeconds(11.10));
		CHECK(t.hasSteadyRate);
		// Est total = 1.10s elapsed + 14 remaining * 0.10s = 2.50s.
		const auto est2 = t.estimatedTotal(atSeconds(11.10));
		CHECK(est2.has_value());
		CHECK_NEAR(*est2, 2.50, 1e-4);

		// Mid-batch ticking keeps estTotal steady while elapsed advances.
		CHECK_NEAR(t.elapsed(atSeconds(11.50)), 1.50, 1e-6);
		CHECK_NEAR(*t.estimatedTotal(atSeconds(11.50)), 2.50, 1e-4);

		// If elapsed overtakes the estimate, estTotal clamps up to elapsed.
		CHECK_NEAR(*t.estimatedTotal(atSeconds(13.00)), 3.00, 1e-4);

		// Finish at t = 12.50s (elapsed = 2.50s).
		t.onSamplesCompleted(20, 20, atSeconds(12.50));
		CHECK(t.finished && !t.running);
		CHECK_NEAR(t.finalSeconds, 2.50, 1e-6);
		// Elapsed and estimatedTotal freeze at finalSeconds even much later.
		CHECK_NEAR(t.elapsed(atSeconds(99.0)), 2.50, 1e-6);
		CHECK_NEAR(*t.estimatedTotal(atSeconds(99.0)), 2.50, 1e-6);
		// Pausing/resuming a finished timer leaves it frozen.
		t.pause(atSeconds(100.0));
		t.resume(atSeconds(101.0));
		CHECK(t.finished && !t.running);
		CHECK_NEAR(t.finalSeconds, 2.50, 1e-6);
	}

	std::printf("C RenderTimer pause and resume exclude hidden/tonemap time\n");
	{
		RenderTimer t;
		t.start(10, atSeconds(0.0));
		t.onSamplesCompleted(1, 10, atSeconds(1.0));
		t.onSamplesCompleted(2, 10, atSeconds(2.0));

		// Pause for 60s (e.g. layer hidden).
		t.pause(atSeconds(2.0));
		CHECK(!t.running && t.started && !t.finished);
		CHECK_NEAR(t.elapsed(atSeconds(30.0)), 2.0, 1e-6);
		CHECK_NEAR(*t.estimatedTotal(atSeconds(30.0)), 10.0, 1e-4);

		// Resume at t = 62.0s; 1s later sample 3 finishes.
		t.resume(atSeconds(62.0));
		CHECK(t.running);
		t.onSamplesCompleted(3, 10, atSeconds(63.0));
		CHECK_NEAR(t.elapsed(atSeconds(63.0)), 3.0, 1e-6);
		CHECK_NEAR(*t.estimatedTotal(atSeconds(63.0)), 10.0, 1e-4);

		// Complete remaining 7 samples in 7s -> total must be 10.0s, not 70.0s.
		t.onSamplesCompleted(10, 10, atSeconds(70.0));
		CHECK(t.finished);
		CHECK_NEAR(t.finalSeconds, 10.0, 1e-6);
	}

	std::printf("D RenderTimer single-sample render and reset\n");
	{
		RenderTimer t;
		t.start(1, atSeconds(5.0));
		t.onSamplesCompleted(1, 1, atSeconds(5.04));
		CHECK(t.finished && !t.running);
		CHECK_NEAR(t.finalSeconds, 0.04, 1e-6);

		t.reset();
		CHECK(!t.started && !t.running && !t.finished);
		CHECK_NEAR(t.elapsed(atSeconds(10.0)), 0.0, 1e-9);
		CHECK(!t.estimatedTotal(atSeconds(10.0)).has_value());
	}

	std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
	return failures ? 1 : 0;
}
