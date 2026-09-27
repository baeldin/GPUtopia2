#pragma once

#include <array>
#include <string>
#include <vector>
#include <iostream>
#include <fstream>
#include <sstream>
#include <map>
#include <CL/opencl.h>

#include "cl_fractal.h"

// Read a text file into a string; empty if it cannot be read.
std::string readCLFragmentFromFile(const std::string& clFileName);

// clFractal::makeCLCode is defined in cl_handler.cpp; the fragments are
// parsed by fragment::parse (fragment_parser.h).
