#include "history.h"

#include "log.h"

namespace
{
	// Make history[L.historyIndex] the layer's fractal. It is not recorded as
	// an undo step of its own, and linked layers don't follow it.
	void restoreHistoryEntry(FractalLayer& L)
	{
		clFractal& cf = L.cf;
		const clFractal previous = cf;
		cf = clFractal(L.history[L.historyIndex]);
		cf.name = previous.name;
		unsigned changes = Change::Render | Change::Tonemap | Change::NoHistory;
		// The kernel only needs rebuilding if the code it is built from differs.
		const bool sameCode =
			cf.fractalCLFragmentFile == previous.fractalCLFragmentFile &&
			cf.outsideColoringCLFragmentFile == previous.outsideColoringCLFragmentFile &&
			cf.insideColoringCLFragmentFile == previous.insideColoringCLFragmentFile &&
			cf.useDouble == previous.useDouble &&
			(cf.mode >= 1) == (previous.mode >= 1);
		if (sameCode)
			cf.fullCLcode = previous.fullCLcode;
		else
			changes |= Change::Code; // keeps the parameters restored from history
		if (cf.image.size != previous.image.size)
			changes |= Change::Size;
		L.markChanged(changes);
	}
}

void undo(FractalLayer& L)
{
	if (L.historyIndex > 0)
	{
		L.historyIndex--;
		restoreHistoryEntry(L);
		logOut(LogLevel::Trace) << "UNDO: History index = " << L.historyIndex << " and length of history vector is " << L.history.size() << "\n";
	}
	else
		logOut(LogLevel::Trace) << "UNDO: History is already at index " << L.historyIndex << ", no further steps to be undone.\n";
}

void redo(FractalLayer& L)
{
	if (L.historyIndex < (int)L.history.size() - 1)
	{
		L.historyIndex++;
		restoreHistoryEntry(L);
		logOut(LogLevel::Trace) << "REDO: History index = " << L.historyIndex << " and length of history vector is " << L.history.size() << "\n";
	}
	else
		logOut(LogLevel::Trace) << "REDO: History index is already at " << L.historyIndex << " and length of history vector is only " << L.history.size() << ", nothing to be redone.\n";
}

void popHistory(std::vector<clFractalContainer>& history, int* historyIndex)
{
	logOut(LogLevel::Trace) << "We are not at the end of history, but the fractal was changed:\n";
	const int historyEnd = history.size();
	for (int ii = *historyIndex + 1; ii < historyEnd; ii++)
	{
		logOut(LogLevel::Trace) << "Popping history[" << ii << "]\n";
		history.pop_back();
	}
	// historyIndex still points at the current entry, which is now the last
	// one; the caller pushes the new state and advances it.
	logOut(LogLevel::Trace) << "POP: History index = " << *historyIndex << " and length of history vector is " << history.size() << "\n";
}



