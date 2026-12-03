#pragma once

#include <vector>

#include "color.h"

std::vector<double> solve_linear_eqs(std::vector<double> M, std::vector<double> b);
std::vector<double> calculate_spline_coefficients(std::vector<float> x, std::vector<float> y);
color splined_color(const float x[4], const color colors[4], float index);
color splined_color(const std::vector<float>& x, const std::vector<color>& colors, float index);
