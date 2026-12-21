#pragma once
#include <map>
#include <cmath>
#include <fstream>
#include <iostream>

#include "json.hpp"
using json = nlohmann::ordered_json;

#include "gradient.h"
#include "sampling.h"
#include "complex_number.h"
#include "fragment_parser.h"

// Default gradient for a new fractal; defined in test_gradients.cpp.
extern const Gradient volcano_under_a_glacier2;

#define NEW_FILES true
#define SAME_FILES false

typedef std::map<std::string, std::pair<int, int>> parameterMapInt;
typedef std::map<std::string, std::pair<bool, int>> parameterMapBool;
typedef std::map<std::string, std::pair<double, int>> parameterMapReal;
typedef std::map<std::string, std::pair<Complex<double>, int>> parameterMapComplex;
typedef std::map<std::string, std::pair<color, int>> parameterMapColor;

typedef std::map<std::string, std::pair<float, int>> parameterMapFloat;
typedef std::map<std::string, std::pair<Complex<float>, int>> parameterMapComplexFloat;

// support enum type parameter that is displayed as combo in the Ui
struct enumParameter
{
	int value;
	std::vector<std::string> labels;
	NLOHMANN_DEFINE_TYPE_INTRUSIVE(enumParameter, value, labels);
};

inline const bool operator==(const enumParameter& lhs, const enumParameter& rhs)
{
	return (lhs.value == rhs.value);
}

typedef std::map<std::string, std::pair<enumParameter, int>> parameterMapEnum;

// Built-in function parameter displayed as a dropdown in the UI and specialized
// at OpenCL compile time via -DSPEC_<kernelName>=<index>. Serialized by name in
// JSON so saved .clf files stay valid if new functions are added later.
struct funcParameter
{
	int value = 22; // index into fragment::builtinFunctionNames() ("ident")
};

inline void to_json(json& j, const funcParameter& p)
{
	const auto& names = fragment::builtinFunctionNames();
	j = names[fragment::sanitizeBuiltinFunction(p.value)];
}

inline void from_json(const json& j, funcParameter& p)
{
	if (j.is_string())
	{
		const int idx = fragment::findBuiltinFunction(j.get<std::string>());
		p.value = (idx >= 0) ? idx : fragment::sanitizeBuiltinFunction(-1);
	}
	else if (j.is_number_integer())
	{
		p.value = fragment::sanitizeBuiltinFunction(j.get<int>());
	}
	else
	{
		p.value = fragment::sanitizeBuiltinFunction(-1);
	}
}

inline const bool operator==(const funcParameter& lhs, const funcParameter& rhs)
{
	return (lhs.value == rhs.value);
}

typedef std::map<std::string, funcParameter> parameterMapFunc;

inline const bool operator==(const cl_int2& lhs, const cl_int2& rhs)
{
	return
		(lhs.x == rhs.x && lhs.y == rhs.y);
}

inline const bool operator==(const cl_float2& lhs, const cl_float2& rhs)
{
	return
		(lhs.x == rhs.x && lhs.y == rhs.y);
}

inline const bool operator==(const cl_float4& lhs, const cl_float4& rhs)
{
	return
		(lhs.x == rhs.x && lhs.y == rhs.y &&
			lhs.z == rhs.z && lhs.w == rhs.w);
}

// flexible struct that holds parameters in a way that they can be used to make UI elements too
struct parameterMaps
{
	parameterMapInt integerParameters;
	parameterMapBool boolParameters;
	parameterMapReal realParameters;
	parameterMapComplex complexParameters;	
	parameterMapColor colorParameters;
	parameterMapEnum enumParameters;
	parameterMapFunc funcParameters;
	NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(parameterMaps, integerParameters, boolParameters,
		realParameters, complexParameters, colorParameters, enumParameters, funcParameters);
};


inline const bool operator==(const parameterMaps& lhs, const parameterMaps& rhs)
{
	return (
		lhs.integerParameters == rhs.integerParameters &&
		lhs.boolParameters == rhs.boolParameters &&
		lhs.realParameters == rhs.realParameters &&
		lhs.complexParameters == rhs.complexParameters &&
		lhs.colorParameters == rhs.colorParameters &&
		lhs.enumParameters == rhs.enumParameters &&
		lhs.funcParameters == rhs.funcParameters);
}

