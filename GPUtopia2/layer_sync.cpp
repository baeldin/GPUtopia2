#include "layer_sync.h"

#include <iostream>

#include "log.h"

#include "history.h"
#include "layer_manager.h"
#include "layer_scheduler.h"

namespace layerSync
{
	namespace
	{
		// Give every layer the image size `source` was set to.
		void applySize(AppState& app, const FractalLayer& source)
		{
			const clSize size = source.cf.image.size;
			// The resize is part of the step that changed the size (an undo
			// restores every layer's size from its own history entry).
			const bool record = !(source.pendingChanges & Change::NoHistory);
			for (auto& lp : app.layers) {
				FractalLayer& li = *lp;
				li.cf.image.size = size;
				li.appliedImage.size = size;
				li.historyDirty = li.historyDirty || record;
				li.cf.image.updateComplexSubplane();
				li.restartRender();
			}
		}

		void applyLayerChanges(AppState& app, FractalLayer& L)
		{
			const unsigned changes = L.pendingChanges;
			L.pendingChanges = Change::None;
			clFractal& cf = L.cf;

			if (changes & (Change::Fragments | Change::Code))
			{
				// New fragments bring their own parameters with default values;
				// everything else keeps the parameters the layer has.
				if (cf.makeCLCode((changes & Change::Fragments) ? NEW_FILES : SAME_FILES))
					scheduler::requestCompile(app, L);
				else
				{
					// Missing or unparsable fragment: the error log says which,
					// and the layer stops rendering until it is fixed.
					cf.status.filesOK = false;
					L.fractalBuild.errors.parseError = 1;
				}
			}
			if (changes & (Change::Fragments | Change::Code | Change::Render | Change::Navigation | Change::Size))
			{
				cf.image.updateComplexSubplane();
				L.restartRender();
			}
			else if (changes & Change::Tonemap)
				L.tonemapPending = true;
			std::vector<FractalLayer*> moved;
			if (changes & Change::Navigation)
				moved = layers::propagateNavigation(app, L, layers::Center | layers::Zoom | layers::Angle);
			L.appliedImage = cf.image;
			if (!(changes & Change::NoHistory))
			{
				// The linked layers moved along are part of the same step.
				L.historyDirty = true;
				for (FractalLayer* li : moved)
					li->historyDirty = true;
			}
		}
	}

	void applyChanges(AppState& app)
	{
		// A size change applies to every layer, so it goes first; the layer
		// that was edited decides the size.
		for (auto& lp : app.layers)
			if (lp->pendingChanges & Change::Size) {
				applySize(app, *lp);
				break;
			}
		for (auto& lp : app.layers)
			if (lp->pendingChanges != Change::None && !lp->needsStartup)
				applyLayerChanges(app, *lp);
		recordHistoryStep(app);
	}
}
