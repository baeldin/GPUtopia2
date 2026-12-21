#include "fragment_parser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <unordered_set>

namespace fragment
{
	namespace
	{
		bool isIdentStart(const char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
		bool isIdentChar(const char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
		bool isDigit(const char c) { return c >= '0' && c <= '9'; }
		bool isBlank(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }
	}

	const char* parameterTypeName(const ParameterType type)
	{
		switch (type)
		{
		case ParameterType::Int:     return "int";
		case ParameterType::Bool:    return "bool";
		case ParameterType::Real:    return "real";
		case ParameterType::Complex: return "complex";
		case ParameterType::Color:   return "color";
		case ParameterType::Enum:    return "enum";
		case ParameterType::Func:    return "func";
		}
		return "unknown";
	}

	const std::vector<std::string>& builtinFunctionNames()
	{
		static const std::vector<std::string> names = {
			"sin", "sinh", "asin", "asinh",
			"cos", "cosh", "acos", "acosh",
			"tan", "tanh", "atan", "atanh",
			"cotan", "cotanh",
			"sqr", "sqrt", "log", "exp",
			"abs", "cabs", "conj", "flip",
			"ident", "zero", "recip",
			"ceil", "floor", "trunc", "round"
		};
		return names;
	}

	int findBuiltinFunction(const std::string& name)
	{
		const auto& names = builtinFunctionNames();
		for (size_t i = 0; i < names.size(); ++i)
			if (names[i] == name)
				return static_cast<int>(i);
		return -1;
	}

	int sanitizeBuiltinFunction(const int index)
	{
		const auto& names = builtinFunctionNames();
		if (index >= 0 && index < static_cast<int>(names.size()))
			return index;
		return findBuiltinFunction("ident");
	}

	std::vector<Token> tokenize(const std::string& s)
	{
		std::vector<Token> tokens;
		int line = 1;
		size_t i = 0;
		const size_t n = s.size();
		auto push = [&](const TokenKind kind, const size_t start) {
			tokens.push_back({ kind, s.substr(start, i - start), line });
			for (size_t k = start; k < i; k++)
				if (s[k] == '\n') line++;
		};
		while (i < n)
		{
			const size_t start = i;
			const char c = s[i];
			if (c == '\n')
			{
				i++;
				push(TokenKind::Newline, start);
			}
			else if (isBlank(c))
			{
				while (i < n && isBlank(s[i])) i++;
				push(TokenKind::Whitespace, start);
			}
			else if (c == '/' && i + 1 < n && s[i + 1] == '/')
			{
				while (i < n && s[i] != '\n') i++;
				push(TokenKind::Comment, start);
			}
			else if (c == '/' && i + 1 < n && s[i + 1] == '*')
			{
				const size_t close = s.find("*/", i + 2);
				i = (close == std::string::npos) ? n : close + 2;
				push(TokenKind::Comment, start);
			}
			else if (isIdentStart(c))
			{
				while (i < n && isIdentChar(s[i])) i++;
				push(TokenKind::Identifier, start);
			}
			else if (isDigit(c) || (c == '.' && i + 1 < n && isDigit(s[i + 1])))
			{
				// Digits, letters (suffixes, hex digits, exponents), dots, and
				// the sign of an exponent: 12, .1f, 2.5e-3f, 0x1Fu, 0x1p-3
				const bool hex = c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X');
				i++;
				while (i < n)
				{
					const char d = s[i];
					const char prev = s[i - 1];
					const bool exponentSign = (d == '+' || d == '-') &&
						(hex ? (prev == 'p' || prev == 'P') : (prev == 'e' || prev == 'E'));
					if (isIdentChar(d) || d == '.' || exponentSign) i++;
					else break;
				}
				push(TokenKind::Number, start);
			}
			else if (c == '"' || c == '\'')
			{
				i++;
				while (i < n && s[i] != c && s[i] != '\n')
				{
					if (s[i] == '\\' && i + 1 < n) i++;
					i++;
				}
				if (i < n && s[i] == c) i++;
				push(TokenKind::String, start);
			}
			else
			{
				i++;
				push(TokenKind::Punct, start);
			}
		}

		// Mark #directive lines, following '\' line continuations.
		bool lineStart = true, directive = false, continued = false;
		for (Token& t : tokens)
		{
			if (t.kind == TokenKind::Newline)
			{
				t.preprocessor = directive;
				directive = directive && continued;
				lineStart = true;
				continued = false;
				continue;
			}
			if (t.kind == TokenKind::Whitespace || t.kind == TokenKind::Comment)
			{
				t.preprocessor = directive;
				continue;
			}
			if (lineStart && t.kind == TokenKind::Punct && t.text == "#")
				directive = true;
			lineStart = false;
			t.preprocessor = directive;
			continued = t.kind == TokenKind::Punct && t.text == "\\";
		}
		return tokens;
	}

	namespace
	{
		// Names the template owns; fragments use them as they are.
		const std::set<std::string> templateNames = { "z", "bailedOut", "outColor", "solid", "solidColor" };

		const std::vector<std::string> sectionOrder = { "parameters", "mapping", "init", "loop", "bailout", "final", "functions", "switch" };

		bool isTypeName(const std::string& t)
		{
			static const std::set<std::string> scalars = { "bool", "char", "uchar", "short", "ushort", "int", "uint",
				"long", "ulong", "float", "double", "half", "real", "complex", "color4", "void", "size_t" };
			static const std::set<std::string> vectorBases = { "char", "uchar", "short", "ushort", "int", "uint",
				"long", "ulong", "float", "double", "half", "real" };
			if (scalars.count(t)) return true;
			for (const std::string suffix : { "2", "3", "4", "8", "16" })
				if (t.size() > suffix.size() && t.compare(t.size() - suffix.size(), suffix.size(), suffix) == 0 &&
					vectorBases.count(t.substr(0, t.size() - suffix.size())))
					return true;
			return false;
		}

		bool isSignificant(const Token& t)
		{
			return t.kind != TokenKind::Whitespace && t.kind != TokenKind::Newline && t.kind != TokenKind::Comment;
		}

		bool isOpening(const std::string& p) { return p == "(" || p == "[" || p == "{"; }
		bool isClosing(const std::string& p) { return p == ")" || p == "]" || p == "}"; }

		struct Section
		{
			std::string name; // without the underscores and colon: "init"
			size_t marker;    // index of the marker token
			size_t begin;     // first token of the section's content
			size_t end;       // one past its last token
			int line;
		};

		struct Rename
		{
			std::string to;
			int line;
		};

		class Parser
		{
		public:
			Parser(const std::string& source, const Kind kind, const Prefixes& prefixes, const int lineOffset = 0)
				: tokens(tokenize(source)), kind(kind), prefixes(prefixes)
			{
				if (lineOffset != 0)
					for (Token& t : tokens)
						t.line += lineOffset;
			}

			Result run()
			{
				if (findSections() && checkSections())
				{
					const Section* functions = section("functions");
					const Section* sw = section("switch");
					for (const Section& s : sections)
						if (s.name != "parameters" && s.name != "switch" && !checkBrackets(s)) return result;
					if (!parseParameters(*section("parameters"))) return result;
					for (const Section& s : sections)
						if (s.name != "parameters" && s.name != "functions" && s.name != "switch" && !collectVariables(s)) return result;
					if (functions) collectFunctions(*functions);
					for (const Section& s : sections)
					{
						if (s.name == "parameters" || s.name == "switch") continue;
						std::string code;
						if (!emit(s, code)) return result;
						result.sections[s.name] = code;
					}
					if (!functions) result.sections["functions"] = "";
					if (sw) parseSwitch(*sw);
					if (const Section* init = section("init"))
					{
						std::string decls, assigns;
						if (emitInitSplit(*init, decls, assigns))
						{
							result.sections["initDecls"] = std::move(decls);
							result.sections["initAssigns"] = std::move(assigns);
							result.initSplittable = true;
						}
					}
				}
				return result;
			}

		private:
			std::vector<Token> tokens;
			Kind kind;
			Prefixes prefixes;
			Result result;
			std::vector<Section> sections; // in file order
			std::map<std::string, Rename> variables; // declared in init/loop/bailout/final
			std::map<std::string, Rename> functions; // declared at the top level of __functions:

			bool fail(const int status, const int line, const std::string& message)
			{
				result.status = status;
				result.message = line > 0 ? "line " + std::to_string(line) + ": " + message : message;
				result.parameters.clear();
				result.sections.clear();
				return false;
			}

			const Section* section(const std::string& name) const
			{
				for (const Section& s : sections)
					if (s.name == name) return &s;
				return nullptr;
			}

			size_t nextSignificant(size_t i, const size_t end, const bool crossLines) const
			{
				for (; i < end; i++)
				{
					if (tokens[i].kind == TokenKind::Newline && !crossLines) return end;
					if (isSignificant(tokens[i])) return i;
				}
				return end;
			}

			// Index of the significant token before i, or npos at the start of the range.
			size_t previousSignificant(size_t i, const size_t begin) const
			{
				while (i > begin)
				{
					i--;
					if (isSignificant(tokens[i])) return i;
				}
				return std::string::npos;
			}

			// Section markers: __name: alone on its line, indentation and a
			// trailing comment allowed.
			bool findSections()
			{
				bool lineStart = true;
				for (size_t i = 0; i < tokens.size(); i++)
				{
					const Token& t = tokens[i];
					if (t.kind == TokenKind::Newline) { lineStart = true; continue; }
					if (t.kind == TokenKind::Whitespace) continue;
					const bool first = lineStart;
					lineStart = false;
					if (!first || t.kind != TokenKind::Identifier || t.preprocessor || t.text.rfind("__", 0) != 0)
						continue;
					const std::string name = t.text.substr(2);
					if (std::find(sectionOrder.begin(), sectionOrder.end(), name) == sectionOrder.end())
						continue;
					if (i + 1 >= tokens.size() || tokens[i + 1].text != ":")
						continue;
					size_t k = i + 2;
					while (k < tokens.size() && (tokens[k].kind == TokenKind::Whitespace || tokens[k].kind == TokenKind::Comment))
						k++;
					if (k < tokens.size() && tokens[k].kind != TokenKind::Newline)
						continue;
					sections.push_back({ name, i, k < tokens.size() ? k + 1 : tokens.size(), tokens.size(), t.line });
					i = k;
					lineStart = true;
				}
				for (size_t s = 0; s + 1 < sections.size(); s++)
					sections[s].end = sections[s + 1].marker;
				return true;
			}

			bool checkSections()
			{
				if (!section("parameters")) return fail(MissingParameters, 0, "there is no __parameters: section");
				std::string expectedOrder;
				if (kind == Kind::Mapping)
				{
					expectedOrder = "__parameters:, __mapping:, __functions:";
					if (!section("mapping")) return fail(MissingMapping, 0, "there is no __mapping: section");
					for (const char* forbidden : { "init", "loop", "bailout", "final", "switch" })
						if (const Section* s = section(forbidden))
							return fail(MisplacedSection, s->line, "__" + std::string(forbidden) +
								": does not belong in a mapping; a mapping has __parameters:, __mapping:, and optional __functions:");
				}
				else
				{
					const std::string endName = kind == Kind::Formula ? "bailout" : "final";
					const std::string wrongEnd = kind == Kind::Formula ? "final" : "bailout";
					expectedOrder = kind == Kind::Formula
						? "__parameters:, __init:, __loop:, __bailout:, __functions:, __switch:"
						: "__parameters:, __init:, __loop:, __final:, __functions:";
					if (!section("init")) return fail(MissingInit, 0, "there is no __init: section");
					if (!section("loop")) return fail(MissingLoop, 0, "there is no __loop: section");
					if (!section(endName))
						return fail(kind == Kind::Formula ? MissingBailout : MissingFinal, 0, "there is no __" + endName + ": section");
					if (const Section* s = section(wrongEnd))
						return fail(MisplacedSection, s->line, kind == Kind::Formula
							? "__final: belongs in a coloring algorithm; a fractal formula has __bailout:"
							: "__bailout: belongs in a fractal formula; a coloring algorithm has __final:");
					if (const Section* s = section("mapping"))
						return fail(MisplacedSection, s->line, "__mapping: belongs in a mapping fragment");
					if (kind == Kind::Coloring)
						if (const Section* s = section("switch"))
							return fail(MisplacedSection, s->line, "__switch: belongs in a fractal formula");
				}
				for (size_t i = 0; i < sections.size(); i++)
					for (size_t j = 0; j < i; j++)
						if (sections[i].name == sections[j].name)
							return fail(MisplacedSection, sections[i].line, "a second __" + sections[i].name +
								": section; the first one is on line " + std::to_string(sections[j].line));
				auto rank = [](const std::string& name) {
					return std::find(sectionOrder.begin(), sectionOrder.end(), name) - sectionOrder.begin();
				};
				// Enforce section ordering on the OpenCL sections while allowing
				// optional __switch: anywhere in a formula.
				const Section* prevOrdered = nullptr;
				for (size_t i = 0; i < sections.size(); i++)
				{
					if (sections[i].name == "switch") continue;
					if (prevOrdered && rank(sections[i].name) < rank(prevOrdered->name))
						return fail(MisplacedSection, sections[i].line, "__" + sections[i].name + ": has to come before __" +
							prevOrdered->name + ":; the order is " + expectedOrder);
					prevOrdered = &sections[i];
				}
				const size_t first = nextSignificant(0, sections.front().marker, true);
				if (first < sections.front().marker)
					return fail(MisplacedSection, tokens[first].line, "everything has to be in a section; this comes before __" +
						sections.front().name + ":");
				return true;
			}

			bool checkBrackets(const Section& s)
			{
				std::vector<const Token*> open;
				for (size_t i = s.begin; i < s.end; i++)
				{
					const Token& t = tokens[i];
					if (t.kind != TokenKind::Punct || t.preprocessor) continue;
					if (isOpening(t.text))
						open.push_back(&t);
					else if (isClosing(t.text))
					{
						if (open.empty())
							return fail(UnbalancedBrackets, t.line, "'" + t.text + "' has no matching opening bracket");
						const std::string expected = open.back()->text == "(" ? ")" : open.back()->text == "[" ? "]" : "}";
						if (t.text != expected)
							return fail(UnbalancedBrackets, t.line, "'" + t.text + "' does not match the '" + open.back()->text +
								"' on line " + std::to_string(open.back()->line));
						open.pop_back();
					}
				}
				if (!open.empty())
					return fail(UnbalancedBrackets, open.back()->line, "'" + open.back()->text + "' is not closed in __" + s.name + ":");
				return true;
			}

			// ---- __parameters: ----------------------------------------------

			// [+|-] number, as a whole number if `whole`. Advances pos.
			bool readNumber(const std::vector<const Token*>& v, size_t& pos, const bool whole, double& out) const
			{
				double sign = 1.;
				if (pos < v.size() && v[pos]->kind == TokenKind::Punct && (v[pos]->text == "-" || v[pos]->text == "+"))
				{
					if (v[pos]->text == "-") sign = -1.;
					pos++;
				}
				if (pos >= v.size() || v[pos]->kind != TokenKind::Number) return false;
				const std::string& text = v[pos]->text;
				char* rest = nullptr;
				if (whole)
				{
					const long value = std::strtol(text.c_str(), &rest, 0);
					if (*rest != '\0') return false;
					out = sign * static_cast<double>(value);
				}
				else
				{
					out = sign * std::strtod(text.c_str(), &rest);
					if (!(*rest == '\0' || ((*rest == 'f' || *rest == 'F') && rest[1] == '\0'))) return false;
				}
				pos++;
				return true;
			}

			bool isPunct(const std::vector<const Token*>& v, const size_t pos, const char* p) const
			{
				return pos < v.size() && v[pos]->kind == TokenKind::Punct && v[pos]->text == p;
			}

			bool parseValue(Parameter& p, const std::vector<const Token*>& v) const
			{
				size_t pos = 0;
				double a = 0., b = 0.;
				switch (p.type)
				{
				case ParameterType::Int:
					if (!readNumber(v, pos, true, a)) return false;
					p.integer = static_cast<int>(a);
					break;
				case ParameterType::Bool:
					if (pos < v.size() && v[pos]->kind == TokenKind::Identifier)
					{
						std::string lower = v[pos]->text;
						for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
						if (lower == "true") { p.integer = 1; pos++; break; }
						if (lower == "false") { p.integer = 0; pos++; break; }
						return false;
					}
					if (!readNumber(v, pos, true, a) || (a != 0. && a != 1.)) return false;
					p.integer = (a != 0.) ? 1 : 0;
					break;
				case ParameterType::Real:
					if (!readNumber(v, pos, false, a)) return false;
					p.real = a;
					break;
				case ParameterType::Complex:
					if (!isPunct(v, pos++, "(") || !readNumber(v, pos, false, a) || !isPunct(v, pos++, ",") ||
						!readNumber(v, pos, false, b) || !isPunct(v, pos++, ")"))
						return false;
					p.real = a;
					p.imag = b;
					break;
				case ParameterType::Color:
				{
					double c = 0., d = 1.;
					if (!isPunct(v, pos++, "(") || !readNumber(v, pos, false, a) || !isPunct(v, pos++, ",") ||
						!readNumber(v, pos, false, b) || !isPunct(v, pos++, ",") || !readNumber(v, pos, false, c))
						return false;
					if (isPunct(v, pos, ","))
					{
						pos++;
						if (!readNumber(v, pos, false, d))
							return false;
					}
					if (!isPunct(v, pos++, ")"))
						return false;
					auto clamp01 = [](const double x) {
						if (!std::isfinite(x)) return 0.f;
						return static_cast<float>(std::clamp(x, 0.0, 1.0));
					};
					p.rgba[0] = clamp01(a);
					p.rgba[1] = clamp01(b);
					p.rgba[2] = clamp01(c);
					p.rgba[3] = clamp01(d);
					break;
				}
				case ParameterType::Enum:
					if (!readNumber(v, pos, true, a) || !isPunct(v, pos++, "{")) return false;
					p.integer = static_cast<int>(a);
					while (true)
					{
						if (pos >= v.size() || v[pos]->kind != TokenKind::Identifier) return false;
						p.labels.push_back(v[pos++]->text);
						if (isPunct(v, pos, "}")) { pos++; break; }
						if (!isPunct(v, pos++, ",")) return false;
					}
					break;
				case ParameterType::Func:
					if (pos >= v.size() || v[pos]->kind != TokenKind::Identifier) return false;
					p.integer = findBuiltinFunction(v[pos++]->text);
					if (p.integer < 0) return false;
					// Allow optional trailing () as in Ultra Fractal (`sqr()`).
					if (isPunct(v, pos, "("))
					{
						pos++;
						if (!isPunct(v, pos++, ")")) return false;
					}
					break;
				}
				return pos == v.size();
			}

			bool parseParameterLine(const std::vector<size_t>& indices)
			{
				std::vector<const Token*> v;
				for (const size_t i : indices) v.push_back(&tokens[i]);
				const int line = v[0]->line;
				if (v[0]->kind != TokenKind::Identifier)
					return fail(InvalidParameter, line, "expected a parameter such as 'real parameter scale = 1.;'");

				Parameter p;
				p.line = line;
				const std::string& type = v[0]->text;
				if (type == "int") p.type = ParameterType::Int;
				else if (type == "bool") p.type = ParameterType::Bool;
				else if (type == "real" || type == "float" || type == "double") p.type = ParameterType::Real;
				else if (type == "complex") p.type = ParameterType::Complex;
				else if (type == "color") p.type = ParameterType::Color;
				else if (type == "enum") p.type = ParameterType::Enum;
				else if (type == "func") p.type = ParameterType::Func;
				else
					return fail(InvalidParameter, line, "unknown parameter type '" + type + "'; use int, bool, real, float, double, complex, color, enum or func");
				if (v.size() < 2 || v[1]->text != "parameter")
					return fail(InvalidParameter, line, "expected 'parameter' after '" + type + "'");
				if (v.size() < 3 || v[2]->kind != TokenKind::Identifier)
					return fail(InvalidParameter, line, "expected the parameter's name after 'parameter'");
				p.name = v[2]->text;
				p.kernelName = prefixes.parameter + p.name;
				for (const Parameter& other : result.parameters)
					if (other.name == p.name)
						return fail(InvalidParameter, line, "parameter '" + p.name + "' is declared twice; the first one is on line " +
							std::to_string(other.line));
				if (v.size() < 4 || v[3]->text != "=")
					return fail(InvalidParameter, line, "expected '=' after '" + p.name + "'");
				if (v.back()->text != ";")
					return fail(InvalidParameter, line, "the parameter line has to end with ';'");

				// the value as written, for the message
				std::string valueText;
				for (size_t i = indices[4]; i < indices.back(); i++) valueText += tokens[i].text;
				const std::vector<const Token*> value(v.begin() + 4, v.end() - 1);
				if (value.empty() || !parseValue(p, value))
				{
					static const std::map<ParameterType, std::string> examples = {
						{ ParameterType::Int, "a whole number such as 10" },
						{ ParameterType::Bool, "true, false, 1 or 0" },
						{ ParameterType::Real, "a number such as 0.5" },
						{ ParameterType::Complex, "(re, im) such as (0.5, 0.)" },
						{ ParameterType::Color, "(r, g, b) or (r, g, b, a) such as (0.86, 0.92, 0.73, 1.0)" },
						{ ParameterType::Enum, "the default's index and the labels, such as 0 {First, Second}" },
						{ ParameterType::Func, "a built-in function name such as sqr, sin or ident" } };
					return fail(InvalidParameter, line, "'" + valueText + "' is not a valid default for " + type + " parameter '" +
						p.name + "'; expected " + examples.at(p.type));
				}
				if (p.type == ParameterType::Enum && (p.integer < 0 || p.integer >= static_cast<int>(p.labels.size())))
					return fail(InvalidParameter, line, "default " + std::to_string(p.integer) + " is out of range for enum '" +
						p.name + "', which has " + std::to_string(p.labels.size()) + " labels");
				result.parameters.push_back(p);
				return true;
			}

			bool parseParameters(const Section& s)
			{
				std::vector<size_t> line;
				for (size_t i = s.begin; i <= s.end; i++)
				{
					if (i == s.end || tokens[i].kind == TokenKind::Newline)
					{
						if (!line.empty() && !parseParameterLine(line)) return false;
						line.clear();
					}
					else if (isSignificant(tokens[i]))
						line.push_back(i);
				}
				return true;
			}

			// ---- __switch: --------------------------------------------------

			void parseSwitchLine(const std::vector<size_t>& indices)
			{
				SwitchSpec& spec = result.switchSpec;
				std::vector<const Token*> v;
				v.reserve(indices.size());
				for (const size_t i : indices) v.push_back(&tokens[i]);
				const int line = v[0]->line;
				auto addError = [&](const std::string& msg) {
					spec.errors.push_back("line " + std::to_string(line) + ": " + msg);
				};

				if (v.size() < 4 || v[0]->kind != TokenKind::Identifier || v[1]->text != "=")
				{
					addError("expected 'formula = \"<file>.cl\";' or '<target_param> = @<source_param>;' / '<target_param> = z;'");
					return;
				}
				if (v.back()->text != ";")
				{
					addError("switch statement has to end with ';'");
					return;
				}

				const std::string& lhs = v[0]->text;
				const std::vector<const Token*> rhs(v.begin() + 2, v.end() - 1);
				if (rhs.empty())
				{
					addError("expected a value after '='");
					return;
				}

				if (lhs == "formula")
				{
					if (!spec.targetFormula.empty())
					{
						addError("'formula' is specified twice in __switch:; the first one is on line " +
							std::to_string(spec.formulaLine));
						return;
					}
					std::string target;
					if (rhs.size() == 1 && rhs[0]->kind == TokenKind::String)
					{
						const std::string& s = rhs[0]->text;
						if (s.size() >= 2 && s.front() == s.back())
							target = s.substr(1, s.size() - 2);
						else
						{
							addError("unterminated string literal in 'formula ='");
							return;
						}
					}
					else
					{
						// Allow unquoted file names such as `formula = julia.cl;`
						const size_t rawStart = indices[2];
						const size_t rawEnd = indices.back();
						for (size_t k = rawStart; k < rawEnd; ++k)
						{
							if (tokens[k].kind == TokenKind::Comment) continue;
							target += tokens[k].text;
						}
						while (!target.empty() && isBlank(target.back())) target.pop_back();
						size_t lead = 0;
						while (lead < target.size() && isBlank(target[lead])) lead++;
						if (lead > 0) target.erase(0, lead);
					}
					if (target.empty())
					{
						addError("expected a target formula file name after 'formula ='");
						return;
					}
					spec.targetFormula = target;
					spec.formulaLine = line;
					return;
				}

				for (const SwitchMapping& existing : spec.mappings)
				{
					if (existing.targetParam == lhs)
					{
						addError("switch parameter '" + lhs + "' is assigned twice; the first one is on line " +
							std::to_string(existing.line));
						return;
					}
				}

				if (rhs.size() == 2 && rhs[0]->kind == TokenKind::Punct && rhs[0]->text == "@" &&
					rhs[1]->kind == TokenKind::Identifier)
				{
					spec.mappings.push_back({ lhs, false, rhs[1]->text, line });
					return;
				}
				if (rhs.size() == 1 && rhs[0]->kind == TokenKind::Identifier && rhs[0]->text == "z")
				{
					spec.mappings.push_back({ lhs, true, "", line });
					return;
				}

				addError("invalid switch assignment for '" + lhs + "'; expected '@<param>' or 'z'");
			}

			void parseSwitch(const Section& s)
			{
				SwitchSpec& spec = result.switchSpec;
				spec.present = true;
				spec.sectionLine = s.line;
				std::vector<size_t> line;
				for (size_t i = s.begin; i <= s.end; i++)
				{
					if (i == s.end || tokens[i].kind == TokenKind::Newline)
					{
						if (!line.empty()) parseSwitchLine(line);
						line.clear();
					}
					else if (isSignificant(tokens[i]))
						line.push_back(i);
				}
				if (spec.targetFormula.empty() && spec.errors.empty())
				{
					spec.errors.push_back("line " + std::to_string(s.line) +
						": __switch: section is missing 'formula = \"<file>.cl\";'");
				}
			}

			// ---- declarations ---------------------------------------------------

			// Variables: [const] <type> <name> at the start of a line, one per line.
			bool collectVariables(const Section& s)
			{
				bool lineStart = true;
				for (size_t i = s.begin; i < s.end; i++)
				{
					const Token& t = tokens[i];
					if (t.kind == TokenKind::Newline) { lineStart = true; continue; }
					if (t.kind == TokenKind::Whitespace) continue;
					const bool first = lineStart;
					lineStart = false;
					if (!first || t.preprocessor || t.kind != TokenKind::Identifier) continue;

					size_t k = (t.text == "const") ? nextSignificant(i + 1, s.end, false) : i;
					if (k >= s.end || tokens[k].kind != TokenKind::Identifier || !isTypeName(tokens[k].text)) continue;
					const size_t nameIndex = nextSignificant(k + 1, s.end, false);
					if (nameIndex >= s.end || tokens[nameIndex].kind != TokenKind::Identifier || isTypeName(tokens[nameIndex].text))
						continue; // a cast or an expression, not a declaration
					const size_t after = nextSignificant(nameIndex + 1, s.end, false);
					if (after >= s.end || !(tokens[after].text == "=" || tokens[after].text == ";" ||
						tokens[after].text == "[" || tokens[after].text == ","))
						continue;
					// one variable per line: no comma outside brackets before the ';'
					int depth = 0;
					for (size_t j = after; j < s.end; j++)
					{
						const Token& u = tokens[j];
						if (u.kind != TokenKind::Punct) continue;
						if (isOpening(u.text)) depth++;
						else if (isClosing(u.text)) depth--;
						else if (u.text == ";" && depth == 0) break;
						else if (u.text == "," && depth == 0)
							return fail(InvalidCode, u.line, "declare one variable per line");
					}
					const std::string& name = tokens[nameIndex].text;
					if (!templateNames.count(name) && !variables.count(name))
						variables[name] = { prefixes.variable + name, tokens[nameIndex].line };
				}
				return true;
			}

			// Functions and constants at the top level of __functions:.
			void collectFunctions(const Section& s)
			{
				static const std::set<std::string> qualifiers = { "const", "__constant", "constant", "inline", "static" };
				int depth = 0;
				bool statementStart = true;
				for (size_t i = s.begin; i < s.end; i++)
				{
					const Token& t = tokens[i];
					if (!isSignificant(t)) continue;
					if (t.preprocessor)
					{
						if (depth == 0) statementStart = true;
						continue;
					}
					const bool atStart = statementStart && depth == 0;
					statementStart = false;
					if (atStart && t.kind == TokenKind::Identifier)
					{
						size_t k = i;
						while (k < s.end && tokens[k].kind == TokenKind::Identifier && qualifiers.count(tokens[k].text))
							k = nextSignificant(k + 1, s.end, true);
						if (k < s.end && isTypeName(tokens[k].text))
						{
							size_t nameIndex = nextSignificant(k + 1, s.end, true);
							while (nameIndex < s.end && tokens[nameIndex].text == "*")
								nameIndex = nextSignificant(nameIndex + 1, s.end, true);
							if (nameIndex < s.end && tokens[nameIndex].kind == TokenKind::Identifier &&
								!isTypeName(tokens[nameIndex].text) && !templateNames.count(tokens[nameIndex].text))
							{
								const std::string& name = tokens[nameIndex].text;
								const size_t after = nextSignificant(nameIndex + 1, s.end, true);
								const bool isFunction = after < s.end && tokens[after].text == "(";
								if (!functions.count(name))
									functions[name] = { (isFunction ? prefixes.function : prefixes.variable) + name, tokens[nameIndex].line };
							}
						}
					}
					if (t.kind == TokenKind::Punct)
					{
						if (isOpening(t.text)) depth++;
						else if (isClosing(t.text))
						{
							depth = std::max(0, depth - 1);
							if (depth == 0 && t.text == "}") statementStart = true;
						}
						else if (t.text == ";" && depth == 0) statementStart = true;
					}
				}
			}

			// ---- output ---------------------------------------------------------

			const Parameter* parameter(const std::string& name) const
			{
				for (const Parameter& p : result.parameters)
					if (p.name == name) return &p;
				return nullptr;
			}

			// Emit token range [begin, end) with parameter/variable/function renames.
			// Assumes emit() already validated @references for the enclosing section.
			std::string emitRange(const size_t begin, const size_t end, const size_t sectionBegin) const
			{
				std::string out;
				for (size_t i = begin; i < end; i++)
				{
					const Token& t = tokens[i];
					if (t.kind == TokenKind::Punct && t.text == "@")
					{
						const Parameter* p = parameter(tokens[i + 1].text);
						if (p) { out += p->kernelName; i++; continue; }
					}
					if (t.kind == TokenKind::Identifier)
					{
						const size_t before = previousSignificant(i, sectionBegin);
						const bool member = before != std::string::npos && tokens[before].kind == TokenKind::Punct &&
							(tokens[before].text == "." ||
								(tokens[before].text == ">" && before > sectionBegin && tokens[before - 1].text == "-"));
						if (!member)
						{
							const auto v = variables.find(t.text);
							if (v != variables.end()) { out += v->second.to; continue; }
							const auto f = functions.find(t.text);
							if (f != functions.end()) { out += f->second.to; continue; }
						}
					}
					out += t.text;
				}
				return out;
			}

			// Split __init: into hoisted declarations (with `const` stripped) and
			// per-sample reset assignments so a persistent lane-refill loop can
			// reinitialize variables without redeclaring them. Returns false if
			// __init: contains constructs that cannot be trivially split (arrays,
			// preprocessor directives, or control-flow blocks).
			bool emitInitSplit(const Section& s, std::string& decls, std::string& assigns) const
			{
				size_t pos = s.begin;
				while (pos < s.end)
				{
					pos = nextSignificant(pos, s.end, true);
					if (pos >= s.end) break;
					if (tokens[pos].preprocessor) return false;

					// Find the statement-terminating ';' at bracket depth 0.
					int depth = 0;
					size_t stmtEnd = s.end;
					for (size_t j = pos; j < s.end; j++)
					{
						const Token& u = tokens[j];
						if (u.preprocessor) return false;
						if (u.kind != TokenKind::Punct) continue;
						if (isOpening(u.text)) depth++;
						else if (isClosing(u.text))
						{
							depth--;
							if (depth == 0 && u.text == "}") return false; // block statement
						}
						else if (u.text == ";" && depth == 0)
						{
							stmtEnd = j;
							break;
						}
					}
					if (stmtEnd >= s.end) return false;

					// Check if this statement is a simple declaration: [const] <type> <name> [= <rhs>];
					size_t typeIdx = (tokens[pos].kind == TokenKind::Identifier && tokens[pos].text == "const")
						? nextSignificant(pos + 1, stmtEnd, true) : pos;
					bool isDecl = false;
					if (typeIdx < stmtEnd && tokens[typeIdx].kind == TokenKind::Identifier && isTypeName(tokens[typeIdx].text))
					{
						const size_t nameIdx = nextSignificant(typeIdx + 1, stmtEnd, true);
						if (nameIdx < stmtEnd && tokens[nameIdx].kind == TokenKind::Identifier && !isTypeName(tokens[nameIdx].text))
						{
							const size_t after = nextSignificant(nameIdx + 1, stmtEnd + 1, true);
							if (after <= stmtEnd && (tokens[after].text == "=" || tokens[after].text == ";" || tokens[after].text == "["))
							{
								if (tokens[after].text == "[") return false; // array declaration
								isDecl = true;
								const std::string& typeStr = tokens[typeIdx].text;
								const auto it = variables.find(tokens[nameIdx].text);
								const std::string renamed = (it != variables.end()) ? it->second.to : tokens[nameIdx].text;
								decls += "    " + typeStr + " " + renamed + ";\n";
								if (tokens[after].text == "=")
								{
									const size_t rhsStart = nextSignificant(after + 1, stmtEnd, true);
									const size_t rhsLast = previousSignificant(stmtEnd, rhsStart);
									if (rhsStart < stmtEnd && rhsLast != std::string::npos &&
										tokens[rhsStart].text == "{" && tokens[rhsLast].text == "}")
									{
										assigns += "    " + renamed + " = (" + typeStr + ")(" +
											emitRange(rhsStart + 1, rhsLast, s.begin) + ");\n";
									}
									else
									{
										assigns += "    " + renamed + " = " +
											emitRange(rhsStart, stmtEnd, s.begin) + ";\n";
									}
								}
							}
						}
					}
					if (!isDecl)
						assigns += "    " + emitRange(pos, stmtEnd + 1, s.begin) + "\n";

					pos = stmtEnd + 1;
				}
				return true;
			}

			// The section's code with the declared names renamed and every
			// @parameter replaced by its kernel argument.
			bool emit(const Section& s, std::string& out)
			{
				const bool isFunctions = s.name == "functions";
				for (size_t i = s.begin; i < s.end; i++)
				{
					const Token& t = tokens[i];
					if (t.kind == TokenKind::Punct && t.text == "@")
					{
						if (i + 1 >= s.end || tokens[i + 1].kind != TokenKind::Identifier)
							return fail(InvalidCode, t.line, "'@' has to be followed by a parameter name");
						const Parameter* p = parameter(tokens[i + 1].text);
						if (!p)
							return fail(InvalidCode, t.line, "'@" + tokens[i + 1].text + "' is not a parameter of this fragment");
						if (isFunctions && p->type != ParameterType::Func)
							return fail(InvalidCode, t.line, "parameters can't be used in __functions:; pass them to the function as arguments");
						out += p->kernelName;
						i++;
						continue;
					}
					if (t.kind == TokenKind::Identifier)
					{
						// z.x and p->x name members, not variables
						const size_t before = previousSignificant(i, s.begin);
						const bool member = before != std::string::npos && tokens[before].kind == TokenKind::Punct &&
							(tokens[before].text == "." ||
								(tokens[before].text == ">" && before > s.begin && tokens[before - 1].text == "-"));
						if (!member)
						{
							if (!isFunctions)
							{
								const auto v = variables.find(t.text);
								if (v != variables.end()) { out += v->second.to; continue; }
							}
							const auto f = functions.find(t.text);
							if (f != functions.end()) { out += f->second.to; continue; }
						}
					}
					out += t.text;
				}
				return true;
			}
		};
		bool isSectionMarkerAt(const std::vector<Token>& tokens, const size_t i, std::string* outName = nullptr)
		{
			if (i >= tokens.size())
				return false;
			const Token& t = tokens[i];
			if (t.kind != TokenKind::Identifier || t.preprocessor || t.text.rfind("__", 0) != 0)
				return false;
			const std::string name = t.text.substr(2);
			if (std::find(sectionOrder.begin(), sectionOrder.end(), name) == sectionOrder.end())
				return false;
			if (i + 1 >= tokens.size() || tokens[i + 1].kind != TokenKind::Punct || tokens[i + 1].text != ":")
				return false;
			size_t k = i + 2;
			while (k < tokens.size() && (tokens[k].kind == TokenKind::Whitespace || tokens[k].kind == TokenKind::Comment))
				k++;
			if (k < tokens.size() && tokens[k].kind != TokenKind::Newline)
				return false;
			if (outName)
				*outName = name;
			return true;
		}

		DetectedKind detectKindFromTokens(const std::vector<Token>& tokens, const size_t begin, const size_t end)
		{
			bool hasMapping = false;
			bool hasBailout = false;
			bool hasFinal = false;
			bool lineStart = true;
			for (size_t i = begin; i < end; ++i)
			{
				const Token& t = tokens[i];
				if (t.kind == TokenKind::Newline) { lineStart = true; continue; }
				if (t.kind == TokenKind::Whitespace) continue;
				const bool first = lineStart;
				lineStart = false;
				if (!first) continue;
				std::string secName;
				if (isSectionMarkerAt(tokens, i, &secName))
				{
					if (secName == "mapping") hasMapping = true;
					else if (secName == "bailout") hasBailout = true;
					else if (secName == "final") hasFinal = true;
				}
			}
			if (hasMapping && !hasBailout && !hasFinal) return DetectedKind::Mapping;
			if (hasBailout && !hasFinal && !hasMapping) return DetectedKind::Formula;
			if (hasFinal && !hasBailout && !hasMapping) return DetectedKind::Coloring;
			return DetectedKind::Unknown;
		}

		std::string unquoteEntryName(const std::string& raw)
		{
			if (raw.size() < 2)
				return raw;
			const char quote = raw.front();
			if ((quote != '"' && quote != '\'') || raw.back() != quote)
				return raw;
			std::string out;
			out.reserve(raw.size() - 2);
			for (size_t i = 1; i + 1 < raw.size(); ++i)
			{
				if (raw[i] == '\\' && i + 2 < raw.size())
				{
					++i;
					switch (raw[i])
					{
					case 'n': out.push_back('\n'); break;
					case 't': out.push_back('\t'); break;
					case '\\': out.push_back('\\'); break;
					case '"': out.push_back('"'); break;
					case '\'': out.push_back('\''); break;
					default: out.push_back(raw[i]); break;
					}
				}
				else
				{
					out.push_back(raw[i]);
				}
			}
			return out;
		}

		// Try to read an entry header starting at `pos` (which must be a significant
		// token). Accepts either:
		//   EntryName {
		//   "Entry Name" {
		//   EntryName\n{
		// Rejects section markers, semicolons before '{', or empty names.
		bool tryReadEntryHeader(const std::vector<Token>& tokens, const size_t pos,
			std::string& outName, int& outLine, size_t& outOpenBrace)
		{
			if (pos >= tokens.size() || !isSignificant(tokens[pos]))
				return false;
			if (isSectionMarkerAt(tokens, pos))
				return false;
			if (tokens[pos].kind == TokenKind::Punct && (tokens[pos].text == "{" || tokens[pos].text == "}" || tokens[pos].text == ";"))
				return false;

			outLine = tokens[pos].line;
			size_t firstSig = pos;
			size_t lastSig = pos;
			size_t sigCount = 0;
			size_t i = pos;
			size_t openBrace = std::string::npos;

			while (i < tokens.size())
			{
				const Token& t = tokens[i];
				if (t.kind == TokenKind::Newline)
				{
					// Allow '{' on the next significant token (Allman brace style).
					size_t peek = i + 1;
					while (peek < tokens.size() && !isSignificant(tokens[peek]))
						peek++;
					if (peek < tokens.size() && tokens[peek].kind == TokenKind::Punct &&
						!tokens[peek].preprocessor && tokens[peek].text == "{")
					{
						openBrace = peek;
					}
					break;
				}
				if (t.kind == TokenKind::Punct && !t.preprocessor)
				{
					if (t.text == "{")
					{
						openBrace = i;
						break;
					}
					if (t.text == ";" || t.text == "}")
						return false;
				}
				if (isSignificant(t))
				{
					lastSig = i;
					sigCount++;
				}
				i++;
			}

			if (openBrace == std::string::npos || sigCount == 0)
				return false;

			std::string name;
			if (sigCount == 1 && tokens[firstSig].kind == TokenKind::String)
			{
				name = unquoteEntryName(tokens[firstSig].text);
			}
			else
			{
				for (size_t k = firstSig; k <= lastSig; ++k)
				{
					if (tokens[k].kind == TokenKind::Comment)
						continue;
					name += tokens[k].text;
				}
				// Trim leading/trailing blanks.
				size_t start = 0;
				while (start < name.size() && isBlank(name[start])) start++;
				size_t end = name.size();
				while (end > start && isBlank(name[end - 1])) end--;
				name = name.substr(start, end - start);
			}

			if (name.empty())
				return false;

			outName = std::move(name);
			outOpenBrace = openBrace;
			return true;
		}
	}

	FileIndex indexFile(const std::string& source)
	{
		FileIndex idx;
		const std::vector<Token> tokens = tokenize(source);
		size_t pos = 0;
		while (pos < tokens.size() && !isSignificant(tokens[pos]))
			pos++;

		if (pos >= tokens.size())
		{
			FileEntry single;
			single.body = source;
			idx.entries.push_back(std::move(single));
			return idx;
		}

		// Plain single-entry file: starts with a section marker, or does not begin
		// with a valid `EntryName { ... }` header (preserving legacy parse errors
		// such as stray code before `__parameters:`).
		std::string firstName;
		int firstLine = 1;
		size_t firstOpenBrace = 0;
		if (isSectionMarkerAt(tokens, pos) ||
			!tryReadEntryHeader(tokens, pos, firstName, firstLine, firstOpenBrace))
		{
			FileEntry single;
			single.startLine = 1;
			single.detectedKind = detectKindFromTokens(tokens, 0, tokens.size());
			single.body = source;
			single.bodyLineOffset = 0;
			idx.entries.push_back(std::move(single));
			return idx;
		}

		// Multi-entry Ultra Fractal-style brace-block file.
		idx.isMultiEntry = true;
		std::unordered_set<std::string> seenNames;

		while (pos < tokens.size())
		{
			while (pos < tokens.size() && !isSignificant(tokens[pos]))
				pos++;
			if (pos >= tokens.size())
				break;

			std::string name;
			int startLine = tokens[pos].line;
			size_t openBrace = 0;
			if (!tryReadEntryHeader(tokens, pos, name, startLine, openBrace))
			{
				idx.status = InvalidCode;
				idx.message = "line " + std::to_string(tokens[pos].line) +
					": expected 'EntryName {' in multi-entry fragment file";
				return idx;
			}

			int depth = 1;
			size_t closeBrace = std::string::npos;
			for (size_t k = openBrace + 1; k < tokens.size(); ++k)
			{
				const Token& t = tokens[k];
				if (t.kind == TokenKind::Punct && !t.preprocessor)
				{
					if (t.text == "{")
						depth++;
					else if (t.text == "}")
					{
						depth--;
						if (depth == 0)
						{
							closeBrace = k;
							break;
						}
					}
				}
			}

			if (closeBrace == std::string::npos)
			{
				idx.status = UnbalancedBrackets;
				idx.message = "line " + std::to_string(tokens[openBrace].line) +
					": '{' for entry '" + name + "' is not closed";
				return idx;
			}

			if (!seenNames.insert(name).second)
			{
				idx.warnings.push_back("line " + std::to_string(startLine) +
					": duplicate entry '" + name + "' skipped");
				pos = closeBrace + 1;
				continue;
			}

			FileEntry entry;
			entry.name = std::move(name);
			entry.startLine = startLine;
			entry.detectedKind = detectKindFromTokens(tokens, openBrace + 1, closeBrace);
			entry.bodyLineOffset = tokens[openBrace].line - 1;
			size_t bodyBytes = 0;
			for (size_t k = openBrace + 1; k < closeBrace; ++k)
				bodyBytes += tokens[k].text.size();
			entry.body.reserve(bodyBytes);
			for (size_t k = openBrace + 1; k < closeBrace; ++k)
				entry.body += tokens[k].text;

			idx.entries.push_back(std::move(entry));
			pos = closeBrace + 1;
		}

		return idx;
	}

	std::string displayName(const std::string& filePath, const std::string& entryName)
	{
		if (!entryName.empty())
			return entryName;
		if (filePath.empty())
			return "(None)";
		const std::string stem = std::filesystem::path(filePath).stem().string();
		return stem.empty() ? filePath : stem;
	}

	std::string displayLabel(const std::string& filePath, const std::string& entryName)
	{
		if (filePath.empty())
			return entryName.empty() ? std::string("(None)") : entryName;
		if (entryName.empty())
			return displayName(filePath);
		const std::string fileName = std::filesystem::path(filePath).filename().string();
		return entryName + " (" + (fileName.empty() ? filePath : fileName) + ")";
	}

	Result parse(const std::string& source, const Kind kind, const Prefixes& prefixes)
	{
		return parse(source, kind, prefixes, "");
	}

	Result parse(const std::string& source, const Kind kind, const Prefixes& prefixes, const std::string& entryName)
	{
		const FileIndex idx = indexFile(source);
		if (idx.status != Ok)
		{
			Result r;
			r.status = idx.status;
			r.message = idx.message;
			return r;
		}

		if (!idx.isMultiEntry)
		{
			if (!entryName.empty())
			{
				Result r;
				r.status = EntryNotFound;
				r.message = "entry '" + entryName + "' not found (fragment file has no named entries)";
				return r;
			}
			return Parser(source, kind, prefixes, 0).run();
		}

		if (idx.entries.empty())
		{
			Result r;
			r.status = MissingParameters;
			r.message = "fragment file contains no entries";
			return r;
		}

		const FileEntry* chosen = nullptr;
		if (entryName.empty())
		{
			// Pick the first entry matching the requested kind, falling back to entry 0.
			for (const FileEntry& e : idx.entries)
			{
				if (kindMatches(e.detectedKind, kind))
				{
					chosen = &e;
					break;
				}
			}
			if (!chosen)
				chosen = &idx.entries[0];
		}
		else
		{
			for (const FileEntry& e : idx.entries)
			{
				if (e.name == entryName)
				{
					chosen = &e;
					break;
				}
			}
			if (!chosen)
			{
				Result r;
				r.status = EntryNotFound;
				r.message = "entry '" + entryName + "' not found in fragment file";
				return r;
			}
		}

		Result r = Parser(chosen->body, kind, prefixes, chosen->bodyLineOffset).run();
		if (r.status == Ok)
			r.resolvedEntry = chosen->name;
		return r;
	}
}
