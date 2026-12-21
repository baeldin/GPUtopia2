#include "cl_handler.h"

#include "fragment_parser.h"

std::string readCLFragmentFromFile(const std::string& clFileName)
{
	std::ifstream clFragmentFile(clFileName);
	std::stringstream clFragmentSS;
	clFragmentSS << clFragmentFile.rdbuf();
	return clFragmentSS.str();
}

namespace
{
	const fragment::Prefixes formulaPrefixes{ "fPar_", "fVar_", "fFunc_" };
	const fragment::Prefixes insideColoringPrefixes{ "ciPar_", "ciVar_", "ciFunc_" };
	const fragment::Prefixes outsideColoringPrefixes{ "coPar_", "coVar_", "coFunc_" };

	fragment::Prefixes mappingPrefixes(const size_t index)
	{
		const std::string tag = "m" + std::to_string(index);
		return { tag + "Par_", tag + "Var_", tag + "Func_" };
	}

	// Give the parameters in `fresh` (just parsed, with their kernel argument
	// indices) the values they have in `old`, where both have one of that
	// name and type.
	template <class Map>
	void keepValues(Map& fresh, const Map& old)
	{
		for (auto& [name, entry] : fresh)
		{
			const auto it = old.find(name);
			if (it != old.end())
				entry.first = it->second.first;
		}
	}

	void keepValues(parameterMaps& fresh, const parameterMaps& old)
	{
		keepValues(fresh.integerParameters, old.integerParameters);
		keepValues(fresh.boolParameters, old.boolParameters);
		keepValues(fresh.realParameters, old.realParameters);
		keepValues(fresh.complexParameters, old.complexParameters);
		keepValues(fresh.colorParameters, old.colorParameters);
		// the labels come from the fragment, only the choice is kept
		for (auto& [name, entry] : fresh.enumParameters)
		{
			const auto it = old.enumParameters.find(name);
			if (it != old.enumParameters.end() && it->second.first.value >= 0 &&
				it->second.first.value < (int)entry.first.labels.size())
				entry.first.value = it->second.first.value;
		}
		for (auto& [name, entry] : fresh.funcParameters)
		{
			const auto it = old.funcParameters.find(name);
			if (it != old.funcParameters.end())
				entry.value = fragment::sanitizeBuiltinFunction(it->second.value);
		}
	}

