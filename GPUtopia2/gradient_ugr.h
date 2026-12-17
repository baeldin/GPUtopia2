#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "color.h"
#include "gradient.h"

namespace ugr
{
	// Ultra Fractal gradient files always use a 400-step cyclic index range [0, 399].
	constexpr int kUgrLength = 400;

	struct UgrGradientEntry
	{
		std::string identifier;  // Block header name before '{'
		std::string title;       // title="..." inside gradient: (empty if omitted)
		Gradient gradient;       // Parsed gradient (length = 400, nodes sorted, fill() called)
		bool smooth = true;      // smooth=yes/no from gradient:
		bool hasOpacity = false; // True when any node has alpha < 1.0

		std::string displayName() const
		{
			if (!title.empty())
				return title;
			if (!identifier.empty())
				return identifier;
			return "Unnamed Gradient";
		}
	};

	struct UgrParseResult
	{
		std::vector<UgrGradientEntry> entries;
		std::vector<std::string> warnings;
		std::string error;

		bool ok() const { return error.empty() && !entries.empty(); }
	};

	// Rounded 24-bit Ultra Fractal BGR integer encoding (R + 256*G + 65536*B).
	uint32_t colorToUgrInt(const color& c);
	color ugrIntToColor(uint32_t ufInt, float alpha = 1.f);

	// Wrap an arbitrary UF index (including negative or >= 400) into [0, 399].
	int wrapUgrIndex(int index);

	// Sanitize a gradient name for use as a UF block identifier before '{'.
	std::string sanitizeUgrIdentifier(const std::string& name);

	// Parse one or more Ultra Fractal gradient definitions from text.
	UgrParseResult parseUgrText(const std::string& text);

	// Read and parse a .ugr file from disk.
	UgrParseResult loadUgrFile(const std::string& path);

	// Format a single gradient in canonical Ultra Fractal .ugr syntax.
	// If `identifierOverride` is non-empty it is used as the block header name;
	// otherwise it is derived from `titleOverride` (or `grad.name`).
	std::string formatUgrEntry(const Gradient& grad,
		const std::string& titleOverride = "",
		const std::string& identifierOverride = "");

	// Format multiple gradients into a single .ugr document.
	std::string formatUgrFile(const std::vector<Gradient>& gradients);

	// Write a single gradient to a .ugr file (overwriting any existing file).
	bool saveUgrFile(const std::string& path,
		const Gradient& grad,
		const std::string& titleOverride = "",
		std::string* errorOut = nullptr);

	// Append a gradient entry to an existing (or new) .ugr file, disambiguating
	// the block identifier if an entry with the same identifier already exists.
	bool appendUgrFile(const std::string& path,
		const Gradient& grad,
		const std::string& titleOverride = "",
		std::string* errorOut = nullptr);
}