struct MappingSlot
{
	std::string fragmentFile = "clFragments/mappings/power.cl";
	std::string fragmentEntry; // optional entry name inside a multi-entry .cl file
	bool enabled = true;
	parameterMaps params;
	// Fragment file/entry `params` was last generated from (not saved).
	std::string paramsFile;
	std::string paramsEntry;
	// Default parameter values parsed from `fragmentFile` (not saved).
	parameterMaps defaultParams;
};

inline void to_json(json& j, const MappingSlot& s)
{
	j = json::object();
	j["fragmentFile"] = s.fragmentFile;
	if (!s.fragmentEntry.empty())
		j["fragmentEntry"] = s.fragmentEntry;
	j["enabled"] = s.enabled;
	j["params"] = s.params;
}

inline void from_json(const json& j, MappingSlot& s)
{
	MappingSlot def;
	s.fragmentFile = j.value("fragmentFile", def.fragmentFile);
	s.fragmentEntry = j.value("fragmentEntry", std::string());
	s.enabled = j.value("enabled", def.enabled);
	s.params = j.contains("params") ? j.at("params").get<parameterMaps>() : def.params;
}

inline const bool operator==(const MappingSlot& lhs, const MappingSlot& rhs)
{
	return (
		lhs.fragmentFile == rhs.fragmentFile &&
		lhs.fragmentEntry == rhs.fragmentEntry &&
		lhs.enabled == rhs.enabled &&
		lhs.params == rhs.params);
}

struct paramCollector
{
	parameterMaps fractalParameterMaps;
	parameterMaps insideColoringParameterMaps;
	parameterMaps outsideColoringParameterMaps;
	NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(paramCollector, fractalParameterMaps,
		outsideColoringParameterMaps, insideColoringParameterMaps);
};

inline const bool operator==(const paramCollector& lhs, const paramCollector& rhs)
{
	return (
		lhs.fractalParameterMaps == rhs.fractalParameterMaps &&
		lhs.insideColoringParameterMaps == rhs.insideColoringParameterMaps &&
		lhs.outsideColoringParameterMaps == rhs.outsideColoringParameterMaps);
}

// True when every parameter present in both `current` and `defaults` already
// holds its default value.
bool parametersMatchDefaults(const parameterMaps& current, const parameterMaps& defaults);

// Reset every parameter in `current` that has a matching entry in `defaults`
// back to its default value (preserving kernel argument indices and enum labels).
// Returns true if at least one parameter changed.
bool resetParametersToDefaults(parameterMaps& current, const parameterMaps& defaults);

struct clSize
{
	int x;
	int y;
	clSize() : x(1280), y(720) {}
	clSize(const float x_, const float y_) : x(x_), y(y_) {}
	NLOHMANN_DEFINE_TYPE_INTRUSIVE(clSize, x, y);
};

inline const bool operator==(const clSize& lhs, const clSize& rhs)
{
	return (lhs.x == rhs.x && lhs.y == rhs.y);
}

inline const bool operator!=(const clSize& lhs, const clSize& rhs) { return !(lhs == rhs); }

// settings for the image generated from the fractal, including default values
struct clFractalImage
{
	clSize size = { 1280, 720 };
	double aspectRatio = (double)size.x / (double)size.y;
	Complex<double> center = Complex<double>(-0.5, 0.);
	Complex<double> span = Complex<double>(4. / 0.75, 4. / 0.75 / aspectRatio);
	// cl_float4 complexSubplane = { 0.f, 0.f, 4.f, 4.f / aspectRatio };
	int targetQuality = 3;
	uint32_t currentQuality = 0;
	double zoom = 0.75;
	float angle = 0.f;
	uint32_t current_sample_count = 0;
	uint32_t target_sample_count = 1;
	uint32_t next_update_sample_count = 1;
	clFractalImage() {
		aspectRatio = (double)size.x / (double)size.y;
		updateComplexSubplane();
	}
	void updateComplexSubplane();
	void resetStatus() {
		this->currentQuality = 0;
		this->current_sample_count = 0;
		this->next_update_sample_count = 1;
		this->target_sample_count = fibonacci_number(this->targetQuality);
	}
	Complex<double> rotation() const { return Complex<double>(std::cos(angle / 180. * CL_M_PI), std::sin(angle / 180. * CL_M_PI)); }
	// cl_float2 complex2image(Complex<float> z);
	Complex<double> image2complex(const cl_double2 xy) const;
	Complex<double> image2complex(const cl_int2 xy_int) const
	{
		const cl_double2 xy = { xy_int.x, xy_int.y };
		return image2complex(xy);
	}
	Complex<double> image2complex(const float x, const float y) const
	{
		const cl_double2 xy = { x, y };
		return image2complex(xy);
	}
	Complex<double> image2complex(const int x, const int y) const
	{
		const cl_double2 xy = { x, y };
		return image2complex(xy);
	}
	NLOHMANN_DEFINE_TYPE_INTRUSIVE(clFractalImage, center, zoom, angle, size, targetQuality, span);
};

