// Golden tests for the CL fragment parser (clFractal::makeCLCode).
//
// For every fractal formula and coloring algorithm in clFragments/ (dump/
// folders excluded) plus a few variants, this generates the OpenCL kernel
// source and the parameter list, and compares them with the files in the
// golden directory. The goldens record what the parser does today, bugs
// included: a difference means the parser's output changed, and whether that
// is a fix or a regression is for the reader of the diff to decide.
//
//   fragment_golden_test <golden dir> [--update] [--actual-dir <dir>]
//
// Must run in the directory that contains clFragments/ (GPUtopia2/ in the
// source tree); the extra fragments in ../tests/fragments/ are found from there. --update rewrites the goldens from the current parser.
// --actual-dir writes the output of every failing case there, for diffing.
// No OpenCL device is needed: nothing is compiled.
#include <algorithm>
#include <cctype>
#include <exception>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "cl_fractal.h"

namespace fs = std::filesystem;

namespace
{
	struct Case
	{
		std::string name;
		std::string fractal;
		std::string inside;
		std::string outside;
		bool useDouble = false;
		int mode = 0;
		std::vector<std::string> mappings;
	};

	// Fragment files in a folder, sorted, without subfolders such as dump/.
	std::vector<std::string> fragmentsIn(const std::string& folder)
	{
		std::vector<std::string> files;
		for (const auto& entry : fs::directory_iterator(folder))
			if (entry.is_regular_file() && entry.path().extension() == ".cl")
				files.push_back(folder + "/" + entry.path().filename().string());
		std::sort(files.begin(), files.end());
		return files;
	}

	// A file name made from a fragment name: "Val's Manowar" -> "Val_s_Manowar"
	std::string caseName(const std::string& prefix, const std::string& fragment)
	{
		std::string stem = fs::path(fragment).stem().string();
		for (char& c : stem)
			if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.'))
				c = '_';
		return prefix + "_" + stem;
	}

	std::vector<Case> allCases()
	{
		const clFractal defaults;
		std::vector<Case> cases;
		auto add = [&](const std::string& name, const std::string& fractal,
			const std::string& inside, const std::string& outside, bool useDouble = false, int mode = 0,
			std::vector<std::string> mappings = {}) {
			cases.push_back({ name, fractal, inside, outside, useDouble, mode, std::move(mappings) });
		};
		for (const auto& f : fragmentsIn("clFragments/fractalFormulas"))
			add(caseName("formula", f), f, defaults.insideColoringCLFragmentFile, defaults.outsideColoringCLFragmentFile);
		// Inside and outside colorings get different name prefixes (ci/co), so
		// each coloring algorithm is tested in both places.
		for (const auto& c : fragmentsIn("clFragments/coloringAlgorithms"))
		{
			add(caseName("outside", c), defaults.fractalCLFragmentFile, defaults.insideColoringCLFragmentFile, c);
			add(caseName("inside", c), defaults.fractalCLFragmentFile, c, defaults.outsideColoringCLFragmentFile);
		}
		const std::string f = defaults.fractalCLFragmentFile, i = defaults.insideColoringCLFragmentFile,
			o = defaults.outsideColoringCLFragmentFile;
		if (fs::exists("clFragments/mappings"))
			for (const auto& m : fragmentsIn("clFragments/mappings"))
				add(caseName("mapping", m), f, i, o, false, 0, { m });
		add("variant_double", f, i, o, true, 0);
		add("variant_flame", f, i, o, false, 1);
		add("variant_double_flame", f, i, o, true, 2);
		add("variant_mapping_double", f, i, o, true, 0, { "clFragments/mappings/power.cl" });
		add("variant_mapping_flame", f, i, o, false, 1, { "clFragments/mappings/power.cl" });
		add("variant_mapping_chain", f, i, o, false, 0, {
			"clFragments/mappings/power.cl",
			"clFragments/mappings/mandeljulia.cl",
			"clFragments/mappings/power.cl"
		});
		add("variant_aa_diag", "clFragments/diag_AA.cl", "clFragments/diag_AA_col.cl", "clFragments/diag_AA_col.cl");
		// fragment paths from a .clf saved elsewhere: found by file name
		add("variant_moved_paths", "/no/such/folder/fractalFormulas/julia.cl",
			"C:\\GPUtopia2\\clFragments\\coloringAlgorithms\\gaussian_integer.cl", "../elsewhere/by_iteration.cl");
		// Hand-written fragments in tests/fragments/: malformed ones that must
		// give a clear error, and valid ones for cases the real fragments
		// don't cover. coloring_* files are used as the outside coloring,
		// mapping_* files as an enabled mapping.
		const std::string testFragments = "../tests/fragments";
		if (fs::exists(testFragments))
			for (const auto& t : fragmentsIn(testFragments))
			{
				const std::string stem = fs::path(t).stem().string();
				if (stem.rfind("coloring_", 0) == 0)
					add(caseName("test", t), f, i, t);
				else if (stem.rfind("mapping_", 0) == 0)
					add(caseName("test", t), f, i, o, false, 0, { t });
				else
					add(caseName("test", t), t, i, o);
			}
		return cases;
	}

