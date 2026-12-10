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

// Make the layer stack `stack`: layers it lacks are released, layers it
// has that don't exist (any more) are created, every other layer gets the
// fractal and settings it holds. Selects the layer `selectKey`. Only safe
// before layers::beginFrame() binds the active layer.
void setLayerStack(AppState& app, const StackSnapshot& stack, uint64_t selectKey);

// Record a step if a layer changed (FractalLayer::historyDirty) or a layer
// operation asked for one. Called at the end of layerSync::applyChanges().
void recordHistoryStep(AppState& app);

// Mark the current document state as clean/saved (after saving to disk).
void markHistorySaved(AppState& app);

// True if the open fractal has changes since the last save (or since startup /
// opening a file / creating a new fractal).
bool hasUnsavedChanges(const AppState& app);