inline const bool operator==(const clFractalImage& lhs, const clFractalImage& rhs)
{
	return(
		lhs.size == rhs.size &&
		lhs.aspectRatio == rhs.aspectRatio &&
		// lhs.complexSubplane == rhs.complexSubplane &&
		lhs.center == rhs.center &&
		lhs.angle == rhs.angle &&
		lhs.targetQuality == rhs.targetQuality &&
		lhs.zoom == rhs.zoom);
}

inline const bool operator!=(const clFractalImage& lhs, const clFractalImage& rhs)
{
	return !(lhs == rhs);
}

// Apply the navigation step `from` -> `to` to `dst`, converted into dst's own
// frame so that layers sitting at different positions, zooms or orientations
// keep their relative arrangement instead of being snapped onto `to`.
// Returns false when nothing moved, so callers can leave dst rendering.
bool applyNavigationDelta(clFractalImage& dst, const clFractalImage& from,
	const clFractalImage& to, const bool doCenter, const bool doZoom, const bool doAngle);

struct clFractalStatus
{
	bool done = false;
	bool filesOK = false;
	// fragment::Status codes and the parser's "line N: ..." messages
	int fractalFragmentStatus = 0;
	int insideColoringFragmentStatus = 0;
	int outsideColoringFragmentStatus = 0;
	std::vector<int> mappingFragmentStatuses;
	std::string fractalFragmentMessage;
	std::string insideColoringFragmentMessage;
	std::string outsideColoringFragmentMessage;
	std::vector<std::string> mappingFragmentMessages;
};

class clFractal;

struct flameRenderSettings
{
	float brightness = 4.f;
	float gamma = 2.f;
	float vibrancy = 1.f;
	float gammaThreshold = 0.01f;
	float highlightPower = 0.f;
	flameRenderSettings() {}
	flameRenderSettings(const float b_, const float g_, const float v_,
		const float gt_ = 0.01f, const float hp_ = 0.f)
		: brightness(b_), gamma(g_), vibrancy(v_), gammaThreshold(gt_), highlightPower(hp_) {}
	NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(flameRenderSettings,
		brightness, gamma, vibrancy, gammaThreshold, highlightPower);
};

inline const bool operator==(const flameRenderSettings& lhs, const flameRenderSettings& rhs)
{
	return (lhs.brightness == rhs.brightness &&
		lhs.gamma == rhs.gamma &&
		lhs.vibrancy == rhs.vibrancy &&
		lhs.gammaThreshold == rhs.gammaThreshold &&
		lhs.highlightPower == rhs.highlightPower);
}

inline const bool operator!=(const flameRenderSettings& lhs, const flameRenderSettings& rhs) { return !(lhs == rhs); }

// Transfer function applied to the coloring index before gradient shift and wrap.
// Stored as integer values in .clf / clipboard JSON.
enum class ColorTransferFunction : int
{
	None = 0,
	Linear = 1,
	Sqr = 2,
	Cube = 3,
	Sqrt = 4,
	CubeRoot = 5,
	Exp = 6,
	Log = 7,
	Sine = 8,
	Tanh = 9,
	Count
};

inline const char* const colorTransferFunctionNames[] = {
	"None", "Linear", "Sqr", "Cube", "Sqrt", "Cube Root", "Exp", "Log", "Sine", "Tanh"
};
static_assert(sizeof(colorTransferFunctionNames) / sizeof(colorTransferFunctionNames[0]) ==
	static_cast<size_t>(ColorTransferFunction::Count),
	"colorTransferFunctionNames must stay in step with ColorTransferFunction");

inline int sanitizeColorTransferFunction(const int value)
{
	if (value >= 0 && value < static_cast<int>(ColorTransferFunction::Count))
		return value;
	return static_cast<int>(ColorTransferFunction::Linear);
}

