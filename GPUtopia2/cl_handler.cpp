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

	void replaceAll(std::string& text, const std::string& marker, const std::string& replacement)
	{
		for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + replacement.size()))
			text.replace(at, marker.size(), replacement);
	}

	// Add a fragment's parameters to its parameter maps and to the kernel's
	// argument list. `index` counts kernel arguments over all three fragments.
	void addParameters(const std::vector<fragment::Parameter>& parameters, parameterMaps& maps,
		int& index, std::string& kernelArguments)
	{
		for (const fragment::Parameter& p : parameters)
		{
			std::string type = "int";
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
				break;
			}
			if (!kernelArguments.empty()) kernelArguments += ",\n";
			kernelArguments += "    const " + type + " " + p.kernelName;
			index++;
		}
	}
}

bool clFractal::makeCLCode(const bool newFiles)
{
	this->resetParseStatus();
	if (!this->pathOK(this->fractalCLFragmentFile, std::string("fractalFormulas")))
		return false;
	if (!this->pathOK(this->insideColoringCLFragmentFile, std::string("coloringInsideAlgorithms")))
		return false;
	if (!this->pathOK(this->outsideColoringCLFragmentFile, std::string("coloringOutsideAlgorithms")))
		return false;

	const fragment::Result formula = fragment::parse(readCLFragmentFromFile(fractalCLFragmentFile),
		fragment::Kind::Formula, formulaPrefixes);
	const fragment::Result inside = fragment::parse(readCLFragmentFromFile(insideColoringCLFragmentFile),
		fragment::Kind::Coloring, insideColoringPrefixes);
	const fragment::Result outside = fragment::parse(readCLFragmentFromFile(outsideColoringCLFragmentFile),
		fragment::Kind::Coloring, outsideColoringPrefixes);
	this->status.fractalFragmentStatus = formula.status;
	this->status.fractalFragmentMessage = formula.message;
	this->status.insideColoringFragmentStatus = inside.status;
	this->status.insideColoringFragmentMessage = inside.message;
	this->status.outsideColoringFragmentStatus = outside.status;
	this->status.outsideColoringFragmentMessage = outside.message;
	if (this->parseError())
		return false;

	// Kernel arguments in the order formula, inside coloring, outside coloring.
	paramCollector pc;
	std::string kernelArguments;
	int index = 0;
	addParameters(formula.parameters, pc.fractalParameterMaps, index, kernelArguments);
	addParameters(inside.parameters, pc.insideColoringParameterMaps, index, kernelArguments);
	addParameters(outside.parameters, pc.outsideColoringParameterMaps, index, kernelArguments);

	std::string code = readCLFragmentFromFile("clFragments/full_template.cl");
	if (this->useDouble)
		replaceAll(code, "//@__DOUBLE", "#define USE_DOUBLE");
	if (this->mode >= 1)
		replaceAll(code, "//@__MODE", "#define FLAME");
	replaceAll(code, "//@__AA", readCLFragmentFromFile("clFragments/anti_aliasing.cl"));
	replaceAll(code, "//@__COLORING", readCLFragmentFromFile("clFragments/colors.cl"));
	replaceAll(code, "//@__COMPLEX", readCLFragmentFromFile("clFragments/complex.cl"));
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
	// The two colorings' functions are swapped relative to the markers' names.
	// Harmless, as the markers are on adjacent lines; kept for now so the
	// generated code stays comparable with the old parser's.
	replaceAll(code, "//@__coloringOutsideFunctions", inside.sections.at("functions"));
	replaceAll(code, "//@__coloringInsideFunctions", outside.sections.at("functions"));
	replaceAll(code, "//@__kernelArguments", kernelArguments);

	this->fullCLcode = code;
	if (newFiles)
		this->params = pc;
	return true;
}
