#pragma once

#include "app_state.h"

// Undo and redo for the whole layer stack; see StackHistory in app_state.h.

// Ask for one step back / forward. The step is taken at the start of the
// next frame (layers::beginFrame), because it can add and remove layers.
void undo(AppState& app);
void redo(AppState& app);

// Take the steps undo()/redo() asked for. Called by layers::beginFrame()
// before it binds the active layer.
void applyRequestedHistorySteps(AppState& app);

// Record a step if a layer changed (FractalLayer::historyDirty) or a layer
// operation asked for one. Called at the end of layerSync::applyChanges().
void recordHistoryStep(AppState& app);