inline float sanitizeColorDensity(const float value)
{
	return std::isfinite(value) ? value : 1.f;
}

class gradientContainer;

class clFractalContainer
{
public:
	paramCollector params;
	clFractalImage image;
	std::string fractalCLfragmentFile;
	std::string fractalCLfragmentEntry;
	std::string outsideColoringCLfragmentFile;
	std::string outsideColoringCLfragmentEntry;
	std::string insideColoringCLfragmentFile;
	std::string insideColoringCLfragmentEntry;
	std::vector<MappingSlot> mappings;
	bool useDouble = false;
	int mode = 0;
	int maxIter = 100;
	float bailout = 128.f;
	flameRenderSettings frs;
	int flamePointSelection = 0;
	int flameWarmup = 0;
	float insideGradientShift = 0.f;
	float outsideGradientShift = 0.f;
	float insideColorDensity = 1.f;
	float outsideColorDensity = 1.f;
	int insideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
	int outsideTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
	color insideSolidColor = color(0.f, 0.f, 0.f, 1.f);
	color outsideSolidColor = color(0.f, 0.f, 0.f, 1.f);
	color mappingSolidColor = color(0.f, 0.f, 0.f, 1.f);
	gradientContainer gradCont;
	clFractalContainer() {};
};

inline void to_json(json& j, const clFractalContainer& c)
{
	j = json::object();
	j["params"] = c.params;
	j["image"] = c.image;
	j["fractalCLfragmentFile"] = c.fractalCLfragmentFile;
	if (!c.fractalCLfragmentEntry.empty())
		j["fractalCLfragmentEntry"] = c.fractalCLfragmentEntry;
	j["outsideColoringCLfragmentFile"] = c.outsideColoringCLfragmentFile;
	if (!c.outsideColoringCLfragmentEntry.empty())
		j["outsideColoringCLfragmentEntry"] = c.outsideColoringCLfragmentEntry;
	j["insideColoringCLfragmentFile"] = c.insideColoringCLfragmentFile;
	if (!c.insideColoringCLfragmentEntry.empty())
		j["insideColoringCLfragmentEntry"] = c.insideColoringCLfragmentEntry;
	j["mappings"] = c.mappings;
	j["useDouble"] = c.useDouble;
	j["mode"] = c.mode;
	j["maxIter"] = c.maxIter;
	j["bailout"] = c.bailout;
	j["frs"] = c.frs;
	j["flamePointSelection"] = c.flamePointSelection;
	j["flameWarmup"] = c.flameWarmup;
	j["insideGradientShift"] = c.insideGradientShift;
	j["outsideGradientShift"] = c.outsideGradientShift;
	j["insideColorDensity"] = c.insideColorDensity;
	j["outsideColorDensity"] = c.outsideColorDensity;
	j["insideTransferFunction"] = c.insideTransferFunction;
	j["outsideTransferFunction"] = c.outsideTransferFunction;
	j["insideSolidColor"] = c.insideSolidColor;
	j["outsideSolidColor"] = c.outsideSolidColor;
	j["mappingSolidColor"] = c.mappingSolidColor;
	j["gradCont"] = c.gradCont;
}

