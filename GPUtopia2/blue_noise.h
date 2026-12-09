#pragma once

#include <cstdint>

// Precalculated 128x128 toroidal Void-and-Cluster blue noise rank mask
// (Ulichney 1993, sigma = 1.9). Every integer rank in [0, kSize*kSize - 1]
// appears exactly once, giving a uniform histogram with isotropic blue-noise
// spatial frequency characteristics at every threshold density.
namespace blueNoise
{
	inline constexpr int kSize = 128;
	inline constexpr int kMask = kSize - 1;
	inline constexpr int kCount = kSize * kSize;

	extern const uint16_t kMask128x128[kCount];

	// Normalized threshold strictly inside (0, 1) with exact mean 0.5.
	inline float sampleNormalized(const int x, const int y)
	{
		const int tx = x & kMask;
		const int ty = y & kMask;
		return (static_cast<float>(kMask128x128[ty * kSize + tx]) + 0.5f) / static_cast<float>(kCount);
	}
}
