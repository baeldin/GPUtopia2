# Changelog

All notable changes to Lincatea (GPUtopia2) are documented here.

## v1.0.0-beta.2 (2026-12-21)

Second beta pre-release of Lincatea (GPUtopia2) for Linux and Windows (x64). This release supersedes the withdrawn `v1.0.0-beta.1` release (which was removed to exclude third-party Ultra Fractal public formulas for licensing clarity) and includes both the full Beta 1.0 feature set and all new features added since then.

### New in v1.0.0-beta.2

- **Multi-window fractal workspace & Formula Switch Mode**: Open and work on multiple fractal documents side by side, and switch between related formulas (such as Mandelbrot ↔ Julia) via `__switch:` definitions with live hover Switch Previews.
- **Multi-entry fragment/parameter files & 2-column Preview Browser**: Support for multi-entry `.cl` fragment collections (`EntryName { ... }`) and `.clf` parameter collections, paired with a 2-column live GPU Preview Browser (`File -> Browse...` and `Browse...` buttons in the Formula, Outside, Inside, and Mapping panels).
- **Ultra Fractal (`.ugr`) gradient import/export & Gradient Browser**: Import and export `.ugr` gradient files and explore multi-gradient collections in a dedicated preview browser.
- **Expanded fragment parameter types**:
  - Native `color` parameters with RGBA color pickers, `.clf` serialization, double-click reset, multi-layer editing, Switch Mode forwarding, and `sRGBtoPremulLinear()` helper in `colors.cl`.
  - Native `bool` parameters, plus rendering 2-label `{False, True}` enums as checkboxes.
- **Built-in Color Density**: Color Density is now a built-in inside/outside coloring setting (with double-click reset, Reset Parameters, multi-layer editing, Parameter Explorer support, and automatic migration from legacy `.clf` files) instead of a per-fragment parameter.
- **Conditional solid masking (`solid` / `solidColor`)**: Mappings can set `solid = true;` to short-circuit subsequent mappings and the formula loop with a dedicated Mapping Solid Color; inside and outside colorings can use `solidColor` for conditional solid masking.
- **Built-in `calcPurpose` specialization**: Exposes `const int calcPurpose` (`0` normal render, `1` browser thumbnail preview, `2` Formula Switch preview) in OpenCL fragments.
- **Parameter Explorer & UI responsiveness**:
  - Pick Parameter Explorer values by hovering over any open fractal window.
  - Pause main renders and yield the GPU worker while interactive and browser previews are rendering.
  - Hardened multi-window Copy Image, preferred `wl-copy` on Wayland, and fixed focus bounce.
- **OpenCL rendering & stability**:
  - Use 64-bit OpenCL 1.2+ atomics for flame accumulation.
  - Periodically drain dual OpenCL band queues (every 150 ms) to prevent OpenGL graphics ring starvation and GPU lockup timeouts during long high-resolution renders.
- **Packaging**: Removed the experimental converted Ultra Fractal public formula pack (`UF_public_experimental`) from release archives.

### Included from Beta 1.0 (`v1.0.0-beta.1`)

- **Multi-layer workflow**: Layer groups with Pass Through compositing, layer masks, multi-layer selection & simultaneous parameter editing, focus-aware copy/paste, and full stack undo/redo.
- **Formulas, mappings & colorings**: Chained complex-plane mappings, interactive 1D/2D Parameter Explorer with live GPU preview, built-in `func` parameters, per-coloring transfer functions & solid color mode, double-click to reset any parameter to its default, and Reset Parameters buttons in all fragment panels.
- **Gradient & rendering quality**: Alpha channel support, gradient node groups & sharp cuts, independent layer/inside/outside gradient shifts, `float4` escape-time accumulation, and 128×128 blue-noise dithering enabled by default.
- **Performance & viewport**: Major OpenCL hot-loop optimizations (compile-time specialization, lane refill, native FP32 math), event-driven UI refresh, DPI-exempt viewport with discrete zoom ladder and panning, and native Linux Wayland + Windows GUI builds.
- **Default layout & built-in fragments**: Ships with a ready-to-use default layout (`imgui.ini`) and built-in CL fragments and collections.