	void replaceAll(std::string& text, const std::string& marker, const std::string& replacement)
	{
		for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + replacement.size()))
			text.replace(at, marker.size(), replacement);
	}

	// True if a coloring fragment has empty __init: and __final: sections and its
	// entire __loop: body is a single `if (iter >= flameWarmup) { ... }` block.
	// In that case, orbits that finish in <= flameWarmup iterations can skip the
	// second (splatting) pass completely in flame point-selection mode.
	bool coloringSkipsBeforeWarmup(const fragment::Result& col)
	{
		auto significantTokens = [](const std::string& code) {
			std::vector<fragment::Token> sig;
			for (const fragment::Token& t : fragment::tokenize(code))
			{
				if (t.kind != fragment::TokenKind::Whitespace &&
					t.kind != fragment::TokenKind::Newline &&
					t.kind != fragment::TokenKind::Comment)
				{
					sig.push_back(t);
				}
			}
			return sig;
		};
		if (!significantTokens(col.sections.at("init")).empty())
			return false;
		if (!significantTokens(col.sections.at("final")).empty())
			return false;
		const std::vector<fragment::Token> loop = significantTokens(col.sections.at("loop"));
		// Expect: if ( iter >= flameWarmup ) { ... } with nothing after the closing '}'.
		if (loop.size() < 8)
			return false;
		if (loop[0].text != "if" || loop[1].text != "(" || loop[2].text != "iter" ||
			loop[3].text != ">" || loop[4].text != "=" || loop[5].text != "flameWarmup" ||
			loop[6].text != ")" || loop[7].text != "{")
		{
			return false;
		}
		int depth = 0;
		for (size_t i = 7; i < loop.size(); ++i)
		{
			if (loop[i].text == "{") depth++;
			else if (loop[i].text == "}")
			{
				depth--;
				if (depth == 0)
					return (i + 1 == loop.size());
			}
		}
		return false;
	}

	// Add a fragment's parameters to its parameter maps and to the kernel's
	// argument list. `index` counts kernel arguments over all fragments.
	// Enum and complex parameters are bound via `<kernelName>_arg` and aliased
	// at the top of computeLoop so the worker can specialize them at compile time
	// with `-DSPEC_<kernelName>*` without changing the kernel signature.
	// Func parameters are specialized purely at compile time as overloaded
	// inline functions emitted before __functions:, so they take no kernel arg.
	void addParameters(const std::vector<fragment::Parameter>& parameters, parameterMaps& maps,
		int& index, std::string& kernelArguments, std::string& enumSpecializations,
		std::string& funcSpecializations)
	{
		for (const fragment::Parameter& p : parameters)
		{
			if (p.type == fragment::ParameterType::Func)
			{
				const int defIdx = fragment::sanitizeBuiltinFunction(p.integer);
				maps.funcParameters[p.name] = funcParameter{ defIdx };
				funcSpecializations += "#ifndef SPEC_" + p.kernelName + "\n"
					"#define SPEC_" + p.kernelName + " " + std::to_string(defIdx) + "\n"
					"#endif\n"
					"inline complex __attribute__((overloadable)) " + p.kernelName + "(const complex z) { return _GPUTOPIA_APPLY_COMPLEX(SPEC_" + p.kernelName + ", z); }\n"
					"inline real __attribute__((overloadable)) " + p.kernelName + "(const real x) { return _GPUTOPIA_APPLY_REAL(SPEC_" + p.kernelName + ", x); }\n";
				continue;
			}
			std::string type = "int";
			std::string argName = p.kernelName;
			switch (p.type)
			{
			case fragment::ParameterType::Int:
				maps.integerParameters[p.name] = std::make_pair(p.integer, index);
				break;
			case fragment::ParameterType::Bool:
				maps.boolParameters[p.name] = std::make_pair(p.integer != 0, index);
				argName = p.kernelName + "_arg";
				enumSpecializations += "#ifdef SPEC_" + p.kernelName + "\n"
					"    const bool " + p.kernelName + " = (SPEC_" + p.kernelName + " != 0);\n"
					"#else\n"
					"    const bool " + p.kernelName + " = (" + argName + " != 0);\n"
					"#endif\n";
				break;
			case fragment::ParameterType::Real:
				maps.realParameters[p.name] = std::make_pair(p.real, index);
				type = "real";
				break;
			case fragment::ParameterType::Complex:
				maps.complexParameters[p.name] = std::make_pair(Complex<double>(p.real, p.imag), index);
				type = "complex";
				argName = p.kernelName + "_arg";
				enumSpecializations += "#ifdef SPEC_" + p.kernelName + "_INT\n"
					"    const complex " + p.kernelName + " = (complex)((real)(SPEC_" + p.kernelName + "_INT), (real)0);\n"
					"#elif defined(SPEC_" + p.kernelName + "_REAL)\n"
					"    const complex " + p.kernelName + " = (complex)(" + argName + ".x, (real)0);\n"
					"#else\n"
					"    const complex " + p.kernelName + " = " + argName + ";\n"
					"#endif\n";
				break;
			case fragment::ParameterType::Color:
				maps.colorParameters[p.name] = std::make_pair(color(p.rgba[0], p.rgba[1], p.rgba[2], p.rgba[3]), index);
				type = "float4";
				break;
			case fragment::ParameterType::Enum:
				maps.enumParameters[p.name] = std::make_pair(enumParameter{ p.integer, p.labels }, index);
				argName = p.kernelName + "_arg";
				enumSpecializations += "#ifdef SPEC_" + p.kernelName + "\n"
					"    const int " + p.kernelName + " = SPEC_" + p.kernelName + ";\n"
					"#else\n"
					"    const int " + p.kernelName + " = " + argName + ";\n"
					"#endif\n";
				break;
			case fragment::ParameterType::Func:
				break;
			}
			if (!kernelArguments.empty()) kernelArguments += ",\n";
			kernelArguments += "    const " + type + " " + argName;
			index++;
		}
	}
}