	bool readFile(const fs::path& p, std::string& out);

	// The helper files makeCLCode pastes into every kernel unchanged. In the
	// goldens their text is replaced by a marker, so an edit to one of them
	// does not change every golden. If the parser inserted one incorrectly,
	// the text would not match and would show up in the diff in full.
	const char* const includedFiles[] = {
		"clFragments/anti_aliasing.cl",
		"clFragments/colors.cl",
		"clFragments/complex.cl",
	};

	std::string collapseIncludes(std::string code)
	{
		for (const char* file : includedFiles)
		{
			std::string text;
			if (!readFile(file, text) || text.empty()) continue;
			const std::string marker = std::string("<<included: ") + file + ">>";
			for (size_t at = code.find(text); at != std::string::npos; at = code.find(text, at + marker.size()))
				code.replace(at, text.size(), marker);
		}
		return code;
	}

	// Everything makeCLCode produces for one case, as text.
	std::string render(const Case& c)
	{
		clFractal cf;
		cf.fractalCLFragmentFile = c.fractal;
		cf.insideColoringCLFragmentFile = c.inside;
		cf.outsideColoringCLFragmentFile = c.outside;
		for (const std::string& m : c.mappings)
		{
			MappingSlot slot;
			slot.fragmentFile = m;
			slot.enabled = true;
			cf.mappings.push_back(std::move(slot));
		}
		cf.useDouble = c.useDouble;
		cf.mode = c.mode;
		std::string outcome;
		{
			// the parser traces every line it reads to std::cout
			std::ostringstream discard;
			std::streambuf* const saved = std::cout.rdbuf(discard.rdbuf());
			try {
				outcome = cf.makeCLCode(NEW_FILES) ? "ok" : "failed";
			}
			catch (const std::exception& e) {
				// recorded rather than fatal: the app would crash here
				outcome = std::string("threw ") + e.what();
			}
			std::cout.rdbuf(saved);
		}
		std::ostringstream out;
		out << "# case: " << c.name << "\n"
			<< "# fractal: " << c.fractal << "\n"
			<< "# inside: " << c.inside << "\n"
			<< "# outside: " << c.outside << "\n";
		for (size_t i = 0; i < c.mappings.size(); ++i)
			out << "# mapping[" << i << "]: " << c.mappings[i] << "\n";
		out << "# useDouble: " << c.useDouble << ", mode: " << c.mode << "\n"
			<< "# makeCLCode: " << outcome << "\n"
			<< "# fragment status: fractal=" << cf.status.fractalFragmentStatus
			<< " inside=" << cf.status.insideColoringFragmentStatus
			<< " outside=" << cf.status.outsideColoringFragmentStatus;
		for (size_t i = 0; i < cf.status.mappingFragmentStatuses.size(); ++i)
			out << " mapping[" << i << "]=" << cf.status.mappingFragmentStatuses[i];
		out << "\n";
		if (!cf.status.fractalFragmentMessage.empty())
			out << "# fractal message: " << cf.status.fractalFragmentMessage << "\n";
		if (!cf.status.insideColoringFragmentMessage.empty())
			out << "# inside message: " << cf.status.insideColoringFragmentMessage << "\n";
		if (!cf.status.outsideColoringFragmentMessage.empty())
			out << "# outside message: " << cf.status.outsideColoringFragmentMessage << "\n";
		for (size_t i = 0; i < cf.status.mappingFragmentMessages.size(); ++i)
			if (!cf.status.mappingFragmentMessages[i].empty())
				out << "# mapping[" << i << "] message: " << cf.status.mappingFragmentMessages[i] << "\n";
		out << "## parameters\n" << json(cf.params).dump(2) << "\n";
		if (!cf.mappings.empty())
			out << "## mappings\n" << json(cf.mappings).dump(2) << "\n";
		out << "## kernel\n" << collapseIncludes(cf.fullCLcode);
		return out.str();
	}

