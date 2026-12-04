#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

// Formats a duration in seconds into a compact, human-readable string:
//   < 10 s:  "0.42 s", "9.99 s"
//   < 60 s:  "10.0 s", "59.9 s"
//   < 1 h:   "1m 00s", "59m 59s"
//   >= 1 h:  "1h 00m 00s"
inline std::string formatDuration(double seconds)
{
	if (!std::isfinite(seconds))
		return "--";
	if (seconds < 0.0)
		seconds = 0.0;

	char buf[64];
	if (seconds < 9.995)
	{
		std::snprintf(buf, sizeof(buf), "%.2f s", seconds);
	}
	else if (seconds < 59.95)
	{
		std::snprintf(buf, sizeof(buf), "%.1f s", seconds);
	}
	else
	{
		const long long totalSec = static_cast<long long>(std::llround(seconds));
		const long long hours = totalSec / 3600;
		const long long minutes = (totalSec % 3600) / 60;
		const long long secs = totalSec % 60;
		if (hours > 0)
			std::snprintf(buf, sizeof(buf), "%lldh %02lldm %02llds", hours, minutes, secs);
		else
			std::snprintf(buf, sizeof(buf), "%lldm %02llds", minutes, secs);
	}
	return std::string(buf);
}

// Tracks active rendering time, estimated total duration, and final total
// duration for a single FractalLayer render generation. UI thread only.
struct RenderTimer
{
	using Clock = std::chrono::steady_clock;
	using TimePoint = Clock::time_point;

	bool started = false;
	bool running = false;
	bool finished = false;

	double accumulatedSeconds = 0.0;  // active render time from completed running segments
	TimePoint segmentStart{};         // start of the current running segment (when running == true)
	double finalSeconds = 0.0;        // frozen total duration once finished == true

	double elapsedAtLastUpdate = 0.0; // active elapsed time at last sample-count advance
	uint32_t lastSampleCount = 0;     // samples completed as of last update
	uint32_t targetSampleCount = 0;   // target samples for the current render

	bool hasSteadyRate = false;
	double smoothedSecPerSample = 0.0; // time-weighted EMA of seconds/sample after the first sample

	void reset() { *this = RenderTimer{}; }

	double elapsed(const TimePoint now = Clock::now()) const
	{
		if (!started) return 0.0;
		if (finished) return finalSeconds;
		if (!running) return accumulatedSeconds;
		const double dt = std::chrono::duration<double>(now - segmentStart).count();
		return accumulatedSeconds + std::max(0.0, dt);
	}

	void start(const uint32_t targetSamples, const TimePoint now = Clock::now())
	{
		reset();
		started = true;
		running = true;
		segmentStart = now;
		targetSampleCount = targetSamples;
	}

	void pause(const TimePoint now = Clock::now())
	{
		if (!started || finished || !running) return;
		accumulatedSeconds = elapsed(now);
		running = false;
	}

	void resume(const TimePoint now = Clock::now())
	{
		if (!started || finished || running) return;
		running = true;
		segmentStart = now;
	}

	void onSamplesCompleted(const uint32_t samplesDone, const uint32_t targetSamples,
		const TimePoint now = Clock::now())
	{
		if (!started)
		{
			started = true;
			running = true;
			segmentStart = now;
		}
		targetSampleCount = targetSamples;
		const double nowElapsed = elapsed(now);
		if (samplesDone > lastSampleCount)
		{
			const uint32_t batchSamples = samplesDone - lastSampleCount;
			const double batchDt = std::max(0.0, nowElapsed - elapsedAtLastUpdate);
			// Ignore the initial 0 -> first-sample batch for the steady-state rate
			// once subsequent batches arrive, since sample 0 includes one-time setup
			// and band-size adaptation overhead.
			if (lastSampleCount > 0 && batchDt > 0.0)
			{
				const double batchRate = batchDt / static_cast<double>(batchSamples);
				if (!hasSteadyRate)
				{
					smoothedSecPerSample = batchRate;
					hasSteadyRate = true;
				}
				else
				{
					constexpr double tau = 3.0;
					const double alpha = 1.0 - std::exp(-batchDt / tau);
					smoothedSecPerSample += alpha * (batchRate - smoothedSecPerSample);
				}
			}
			elapsedAtLastUpdate = nowElapsed;
			lastSampleCount = samplesDone;
		}
		if (targetSamples > 0 && samplesDone >= targetSamples)
		{
			accumulatedSeconds = nowElapsed;
			finalSeconds = nowElapsed;
			running = false;
			finished = true;
		}
	}

	// Estimated total render time in seconds, or std::nullopt before the first
	// sample completes. Returns finalSeconds once finished.
	std::optional<double> estimatedTotal(const TimePoint now = Clock::now()) const
	{
		if (!started || targetSampleCount == 0)
			return std::nullopt;
		if (finished)
			return finalSeconds;
		if (lastSampleCount == 0)
			return std::nullopt;

		const uint32_t remaining = (targetSampleCount > lastSampleCount)
			? (targetSampleCount - lastSampleCount)
			: 0u;
		const double secPerSample = hasSteadyRate
			? smoothedSecPerSample
			: (elapsedAtLastUpdate / static_cast<double>(lastSampleCount));
		const double est = elapsedAtLastUpdate + static_cast<double>(remaining) * secPerSample;
		return std::max(est, elapsed(now));
	}
};
