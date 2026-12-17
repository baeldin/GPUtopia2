#include "gradient_ugr.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <numeric>
#include <sstream>
#include <unordered_set>

namespace ugr
{
	namespace
	{
		struct RawColorNode
		{
			int rawIndex = 0;
			int wrappedIndex = 0;
			color col;
		};

		struct RawOpacityNode
		{
			int rawIndex = 0;
			int wrappedIndex = 0;
			int opacityByte = 255;
		};

		std::string toLowerAscii(std::string s)
		{
			std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) {
				return static_cast<char>(std::tolower(ch));
			});
			return s;
		}

		std::string trimWhitespace(const std::string& s)
		{
			size_t start = 0;
			while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])))
				++start;
			size_t end = s.size();
			while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])))
				--end;
			return s.substr(start, end - start);
		}

		// Strip UTF-8 BOM, normalize line endings to '\n', and handle '\' line continuations.
		std::string preprocessText(const std::string& raw)
		{
			size_t start = 0;
			if (raw.size() >= 3 &&
				static_cast<unsigned char>(raw[0]) == 0xEF &&
				static_cast<unsigned char>(raw[1]) == 0xBB &&
				static_cast<unsigned char>(raw[2]) == 0xBF)
			{
				start = 3;
			}

			std::string norm;
			norm.reserve(raw.size() - start);
			for (size_t i = start; i < raw.size(); ++i)
			{
				if (raw[i] == '\r')
				{
					norm.push_back('\n');
					if (i + 1 < raw.size() && raw[i + 1] == '\n')
						++i;
				}
				else
				{
					norm.push_back(raw[i]);
				}
			}

			// Collapse backslash line continuations ('\' followed by optional spaces/tabs and '\n').
			// Preserve escaped backslashes '\\' inside quotes.
			std::string out;
			out.reserve(norm.size());
			bool inQuotes = false;
			for (size_t i = 0; i < norm.size(); ++i)
			{
				const char c = norm[i];
				if (c == '\\')
				{
					// Check if followed only by horizontal whitespace and newline.
					size_t j = i + 1;
					while (j < norm.size() && (norm[j] == ' ' || norm[j] == '\t'))
						++j;
					if (j < norm.size() && norm[j] == '\n')
					{
						i = j; // skip continuation and newline
						continue;
					}
					// Inside quotes, keep escaped character pair intact so '\"' doesn't toggle inQuotes.
					if (inQuotes && i + 1 < norm.size())
					{
						out.push_back(c);
						out.push_back(norm[i + 1]);
						++i;
						continue;
					}
				}
				if (c == '"')
					inQuotes = !inQuotes;
				out.push_back(c);
			}
			return out;
		}

		// Strip ';' comments outside double-quoted strings, preserving newlines.
		std::string stripLineComments(const std::string& text)
		{
			std::string out;
			out.reserve(text.size());
			bool inQuotes = false;
			for (size_t i = 0; i < text.size(); ++i)
			{
				const char c = text[i];
				if (inQuotes)
				{
					out.push_back(c);
					if (c == '\\' && i + 1 < text.size())
					{
						out.push_back(text[++i]);
					}
					else if (c == '"')
					{
						inQuotes = false;
					}
					else if (c == '\n')
					{
						// Unterminated quote on line; recover cleanly on next line.
						inQuotes = false;
					}
				}
				else
				{
					if (c == '"')
					{
						inQuotes = true;
						out.push_back(c);
					}
					else if (c == ';')
					{
						while (i < text.size() && text[i] != '\n')
							++i;
						if (i < text.size() && text[i] == '\n')
							out.push_back('\n');
					}
					else
					{
						out.push_back(c);
					}
				}
			}
			return out;
		}

		// Find the matching '}' for the '{' at `openPos`, respecting quotes and nested braces.
		// Returns std::string::npos if unmatched.
		size_t findMatchingBrace(const std::string& text, size_t openPos)
		{
			int depth = 0;
			bool inQuotes = false;
			for (size_t i = openPos; i < text.size(); ++i)
			{
				const char c = text[i];
				if (inQuotes)
				{
					if (c == '\\' && i + 1 < text.size())
						++i;
					else if (c == '"' || c == '\n')
						inQuotes = false;
					continue;
				}
				if (c == '"')
				{
					inQuotes = true;
				}
				else if (c == '{')
				{
					++depth;
				}
				else if (c == '}')
				{
					--depth;
					if (depth == 0)
						return i;
				}
			}
			return std::string::npos;
		}

		// Parse an integer token (returns false if not a valid integer).
		bool parseIntStrict(const std::string& s, int64_t& out)
		{
			if (s.empty())
				return false;
			char* endPtr = nullptr;
			const long long v = std::strtoll(s.c_str(), &endPtr, 10);
			if (endPtr == s.c_str() || *endPtr != '\0')
				return false;
			out = static_cast<int64_t>(v);
			return true;
		}

		bool parseBoolValue(const std::string& s, bool defaultVal)
		{
			const std::string low = toLowerAscii(s);
			if (low == "yes" || low == "true" || low == "1")
				return true;
			if (low == "no" || low == "false" || low == "0")
				return false;
			return defaultVal;
		}

		// Remove nested `name { ... }` sub-blocks (e.g., `comment { ... }`) inside a gradient block body.
		std::string stripNestedBlocks(const std::string& body)
		{
			std::string out;
			out.reserve(body.size());
			bool inQuotes = false;
			for (size_t i = 0; i < body.size(); ++i)
			{
				const char c = body[i];
				if (inQuotes)
				{
					out.push_back(c);
					if (c == '\\' && i + 1 < body.size())
						out.push_back(body[++i]);
					else if (c == '"' || c == '\n')
						inQuotes = false;
					continue;
				}
				if (c == '"')
				{
					inQuotes = true;
					out.push_back(c);
				}
				else if (c == '{')
				{
					// Also trim back a preceding identifier token like "comment" on the same line.
					size_t trimEnd = out.size();
					while (trimEnd > 0 && (out[trimEnd - 1] == ' ' || out[trimEnd - 1] == '\t'))
						--trimEnd;
					size_t wordStart = trimEnd;
					while (wordStart > 0 && (std::isalnum(static_cast<unsigned char>(out[wordStart - 1])) || out[wordStart - 1] == '_'))
						--wordStart;
					if (wordStart < trimEnd)
					{
						const std::string word = toLowerAscii(out.substr(wordStart, trimEnd - wordStart));
						if (word == "comment")
							out.resize(wordStart);
					}
					const size_t closePos = findMatchingBrace(body, i);
					if (closePos == std::string::npos)
						break;
					out.push_back('\n');
					i = closePos;
				}
				else
				{
					out.push_back(c);
				}
			}
			return out;
		}

		// Check if `pos` begins an identifier followed by optional whitespace and `=` or `:`.
		bool looksLikeKeyToken(const std::string& s, size_t pos)
		{
			if (pos >= s.size() || !std::isalpha(static_cast<unsigned char>(s[pos])))
				return false;
			size_t i = pos;
			while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'))
				++i;
			while (i < s.size() && (s[i] == ' ' || s[i] == '\t'))
				++i;
			return i < s.size() && (s[i] == '=' || s[i] == ':');
		}

		// Evaluate piecewise-linear cyclic RGB curve at location `x` in [0, 400).
		color evalLinearRgbCyclic(const std::vector<RawColorNode>& sortedNodes, float x)
		{
			if (sortedNodes.empty())
				return color(0.f, 0.f, 0.f, 1.f);
			if (sortedNodes.size() == 1)
				return sortedNodes[0].col;

			const int n = static_cast<int>(sortedNodes.size());
			// Find first node with location > x
			auto it = std::upper_bound(sortedNodes.begin(), sortedNodes.end(), x,
				[](float val, const RawColorNode& node) { return val < static_cast<float>(node.wrappedIndex); });
			const int nextIdx = static_cast<int>(it - sortedNodes.begin());
			const int i1 = nextIdx % n;
			const int i0 = (nextIdx - 1 + n) % n;

			float x0 = static_cast<float>(sortedNodes[i0].wrappedIndex);
			float x1 = static_cast<float>(sortedNodes[i1].wrappedIndex);
			float qx = x;
			if (nextIdx == 0)
			{
				x0 -= static_cast<float>(kUgrLength);
			}
			else if (nextIdx == n)
			{
				x1 += static_cast<float>(kUgrLength);
			}

			const float span = x1 - x0;
			if (span <= 1e-5f)
				return sortedNodes[i0].col;
			const float t = std::clamp((qx - x0) / span, 0.f, 1.f);
			const color& c0 = sortedNodes[i0].col;
			const color& c1 = sortedNodes[i1].col;
			return color(
				c0.r + t * (c1.r - c0.r),
				c0.g + t * (c1.g - c0.g),
				c0.b + t * (c1.b - c0.b),
				1.f);
		}

		// Evaluate piecewise-linear cyclic opacity curve at location `x` in [0, 400).
		float evalLinearAlphaCyclic(const std::vector<RawOpacityNode>& sortedNodes, float x)
		{
			if (sortedNodes.empty())
				return 1.f;
			if (sortedNodes.size() == 1)
				return static_cast<float>(sortedNodes[0].opacityByte) * inv255;

			const int n = static_cast<int>(sortedNodes.size());
			auto it = std::upper_bound(sortedNodes.begin(), sortedNodes.end(), x,
				[](float val, const RawOpacityNode& node) { return val < static_cast<float>(node.wrappedIndex); });
			const int nextIdx = static_cast<int>(it - sortedNodes.begin());
			const int i1 = nextIdx % n;
			const int i0 = (nextIdx - 1 + n) % n;

			float x0 = static_cast<float>(sortedNodes[i0].wrappedIndex);
			float x1 = static_cast<float>(sortedNodes[i1].wrappedIndex);
			if (nextIdx == 0)
				x0 -= static_cast<float>(kUgrLength);
			else if (nextIdx == n)
				x1 += static_cast<float>(kUgrLength);

			const float span = x1 - x0;
			const float a0 = static_cast<float>(sortedNodes[i0].opacityByte) * inv255;
			const float a1 = static_cast<float>(sortedNodes[i1].opacityByte) * inv255;
			if (span <= 1e-5f)
				return a0;
			const float t = std::clamp((x - x0) / span, 0.f, 1.f);
			return a0 + t * (a1 - a0);
		}

		// Remove redundant closing node at rawIndex == 400 when rawIndex == 0 has the exact same color
		// and all raw indices are in [0, 400] (common in third-party non-cyclic exporters).
		void dropRedundantClosingColorNode(std::vector<RawColorNode>& nodes)
		{
			if (nodes.size() < 2)
				return;
			bool hasZero = false;
			bool has400 = false;
			bool hasOutOf0To400 = false;
			for (const auto& nd : nodes)
			{
				if (nd.rawIndex == 0) hasZero = true;
				else if (nd.rawIndex == kUgrLength) has400 = true;
				else if (nd.rawIndex < 0 || nd.rawIndex > kUgrLength) hasOutOf0To400 = true;
			}
			if (!hasZero || !has400 || hasOutOf0To400)
				return;

			// Find first node at rawIndex 0 and last node at rawIndex 400.
			const RawColorNode* zeroNode = nullptr;
			for (const auto& nd : nodes)
			{
				if (nd.rawIndex == 0) { zeroNode = &nd; break; }
			}
			if (!zeroNode)
				return;

			nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](const RawColorNode& nd) {
				return nd.rawIndex == kUgrLength && nd.col == zeroNode->col;
			}), nodes.end());
		}

		void dropRedundantClosingOpacityNode(std::vector<RawOpacityNode>& nodes)
		{
			if (nodes.size() < 2)
				return;
			bool hasZero = false;
			bool has400 = false;
			bool hasOutOf0To400 = false;
			for (const auto& nd : nodes)
			{
				if (nd.rawIndex == 0) hasZero = true;
				else if (nd.rawIndex == kUgrLength) has400 = true;
				else if (nd.rawIndex < 0 || nd.rawIndex > kUgrLength) hasOutOf0To400 = true;
			}
			if (!hasZero || !has400 || hasOutOf0To400)
				return;

			const RawOpacityNode* zeroNode = nullptr;
			for (const auto& nd : nodes)
			{
				if (nd.rawIndex == 0) { zeroNode = &nd; break; }
			}
			if (!zeroNode)
				return;

			nodes.erase(std::remove_if(nodes.begin(), nodes.end(), [&](const RawOpacityNode& nd) {
				return nd.rawIndex == kUgrLength && nd.opacityByte == zeroNode->opacityByte;
			}), nodes.end());
		}

		bool parseGradientBlockBody(const std::string& identifier,
			const std::string& rawBody,
			UgrGradientEntry& outEntry,
			std::string& warningOut)
		{
			const std::string body = stripNestedBlocks(rawBody);

			enum class Section { None, Gradient, Opacity, Other };
			Section section = Section::None;

			std::string title;
			bool gradSmooth = true;
			bool opacitySmooth = true;
			int rotation = 0;

			std::vector<RawColorNode> colorNodes;
			std::vector<RawOpacityNode> opacityNodes;

			bool hasPendingColorIndex = false;
			int pendingColorIndex = 0;
			bool hasPendingOpacityIndex = false;
			int pendingOpacityIndex = 0;

			const size_t len = body.size();
			size_t i = 0;

			auto skipWsAndCommas = [&]() {
				while (i < len)
				{
					const char c = body[i];
					if (std::isspace(static_cast<unsigned char>(c)) || c == ',')
						++i;
					else
						break;
				}
			};

			auto readQuotedString = [&]() -> std::string {
				std::string val;
				if (i >= len || body[i] != '"')
					return val;
				++i; // skip opening '"'
				while (i < len)
				{
					const char c = body[i++];
					if (c == '\\' && i < len)
					{
						const char next = body[i++];
						if (next == '"' || next == '\\')
							val.push_back(next);
						else
						{
							val.push_back('\\');
							val.push_back(next);
						}
					}
					else if (c == '"' || c == '\n')
					{
						break;
					}
					else
					{
						val.push_back(c);
					}
				}
				return val;
			};

			auto readSimpleToken = [&]() -> std::string {
				size_t start = i;
				while (i < len)
				{
					const char c = body[i];
					if (std::isspace(static_cast<unsigned char>(c)) || c == ',' || c == '=' || c == ':')
						break;
					++i;
				}
				return body.substr(start, i - start);
			};

			while (i < len)
			{
				skipWsAndCommas();
				if (i >= len)
					break;

				// Read identifier/key token.
				const size_t tokStart = i;
				while (i < len && (std::isalnum(static_cast<unsigned char>(body[i])) || body[i] == '_'))
					++i;
				if (i == tokStart)
				{
					// Skip unexpected punctuation/characters gracefully.
					if (body[i] == '"')
						(void)readQuotedString();
					else
						++i;
					continue;
				}

				const std::string key = toLowerAscii(body.substr(tokStart, i - tokStart));

				// Skip horizontal spaces before ':' or '='.
				while (i < len && (body[i] == ' ' || body[i] == '\t'))
					++i;

				if (i < len && body[i] == ':')
				{
					++i; // consume ':'
					if (key == "gradient")
						section = Section::Gradient;
					else if (key == "opacity")
						section = Section::Opacity;
					else
						section = Section::Other;
					hasPendingColorIndex = false;
					hasPendingOpacityIndex = false;
					continue;
				}

				if (i < len && body[i] == '=')
				{
					++i; // consume '='
					while (i < len && (body[i] == ' ' || body[i] == '\t'))
						++i;

					std::string value;
					if (i < len && body[i] == '"')
					{
						value = readQuotedString();
					}
					else if (section == Section::Gradient && key == "title")
					{
						// Unquoted title fallback (e.g. "title=Unnamed Gradient smooth=yes,").
						const size_t valStart = i;
						while (i < len && body[i] != '\n' && body[i] != ',')
						{
							if (std::isspace(static_cast<unsigned char>(body[i])))
							{
								size_t peek = i;
								while (peek < len && (body[peek] == ' ' || body[peek] == '\t'))
									++peek;
								if (looksLikeKeyToken(body, peek))
									break;
							}
							++i;
						}
						value = trimWhitespace(body.substr(valStart, i - valStart));
					}
					else
					{
						value = readSimpleToken();
					}

					if (section == Section::Gradient)
					{
						if (key == "title")
						{
							title = value;
						}
						else if (key == "smooth")
						{
							gradSmooth = parseBoolValue(value, true);
						}
						else if (key == "rotation")
						{
							int64_t rotVal = 0;
							if (parseIntStrict(value, rotVal))
								rotation = static_cast<int>(rotVal);
						}
						else if (key == "index")
						{
							int64_t idxVal = 0;
							if (parseIntStrict(value, idxVal))
							{
								pendingColorIndex = static_cast<int>(idxVal);
								hasPendingColorIndex = true;
							}
						}
						else if (key == "color")
						{
							int64_t colVal = 0;
							if (hasPendingColorIndex && parseIntStrict(value, colVal))
							{
								const uint32_t ufInt = (colVal < 0) ? 0u : static_cast<uint32_t>(colVal & 0x00FFFFFFLL);
								colorNodes.push_back(RawColorNode{
									pendingColorIndex,
									wrapUgrIndex(pendingColorIndex),
									ugrIntToColor(ufInt, 1.f)
								});
								hasPendingColorIndex = false;
							}
						}
					}
					else if (section == Section::Opacity)
					{
						if (key == "smooth")
						{
							opacitySmooth = parseBoolValue(value, true);
						}
						else if (key == "index")
						{
							int64_t idxVal = 0;
							if (parseIntStrict(value, idxVal))
							{
								pendingOpacityIndex = static_cast<int>(idxVal);
								hasPendingOpacityIndex = true;
							}
						}
						else if (key == "opacity")
						{
							int64_t opVal = 0;
							if (hasPendingOpacityIndex && parseIntStrict(value, opVal))
							{
								const int clamped = static_cast<int>(std::clamp<int64_t>(opVal, 0, 255));
								opacityNodes.push_back(RawOpacityNode{
									pendingOpacityIndex,
									wrapUgrIndex(pendingOpacityIndex),
									clamped
								});
								hasPendingOpacityIndex = false;
							}
						}
					}
				}
			}

			if (colorNodes.empty())
			{
				warningOut = "Skipped entry '" + (identifier.empty() ? std::string("<unnamed>") : identifier) + "' (no gradient color nodes).";
				return false;
			}

			dropRedundantClosingColorNode(colorNodes);
			dropRedundantClosingOpacityNode(opacityNodes);

			std::stable_sort(colorNodes.begin(), colorNodes.end(),
				[](const RawColorNode& a, const RawColorNode& b) { return a.wrappedIndex < b.wrappedIndex; });
			std::stable_sort(opacityNodes.begin(), opacityNodes.end(),
				[](const RawOpacityNode& a, const RawOpacityNode& b) { return a.wrappedIndex < b.wrappedIndex; });

			std::vector<color> finalColors;
			std::vector<int> finalLocs;
			bool hasNonOpaque = false;

			auto sameLocationsOneToOne = [&]() -> bool {
				if (opacityNodes.size() != colorNodes.size())
					return false;
				for (size_t k = 0; k < colorNodes.size(); ++k)
				{
					if (opacityNodes[k].wrappedIndex != colorNodes[k].wrappedIndex)
						return false;
				}
				return true;
			};

			if (opacityNodes.empty())
			{
				finalColors.reserve(colorNodes.size());
				finalLocs.reserve(colorNodes.size());
				for (const auto& cn : colorNodes)
				{
					finalColors.push_back(cn.col);
					finalLocs.push_back(cn.wrappedIndex);
				}
			}
			else if (opacityNodes.size() == 1)
			{
				const float alpha = static_cast<float>(opacityNodes[0].opacityByte) * inv255;
				hasNonOpaque = (opacityNodes[0].opacityByte < 255);
				finalColors.reserve(colorNodes.size());
				finalLocs.reserve(colorNodes.size());
				for (const auto& cn : colorNodes)
				{
					color c = cn.col;
					c.a = alpha;
					finalColors.push_back(c);
					finalLocs.push_back(cn.wrappedIndex);
				}
			}
			else if (sameLocationsOneToOne())
			{
				finalColors.reserve(colorNodes.size());
				finalLocs.reserve(colorNodes.size());
				for (size_t k = 0; k < colorNodes.size(); ++k)
				{
					color c = colorNodes[k].col;
					c.a = static_cast<float>(opacityNodes[k].opacityByte) * inv255;
					if (opacityNodes[k].opacityByte < 255)
						hasNonOpaque = true;
					finalColors.push_back(c);
					finalLocs.push_back(colorNodes[k].wrappedIndex);
				}
			}
			else
			{
				// General merge: keep all color nodes and insert any opacity nodes whose
				// locations do not exist in the color node list.
				std::vector<color> tmpColorCols;
				std::vector<int> tmpColorLocs;
				tmpColorCols.reserve(colorNodes.size());
				tmpColorLocs.reserve(colorNodes.size());
				for (const auto& cn : colorNodes)
				{
					tmpColorCols.push_back(cn.col);
					tmpColorLocs.push_back(cn.wrappedIndex);
				}
				const Gradient rgbGrad(kUgrLength, tmpColorCols, tmpColorLocs);

				std::vector<color> tmpOpCols;
				std::vector<int> tmpOpLocs;
				tmpOpCols.reserve(opacityNodes.size());
				tmpOpLocs.reserve(opacityNodes.size());
				for (const auto& on : opacityNodes)
				{
					const float a = static_cast<float>(on.opacityByte) * inv255;
					if (on.opacityByte < 255)
						hasNonOpaque = true;
					tmpOpCols.push_back(color(a, a, a, a));
					tmpOpLocs.push_back(on.wrappedIndex);
				}
				const Gradient opGrad(kUgrLength, tmpOpCols, tmpOpLocs);

				auto evalRgbAt = [&](int loc) -> color {
					if (gradSmooth)
						return rgbGrad.get_color_cubic_at(static_cast<float>(loc), false);
					return evalLinearRgbCyclic(colorNodes, static_cast<float>(loc));
				};

				auto evalAlphaAt = [&](int loc) -> float {
					if (opacitySmooth)
						return std::clamp(opGrad.get_color_cubic_at(static_cast<float>(loc), false).a, 0.f, 1.f);
					return std::clamp(evalLinearAlphaCyclic(opacityNodes, static_cast<float>(loc)), 0.f, 1.f);
				};

				// Merge by walking unique locations in sorted order.
				struct MergedNode
				{
					int loc = 0;
					color col;
				};
				std::vector<MergedNode> merged;
				merged.reserve(colorNodes.size() + opacityNodes.size());

				size_t ci = 0;
				size_t oi = 0;
				while (ci < colorNodes.size() || oi < opacityNodes.size())
				{
					const int nextCLoc = (ci < colorNodes.size()) ? colorNodes[ci].wrappedIndex : (kUgrLength + 1);
					const int nextOLoc = (oi < opacityNodes.size()) ? opacityNodes[oi].wrappedIndex : (kUgrLength + 1);
					const int loc = std::min(nextCLoc, nextOLoc);

					const size_t cStart = ci;
					while (ci < colorNodes.size() && colorNodes[ci].wrappedIndex == loc)
						++ci;
					const size_t cCount = ci - cStart;

					const size_t oStart = oi;
					while (oi < opacityNodes.size() && opacityNodes[oi].wrappedIndex == loc)
						++oi;
					const size_t oCount = oi - oStart;

					if (cCount > 0 && oCount == 0)
					{
						const float a = evalAlphaAt(loc);
						for (size_t k = 0; k < cCount; ++k)
						{
							color c = colorNodes[cStart + k].col;
							c.a = a;
							merged.push_back({ loc, c });
						}
					}
					else if (cCount == 0 && oCount > 0)
					{
						const color rgb = evalRgbAt(loc);
						for (size_t k = 0; k < oCount; ++k)
						{
							color c = rgb;
							c.a = static_cast<float>(opacityNodes[oStart + k].opacityByte) * inv255;
							merged.push_back({ loc, c });
						}
					}
					else
					{
						// Both present at `loc` (possibly multiple coincident nodes on either side).
						const size_t count = std::max(cCount, oCount);
						for (size_t k = 0; k < count; ++k)
						{
							const size_t ck = std::min(k, cCount - 1);
							const size_t ok = std::min(k, oCount - 1);
							color c = colorNodes[cStart + ck].col;
							c.a = static_cast<float>(opacityNodes[oStart + ok].opacityByte) * inv255;
							merged.push_back({ loc, c });
						}
					}
				}

				finalColors.reserve(merged.size());
				finalLocs.reserve(merged.size());
				for (const auto& m : merged)
				{
					finalColors.push_back(m.col);
					finalLocs.push_back(m.loc);
				}
			}

			Gradient g(kUgrLength, std::move(finalColors), std::move(finalLocs));
			if (rotation != 0)
				g.setShift(Gradient::wrapShift(static_cast<float>(rotation) / static_cast<float>(kUgrLength)));

			outEntry.identifier = identifier;
			outEntry.title = title;
			outEntry.smooth = gradSmooth;
			outEntry.hasOpacity = hasNonOpaque;
			g.name = outEntry.displayName();
			outEntry.gradient = std::move(g);
			return true;
		}

		std::string escapeUgrTitle(const std::string& rawTitle)
		{
			std::string out;
			out.reserve(rawTitle.size());
			for (char c : rawTitle)
			{
				if (c == '\r' || c == '\n')
					out.push_back(' ');
				else if (c == '\\' || c == '"')
				{
					out.push_back('\\');
					out.push_back(c);
				}
				else
				{
					out.push_back(c);
				}
			}
			return out;
		}

		// Wrap space-separated tokens onto indented lines of at most `maxCols` columns.
		void appendWrappedTokens(std::string& out, const std::vector<std::string>& tokens, size_t maxCols = 76)
		{
			std::string line = " ";
			bool firstOnLine = true;
			for (const std::string& tok : tokens)
			{
				if (!firstOnLine && line.size() + 1 + tok.size() > maxCols)
				{
					out += line;
					out += '\n';
					line = "  " + tok;
				}
				else
				{
					if (firstOnLine)
						line = "  " + tok;
					else
					{
						line += ' ';
						line += tok;
					}
				}
				firstOnLine = false;
			}
			if (!firstOnLine)
			{
				out += line;
				out += '\n';
			}
		}

		struct ExportNode
		{
			int loc = 0;
			color col;
		};

		std::vector<ExportNode> buildExportNodes(const Gradient& grad)
		{
			std::vector<ExportNode> nodes;
			if (grad.nodeCount <= 0 || grad.nodeLocations.empty() || grad.nodeColors.empty())
			{
				nodes.push_back({ 0, color(0.f, 0.f, 0.f, 1.f) });
				return nodes;
			}

			const int n = std::min({ grad.nodeCount,
				static_cast<int>(grad.nodeLocations.size()),
				static_cast<int>(grad.nodeColors.size()) });
			const int srcLen = std::max(1, grad.length);
			const int shiftSteps = static_cast<int>(
				std::lround(static_cast<double>(Gradient::wrapShift(grad.shift)) * static_cast<double>(kUgrLength)));

			nodes.reserve(static_cast<size_t>(n));
			for (int i = 0; i < n; ++i)
			{
				int loc = grad.nodeLocations[i];
				if (srcLen != kUgrLength)
				{
					loc = static_cast<int>(std::lround(
						static_cast<double>(loc) * static_cast<double>(kUgrLength) / static_cast<double>(srcLen)));
					loc = std::clamp(loc, 0, kUgrLength - 1);
				}
				if (shiftSteps != 0)
					loc = wrapUgrIndex(loc + shiftSteps);
				else
					loc = std::clamp(loc, 0, kUgrLength - 1);
				nodes.push_back({ loc, grad.nodeColors[i] });
			}

			// Preserve relative order of coincident nodes (sharp cuts) while sorting ascending.
			std::stable_sort(nodes.begin(), nodes.end(),
				[](const ExportNode& a, const ExportNode& b) { return a.loc < b.loc; });
			return nodes;
		}
	}

	uint32_t colorToUgrInt(const color& c)
	{
		const uint32_t ir = static_cast<uint32_t>(std::lround(std::clamp(c.r, 0.f, 1.f) * 255.f));
		const uint32_t ig = static_cast<uint32_t>(std::lround(std::clamp(c.g, 0.f, 1.f) * 255.f));
		const uint32_t ib = static_cast<uint32_t>(std::lround(std::clamp(c.b, 0.f, 1.f) * 255.f));
		return (ib << 16) | (ig << 8) | ir;
	}

	color ugrIntToColor(uint32_t ufInt, float alpha)
	{
		const uint32_t ir = ufInt & 0xFFu;
		const uint32_t ig = (ufInt >> 8) & 0xFFu;
		const uint32_t ib = (ufInt >> 16) & 0xFFu;
		return color(
			static_cast<float>(ir) * inv255,
			static_cast<float>(ig) * inv255,
			static_cast<float>(ib) * inv255,
			std::clamp(alpha, 0.f, 1.f));
	}

	int wrapUgrIndex(int index)
	{
		int r = index % kUgrLength;
		if (r < 0)
			r += kUgrLength;
		return r;
	}

	std::string sanitizeUgrIdentifier(const std::string& name)
	{
		std::string out;
		out.reserve(name.size());
		for (unsigned char c : name)
		{
			if (c < 32 || c == '{' || c == '}' || c == ';')
				continue;
			out.push_back(static_cast<char>(c));
		}
		out = trimWhitespace(out);
		if (out.empty())
			return "Unnamed_Gradient";
		return out;
	}

	UgrParseResult parseUgrText(const std::string& rawText)
	{
		UgrParseResult result;
		const std::string text = stripLineComments(preprocessText(rawText));

		bool foundAnyBlock = false;
		size_t pos = 0;
		const size_t len = text.size();

		while (pos < len)
		{
			// Find the next top-level '{' outside quotes.
			bool inQuotes = false;
			size_t bracePos = std::string::npos;
			for (size_t i = pos; i < len; ++i)
			{
				const char c = text[i];
				if (inQuotes)
				{
					if (c == '\\' && i + 1 < len)
						++i;
					else if (c == '"' || c == '\n')
						inQuotes = false;
					continue;
				}
				if (c == '"')
					inQuotes = true;
				else if (c == '{')
				{
					bracePos = i;
					break;
				}
			}

			if (bracePos == std::string::npos)
				break;

			foundAnyBlock = true;
			const size_t closePos = findMatchingBrace(text, bracePos);
			if (closePos == std::string::npos)
			{
				result.warnings.push_back("Encountered an unclosed '{' block near end of file.");
				break;
			}

			// Extract the entry header name from the last non-empty line before '{'.
			std::string headerChunk = text.substr(pos, bracePos - pos);
			std::string identifier;
			{
				size_t end = headerChunk.size();
				while (end > 0 && std::isspace(static_cast<unsigned char>(headerChunk[end - 1])))
					--end;
				size_t lineStart = end;
				while (lineStart > 0 && headerChunk[lineStart - 1] != '\n')
					--lineStart;
				identifier = trimWhitespace(headerChunk.substr(lineStart, end - lineStart));
				// Strip surrounding quotes if header itself was quoted.
				if (identifier.size() >= 2 && identifier.front() == '"' && identifier.back() == '"')
					identifier = identifier.substr(1, identifier.size() - 2);
			}

			const std::string lowerId = toLowerAscii(identifier);
			if (lowerId != "comment")
			{
				const std::string body = text.substr(bracePos + 1, closePos - bracePos - 1);
				UgrGradientEntry entry;
				std::string warning;
				if (parseGradientBlockBody(identifier, body, entry, warning))
				{
					result.entries.push_back(std::move(entry));
				}
				else if (!warning.empty())
				{
					result.warnings.push_back(std::move(warning));
				}
			}

			pos = closePos + 1;
		}

		// Fallback: if no `{ ... }` block existed at all, check if the file is a bare `gradient:` snippet.
		if (!foundAnyBlock && result.entries.empty())
		{
			const std::string lower = toLowerAscii(text);
			if (lower.find("gradient:") != std::string::npos)
			{
				UgrGradientEntry entry;
				std::string warning;
				if (parseGradientBlockBody("Unnamed Gradient", text, entry, warning))
					result.entries.push_back(std::move(entry));
			}
		}

		if (result.entries.empty())
		{
			result.error = "No valid Ultra Fractal gradients were found in the file.";
		}
		return result;
	}

	UgrParseResult loadUgrFile(const std::string& path)
	{
		UgrParseResult result;
		std::ifstream inFile(path, std::ios::binary);
		if (!inFile)
		{
			result.error = "Could not open file: " + path;
			return result;
		}
		std::ostringstream ss;
		ss << inFile.rdbuf();
		if (!inFile && !inFile.eof())
		{
			result.error = "Could not read file: " + path;
			return result;
		}
		return parseUgrText(ss.str());
	}

	std::string formatUgrEntry(const Gradient& grad,
		const std::string& titleOverride,
		const std::string& identifierOverride)
	{
		const std::string rawTitle = !titleOverride.empty()
			? titleOverride
			: (!grad.name.empty() ? grad.name : std::string("Unnamed Gradient"));
		const std::string identifier = sanitizeUgrIdentifier(
			!identifierOverride.empty() ? identifierOverride : rawTitle);
		const std::string escapedTitle = escapeUgrTitle(rawTitle);

		const std::vector<ExportNode> nodes = buildExportNodes(grad);

		std::string out;
		out.reserve(256 + nodes.size() * 32);
		out += identifier + " {\n";
		out += "gradient:\n";

		std::vector<std::string> gradTokens;
		gradTokens.reserve(2 + nodes.size() * 2);
		gradTokens.push_back("title=\"" + escapedTitle + "\"");
		gradTokens.push_back("smooth=yes");
		for (const ExportNode& nd : nodes)
		{
			gradTokens.push_back("index=" + std::to_string(nd.loc));
			gradTokens.push_back("color=" + std::to_string(colorToUgrInt(nd.col)));
		}
		appendWrappedTokens(out, gradTokens);

		out += "opacity:\n";
		bool hasAlpha = false;
		for (const ExportNode& nd : nodes)
		{
			if (static_cast<int>(std::lround(std::clamp(nd.col.a, 0.f, 1.f) * 255.f)) < 255)
			{
				hasAlpha = true;
				break;
			}
		}

		if (!hasAlpha)
		{
			out += "  smooth=no index=0 opacity=255\n";
		}
		else
		{
			std::vector<std::string> opTokens;
			opTokens.reserve(1 + nodes.size() * 2);
			opTokens.push_back("smooth=yes");
			for (const ExportNode& nd : nodes)
			{
				const int opByte = static_cast<int>(std::lround(std::clamp(nd.col.a, 0.f, 1.f) * 255.f));
				opTokens.push_back("index=" + std::to_string(nd.loc));
				opTokens.push_back("opacity=" + std::to_string(opByte));
			}
			appendWrappedTokens(out, opTokens);
		}

		out += "}\n";
		return out;
	}

	std::string formatUgrFile(const std::vector<Gradient>& gradients)
	{
		std::string out;
		std::unordered_set<std::string> usedIds;
		for (size_t i = 0; i < gradients.size(); ++i)
		{
			const std::string baseId = sanitizeUgrIdentifier(gradients[i].name);
			std::string uniqueId = baseId;
			int suffix = 2;
			while (usedIds.count(toLowerAscii(uniqueId)) > 0)
				uniqueId = baseId + "_" + std::to_string(suffix++);
			usedIds.insert(toLowerAscii(uniqueId));

			if (i > 0)
				out += '\n';
			out += formatUgrEntry(gradients[i], "", uniqueId);
		}
		return out;
	}

	bool saveUgrFile(const std::string& path,
		const Gradient& grad,
		const std::string& titleOverride,
		std::string* errorOut)
	{
		std::ofstream outFile(path, std::ios::binary | std::ios::trunc);
		if (!outFile)
		{
			if (errorOut)
				*errorOut = "Could not open file for writing: " + path;
			return false;
		}
		const std::string content = formatUgrEntry(grad, titleOverride);
		outFile.write(content.data(), static_cast<std::streamsize>(content.size()));
		outFile.flush();
		if (!outFile)
		{
			if (errorOut)
				*errorOut = "Could not write to file: " + path;
			return false;
		}
		return true;
	}

	bool appendUgrFile(const std::string& path,
		const Gradient& grad,
		const std::string& titleOverride,
		std::string* errorOut)
	{
		std::string existing;
		{
			std::ifstream inFile(path, std::ios::binary);
			if (inFile)
			{
				std::ostringstream ss;
				ss << inFile.rdbuf();
				existing = ss.str();
			}
		}

		// Collect existing block identifiers so appended entries don't collide in Ultra Fractal.
		std::unordered_set<std::string> existingIds;
		if (!existing.empty())
		{
			const UgrParseResult parsed = parseUgrText(existing);
			for (const auto& entry : parsed.entries)
			{
				if (!entry.identifier.empty())
					existingIds.insert(toLowerAscii(entry.identifier));
			}
		}

		const std::string rawTitle = !titleOverride.empty()
			? titleOverride
			: (!grad.name.empty() ? grad.name : std::string("Unnamed Gradient"));
		const std::string baseId = sanitizeUgrIdentifier(rawTitle);
		std::string uniqueId = baseId;
		int suffix = 2;
		while (existingIds.count(toLowerAscii(uniqueId)) > 0)
			uniqueId = baseId + "_" + std::to_string(suffix++);

		const std::string entryText = formatUgrEntry(grad, rawTitle, uniqueId);

		std::ofstream outFile(path, std::ios::binary | std::ios::app);
		if (!outFile)
		{
			if (errorOut)
				*errorOut = "Could not open file for appending: " + path;
			return false;
		}

		if (!existing.empty())
		{
			if (existing.back() != '\n')
				outFile << "\n\n";
			else if (existing.size() >= 2 && existing[existing.size() - 2] != '\n')
				outFile << "\n";
		}

		outFile.write(entryText.data(), static_cast<std::streamsize>(entryText.size()));
		outFile.flush();
		if (!outFile)
		{
			if (errorOut)
				*errorOut = "Could not append to file: " + path;
			return false;
		}
		return true;
	}
}