	bool readFile(const fs::path& p, std::string& out)
	{
		std::ifstream in(p, std::ios::binary);
		if (!in) return false;
		std::ostringstream ss;
		ss << in.rdbuf();
		out = ss.str();
		return true;
	}

	void writeFile(const fs::path& p, const std::string& text)
	{
		std::ofstream(p, std::ios::binary) << text;
	}

	// "line N: expected ... / actual ..." for the first line that differs
	std::string firstDifference(const std::string& expected, const std::string& actual)
	{
		std::istringstream e(expected), a(actual);
		std::string le, la;
		for (int line = 1; ; line++)
		{
			const bool he = static_cast<bool>(std::getline(e, le));
			const bool ha = static_cast<bool>(std::getline(a, la));
			if (!he && !ha) return "only line endings differ";
			if (!he) le = "<end of file>";
			if (!ha) la = "<end of file>";
			if (!he || !ha || le != la)
				return "line " + std::to_string(line) + "\n      golden: " + le + "\n      actual: " + la;
		}
	}
}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: %s <golden dir> [--update] [--actual-dir <dir>]\n", argv[0]);
		return 2;
	}
	const fs::path goldenDir = argv[1];
	bool update = false;
	fs::path actualDir;
	for (int i = 2; i < argc; i++)
	{
		const std::string arg = argv[i];
		if (arg == "--update") update = true;
		else if (arg == "--actual-dir" && i + 1 < argc) actualDir = argv[++i];
		else { std::fprintf(stderr, "unknown argument %s\n", arg.c_str()); return 2; }
	}
	if (!fs::exists("clFragments/full_template.cl"))
	{
		std::fprintf(stderr, "run this in the directory that contains clFragments/ (GPUtopia2/ in the source tree)\n");
		return 2;
	}

	const std::vector<Case> cases = allCases();
	std::set<std::string> expectedFiles;
	int failures = 0, written = 0;
	if (update) fs::create_directories(goldenDir);
	if (!actualDir.empty()) fs::create_directories(actualDir);

	for (const Case& c : cases)
	{
		const std::string file = c.name + ".golden";
		expectedFiles.insert(file);
		const std::string actual = render(c);
		if (update)
		{
			std::string old;
			if (!readFile(goldenDir / file, old) || old != actual)
			{
				writeFile(goldenDir / file, actual);
				written++;
			}
			continue;
		}
		std::string golden;
		if (!readFile(goldenDir / file, golden))
		{
			std::printf("MISSING %s (run with --update to create it)\n", file.c_str());
			failures++;
		}
		else if (golden != actual)
		{
			std::printf("CHANGED %s: %s\n", file.c_str(), firstDifference(golden, actual).c_str());
			failures++;
		}
		else
			continue;
		if (!actualDir.empty())
			writeFile(actualDir / file, actual);
	}

	// goldens whose fragment no longer exists
	int stale = 0;
	if (fs::exists(goldenDir))
		for (const auto& entry : fs::directory_iterator(goldenDir))
			if (entry.path().extension() == ".golden" && !expectedFiles.count(entry.path().filename().string()))
			{
				if (update)
					fs::remove(entry.path());
				else
					std::printf("STALE %s (no such case any more; --update removes it)\n", entry.path().filename().string().c_str());
				stale++;
			}

	if (update)
	{
		std::printf("%zu cases, %d golden files written, %d stale removed\n", cases.size(), written, stale);
		return 0;
	}
	failures += stale;
	std::printf("%zu cases, %d failed\n", cases.size(), failures);
	if (failures && !actualDir.empty())
		std::printf("actual output of the failing cases is in %s\n", actualDir.string().c_str());
	return failures ? 1 : 0;
}