inline void from_json(const json& j, clFractalContainer& c)
{
	const clFractalContainer def;
	c.params = j.value("params", def.params);
	c.image = j.value("image", def.image);
	c.fractalCLfragmentFile = j.value("fractalCLfragmentFile", def.fractalCLfragmentFile);
	c.fractalCLfragmentEntry = j.value("fractalCLfragmentEntry", std::string());
	c.outsideColoringCLfragmentFile = j.value("outsideColoringCLfragmentFile", def.outsideColoringCLfragmentFile);
	c.outsideColoringCLfragmentEntry = j.value("outsideColoringCLfragmentEntry", std::string());
	c.insideColoringCLfragmentFile = j.value("insideColoringCLfragmentFile", def.insideColoringCLfragmentFile);
	c.insideColoringCLfragmentEntry = j.value("insideColoringCLfragmentEntry", std::string());
	c.mappings = j.value("mappings", def.mappings);
	c.useDouble = j.value("useDouble", def.useDouble);
	c.mode = j.value("mode", def.mode);
	c.maxIter = j.value("maxIter", def.maxIter);
	c.bailout = j.value("bailout", def.bailout);
	c.frs = j.value("frs", def.frs);
	c.flamePointSelection = j.value("flamePointSelection", def.flamePointSelection);
	c.flameWarmup = j.value("flameWarmup", def.flameWarmup);
	c.insideGradientShift = j.value("insideGradientShift", def.insideGradientShift);
	c.outsideGradientShift = j.value("outsideGradientShift", def.outsideGradientShift);
	if (j.contains("insideColorDensity"))
		c.insideColorDensity = j.value("insideColorDensity", def.insideColorDensity);
	else if (const auto it = c.params.insideColoringParameterMaps.realParameters.find("colorDensity");
		it != c.params.insideColoringParameterMaps.realParameters.end())
		c.insideColorDensity = static_cast<float>(it->second.first);
	else
		c.insideColorDensity = def.insideColorDensity;
	if (j.contains("outsideColorDensity"))
		c.outsideColorDensity = j.value("outsideColorDensity", def.outsideColorDensity);
	else if (const auto it = c.params.outsideColoringParameterMaps.realParameters.find("colorDensity");
		it != c.params.outsideColoringParameterMaps.realParameters.end())
		c.outsideColorDensity = static_cast<float>(it->second.first);
	else
		c.outsideColorDensity = def.outsideColorDensity;
	c.insideTransferFunction = j.value("insideTransferFunction", def.insideTransferFunction);
	c.outsideTransferFunction = j.value("outsideTransferFunction", def.outsideTransferFunction);
	c.insideSolidColor = j.value("insideSolidColor", def.insideSolidColor);
	c.outsideSolidColor = j.value("outsideSolidColor", def.outsideSolidColor);
	c.mappingSolidColor = j.value("mappingSolidColor", def.mappingSolidColor);
	c.gradCont = j.value("gradCont", def.gradCont);
}

