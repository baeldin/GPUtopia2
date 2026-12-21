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

	// Section-inferred fragment kind when inspecting an arbitrary .cl file.
	enum class DetectedKind { Unknown, Formula, Coloring, Mapping };

	inline bool kindMatches(const DetectedKind detected, const Kind expected)
	{
		switch (expected)
		{
		case Kind::Formula:  return detected == DetectedKind::Formula;
		case Kind::Coloring: return detected == DetectedKind::Coloring;
		case Kind::Mapping:  return detected == DetectedKind::Mapping;
		}
		return false;
	}

	// One entry discovered in a .cl file. Legacy single-entry files produce
	// one entry with an empty `name` and `isMultiEntry == false`; multi-entry
	// files use Ultra Fractal-style brace blocks: `EntryName { __parameters: ... }`.
	struct FileEntry
	{
		std::string name;
		int startLine = 1;
		DetectedKind detectedKind = DetectedKind::Unknown;
		std::string body;
		int bodyLineOffset = 0;
	};

	struct FileIndex
	{
		bool isMultiEntry = false;
		std::vector<FileEntry> entries;
		std::vector<std::string> warnings;
		int status = 0; // fragment::Status (Ok == 0)
		std::string message;
	};

	// Split a .cl file into its entry blocks (or a single anonymous entry for plain files).
	FileIndex indexFile(const std::string& source);

	// Human-readable name for a fragment reference: entry name if non-empty,
	// otherwise the file stem, or "(None)" when filePath is empty.
	std::string displayName(const std::string& filePath, const std::string& entryName = "");

	// Display label including the file name for multi-entry references,
	// e.g. "Mandelbrot (standard.cl)" or "mandelbrot" for single-entry files.
	std::string displayLabel(const std::string& filePath, const std::string& entryName = "");

	// Prefixes for what a fragment declares, e.g. fPar_, fVar_, fFunc_.
	struct Prefixes
	{
		std::string parameter;
		std::string variable;
		std::string function;
	};

	enum class ParameterType { Int, Bool, Real, Complex, Color, Enum, Func };

	const char* parameterTypeName(ParameterType type);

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
		float rgba[4] = { 0.f, 0.f, 0.f, 1.f }; // Color (straight sRGB RGBA in [0, 1])
		std::vector<std::string> labels; // Enum
	};

	// One parameter assignment inside an optional __switch: section of a formula:
	//   targetParam = @sourceParam;
	//   targetParam = z;
	struct SwitchMapping
	{
		std::string targetParam;
		bool usesPickedZ = false;
		std::string sourceParam; // without '@', valid when !usesPickedZ
		int line = 0;
	};

	// Parsed contents of an optional __switch: section in a formula fragment.
	// Syntax errors inside __switch: are collected in `errors` rather than
	// failing fragment compilation so the formula itself keeps rendering and
	// errors are reported when activating Switch Mode.
	struct SwitchSpec
	{
		bool present = false;
		std::string targetFormula;
		int sectionLine = 0;
		int formulaLine = 0;
		std::vector<SwitchMapping> mappings;
		std::vector<std::string> errors;

		bool needsCoordinatePick() const
		{
			for (const SwitchMapping& m : mappings)
				if (m.usesPickedZ)
					return true;
			return false;
		}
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
		MissingMapping = 11,
		EntryNotFound = 12
	};

	struct Result
	{
		int status = Ok;
		std::string message; // "line N: ..." for the error log, empty when ok
		std::string resolvedEntry; // entry name resolved when parsing a multi-entry file (empty for plain files)
		std::vector<Parameter> parameters; // in the order they are declared
		// The code of each section, with names renamed and @ references
		// replaced: "init", "loop", "bailout" (formulas), "final" (colorings),
		// "mapping" (mappings), and "functions" (empty if the fragment has none).
		// When initSplittable is true, "initDecls" and "initAssigns" hold
		// the __init section split into hoisted variable declarations and
		// per-sample reset assignments (used by persistent lane-refill loops).
		std::map<std::string, std::string> sections;
		bool initSplittable = false;
		SwitchSpec switchSpec;
	};

	Result parse(const std::string& source, Kind kind, const Prefixes& prefixes);
	Result parse(const std::string& source, Kind kind, const Prefixes& prefixes, const std::string& entryName);
}
