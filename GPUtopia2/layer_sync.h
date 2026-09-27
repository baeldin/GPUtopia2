#pragma once

#include "app_state.h"

namespace layerSync
{
	// Act on the Change:: flags every layer collected this frame: regenerate
	// the CL code and rebuild the kernel for fragment, precision or mode
	// changes, restart rendering, re-run only the image kernel for render
	// settings, resize all layers, move linked layers along, and record an
	// undo step.
	void applyChanges(AppState& app);
}