// Fractal class that holds parameters, names of the code fragmens, and the full
// CL code of the fractal + coloring
class clFractal
{
public:
	std::string name = "Untitled";
	paramCollector params;
	clFractalImage image;
	Gradient gradient = volcano_under_a_glacier2;
	std::string fractalCLFragmentFile = "clFragments/fractalFormulas/mandelbrot.cl";
	std::string fractalCLFragmentEntry;
	std::string outsideColoringCLFragmentFile = "clFragments/coloringAlgorithms/smoothMandelbrot.cl";
	std::string outsideColoringCLFragmentEntry;
	std::string insideColoringCLFragmentFile = "clFragments/coloringAlgorithms/gaussian_integer.cl";
	std::string insideColoringCLFragmentEntry;
	std::vector<MappingSlot> mappings;
	std::string fullCLcode = "";
	// The fragment files/entries `params` were last generated from (not saved). When
	// a fragment file or entry changes, only that fragment's parameters start from
	// their defaults; the others keep their values.
	std::string paramsFractalFile, paramsInsideFile, paramsOutsideFile;
	std::string paramsFractalEntry, paramsInsideEntry, paramsOutsideEntry;
	// Default parameter values parsed from the current fragments (not saved).
	paramCollector defaultParams;
	// Optional __switch: section parsed from the current fractal formula (not saved).
	fragment::SwitchSpec switchSpec;
	std::vector<float> timings;
	static constexpr float defaultBailout = 128.f;
	static constexpr float defaultGradientShift = 0.f;
	static constexpr float defaultColorDensity = 1.f;
	static constexpr int defaultTransferFunction = static_cast<int>(ColorTransferFunction::Linear);
	static color defaultSolidColor() { return color(0.f, 0.f, 0.f, 1.f); }
	bool useDouble = false;
	int mode = 0;
	int maxIter = 100;
	float bailout = defaultBailout;
	int samples_per_kernel_run = 1;
	// brightness, gamma, vibrancy
	flameRenderSettings frs = { 4.f, 2.f, 1.f };
	cl_int flamePointSelection = 0;
	cl_int flameWarmup = 0;
	float insideGradientShift = defaultGradientShift;
	float outsideGradientShift = defaultGradientShift;
	float insideColorDensity = defaultColorDensity;
	float outsideColorDensity = defaultColorDensity;
	int insideTransferFunction = defaultTransferFunction;
	int outsideTransferFunction = defaultTransferFunction;
	color insideSolidColor = defaultSolidColor();
	color outsideSolidColor = defaultSolidColor();
	color mappingSolidColor = defaultSolidColor();
	// Transient calculation purpose (not saved): 0 = normal render,
	// 1 = thumbnail/browser preview, 2 = interactive explore/switch preview.
	int calcPurpose = 0;
	clFractalStatus status;
	uint32_t verbosity = 0;
	clFractal() {}
	clFractal(const clFractalContainer& cfc);
	bool makeCLCode(const bool sameFiles = NEW_FILES);
	bool clFragmentExists(const std::string& fileName) const
	{
		std::ifstream f(fileName.c_str());
		return f.good();
	}
	// True if filePath exists. If not (a .clf saved on another machine or
	// from another build directory), look for a fragment of the same file name
	// in clFragments/<fragmentFolder>/ and switch filePath to it.
	bool pathOK(std::string& filePath, const std::string& fragmentFolder)
	{
		if (clFragmentExists(filePath))
			return true;
		// the file name after the last separator of either kind, so that a
		// Windows path read on Linux (or the other way round) still works
		const size_t slash = filePath.find_last_of("/\\");
		const std::string fileName = (slash == std::string::npos) ? filePath : filePath.substr(slash + 1);
		const std::string local = (std::filesystem::path("clFragments") / fragmentFolder / fileName).string();
		if (!clFragmentExists(local))
			return false;
		filePath = local;
		return true;
	}
	bool parseError() const
	{
		int sum = this->status.fractalFragmentStatus + this->status.insideColoringFragmentStatus +
			this->status.outsideColoringFragmentStatus;
		for (const int s : this->status.mappingFragmentStatuses)
			sum += s;
		return (sum > 0);
	}
	void resetParseStatus() {
		this->status.fractalFragmentStatus = 0;
		this->status.outsideColoringFragmentStatus = 0;
		this->status.insideColoringFragmentStatus = 0;
		this->status.mappingFragmentStatuses.clear();
		this->status.fractalFragmentMessage.clear();
		this->status.outsideColoringFragmentMessage.clear();
		this->status.insideColoringFragmentMessage.clear();
		this->status.mappingFragmentMessages.clear();
		this->switchSpec = {};
	}
	clFractalContainer toExport()
	{
		clFractalContainer cfc;
		cfc.params = this->params;
		cfc.image = this->image;
		cfc.fractalCLfragmentFile = this->fractalCLFragmentFile;
		cfc.fractalCLfragmentEntry = this->fractalCLFragmentEntry;
		cfc.outsideColoringCLfragmentFile = this->outsideColoringCLFragmentFile;
		cfc.outsideColoringCLfragmentEntry = this->outsideColoringCLFragmentEntry;
		cfc.insideColoringCLfragmentFile = this->insideColoringCLFragmentFile;
		cfc.insideColoringCLfragmentEntry = this->insideColoringCLFragmentEntry;
		cfc.mappings = this->mappings;
		cfc.useDouble = this->useDouble;
		cfc.mode = this->mode;
		cfc.maxIter = this->maxIter;
		cfc.bailout = this->bailout;
		cfc.frs = this->frs;
		cfc.flamePointSelection = this->flamePointSelection;
		cfc.flameWarmup = this->flameWarmup;
		cfc.insideGradientShift = Gradient::normalizeShift(this->insideGradientShift);
		cfc.outsideGradientShift = Gradient::normalizeShift(this->outsideGradientShift);
		cfc.insideColorDensity = sanitizeColorDensity(this->insideColorDensity);
		cfc.outsideColorDensity = sanitizeColorDensity(this->outsideColorDensity);
		cfc.insideTransferFunction = sanitizeColorTransferFunction(this->insideTransferFunction);
		cfc.outsideTransferFunction = sanitizeColorTransferFunction(this->outsideTransferFunction);
		cfc.insideSolidColor = clamp(this->insideSolidColor);
		cfc.outsideSolidColor = clamp(this->outsideSolidColor);
		cfc.mappingSolidColor = clamp(this->mappingSolidColor);
		cfc.gradCont = this->gradient.toExport();
		return cfc;
	}
	//NLOHMANN_DEFINE_TYPE_INTRUSIVE(clFractal,
	//	image, frs, maxIter, bailout, mode, flamePointSelection, useDouble,
	//	params, gradient, fractalCLFragmentFile, insideColoringCLFragmentFile, outsideColoringCLFragmentFile); 
};


