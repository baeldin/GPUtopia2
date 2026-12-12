#pragma once

#include <map>
#include <string>
#include <vector>

// Parser for CL fragments, the fractal formula and coloring algorithm files in
// clFragments/. The format is described in clFragments/README.md; anything
// that does not follow it is reported as an error with its line number.
//
// The parser reads a fragment as tokens rather than as text, so comments,
// strings and member names (z.x) are never mistaken for code to change. It
// renames every variable and function the fragment declares with a prefix of
// its own, so the three fragments of one kernel cannot collide, and replaces
// each @parameter with the name of its kernel argument.
namespace fragment
{
	enum class TokenKind { Identifier, Number, String, Punct, Whitespace, Newline, Comment };

	struct Token
	{
		TokenKind kind;
		std::string text;
		int line = 1;              // where the token starts
		bool preprocessor = false; // part of a #directive line, continuations included
	};

	// Split source into tokens. Concatenating the token texts gives back the
	// source exactly, including whitespace and comments.
	std::vector<Token> tokenize(const std::string& source);

	enum class Kind { Formula, Coloring, Mapping };

	// Prefixes for what a fragment declares, e.g. fPar_, fVar_, fFunc_.
	struct Prefixes
	{
		std::string parameter;
		std::string variable;
		std::string function;
	};

	enum class ParameterType { Int, Real, Complex, Enum, Func };

	// Built-in functions selectable by `func` parameters. Indices match the
	// `_GPUTOPIA_CFN_<id>` / `_GPUTOPIA_RFN_<id>` dispatch tables in complex.cl.
	const std::vector<std::string>& builtinFunctionNames();
	int findBuiltinFunction(const std::string& name);
	int sanitizeBuiltinFunction(int index);

	struct Parameter
	{
		ParameterType type = ParameterType::Real;
		std::string name;       // as written in the fragment
		std::string kernelName; // with the fragment's prefix: the kernel argument
		int line = 0;
		// the default value; which member is used depends on the type
		int integer = 0;        // Int, default label index for Enum, or builtin function index for Func
		double real = 0.;       // Real, and the real part for Complex
		double imag = 0.;       // Complex
		std::vector<std::string> labels; // Enum
	};

	// Error codes, shared with the messages of the error log window.
	enum Status
	{
		Ok = 0,
		MissingParameters = 1,
		MissingInit = 2,
		MissingLoop = 3,
		// 4 was "missing __functions:"; that section is optional
		MissingBailout = 5,
		MissingFinal = 6,
		UnbalancedBrackets = 7,
		InvalidParameter = 8,
		MisplacedSection = 9,
		InvalidCode = 10,
		MissingMapping = 11
	};

	struct Result
	{
		int status = Ok;
		std::string message; // "line N: ..." for the error log, empty when ok
		std::vector<Parameter> parameters; // in the order they are declared
		// The code of each section, with names renamed and @ references
		// replaced: "init", "loop", "bailout" (formulas), "final" (colorings),
		// "mapping" (mappings), and "functions" (empty if the fragment has none).
		// When initSplittable is true, "initDecls" and "initAssigns" hold
		// the __init section split into hoisted variable declarations and
		// per-sample reset assignments (used by persistent lane-refill loops).
		std::map<std::string, std::string> sections;
		bool initSplittable = false;
	};

	Result parse(const std::string& source, Kind kind, const Prefixes& prefixes);
}
