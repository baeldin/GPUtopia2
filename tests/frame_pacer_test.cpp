// Unit tests for FramePacer and FrameRefreshHint (needs no GPU).
#include <cmath>
#include <cstdio>
#include <limits>

#include "frame_pacer.h"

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
	std::printf("A FrameRefreshHint takes minimum positive wake timeout\n");
	{
		FrameRefreshHint h;
		CHECK(!h.needsImmediateNextFrame);
		CHECK_NEAR(h.nextWakeSeconds, 0.0, 1e-9);

		h.requestWakeIn(0.0);
		h.requestWakeIn(-1.0);
		h.requestWakeIn(std::numeric_limits<double>::quiet_NaN());
		h.requestWakeIn(std::numeric_limits<double>::infinity());
		CHECK_NEAR(h.nextWakeSeconds, 0.0, 1e-9);

		h.requestWakeIn(0.25);
		CHECK_NEAR(h.nextWakeSeconds, 0.25, 1e-9);
		h.requestWakeIn(0.50);
		CHECK_NEAR(h.nextWakeSeconds, 0.25, 1e-9);
		h.requestWakeIn(0.05);
		CHECK_NEAR(h.nextWakeSeconds, 0.05, 1e-9);
	}

	std::printf("B Settles after startup/activity and sleeps indefinitely when idle\n");
	{
		FramePacer pacer({ 60.0, 3, 3 });
		const FrameRefreshHint idleHint;
		// Startup arms 3 settle frames; each VSync-paced frame decrements it.
		auto a1 = pacer.finishFrame(0.0166, 0.015, true, false, idleHint, false, false);
		CHECK(a1.kind == FrameWaitKind::PollNow);
		CHECK(pacer.settleFramesRemaining() == 2);

		auto a2 = pacer.finishFrame(0.0166, 0.015, true, false, idleHint, false, false);
		CHECK(a2.kind == FrameWaitKind::PollNow);
		CHECK(pacer.settleFramesRemaining() == 1);

		auto a3 = pacer.finishFrame(0.0166, 0.015, true, false, idleHint, false, false);
		CHECK(a3.kind == FrameWaitKind::WaitEventsIndefinitely);
		CHECK(pacer.settleFramesRemaining() == 0);
		CHECK(pacer.isVsyncThrottling());
	}

	std::printf("C Pure periodic timer ticks render one frame and return to WaitEventsTimeout\n");
	{
		FramePacer pacer({ 60.0, 3, 3 });
		FrameRefreshHint timerHint;
		timerHint.requestWakeIn(0.10);

		// Drain initial settle frames.
		pacer.finishFrame(0.016, 0.014, true, false, timerHint, false, false);
		pacer.finishFrame(0.016, 0.014, true, false, timerHint, false, false);
		auto w1 = pacer.finishFrame(0.016, 0.014, true, false, timerHint, false, false);
		CHECK(w1.kind == FrameWaitKind::WaitEventsTimeout);
		CHECK_NEAR(w1.seconds, 0.10, 1e-6);

		// Timer wakes up with no OS activity and no immediate change: renders
		// one frame and sleeps again immediately (no wasted settle frames).
		auto w2 = pacer.finishFrame(0.001, 0.0005, true, false, timerHint, false, false);
		CHECK(w2.kind == FrameWaitKind::WaitEventsTimeout);
		CHECK_NEAR(w2.seconds, 0.10, 1e-6);
		CHECK(pacer.settleFramesRemaining() == 0);
	}

	std::printf("D Detects VSync off on consecutive fast swaps and paces to monitor refresh\n");
	{
		FramePacer pacer({ 60.0, 3, 3 });
		const double target = pacer.targetFrameInterval();
		CHECK_NEAR(target, 1.0 / 60.0, 1e-6);

		FrameRefreshHint idleHint;
		// First frame after idle can legitimately be fast; does not count.
		auto a1 = pacer.finishFrame(0.001, 0.0002, true, true, idleHint, true, false);
		CHECK(a1.kind == FrameWaitKind::PollNow);
		CHECK(pacer.isVsyncThrottling());

		// Three consecutive fast active swaps trip the no-VSync detector.
		auto a2 = pacer.finishFrame(0.001, 0.0002, true, false, idleHint, true, false);
		CHECK(a2.kind == FrameWaitKind::PollNow);
		CHECK(pacer.isVsyncThrottling());

		auto a3 = pacer.finishFrame(0.001, 0.0002, true, false, idleHint, true, false);
		CHECK(a3.kind == FrameWaitKind::PollNow);
		CHECK(pacer.isVsyncThrottling());

		auto a4 = pacer.finishFrame(0.001, 0.0002, true, false, idleHint, true, false);
		CHECK(!pacer.isVsyncThrottling());
		CHECK(a4.kind == FrameWaitKind::SleepThenPoll);
		CHECK_NEAR(a4.seconds, target - 0.001, 1e-6);

		// If VSync starts blocking again (e.g. window restored / compositor engaged),
		// detection flips right back to VSync throttling with zero extra sleep.
		auto a5 = pacer.finishFrame(0.0165, 0.015, true, false, idleHint, true, false);
		CHECK(pacer.isVsyncThrottling());
		CHECK(a5.kind == FrameWaitKind::PollNow);
	}

	std::printf("E Secondary-viewport-only rendering (swapped=false) still paces cleanly\n");
	{
		FramePacer pacer({ 120.0, 2, 3 });
		const double target = pacer.targetFrameInterval();
		CHECK_NEAR(target, 1.0 / 120.0, 1e-6);

		FrameRefreshHint idleHint;
		auto a1 = pacer.finishFrame(0.001, 0.0, false, true, idleHint, true, false);
		CHECK(a1.kind == FrameWaitKind::SleepThenPoll);
		CHECK_NEAR(a1.seconds, target - 0.001, 1e-6);
	}

	std::printf("F Minimized window skips cosmetic wakeups but drains immediate GPU/state updates\n");
	{
		FramePacer pacer({ 60.0, 3, 3 });
		FrameRefreshHint timerHint;
		timerHint.requestWakeIn(0.05);

		auto m1 = pacer.finishFrame(0.0005, 0.0, false, false, timerHint, false, true);
		CHECK(m1.kind == FrameWaitKind::WaitEventsIndefinitely);

		FrameRefreshHint gpuResultHint;
		gpuResultHint.needsImmediateNextFrame = true;
		gpuResultHint.requestWakeIn(0.05);
		auto m2 = pacer.finishFrame(0.0005, 0.0, false, false, gpuResultHint, false, true);
		CHECK(m2.kind == FrameWaitKind::PollNow);

		// Next frame after draining immediate transition goes straight back to sleep.
		auto m3 = pacer.finishFrame(0.0005, 0.0, false, false, timerHint, false, true);
		CHECK(m3.kind == FrameWaitKind::WaitEventsIndefinitely);
	}

	std::printf("G Refresh rate clamping\n");
	{
		FramePacer pacer;
		pacer.setMonitorRefreshHz(10.0);
		CHECK_NEAR(pacer.monitorRefreshHz(), 30.0, 1e-9);
		pacer.setMonitorRefreshHz(500.0);
		CHECK_NEAR(pacer.monitorRefreshHz(), 240.0, 1e-9);
		pacer.setMonitorRefreshHz(144.0);
		CHECK_NEAR(pacer.monitorRefreshHz(), 144.0, 1e-9);
		pacer.setMonitorRefreshHz(-5.0);
		CHECK_NEAR(pacer.monitorRefreshHz(), 144.0, 1e-9);
	}

	if (failures == 0)
		std::printf("ALL PASSED\n");
	else
		std::printf("%d FAILURES\n", failures);
	return failures == 0 ? 0 : 1;
}
