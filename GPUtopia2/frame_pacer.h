#pragma once

#include <algorithm>
#include <cmath>

// Per-frame hint returned by the UI/application layer telling the main loop
// whether it must render another frame right away or can sleep until an event
// or timed wakeup occurs.
struct FrameRefreshHint
{
	// State changed this frame in a way that takes effect or becomes visible on
	// the next frame (e.g., GPU result consumed after panels drew, deferred
	// layer switch/removal/undo, pending fractal changes, or pending GPU results).
	bool needsImmediateNextFrame = false;

	// Seconds until the next periodic UI update (e.g. active render timer tick,
	// flashing error tab, or blinking text caret). <= 0 means no periodic wake.
	double nextWakeSeconds = 0.0;

	void requestWakeIn(const double seconds)
	{
		if (seconds <= 0.0 || !std::isfinite(seconds))
			return;
		if (nextWakeSeconds <= 0.0 || seconds < nextWakeSeconds)
			nextWakeSeconds = seconds;
	}
};

struct FramePacerConfig
{
	double monitorRefreshHz = 60.0; // clamped to [30, 240]
	int settleFrames = 4;           // frames to run after an event/state change so ImGui settles
	int fastSwapsToDetectNoVsync = 3;
};

enum class FrameWaitKind
{
	PollNow,               // render next frame immediately (VSync paces us)
	SleepThenPoll,         // VSync is not throttling: sleep `seconds`, then poll & coalesce events
	WaitEventsTimeout,     // idle with periodic UI wakeup: glfwWaitEventsTimeout(seconds)
	WaitEventsIndefinitely // completely idle: glfwWaitEvents()
};

struct FrameWaitAction
{
	FrameWaitKind kind = FrameWaitKind::PollNow;
	double seconds = 0.0;
};

// Decides how the main loop waits between GUI frames:
// - When idle, sleeps via GLFW wait-events (0% CPU/GPU) or wakes only for
//   scheduled UI ticks (e.g. active render timer) and async GPU results.
// - When active with working VSync, lets glfwSwapBuffers pace the loop without
//   adding extra sleep that could miss a vblank.
// - When active without working VSync (driver override, compositor quirk, or
//   secondary-viewport-only rendering), detects consecutive fast swaps and
//   paces frames to the monitor's refresh interval so the loop never busy-spins.
class FramePacer
{
public:
	explicit FramePacer(FramePacerConfig cfg = {})
		: config(cfg)
	{
		config.monitorRefreshHz = clampRefreshHz(config.monitorRefreshHz);
		remainingSettleFrames = std::max(1, config.settleFrames);
	}

	void setMonitorRefreshHz(const double hz)
	{
		if (std::isfinite(hz) && hz > 0.0)
			config.monitorRefreshHz = clampRefreshHz(hz);
	}

	double monitorRefreshHz() const { return config.monitorRefreshHz; }

	double targetFrameInterval() const
	{
		return 1.0 / clampRefreshHz(config.monitorRefreshHz);
	}

	bool isVsyncThrottling() const { return vsyncThrottling; }
	int settleFramesRemaining() const { return remainingSettleFrames; }

	void onActivity()
	{
		remainingSettleFrames = std::max(remainingSettleFrames, std::max(1, config.settleFrames));
	}

	FrameWaitAction finishFrame(
		const double frameDurationSec,
		const double swapDurationSec,
		const bool swapped,
		const bool hadActivityThisFrame,
		const FrameRefreshHint& hint,
		const bool anyMouseDown,
		const bool minimized)
	{
		const double targetInterval = targetFrameInterval();

		// Update VSync detection only from consecutive active frames that
		// actually swapped on a visible main window. The first frame after an
		// idle sleep can legitimately swap quickly even with VSync on (just
		// before vblank or on a triple-buffered swapchain), so ignore it.
		if (swapped)
		{
			if (swapDurationSec >= targetInterval * 0.65)
			{
				fastConsecutiveSwaps = 0;
				vsyncThrottling = true;
			}
			else if (!previousFrameWasIdle && frameDurationSec < targetInterval * 0.5)
			{
				fastConsecutiveSwaps++;
				if (fastConsecutiveSwaps >= std::max(1, config.fastSwapsToDetectNoVsync))
					vsyncThrottling = false;
			}
			else if (!previousFrameWasIdle)
			{
				fastConsecutiveSwaps = 0;
			}
		}

		if (hadActivityThisFrame || hint.needsImmediateNextFrame)
			onActivity();

		// Consume one settle frame for the frame we just rendered unless a
		// brand-new immediate requirement or held mouse keeps us active.
		if (remainingSettleFrames > 0 && !hint.needsImmediateNextFrame && !anyMouseDown)
			remainingSettleFrames--;

		if (minimized)
		{
			// While minimized (and no secondary viewports visible), skip
			// cosmetic settle/timer wakeups, but still drain immediate state
			// transitions (e.g. applying a completed GPU batch and submitting
			// the next one).
			remainingSettleFrames = 0;
			fastConsecutiveSwaps = 0;
			if (hint.needsImmediateNextFrame)
			{
				previousFrameWasIdle = false;
				return { FrameWaitKind::PollNow, 0.0 };
			}
			previousFrameWasIdle = true;
			return { FrameWaitKind::WaitEventsIndefinitely, 0.0 };
		}

		const bool needsContinuous =
			hint.needsImmediateNextFrame || anyMouseDown || (remainingSettleFrames > 0);

		if (needsContinuous)
		{
			previousFrameWasIdle = false;
			// When VSync is not throttling (or we skipped swapping on a hidden
			// main window while interacting with a secondary viewport), pace to
			// the monitor's refresh interval so we never busy-spin.
			if ((!vsyncThrottling || !swapped) && frameDurationSec < targetInterval)
			{
				return { FrameWaitKind::SleepThenPoll, targetInterval - frameDurationSec };
			}
			return { FrameWaitKind::PollNow, 0.0 };
		}

		// Idle: sleep until an OS/GPU event or scheduled periodic UI wakeup.
		previousFrameWasIdle = true;
		fastConsecutiveSwaps = 0;
		if (hint.nextWakeSeconds > 0.0)
		{
			const double waitSec = std::max(hint.nextWakeSeconds, targetInterval);
			return { FrameWaitKind::WaitEventsTimeout, waitSec };
		}
		return { FrameWaitKind::WaitEventsIndefinitely, 0.0 };
	}

private:
	static double clampRefreshHz(const double hz)
	{
		return std::clamp(hz, 30.0, 240.0);
	}

	FramePacerConfig config;
	int remainingSettleFrames = 0;
	int fastConsecutiveSwaps = 0;
	bool vsyncThrottling = true;
	bool previousFrameWasIdle = true;
};
