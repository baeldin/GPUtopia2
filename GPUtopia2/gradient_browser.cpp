#include "gradient_browser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "imgui.h"

#include "app_state.h"
#include "selectFile.h"

namespace gradientBrowser
{
	namespace
	{
		std::string toLowerAscii(const std::string& s)
		{
			std::string out = s;
			std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
				return static_cast<char>(std::tolower(ch));
			});
			return out;
		}

		std::string ensureUgrExtension(const std::string& path)
		{
			if (path.empty())
				return path;
			const std::filesystem::path p(path);
			if (p.extension().empty())
				return path + ".ugr";
			return path;
		}

		std::string defaultExportName(const AppState& app)
		{
			if (!app.frameLayer)
				return "Untitled";
			const Gradient& g = app.frameLayer->cf.gradient;
			if (!g.name.empty() && g.name != "Unnamed Gradient")
				return g.name;
			if (!app.frameLayer->cf.name.empty() && app.frameLayer->cf.name != "Untitled")
				return app.frameLayer->cf.name;
			return "Untitled";
		}

		FractalLayer* findLayerById(AppState& app, uint64_t layerId)
		{
			if (layerId == 0)
				return nullptr;
			for (auto& lp : app.layers)
			{
				if (lp && lp->id == layerId && !lp->pendingRemoval)
					return lp.get();
			}
			return nullptr;
		}

		FractalLayer* activeLayerPtr(AppState& app)
		{
			if (app.frameLayer != nullptr)
				return app.frameLayer;
			if (app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()))
				return app.layers[app.activeLayer].get();
			if (!app.layers.empty())
				return app.layers[0].get();
			return nullptr;
		}

		bool gradientsEqualWithName(const Gradient& a, const Gradient& b)
		{
			return a == b && a.name == b.name;
		}

		void captureBackupIfNeeded(GradientBrowserState& browser, FractalLayer& L)
		{
			if (browser.backupLayerId == L.id)
				return;
			browser.backupLayerId = L.id;
			browser.backupGradient = L.cf.gradient;
			browser.previewApplied = false;
		}

		void restorePreviewOnBackupLayer(AppState& app)
		{
			GradientBrowserState& browser = app.gradientBrowser;
			if (!browser.previewApplied)
				return;
			if (FractalLayer* prev = findLayerById(app, browser.backupLayerId))
			{
				// Only restore if the user didn't replace/edit the gradient underneath us
				// (e.g. via Undo/Redo or manual edits in the Gradient window).
				if (gradientsEqualWithName(prev->cf.gradient, browser.lastPreviewedGradient))
				{
					prev->cf.gradient = browser.backupGradient;
					prev->cf.gradient.isNew = true;
					prev->markChanged(Change::Render | Change::NoHistory);
				}
			}
			browser.previewApplied = false;
		}

		void applyLivePreviewToActive(AppState& app)
		{
			GradientBrowserState& browser = app.gradientBrowser;
			FractalLayer* L = activeLayerPtr(app);
			if (!L)
				return;
			if (!browser.livePreview ||
				browser.selectedEntry < 0 ||
				browser.selectedEntry >= static_cast<int>(browser.entries.size()))
			{
				return;
			}

			// If the active layer changed while previewing another layer, restore the old layer first.
			if (browser.backupLayerId != 0 && browser.backupLayerId != L->id)
			{
				restorePreviewOnBackupLayer(app);
				browser.backupLayerId = 0;
			}
			captureBackupIfNeeded(browser, *L);

			const Gradient& chosen = browser.entries[static_cast<size_t>(browser.selectedEntry)].gradient;
			L->cf.gradient = chosen;
			L->cf.gradient.isNew = true;
			L->markChanged(Change::Render | Change::NoHistory);
			browser.lastPreviewedGradient = chosen;
			browser.previewApplied = true;
		}

		void ensureCheckerTexture(GLuint& texture)
		{
			if (texture != 0)
				return;
			const uint8_t pixels[2 * 2 * 4] = {
				140, 140, 146, 255,   88,  88,  94, 255,
				 88,  88,  94, 255,  140, 140, 146, 255
			};
			glGenTextures(1, &texture);
			glBindTexture(GL_TEXTURE_2D, texture);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
			glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
			glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
		}

		void drawCheckerRect(ImDrawList* dl, GLuint checkerTex, const ImVec2& pMin, const ImVec2& pMax, float tilePx = 6.f)
		{
			if (checkerTex == 0)
				return;
			const float period = std::max(2.f, tilePx * 2.f);
			const ImVec2 uvMax((pMax.x - pMin.x) / period, (pMax.y - pMin.y) / period);
			dl->AddImage((ImTextureID)(intptr_t)checkerTex, pMin, pMax, ImVec2(0.f, 0.f), uvMax);
		}

		void uploadPreviewAtlases(GradientBrowserState& browser)
		{
			ensureCheckerTexture(browser.checkerTex);
			if (!browser.atlasTextures.empty())
			{
				glDeleteTextures(static_cast<GLsizei>(browser.atlasTextures.size()), browser.atlasTextures.data());
				browser.atlasTextures.clear();
				browser.atlasRowCounts.clear();
			}

			const int total = static_cast<int>(browser.entries.size());
			if (total <= 0)
			{
				browser.texturesDirty = false;
				return;
			}

			const int width = GradientBrowserState::kStripWidth;
			const int maxRows = GradientBrowserState::kRowsPerAtlas;
			const float invW = 1.f / static_cast<float>(width);

			std::vector<uint8_t> rgbaBuf;
			for (int base = 0; base < total; base += maxRows)
			{
				const int rows = std::min(maxRows, total - base);
				rgbaBuf.resize(static_cast<size_t>(width) * static_cast<size_t>(rows) * 4u);

				for (int r = 0; r < rows; ++r)
				{
					const Gradient& grad = browser.entries[static_cast<size_t>(base + r)].gradient;
					uint8_t* dst = rgbaBuf.data() + static_cast<size_t>(r) * static_cast<size_t>(width) * 4u;
					for (int x = 0; x < width; ++x)
					{
						const color c = grad.get_color((static_cast<float>(x) + 0.5f) * invW);
						dst[x * 4 + 0] = static_cast<uint8_t>(std::lround(std::clamp(c.r, 0.f, 1.f) * 255.f));
						dst[x * 4 + 1] = static_cast<uint8_t>(std::lround(std::clamp(c.g, 0.f, 1.f) * 255.f));
						dst[x * 4 + 2] = static_cast<uint8_t>(std::lround(std::clamp(c.b, 0.f, 1.f) * 255.f));
						dst[x * 4 + 3] = static_cast<uint8_t>(std::lround(std::clamp(c.a, 0.f, 1.f) * 255.f));
					}
				}

				GLuint tex = 0;
				glGenTextures(1, &tex);
				glBindTexture(GL_TEXTURE_2D, tex);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
				glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
				glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgbaBuf.data());

				browser.atlasTextures.push_back(tex);
				browser.atlasRowCounts.push_back(rows);
			}

			browser.texturesDirty = false;
		}

		void drawEntryPreviewStrip(ImDrawList* dl,
			const GradientBrowserState& browser,
			int entryIdx,
			const ImVec2& pMin,
			const ImVec2& pMax,
			bool selected)
		{
			if (entryIdx < 0 || entryIdx >= static_cast<int>(browser.entries.size()))
				return;

			drawCheckerRect(dl, browser.checkerTex, pMin, pMax, 6.f);

			const int atlasIdx = entryIdx / GradientBrowserState::kRowsPerAtlas;
			const int rowInAtlas = entryIdx % GradientBrowserState::kRowsPerAtlas;
			if (atlasIdx >= 0 && atlasIdx < static_cast<int>(browser.atlasTextures.size()))
			{
				const GLuint tex = browser.atlasTextures[static_cast<size_t>(atlasIdx)];
				const int rows = browser.atlasRowCounts[static_cast<size_t>(atlasIdx)];
				// Sampling both top and bottom at the exact row center gives horizontal
				// linear filtering with zero vertical bleed from adjacent gradients.
				if (tex != 0 && rows > 0 && rowInAtlas < rows)
				{
					const float v = (static_cast<float>(rowInAtlas) + 0.5f) / static_cast<float>(rows);
					dl->AddImage(
						(ImTextureID)(intptr_t)tex,
						pMin, pMax,
						ImVec2(0.f, v), ImVec2(1.f, v));
				}
			}

			const ImU32 borderCol = selected
				? IM_COL32(255, 255, 255, 220)
				: IM_COL32(60, 60, 66, 255);
			dl->AddRect(pMin, pMax, borderCol, 0.f, 0, selected ? 1.5f : 1.0f);
		}
	}

	void releaseTextures(GradientBrowserState& browser)
	{
		if (!browser.atlasTextures.empty())
		{
			glDeleteTextures(static_cast<GLsizei>(browser.atlasTextures.size()), browser.atlasTextures.data());
			browser.atlasTextures.clear();
			browser.atlasRowCounts.clear();
		}
		if (browser.checkerTex != 0)
		{
			glDeleteTextures(1, &browser.checkerTex);
			browser.checkerTex = 0;
		}
	}

	void rebuildFilter(GradientBrowserState& browser)
	{
		const std::string needle = toLowerAscii(std::string(browser.filterBuf));
		browser.appliedFilter = needle;
		browser.filteredIndices.clear();
		browser.filteredIndices.reserve(browser.entries.size());

		for (int i = 0; i < static_cast<int>(browser.entries.size()); ++i)
		{
			if (needle.empty())
			{
				browser.filteredIndices.push_back(i);
			}
			else
			{
				const std::string hayName = toLowerAscii(browser.entries[static_cast<size_t>(i)].displayName());
				const std::string hayId = toLowerAscii(browser.entries[static_cast<size_t>(i)].identifier);
				if (hayName.find(needle) != std::string::npos || hayId.find(needle) != std::string::npos)
					browser.filteredIndices.push_back(i);
			}
		}

		browser.filterDirty = false;
	}

	void selectEntry(AppState& app, int entryIndex)
	{
		GradientBrowserState& browser = app.gradientBrowser;
		if (entryIndex < 0 || entryIndex >= static_cast<int>(browser.entries.size()))
		{
			browser.selectedEntry = -1;
			return;
		}
		if (browser.selectedEntry == entryIndex && (!browser.livePreview || browser.previewApplied))
			return;

		browser.selectedEntry = entryIndex;
		if (browser.livePreview)
			applyLivePreviewToActive(app);
	}

	void setLivePreview(AppState& app, bool enabled)
	{
		GradientBrowserState& browser = app.gradientBrowser;
		if (browser.livePreview == enabled)
			return;
		browser.livePreview = enabled;
		if (!enabled)
			restorePreviewOnBackupLayer(app);
		else if (browser.open && browser.selectedEntry >= 0)
			applyLivePreviewToActive(app);
	}

	bool applySelection(AppState& app)
	{
		GradientBrowserState& browser = app.gradientBrowser;
		FractalLayer* L = activeLayerPtr(app);
		if (!L ||
			browser.selectedEntry < 0 ||
			browser.selectedEntry >= static_cast<int>(browser.entries.size()))
		{
			return false;
		}

		const Gradient& chosen = browser.entries[static_cast<size_t>(browser.selectedEntry)].gradient;
		if (browser.previewApplied &&
			browser.backupLayerId == L->id &&
			gradientsEqualWithName(L->cf.gradient, chosen))
		{
			// Already rendered via live preview; just commit the undo step without restarting GPU render.
			L->historyDirty = true;
		}
		else
		{
			L->cf.gradient = chosen;
			L->cf.gradient.isNew = true;
			L->markChanged(Change::Render);
		}

		browser.previewApplied = false;
		browser.backupLayerId = 0;
		browser.open = false;
		return true;
	}

	void cancelAndClose(AppState& app)
	{
		GradientBrowserState& browser = app.gradientBrowser;
		restorePreviewOnBackupLayer(app);
		browser.backupLayerId = 0;
		browser.open = false;
	}

	bool loadParsedResult(AppState& app,
		const std::string& filePath,
		ugr::UgrParseResult result,
		bool alwaysShowBrowser,
		bool showErrors)
	{
		if (!result.ok())
		{
			if (showErrors)
				showErrorMessage("Import Gradient", result.error.empty()
					? ("Could not read gradients from " + filePath)
					: result.error);
			return false;
		}

		GradientBrowserState& browser = app.gradientBrowser;
		FractalLayer* L = activeLayerPtr(app);

		// Fast path for single-gradient files when the browser isn't already open.
		if (result.entries.size() == 1 && !alwaysShowBrowser && !browser.open)
		{
			if (!L)
				return false;
			L->cf.gradient = result.entries[0].gradient;
			L->cf.gradient.isNew = true;
			L->markChanged(Change::Render);
			return true;
		}

		// Preserve the original backup if the browser is already open on the same layer,
		// so opening another .ugr file and then cancelling still restores the pre-browse gradient.
		if (L)
		{
			if (browser.backupLayerId != 0 && browser.backupLayerId != L->id)
			{
				restorePreviewOnBackupLayer(app);
				browser.backupLayerId = 0;
			}
			captureBackupIfNeeded(browser, *L);
		}

		browser.filePath = filePath;
		browser.entries = std::move(result.entries);
		browser.warnings = std::move(result.warnings);
		browser.filterBuf[0] = '\0';
		browser.appliedFilter.clear();
		browser.filterDirty = true;
		rebuildFilter(browser);

		browser.selectedEntry = browser.entries.empty() ? -1 : 0;
		browser.scrollToSelected = true;
		browser.texturesDirty = true;
		browser.open = true;
		browser.focusWindow = true;

		if (browser.livePreview && browser.selectedEntry >= 0)
			applyLivePreviewToActive(app);

		return true;
	}

	void openImportDialog(AppState& app, bool alwaysShowBrowser)
	{
		std::string path;
		bool success = false;
		openFileDialog(path, success, "ugr", "Ultra Fractal Gradients (*.ugr)", app.gradientBrowser.lastDirectory);
		if (!success)
			return;

		const std::filesystem::path p(path);
		if (p.has_parent_path())
			app.gradientBrowser.lastDirectory = p.parent_path().string();

		ugr::UgrParseResult result = ugr::loadUgrFile(path);
		loadParsedResult(app, path, std::move(result), alwaysShowBrowser, true);
	}

	bool exportGradientDialog(AppState& app)
	{
		FractalLayer* L = activeLayerPtr(app);
		if (!L)
			return false;

		std::string path;
		bool success = false;
		const std::string suggested = defaultExportName(app);
		saveFileDialog(path, success, "ugr", "Ultra Fractal Gradients (*.ugr)", suggested, app.gradientBrowser.lastDirectory);
		if (!success)
			return false;

		path = ensureUgrExtension(path);
		const std::filesystem::path p(path);
		if (p.has_parent_path())
			app.gradientBrowser.lastDirectory = p.parent_path().string();

		std::string titleOverride;
		if (L->cf.gradient.name.empty() || L->cf.gradient.name == "Unnamed Gradient")
		{
			const std::string stem = p.stem().string();
			if (!stem.empty())
				titleOverride = stem;
		}

		std::string err;
		if (!ugr::saveUgrFile(path, L->cf.gradient, titleOverride, &err))
		{
			showErrorMessage("Export Gradient", err.empty() ? ("Could not write " + path) : err);
			return false;
		}
		return true;
	}

	bool appendGradientDialog(AppState& app)
	{
		FractalLayer* L = activeLayerPtr(app);
		if (!L)
			return false;

		std::string path;
		bool success = false;
		openFileDialog(path, success, "ugr", "Ultra Fractal Gradients (*.ugr)", app.gradientBrowser.lastDirectory);
		if (!success)
			return false;

		const std::filesystem::path p(path);
		if (p.has_parent_path())
			app.gradientBrowser.lastDirectory = p.parent_path().string();

		std::string titleOverride;
		if (L->cf.gradient.name.empty() || L->cf.gradient.name == "Unnamed Gradient")
			titleOverride = defaultExportName(app);

		std::string err;
		if (!ugr::appendUgrFile(path, L->cf.gradient, titleOverride, &err))
		{
			showErrorMessage("Append Gradient", err.empty() ? ("Could not append to " + path) : err);
			return false;
		}

		// If the browser is currently displaying this same file, reload it so the newly appended
		// gradient appears immediately.
		if (app.gradientBrowser.open && app.gradientBrowser.filePath == path)
		{
			ugr::UgrParseResult reloaded = ugr::loadUgrFile(path);
			if (reloaded.ok())
			{
				app.gradientBrowser.entries = std::move(reloaded.entries);
				app.gradientBrowser.warnings = std::move(reloaded.warnings);
				app.gradientBrowser.filterDirty = true;
				app.gradientBrowser.texturesDirty = true;
			}
		}
		return true;
	}

	bool drawBrowserWindow(AppState& app)
	{
		GradientBrowserState& browser = app.gradientBrowser;
		if (!browser.open)
			return false;

		// Keep live-preview backup consistent if the user switched layers while browsing.
		if (FractalLayer* L = activeLayerPtr(app))
		{
			if (browser.backupLayerId != 0 && browser.backupLayerId != L->id)
			{
				restorePreviewOnBackupLayer(app);
				browser.backupLayerId = 0;
				captureBackupIfNeeded(browser, *L);
				if (browser.livePreview && browser.selectedEntry >= 0)
					applyLivePreviewToActive(app);
			}
		}

		if (browser.filterDirty)
			rebuildFilter(browser);
		if (browser.texturesDirty)
			uploadPreviewAtlases(browser);

		ImGui::SetNextWindowSize(ImVec2(520.f, 560.f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSizeConstraints(ImVec2(360.f, 300.f), ImVec2(1400.f, 1400.f));
		if (browser.focusWindow)
		{
			ImGui::SetNextWindowFocus();
			browser.focusWindow = false;
		}

		bool windowOpen = true;
		const bool visible = ImGui::Begin("Import Gradient", &windowOpen);
		if (!windowOpen)
		{
			ImGui::End();
			cancelAndClose(app);
			return false;
		}

		if (!visible)
		{
			ImGui::End();
			return false;
		}

		const bool windowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

		// Top file header bar
		{
			const std::string fileLabel = browser.filePath.empty()
				? std::string("(no file)")
				: std::filesystem::path(browser.filePath).filename().string();
			const float openBtnW = ImGui::CalcTextSize("Open File...").x + ImGui::GetStyle().FramePadding.x * 2.f;
			const float availX = ImGui::GetContentRegionAvail().x;

			ImGui::BeginGroup();
			ImGui::Text("%s", fileLabel.c_str());
			if (!browser.filePath.empty() && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", browser.filePath.c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("(%zu gradient%s)",
				browser.entries.size(), browser.entries.size() == 1 ? "" : "s");
			ImGui::EndGroup();

			ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorStartPos().x + availX - openBtnW));
			if (ImGui::Button("Open File..."))
			{
				openImportDialog(app, true);
				if (browser.filterDirty)
					rebuildFilter(browser);
				if (browser.texturesDirty)
					uploadPreviewAtlases(browser);
			}
		}

		if (!browser.warnings.empty())
		{
			ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.f),
				"Skipped %zu malformed entr%s (hover for details)",
				browser.warnings.size(), browser.warnings.size() == 1 ? "y" : "ies");
			if (ImGui::IsItemHovered())
			{
				std::string tip;
				const size_t maxShow = std::min<size_t>(browser.warnings.size(), 8);
				for (size_t i = 0; i < maxShow; ++i)
				{
					if (i > 0) tip += '\n';
					tip += browser.warnings[i];
				}
				if (browser.warnings.size() > maxShow)
					tip += "\n... and " + std::to_string(browser.warnings.size() - maxShow) + " more";
				ImGui::SetTooltip("%s", tip.c_str());
			}
		}

		// Filter + live preview row
		bool filterInputActive = false;
		{
			const bool hasFilter = (browser.filterBuf[0] != '\0');
			const float clearW = hasFilter
				? (ImGui::CalcTextSize("Clear").x + ImGui::GetStyle().FramePadding.x * 2.f + ImGui::GetStyle().ItemSpacing.x)
				: 0.f;
			const float livePreviewW = ImGui::CalcTextSize("Live preview").x + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetStyle().ItemSpacing.x * 2.f;

			ImGui::SetNextItemWidth(std::max(120.f, ImGui::GetContentRegionAvail().x - clearW - livePreviewW));
			if (ImGui::InputTextWithHint("##ugr_filter", "Filter gradients...", browser.filterBuf, sizeof(browser.filterBuf)))
			{
				rebuildFilter(browser);
			}
			filterInputActive = ImGui::IsItemActive();

			if (hasFilter)
			{
				ImGui::SameLine();
				if (ImGui::Button("Clear##ugr_filter_clear"))
				{
					browser.filterBuf[0] = '\0';
					rebuildFilter(browser);
				}
			}

			ImGui::SameLine();
			bool liveEdit = browser.livePreview;
			if (ImGui::Checkbox("Live preview", &liveEdit))
				setLivePreview(app, liveEdit);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Preview the selected gradient directly on the active layer.\nCancelling restores the original gradient without adding an undo step.");
		}

		if (browser.filterBuf[0] != '\0')
		{
			ImGui::TextDisabled("Showing %zu of %zu gradients",
				browser.filteredIndices.size(), browser.entries.size());
		}

		// Keyboard navigation across the filtered list when the filter box isn't capturing text input.
		if (windowFocused && !filterInputActive && !browser.filteredIndices.empty())
		{
			int filteredPos = -1;
			for (int i = 0; i < static_cast<int>(browser.filteredIndices.size()); ++i)
			{
				if (browser.filteredIndices[static_cast<size_t>(i)] == browser.selectedEntry)
				{
					filteredPos = i;
					break;
				}
			}

			int nextFilteredPos = -1;
			const int maxPos = static_cast<int>(browser.filteredIndices.size()) - 1;
			if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
				nextFilteredPos = (filteredPos < 0) ? 0 : std::min(filteredPos + 1, maxPos);
			else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
				nextFilteredPos = (filteredPos < 0) ? maxPos : std::max(filteredPos - 1, 0);
			else if (ImGui::IsKeyPressed(ImGuiKey_Home))
				nextFilteredPos = 0;
			else if (ImGui::IsKeyPressed(ImGuiKey_End))
				nextFilteredPos = maxPos;

			if (nextFilteredPos >= 0)
			{
				selectEntry(app, browser.filteredIndices[static_cast<size_t>(nextFilteredPos)]);
				browser.scrollToSelected = true;
			}
		}

		// Reserve space at the bottom for the large selected preview bar + Apply/Cancel row.
		const float detailBlockH = 98.f;
		const float listHeight = std::max(120.f, ImGui::GetContentRegionAvail().y - detailBlockH);

		bool doubleClickedApply = false;
		if (ImGui::BeginChild("##ugr_gradient_list", ImVec2(0.f, listHeight), true))
		{
			if (browser.filteredIndices.empty())
			{
				ImGui::TextDisabled("No gradients match \"%s\".", browser.filterBuf);
			}
			else
			{
				const float rowH = 46.f;
				const float stripH = 18.f;

				if (browser.scrollToSelected && browser.selectedEntry >= 0)
				{
					for (int i = 0; i < static_cast<int>(browser.filteredIndices.size()); ++i)
					{
						if (browser.filteredIndices[static_cast<size_t>(i)] == browser.selectedEntry)
						{
							const float rowTop = static_cast<float>(i) * (rowH + ImGui::GetStyle().ItemSpacing.y);
							const float scrollY = ImGui::GetScrollY();
							const float visibleH = ImGui::GetWindowHeight();
							if (rowTop < scrollY)
								ImGui::SetScrollY(rowTop);
							else if (rowTop + rowH > scrollY + visibleH)
								ImGui::SetScrollY(rowTop + rowH - visibleH);
							break;
						}
					}
					browser.scrollToSelected = false;
				}

				ImDrawList* dl = ImGui::GetWindowDrawList();
				const ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
				const ImU32 mutedCol = ImGui::GetColorU32(ImGuiCol_TextDisabled);

				ImGuiListClipper clipper;
				clipper.Begin(static_cast<int>(browser.filteredIndices.size()), rowH + ImGui::GetStyle().ItemSpacing.y);
				while (clipper.Step())
				{
					for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
					{
						const int entryIdx = browser.filteredIndices[static_cast<size_t>(row)];
						const ugr::UgrGradientEntry& entry = browser.entries[static_cast<size_t>(entryIdx)];
						const bool isSelected = (entryIdx == browser.selectedEntry);

						ImGui::PushID(entryIdx);
						const float rowW = std::max(100.f, ImGui::GetContentRegionAvail().x);
						if (ImGui::Selectable("##ugr_row", isSelected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(rowW, rowH)))
						{
							selectEntry(app, entryIdx);
							if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
								doubleClickedApply = true;
						}

						const ImVec2 itemMin = ImGui::GetItemRectMin();
						const ImVec2 itemMax = ImGui::GetItemRectMax();
						const float padX = 6.f;
						const float padTop = 3.f;

						char metaBuf[48];
						if (entry.hasOpacity)
							std::snprintf(metaBuf, sizeof(metaBuf), "%d nodes | alpha", entry.gradient.nodeCount);
						else
							std::snprintf(metaBuf, sizeof(metaBuf), "%d nodes", entry.gradient.nodeCount);
						const ImVec2 metaSize = ImGui::CalcTextSize(metaBuf);
						const float metaX = itemMax.x - padX - metaSize.x;

						// Clip title text so long names never collide with the right-aligned metadata.
						const ImVec2 titleMin(itemMin.x + padX, itemMin.y + padTop);
						const ImVec2 titleMax(std::max(titleMin.x + 20.f, metaX - 8.f), itemMin.y + rowH - stripH - 4.f);
						const std::string title = entry.displayName();
						dl->PushClipRect(titleMin, titleMax, true);
						dl->AddText(titleMin, textCol, title.c_str());
						dl->PopClipRect();

						if (metaX > titleMin.x + 30.f)
							dl->AddText(ImVec2(metaX, itemMin.y + padTop), mutedCol, metaBuf);

						const ImVec2 stripMin(itemMin.x + padX, itemMax.y - stripH - 4.f);
						const ImVec2 stripMax(itemMax.x - padX, itemMax.y - 4.f);
						drawEntryPreviewStrip(dl, browser, entryIdx, stripMin, stripMax, isSelected);

						ImGui::PopID();
					}
				}
			}
		}
		ImGui::EndChild();

		// Selected gradient large preview + details
		const bool hasValidSelection =
			browser.selectedEntry >= 0 &&
			browser.selectedEntry < static_cast<int>(browser.entries.size());

		ImGui::Spacing();
		if (hasValidSelection)
		{
			const ugr::UgrGradientEntry& sel = browser.entries[static_cast<size_t>(browser.selectedEntry)];
			ImGui::Text("%s", sel.displayName().c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("(%d nodes%s%s)",
				sel.gradient.nodeCount,
				sel.hasOpacity ? ", alpha" : "",
				sel.smooth ? "" : ", stepped");

			const float previewW = std::max(100.f, ImGui::GetContentRegionAvail().x);
			ImGui::InvisibleButton("##ugr_selected_preview", ImVec2(previewW, 28.f));
			drawEntryPreviewStrip(
				ImGui::GetWindowDrawList(),
				browser,
				browser.selectedEntry,
				ImGui::GetItemRectMin(),
				ImGui::GetItemRectMax(),
				false);
		}
		else
		{
			ImGui::TextDisabled("Select a gradient from the list.");
			ImGui::Dummy(ImVec2(0.f, 28.f));
		}

		ImGui::Spacing();

		// Bottom action buttons
		bool doApply = doubleClickedApply;
		bool doCancel = false;
		{
			const float buttonW = 100.f;
			const float totalButtonsW = buttonW * 2.f + ImGui::GetStyle().ItemSpacing.x;
			const float startX = ImGui::GetCursorPosX() + std::max(0.f, ImGui::GetContentRegionAvail().x - totalButtonsW);
			ImGui::SetCursorPosX(startX);

			ImGui::BeginDisabled(!hasValidSelection);
			if (ImGui::Button("Apply", ImVec2(buttonW, 0.f)))
				doApply = true;
			ImGui::EndDisabled();

			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(buttonW, 0.f)))
				doCancel = true;
		}

		if (windowFocused && !filterInputActive)
		{
			if (hasValidSelection && ImGui::IsKeyPressed(ImGuiKey_Enter, false))
				doApply = true;
			else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				doCancel = true;
		}

		ImGui::End();

		if (doApply)
			applySelection(app);
		else if (doCancel)
			cancelAndClose(app);

		return windowFocused;
	}
}