bool clFractal::makeCLCode(const bool newFiles)
{
	this->resetParseStatus();
	if (!this->pathOK(this->fractalCLFragmentFile, std::string("fractalFormulas")))
		return false;
	if (!this->pathOK(this->insideColoringCLFragmentFile, std::string("coloringAlgorithms")))
		return false;
	if (!this->pathOK(this->outsideColoringCLFragmentFile, std::string("coloringAlgorithms")))
		return false;

	const size_t mappingCount = this->mappings.size();
	std::vector<bool> mappingFileOK(mappingCount, false);
	for (size_t i = 0; i < mappingCount; ++i)
	{
		MappingSlot& slot = this->mappings[i];
		mappingFileOK[i] = !slot.fragmentFile.empty() &&
			this->pathOK(slot.fragmentFile, std::string("mappings"));
		if (slot.enabled && !mappingFileOK[i])
			return false;
	}

	const fragment::Result formula = fragment::parse(readCLFragmentFromFile(fractalCLFragmentFile),
		fragment::Kind::Formula, formulaPrefixes, fractalCLFragmentEntry);
	const fragment::Result inside = fragment::parse(readCLFragmentFromFile(insideColoringCLFragmentFile),
		fragment::Kind::Coloring, insideColoringPrefixes, insideColoringCLFragmentEntry);
	const fragment::Result outside = fragment::parse(readCLFragmentFromFile(outsideColoringCLFragmentFile),
		fragment::Kind::Coloring, outsideColoringPrefixes, outsideColoringCLFragmentEntry);

	std::vector<fragment::Result> mappingResults(mappingCount);
	this->status.mappingFragmentStatuses.assign(mappingCount, 0);
	this->status.mappingFragmentMessages.assign(mappingCount, "");
	for (size_t i = 0; i < mappingCount; ++i)
	{
		if (mappingFileOK[i])
			mappingResults[i] = fragment::parse(readCLFragmentFromFile(this->mappings[i].fragmentFile),
				fragment::Kind::Mapping, mappingPrefixes(i), this->mappings[i].fragmentEntry);
		if (this->mappings[i].enabled)
		{
			this->status.mappingFragmentStatuses[i] = mappingResults[i].status;
			this->status.mappingFragmentMessages[i] = mappingResults[i].message;
		}
	}

	this->status.fractalFragmentStatus = formula.status;
	this->status.fractalFragmentMessage = formula.message;
	this->status.insideColoringFragmentStatus = inside.status;
	this->status.insideColoringFragmentMessage = inside.message;
	this->status.outsideColoringFragmentStatus = outside.status;
	this->status.outsideColoringFragmentMessage = outside.message;
	if (this->parseError())
		return false;

	this->switchSpec = formula.switchSpec;

	// Kernel arguments in the order formula, inside coloring, outside coloring, then enabled mappings.
	paramCollector pc;
	std::string kernelArguments;
	std::string enumSpecializations;
	std::string funcSpecializations;
	int index = 0;
	addParameters(formula.parameters, pc.fractalParameterMaps, index, kernelArguments, enumSpecializations, funcSpecializations);
	addParameters(inside.parameters, pc.insideColoringParameterMaps, index, kernelArguments, enumSpecializations, funcSpecializations);
	addParameters(outside.parameters, pc.outsideColoringParameterMaps, index, kernelArguments, enumSpecializations, funcSpecializations);

	std::vector<parameterMaps> freshMappingParams(mappingCount);
	for (size_t i = 0; i < mappingCount; ++i)
	{
		if (this->mappings[i].enabled)
		{
			addParameters(mappingResults[i].parameters, freshMappingParams[i], index, kernelArguments, enumSpecializations, funcSpecializations);
		}
		else if (mappingFileOK[i] && mappingResults[i].status == fragment::Ok)
		{
			// Populate mapping parameter defaults for the UI without adding unused kernel arguments.
			int unusedIndex = 0;
			std::string unusedArgs, unusedSpecs, unusedFuncs;
			addParameters(mappingResults[i].parameters, freshMappingParams[i], unusedIndex, unusedArgs, unusedSpecs, unusedFuncs);
		}
	}

	std::string code = readCLFragmentFromFile("clFragments/full_template.cl");
	if (this->useDouble)
		replaceAll(code, "//@__DOUBLE", "#define USE_DOUBLE");
	if (this->mode >= 1)
		replaceAll(code, "//@__MODE", "#define FLAME");
	std::string warmupFlags;
	if (this->mode >= 1)
	{
		if (coloringSkipsBeforeWarmup(outside))
			warmupFlags += "#define OUTSIDE_WARMUP_ONLY\n";
		if (coloringSkipsBeforeWarmup(inside))
			warmupFlags += "#define INSIDE_WARMUP_ONLY\n";
	}
	const bool useLaneRefill = (this->mode >= 1) && formula.initSplittable && inside.initSplittable && outside.initSplittable;
	if (useLaneRefill)
		warmupFlags += "#define USE_LANE_REFILL";
	if (!warmupFlags.empty())
		replaceAll(code, "//@__LANE_REFILL", warmupFlags);
	replaceAll(code, "//@__AA", readCLFragmentFromFile("clFragments/anti_aliasing.cl"));
	replaceAll(code, "//@__COLORING", readCLFragmentFromFile("clFragments/colors.cl"));
	replaceAll(code, "//@__COMPLEX", readCLFragmentFromFile("clFragments/complex.cl"));
	replaceAll(code, "//@__funcSpecializations", funcSpecializations);

	std::string allMappingFunctions;
	std::string allMappingCode;
	for (size_t i = 0; i < mappingCount; ++i)
	{
		if (!this->mappings[i].enabled)
			continue;
		const std::string& funcs = mappingResults[i].sections.at("functions");
		if (!funcs.empty())
		{
			if (!allMappingFunctions.empty() && allMappingFunctions.back() != '\n')
				allMappingFunctions += '\n';
			allMappingFunctions += funcs;
		}
		std::string mappingBody = mappingResults[i].sections.at("mapping");
		if (!mappingBody.empty() && mappingBody.back() != '\n')
			mappingBody += '\n';
		if (!allMappingCode.empty())
			allMappingCode += '\n';
		allMappingCode +=
			"if (!mappingSolid)\n"
			"{\n"
			"    complex z = z0;\n"
			"    bool solid = false;\n" +
			mappingBody +
			"    z0 = z;\n"
			"    mappingSolid = solid;\n"
			"}";
	}
	replaceAll(code, "//@__mappingFunctions", allMappingFunctions);
	replaceAll(code, "//@__mappingCode", allMappingCode);

	replaceAll(code, "//@__formulaInitDecls", formula.initSplittable ? formula.sections.at("initDecls") : "");
	replaceAll(code, "//@__formulaInitAssigns", formula.initSplittable ? formula.sections.at("initAssigns") : "");
	replaceAll(code, "//@__coloringInsideInitDecls", inside.initSplittable ? inside.sections.at("initDecls") : "");
	replaceAll(code, "//@__coloringInsideInitAssigns", inside.initSplittable ? inside.sections.at("initAssigns") : "");
	replaceAll(code, "//@__coloringOutsideInitDecls", outside.initSplittable ? outside.sections.at("initDecls") : "");
	replaceAll(code, "//@__coloringOutsideInitAssigns", outside.initSplittable ? outside.sections.at("initAssigns") : "");
	replaceAll(code, "//@__formulaInit", formula.sections.at("init"));
	replaceAll(code, "//@__formulaLoop", formula.sections.at("loop"));
	replaceAll(code, "//@__bailout", formula.sections.at("bailout"));
	replaceAll(code, "//@__formulaFunctions", formula.sections.at("functions"));
	replaceAll(code, "//@__coloringInsideInit", inside.sections.at("init"));
	replaceAll(code, "//@__coloringInsideLoop", inside.sections.at("loop"));
	replaceAll(code, "//@__coloringInsideFinal", inside.sections.at("final"));
	replaceAll(code, "//@__coloringOutsideInit", outside.sections.at("init"));
	replaceAll(code, "//@__coloringOutsideLoop", outside.sections.at("loop"));
	replaceAll(code, "//@__coloringOutsideFinal", outside.sections.at("final"));
	replaceAll(code, "//@__coloringInsideFunctions", inside.sections.at("functions"));
	replaceAll(code, "//@__coloringOutsideFunctions", outside.sections.at("functions"));
	replaceAll(code, "//@__kernelArguments", kernelArguments.empty() ? std::string() : (",\n" + kernelArguments));
	replaceAll(code, "//@__enumSpecializations", enumSpecializations);

	this->fullCLcode = code;
	// Preserve the freshly parsed default values before overlaying the user's
	// current parameter values, so the UI can reset individual or all parameters.
	this->defaultParams = pc;
	// When a multi-entry file was opened without specifying an entry name,
	// record the resolved entry name so UI labels and saved .clf files stay explicit.
	if (fractalCLFragmentEntry.empty() && !formula.resolvedEntry.empty())
		fractalCLFragmentEntry = formula.resolvedEntry;
	if (insideColoringCLFragmentEntry.empty() && !inside.resolvedEntry.empty())
		insideColoringCLFragmentEntry = inside.resolvedEntry;
	if (outsideColoringCLFragmentEntry.empty() && !outside.resolvedEntry.empty())
		outsideColoringCLFragmentEntry = outside.resolvedEntry;
	for (size_t i = 0; i < mappingCount; ++i)
	{
		if (this->mappings[i].fragmentEntry.empty() && !mappingResults[i].resolvedEntry.empty())
			this->mappings[i].fragmentEntry = mappingResults[i].resolvedEntry;
	}

	// The kernel argument indices come from this parse: they shift when
	// another fragment's parameter count changes. The values are kept for
	// every fragment that is still the one they were set for; with new files,
	// the fragments that changed start from their defaults.
	if (!newFiles || (fractalCLFragmentFile == paramsFractalFile && fractalCLFragmentEntry == paramsFractalEntry))
		keepValues(pc.fractalParameterMaps, params.fractalParameterMaps);
	if (!newFiles || (insideColoringCLFragmentFile == paramsInsideFile && insideColoringCLFragmentEntry == paramsInsideEntry))
		keepValues(pc.insideColoringParameterMaps, params.insideColoringParameterMaps);
	if (!newFiles || (outsideColoringCLFragmentFile == paramsOutsideFile && outsideColoringCLFragmentEntry == paramsOutsideEntry))
		keepValues(pc.outsideColoringParameterMaps, params.outsideColoringParameterMaps);
	this->params = pc;
	paramsFractalFile = fractalCLFragmentFile;
	paramsFractalEntry = fractalCLFragmentEntry;
	paramsInsideFile = insideColoringCLFragmentFile;
	paramsInsideEntry = insideColoringCLFragmentEntry;
	paramsOutsideFile = outsideColoringCLFragmentFile;
	paramsOutsideEntry = outsideColoringCLFragmentEntry;

	for (size_t i = 0; i < mappingCount; ++i)
	{
		MappingSlot& slot = this->mappings[i];
		slot.defaultParams = freshMappingParams[i];
		if (!newFiles || (slot.fragmentFile == slot.paramsFile && slot.fragmentEntry == slot.paramsEntry))
			keepValues(freshMappingParams[i], slot.params);
		slot.params = std::move(freshMappingParams[i]);
		slot.paramsFile = slot.fragmentFile;
		slot.paramsEntry = slot.fragmentEntry;
	}
	return true;
}
