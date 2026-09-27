#include "history.h"

#include "log.h"

namespace
{
	// Make history[L.historyIndex] the layer's fractal. It is not recorded as
	// a change of its own: cf_old is updated so layerSync stays quiet.
	void restoreHistoryEntry(FractalLayer& L)
	{
		clFractal& cf = L.cf;
		clFractal& cf_old = L.cf_old;
		cf = clFractal(L.history[L.historyIndex]);
		if (cf.fractalCLFragmentFile != cf_old.fractalCLFragmentFile ||
			cf.outsideColoringCLFragmentFile != cf_old.outsideColoringCLFragmentFile ||
			cf.insideColoringCLFragmentFile != cf_old.insideColoringCLFragmentFile)
		{
			cf.makeCLCode();
			cf.buildKernel = true;
		}
		L.restartRender();
		cf.resetCLFragmentQueue();
		cf_old = cf;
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



