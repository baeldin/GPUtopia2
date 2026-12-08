#include "cubic_spline.h"

#include <algorithm>
#include <cmath>

namespace
{
	// Closed-form cubic Hermite interpolation on [x1, x2] with Catmull-Rom
	// tangents clamped to 0 at local extrema so the curve does not overshoot.
	inline float hermiteChannel(
		float x0, float x1, float x2, float x3,
		float y0, float y1, float y2, float y3,
		float x)
	{
		const float h = x2 - x1;
		if (h <= 0.f)
			return std::clamp(y1, 0.f, 1.f);

		const float dx1 = x2 - x0;
		const float dx2 = x3 - x1;
		float s1 = 0.f;
		// Do not differentiate across a coincident-node discontinuity (x0 == x1 or x2 == x3).
		if (x1 > x0 && dx1 > 0.f && !((y1 >= y0 && y1 >= y2) || (y1 <= y0 && y1 <= y2)))
			s1 = (y2 - y0) / dx1;
		float s2 = 0.f;
		if (x3 > x2 && dx2 > 0.f && !((y2 >= y1 && y2 >= y3) || (y2 <= y1 && y2 <= y3)))
			s2 = (y3 - y1) / dx2;

		const float t = (x - x1) / h;
		const float t2 = t * t;
		const float t3 = t2 * t;
		const float h00 = 2.f * t3 - 3.f * t2 + 1.f;
		const float h10 = t3 - 2.f * t2 + t;
		const float h01 = -2.f * t3 + 3.f * t2;
		const float h11 = t3 - t2;

		const float val = h00 * y1 + h10 * (h * s1) + h01 * y2 + h11 * (h * s2);
		return std::clamp(val, 0.f, 1.f);
	}
}

std::vector<double> solve_linear_eqs(std::vector<double> M, std::vector<double> b)
{
	const int n = static_cast<int>(b.size());
	for (int ii = 0; ii < n; ii++)
	{
		// Partial pivoting for numerical stability.
		int pivot = ii;
		double maxAbs = std::abs(M[n * ii + ii]);
		for (int kk = ii + 1; kk < n; kk++)
		{
			const double v = std::abs(M[n * kk + ii]);
			if (v > maxAbs)
			{
				maxAbs = v;
				pivot = kk;
			}
		}
		if (maxAbs == 0.0)
			continue;
		if (pivot != ii)
		{
			for (int kk = 0; kk < n; kk++)
				std::swap(M[n * ii + kk], M[n * pivot + kk]);
			std::swap(b[ii], b[pivot]);
		}
		for (int jj = 0; jj < n; jj++)
		{
			if (jj != ii)
			{
				const double fac = M[n * jj + ii] / M[n * ii + ii];
				b[jj] -= fac * b[ii];
				for (int kk = ii; kk < n; kk++)
					M[n * jj + kk] -= fac * M[n * ii + kk];
			}
		}
	}
	for (int ii = 0; ii < n; ii++)
	{
		if (M[n * ii + ii] != 0.0)
		{
			b[ii] /= M[n * ii + ii];
			M[n * ii + ii] = 1.0;
		}
	}
	return b;
}

std::vector<double> calculate_spline_coefficients(std::vector<float> x, std::vector<float> y)
{
	const float dx1 = x[2] - x[0];
	const float dx2 = x[3] - x[1];
	const float s1 = (x[1] <= x[0] || dx1 <= 0.f || (y[1] >= y[0] && y[1] >= y[2]) || (y[1] <= y[0] && y[1] <= y[2]))
		? 0.f : (y[2] - y[0]) / dx1;
	const float s2 = (x[3] <= x[2] || dx2 <= 0.f || (y[2] >= y[1] && y[2] >= y[3]) || (y[2] <= y[1] && y[2] <= y[3]))
		? 0.f : (y[3] - y[1]) / dx2;
	std::vector<double> M = {
			std::pow(x[1], 3), std::pow(x[1], 2), x[1], 1.0,
		3 * std::pow(x[1], 2),     2.0 * x[1],    1.0, 0.0,
			std::pow(x[2], 3), std::pow(x[2], 2), x[2], 1.0,
		3 * std::pow(x[2], 2),     2.0 * x[2],    1.0, 0.0 };
	std::vector<double> b = { y[1], s1, y[2], s2 };
	return solve_linear_eqs(M, b);
}

color splined_color(const float x[4], const color colors[4], float index)
{
	return color(
		hermiteChannel(x[0], x[1], x[2], x[3], colors[0].r, colors[1].r, colors[2].r, colors[3].r, index),
		hermiteChannel(x[0], x[1], x[2], x[3], colors[0].g, colors[1].g, colors[2].g, colors[3].g, index),
		hermiteChannel(x[0], x[1], x[2], x[3], colors[0].b, colors[1].b, colors[2].b, colors[3].b, index),
		hermiteChannel(x[0], x[1], x[2], x[3], colors[0].a, colors[1].a, colors[2].a, colors[3].a, index));
}

color splined_color(const std::vector<float>& x, const std::vector<color>& colors, float index)
{
	return splined_color(x.data(), colors.data(), index);
}
