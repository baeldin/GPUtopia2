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
		// the labels come from the fragment, only the choice is kept
		for (auto& [name, entry] : fresh.enumParameters)
		{
			const auto it = old.enumParameters.find(name);
			if (it != old.enumParameters.end() && it->second.first.value >= 0 &&
				it->second.first.value < (int)entry.first.labels.size())
				entry.first.value = it->second.first.value;
		}
	}

	void replaceAll(std::string& text, const std::string& marker, const std::string& replacement)
	{
		for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + replacement.size()))
			text.replace(at, marker.size(), replacement);
	}

	// Add a fragment's parameters to its parameter maps and to the kernel's
	// argument list. `index` counts kernel arguments over all three fragments.
	// Enum parameters are bound via `<kernelName>_arg` and aliased at the top
	// of computeLoop so the worker can specialize them at compile time with
	// `-DSPEC_<kernelName>=<value>` without changing the kernel signature.
	void addParameters(const std::vector<fragment::Parameter>& parameters, parameterMaps& maps,
		int& index, std::string& kernelArguments, std::string& enumSpecializations)
	{
		for (const fragment::Parameter& p : parameters)
		{
			std::string type = "int";
			std::string argName = p.kernelName;
			switch (p.type)
			{
			case fragment::ParameterType::Int:
				maps.integerParameters[p.name] = std::make_pair(p.integer, index);
				break;
			case fragment::ParameterType::Real:
				maps.realParameters[p.name] = std::make_pair(p.real, index);
				type = "real";
				break;
			case fragment::ParameterType::Complex:
				maps.complexParameters[p.name] = std::make_pair(Complex<double>(p.real, p.imag), index);
				type = "complex";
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
		fragment::Kind::Formula, formulaPrefixes);
	const fragment::Result inside = fragment::parse(readCLFragmentFromFile(insideColoringCLFragmentFile),
		fragment::Kind::Coloring, insideColoringPrefixes);
	const fragment::Result outside = fragment::parse(readCLFragmentFromFile(outsideColoringCLFragmentFile),
		fragment::Kind::Coloring, outsideColoringPrefixes);

	std::vector<fragment::Result> mappingResults(mappingCount);
	this->status.mappingFragmentStatuses.assign(mappingCount, 0);
	this->status.mappingFragmentMessages.assign(mappingCount, "");
	for (size_t i = 0; i < mappingCount; ++i)
	{
		if (mappingFileOK[i])
			mappingResults[i] = fragment::parse(readCLFragmentFromFile(this->mappings[i].fragmentFile),
				fragment::Kind::Mapping, mappingPrefixes(i));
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

	// Kernel arguments in the order formula, inside coloring, outside coloring, then enabled mappings.
	paramCollector pc;
	std::string kernelArguments;
	std::string enumSpecializations;
	int index = 0;
	addParameters(formula.parameters, pc.fractalParameterMaps, index, kernelArguments, enumSpecializations);
	addParameters(inside.parameters, pc.insideColoringParameterMaps, index, kernelArguments, enumSpecializations);
	addParameters(outside.parameters, pc.outsideColoringParameterMaps, index, kernelArguments, enumSpecializations);

	std::vector<parameterMaps> freshMappingParams(mappingCount);
	for (size_t i = 0; i < mappingCount; ++i)
	{
		if (this->mappings[i].enabled)
		{
			addParameters(mappingResults[i].parameters, freshMappingParams[i], index, kernelArguments, enumSpecializations);
		}
		else if (mappingFileOK[i] && mappingResults[i].status == fragment::Ok)
		{
			// Populate mapping parameter defaults for the UI without adding unused kernel arguments.
			int unusedIndex = 0;
			std::string unusedArgs, unusedSpecs;
			addParameters(mappingResults[i].parameters, freshMappingParams[i], unusedIndex, unusedArgs, unusedSpecs);
		}
	}

	std::string code = readCLFragmentFromFile("clFragments/full_template.cl");
	if (this->useDouble)
		replaceAll(code, "//@__DOUBLE", "#define USE_DOUBLE");
	if (this->mode >= 1)
		replaceAll(code, "//@__MODE", "#define FLAME");
	const bool useLaneRefill = (this->mode >= 1) && formula.initSplittable && inside.initSplittable && outside.initSplittable;
	if (useLaneRefill)
		replaceAll(code, "//@__LANE_REFILL", "#define USE_LANE_REFILL");
	replaceAll(code, "//@__AA", readCLFragmentFromFile("clFragments/anti_aliasing.cl"));
	replaceAll(code, "//@__COLORING", readCLFragmentFromFile("clFragments/colors.cl"));
	replaceAll(code, "//@__COMPLEX", readCLFragmentFromFile("clFragments/complex.cl"));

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
			"{\n"
			"    complex z = z0;\n" +
			mappingBody +
			"    z0 = z;\n"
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
	replaceAll(code, "//@__kernelArguments", kernelArguments);
	replaceAll(code, "//@__enumSpecializations", enumSpecializations);

	this->fullCLcode = code;
	// The kernel argument indices come from this parse: they shift when
	// another fragment's parameter count changes. The values are kept for
	// every fragment that is still the one they were set for; with new files,
	// the fragments that changed start from their defaults.
	if (!newFiles || fractalCLFragmentFile == paramsFractalFile)
		keepValues(pc.fractalParameterMaps, params.fractalParameterMaps);
	if (!newFiles || insideColoringCLFragmentFile == paramsInsideFile)
		keepValues(pc.insideColoringParameterMaps, params.insideColoringParameterMaps);
	if (!newFiles || outsideColoringCLFragmentFile == paramsOutsideFile)
		keepValues(pc.outsideColoringParameterMaps, params.outsideColoringParameterMaps);
	this->params = pc;
	paramsFractalFile = fractalCLFragmentFile;
	paramsInsideFile = insideColoringCLFragmentFile;
	paramsOutsideFile = outsideColoringCLFragmentFile;

	for (size_t i = 0; i < mappingCount; ++i)
	{
		MappingSlot& slot = this->mappings[i];
		if (!newFiles || slot.fragmentFile == slot.paramsFile)
			keepValues(freshMappingParams[i], slot.params);
		slot.params = std::move(freshMappingParams[i]);
		slot.paramsFile = slot.fragmentFile;
	}
	return true;
}
