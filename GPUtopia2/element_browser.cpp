#include "element_browser.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "imgui.h"

#include "app_state.h"
#include "cl_core.h"
#include "cl_handler.h"
#include "layer_manager.h"
#include "multi_edit.h"
#include "param_explorer.h"
#include "selectFile.h"
#include "stack_file.h"

namespace elementBrowser
{
	namespace
	{
		constexpr uint32_t kMaxEscapeThumbSamples = 2;
		constexpr uint32_t kMaxFlameThumbSamples = 13;

		std::string toLowerAscii(const std::string& s)
		{
			std::string out = s;
			std::transform(out.begin(), out.end(), out.begin(), [](unsigned char ch) {
				return static_cast<char>(std::tolower(ch));
			});
			return out;
		}

		std::string normalizeDirPath(const std::string& dir)
		{
			if (dir.empty())
				return {};
			std::error_code ec;
			const std::filesystem::path p(dir);
			const std::filesystem::path canon = std::filesystem::weakly_canonical(p, ec);
			if (!ec)
				return canon.generic_string();
			return p.lexically_normal().generic_string();
		}

		bool samePath(const std::string& a, const std::string& b)
		{
			return multiEdit::sameFragmentFile(a, b);
		}

		std::string ensureClfExtension(const std::string& path)
		{
			if (path.empty())
				return path;
			const std::filesystem::path p(path);
			if (p.extension().empty())
				return path + ".clf";
			return path;
		}

		void copyToBuf(char* dst, const size_t cap, const std::string& src)
		{
			if (cap == 0) return;
			const size_t n = std::min(src.size(), cap - 1);
			std::memcpy(dst, src.data(), n);
			dst[n] = '\0';
		}

		bool matchesFilter(const std::string& haystack, const std::string& filterLower)
		{
			if (filterLower.empty())
				return true;
			return toLowerAscii(haystack).find(filterLower) != std::string::npos;
		}

		const char* detectedKindBadge(const fragment::DetectedKind k)
		{
			switch (k)
			{
			case fragment::DetectedKind::Formula:  return "Formula";
			case fragment::DetectedKind::Coloring: return "Coloring";
			case fragment::DetectedKind::Mapping:  return "Mapping";
			case fragment::DetectedKind::Unknown:  return "?";
			}
			return "?";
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

		std::vector<FractalLayer*> targetSelectedLayers(AppState& app)
		{
			if (!app.frameSelectedLayers.empty())
				return app.frameSelectedLayers;
			if (FractalLayer* active = activeLayerPtr(app))
				return { active };
			return {};
		}

		int resolvedMappingSlot(const std::vector<FractalLayer*>& selected)
		{
			if (selected.empty() || !multiEdit::allSameMappingSequence(selected))
				return -1;
			const FractalLayer& primary = *selected[0];
			if (primary.cf.mappings.empty())
				return -1;
			return std::clamp(primary.selectedMapping, 0, static_cast<int>(primary.cf.mappings.size()) - 1);
		}

		StackSnapshot cloneStackWithFreshIds(const StackSnapshot& src)
		{
			StackSnapshot out = src;
			std::unordered_map<uint64_t, uint64_t> groupRemap;
			for (GroupSnapshot& g : out.groups)
			{
				const uint64_t oldId = g.id;
				g.id = newLayerId();
				groupRemap[oldId] = g.id;
			}
			uint64_t newActiveKey = 0;
			for (LayerSnapshot& l : out.layers)
			{
				const uint64_t oldKey = l.key;
				l.key = newLayerId();
				if (oldKey == src.activeKey)
					newActiveKey = l.key;
				if (l.groupId != 0)
				{
					auto it = groupRemap.find(l.groupId);
					l.groupId = (it != groupRemap.end()) ? it->second : 0;
				}
			}
			if (newActiveKey == 0 && !out.layers.empty())
				newActiveKey = out.layers.back().key;
			out.activeKey = newActiveKey;
			if (out.selectedGroupId != 0)
			{
				auto it = groupRemap.find(out.selectedGroupId);
				out.selectedGroupId = (it != groupRemap.end()) ? it->second : 0;
			}
			return out;
		}

		void ensureCategoryInitialized(BrowserCategory cat, BrowserCategoryView& view)
		{
			if (view.initialized)
				return;
			view.initialized = true;
			view.currentDir = normalizeDirPath(defaultDirectoryForCategory(cat));
			copyToBuf(view.dirBuf, sizeof(view.dirBuf), view.currentDir);
			view.dirDirty = true;
		}

		bool hasAnySingleEntryFiles(const BrowserCategoryView& view)
		{
			for (const BrowserFileItem& f : view.files)
			{
				if (!f.isDirectory && !f.isMultiEntry)
					return true;
			}
			return false;
		}

		// --- Linear-light CPU compositing matching compositor.cpp -----------

		inline float sat(const float x)
		{
			return std::clamp(x, 0.f, 1.f);
		}

		inline float blendChannel(const int mode, const float s, const float d)
		{
			switch (mode)
			{
			case 1: return s * d;
			case 2: return s + d - s * d;
			case 3: return (d <= 0.5f) ? 2.f * s * d : 1.f - 2.f * (1.f - s) * (1.f - d);
			case 4: return std::min(s, d);
			case 5: return std::max(s, d);
			case 6: return (d <= 0.f) ? 0.f : (s >= 1.f) ? 1.f : sat(d / (1.f - s));
			case 7: return (d >= 1.f) ? 1.f : (s <= 0.f) ? 0.f : 1.f - sat((1.f - d) / s);
			case 8: return (s <= 0.5f) ? 2.f * s * d : 1.f - 2.f * (1.f - s) * (1.f - d);
			case 9:
				if (s <= 0.5f)
					return d - (1.f - 2.f * s) * d * (1.f - d);
				else
				{
					const float dd = (d <= 0.25f) ? ((16.f * d - 12.f) * d + 4.f) * d : std::sqrt(d);
					return d + (2.f * s - 1.f) * (dd - d);
				}
			case 10: return std::fabs(d - s);
			case 11: return s + d - 2.f * s * d;
			case 12: return sat(s + d);
			case 13: return sat(d - s);
			default: return s;
			}
		}

		struct PremulPixel
		{
			float r = 0.f, g = 0.f, b = 0.f, a = 0.f;
		};

		void blendIntoBuffer(std::vector<PremulPixel>& dst,
			const std::vector<PremulPixel>& src,
			const std::vector<float>* maskAlpha,
			const int mode,
			const float opacity,
			const bool srcPremultiplied)
		{
			const size_t n = dst.size();
			if (src.size() != n)
				return;
			for (size_t i = 0; i < n; ++i)
			{
				const float m = maskAlpha ? sat((*maskAlpha)[i]) : 1.f;
				if (mode < 0)
				{
					const float t = opacity * m;
					const float omt = 1.f - t;
					dst[i].r = dst[i].r * omt + src[i].r * t;
					dst[i].g = dst[i].g * omt + src[i].g * t;
					dst[i].b = dst[i].b * omt + src[i].b * t;
					dst[i].a = dst[i].a * omt + src[i].a * t;
					continue;
				}
				const float sa = src[i].a;
				float sr = src[i].r, sg = src[i].g, sb = src[i].b;
				if (srcPremultiplied)
				{
					if (sa > 0.f) { sr /= sa; sg /= sa; sb /= sa; }
					else { sr = sg = sb = 0.f; }
				}
				const float as = sat(sa) * opacity * m;
				if (mode == 0)
				{
					const float oma = 1.f - as;
					dst[i].r = sr * as + dst[i].r * oma;
					dst[i].g = sg * as + dst[i].g * oma;
					dst[i].b = sb * as + dst[i].b * oma;
					dst[i].a = as + dst[i].a * oma;
				}
				else
				{
					const float ab = dst[i].a;
					const float dr = (ab > 0.f) ? dst[i].r / ab : 0.f;
					const float dg = (ab > 0.f) ? dst[i].g / ab : 0.f;
					const float db = (ab > 0.f) ? dst[i].b / ab : 0.f;
					const float br = blendChannel(mode, sr, dr);
					const float bg = blendChannel(mode, sg, dg);
					const float bb = blendChannel(mode, sb, db);
					const float srr = sr * (1.f - ab) + br * ab;
					const float sgg = sg * (1.f - ab) + bg * ab;
					const float sbb = sb * (1.f - ab) + bb * ab;
					const float oma = 1.f - as;
					dst[i].r = srr * as + dst[i].r * oma;
					dst[i].g = sgg * as + dst[i].g * oma;
					dst[i].b = sbb * as + dst[i].b * oma;
					dst[i].a = as + ab * oma;
				}
			}
		}

		inline uint8_t linearToSrgbByte(const float v)
		{
			const float clamped = (v > 0.f) ? std::min(v, 1.f) : 0.f;
			const float srgb = (clamped <= 0.0031308f)
				? (12.92f * clamped)
				: (1.055f * std::pow(clamped, 1.f / 2.4f) - 0.055f);
			return static_cast<uint8_t>(std::lround(std::clamp(srgb, 0.f, 1.f) * 255.f));
		}

		struct StackTopItem
		{
			bool isGroup = false;
			int groupIndex = -1;
			int layerIndex = -1;
			std::vector<int> childLayers;
		};

		std::vector<StackTopItem> buildStackTopLevel(const StackSnapshot& stack)
		{
			std::vector<StackTopItem> items;
			const size_t numGroups = stack.groups.size();
			if (numGroups == 0)
			{
				items.reserve(stack.layers.size());
				for (int i = 0; i < static_cast<int>(stack.layers.size()); ++i)
					items.push_back({ false, -1, i, {} });
				return items;
			}

			std::unordered_map<uint64_t, int> groupIdxById;
			for (size_t g = 0; g < numGroups; ++g)
				groupIdxById[stack.groups[g].id] = static_cast<int>(g);

			std::vector<bool> groupHasChildren(numGroups, false);
			for (const LayerSnapshot& l : stack.layers)
			{
				if (l.groupId != 0)
				{
					auto it = groupIdxById.find(l.groupId);
					if (it != groupIdxById.end())
						groupHasChildren[it->second] = true;
				}
			}

			std::vector<bool> groupEmitted(numGroups, false);
			std::vector<int> groupItemIndex(numGroups, -1);
			size_t nextGroup = 0;
			const int numLayers = static_cast<int>(stack.layers.size());
			for (int i = 0; i < numLayers;)
			{
				while (nextGroup < numGroups)
				{
					if (groupEmitted[nextGroup]) { nextGroup++; continue; }
					if (!groupHasChildren[nextGroup] && stack.groups[nextGroup].insertPos <= i)
					{
						groupItemIndex[nextGroup] = static_cast<int>(items.size());
						items.push_back({ true, static_cast<int>(nextGroup), -1, {} });
						groupEmitted[nextGroup] = true;
						nextGroup++;
					}
					else
					{
						break;
					}
				}
				const uint64_t gid = stack.layers[i].groupId;
				auto it = (gid != 0) ? groupIdxById.find(gid) : groupIdxById.end();
				if (it == groupIdxById.end())
				{
					items.push_back({ false, -1, i, {} });
					i++;
				}
				else
				{
					const int gIdx = it->second;
					if (!groupEmitted[gIdx])
					{
						groupItemIndex[gIdx] = static_cast<int>(items.size());
						items.push_back({ true, gIdx, -1, {} });
						groupEmitted[gIdx] = true;
					}
					items[groupItemIndex[gIdx]].childLayers.push_back(i);
					i++;
				}
			}
			for (size_t g = 0; g < numGroups; ++g)
			{
				if (!groupEmitted[g])
					items.push_back({ true, static_cast<int>(g), -1, {} });
			}
			return items;
		}

		// --- Thumbnail cache & GPU lifecycle helpers ------------------------

		void cancelActiveRender(ElementBrowserState& browser)
		{
			browser.generation->fetch_add(1, std::memory_order_relaxed);
			browser.layerPlans.clear();
			browser.previewStack.reset();
			browser.currentPlanIndex = 0;
			browser.activeRenderKey.clear();
			browser.phase = ElementBrowserState::PreviewPhase::Idle;
		}

		void clearThumbnailCache(ElementBrowserState& browser)
		{
			for (auto& [k, entry] : browser.thumbnails)
			{
				if (entry.texture != 0)
					browser.texturesToDelete.push_back(entry.texture);
			}
			browser.thumbnails.clear();
			browser.anyTextureDirty = false;
		}

		void evictThumbnailsIfNeeded(ElementBrowserState& browser, const std::string& protectKey)
		{
			while (browser.thumbnails.size() > ElementBrowserState::kMaxThumbnailCache)
			{
				auto victim = browser.thumbnails.end();
				for (auto it = browser.thumbnails.begin(); it != browser.thumbnails.end(); ++it)
				{
					if (it->first == protectKey)
						continue;
					if (victim == browser.thumbnails.end() || it->second.lastUsedSeq < victim->second.lastUsedSeq)
						victim = it;
				}
				if (victim == browser.thumbnails.end())
					break;
				if (victim->second.texture != 0)
					browser.texturesToDelete.push_back(victim->second.texture);
				browser.thumbnails.erase(victim);
			}
		}

		void releasePreviewGpu(AppState& app)
		{
			ElementBrowserState& browser = app.elementBrowser;
			cancelActiveRender(browser);
			browser.hasPendingThumbnails = false;
			if (browser.previewLayerId != 0 && !browser.hasReleasedGpu)
			{
				GpuJob job;
				job.kind = GpuJob::Kind::Release;
				job.layer = browser.previewLayerId;
				app.gpu.submit(std::move(job));
				browser.hasReleasedGpu = true;
				browser.imgKernelRequested = false;
				browser.imgKernelReady = false;
				browser.compiledCode.clear();
				browser.compiledSpecFlags.clear();
				browser.compiledUseDouble = false;
			}
		}

		void flushPendingGlDeletesAndUploads(ElementBrowserState& browser)
		{
			if (!browser.texturesToDelete.empty())
			{
				glDeleteTextures(static_cast<GLsizei>(browser.texturesToDelete.size()), browser.texturesToDelete.data());
				browser.texturesToDelete.clear();
			}
			if (!browser.anyTextureDirty)
				return;

			for (auto& [key, entry] : browser.thumbnails)
			{
				if (!entry.textureDirty)
					continue;
				entry.textureDirty = false;
				const int w = entry.size.x;
				const int h = entry.size.y;
				const size_t expected = static_cast<size_t>(std::max(0, w)) * static_cast<size_t>(std::max(0, h)) * 4u;
				if (w <= 0 || h <= 0 || entry.rgba8.size() != expected)
					continue;

				if (entry.texture == 0)
				{
					glGenTextures(1, &entry.texture);
					glBindTexture(GL_TEXTURE_2D, entry.texture);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
					glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
				}
				else
				{
					glBindTexture(GL_TEXTURE_2D, entry.texture);
				}
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
				glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
				glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
				if (w != entry.texW || h != entry.texH)
				{
					glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, entry.rgba8.data());
					entry.texW = w;
					entry.texH = h;
				}
				else
				{
					glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, entry.rgba8.data());
				}
			}
			browser.anyTextureDirty = false;
		}

		std::string buildBaseSignature(const AppState& app, const BrowserCategory cat,
			const BrowserMappingAction mapAction, const int mapSlot)
		{
			std::ostringstream oss;
			oss << "cat=" << static_cast<int>(cat);
			if (cat == BrowserCategory::Parameters)
				return oss.str();

			const FractalLayer* lp = app.frameLayer;
			if (!lp && app.activeLayer >= 0 && app.activeLayer < static_cast<int>(app.layers.size()))
				lp = app.layers[app.activeLayer].get();
			if (!lp)
				return oss.str();

			const clFractal& cf = lp->cf;
			oss << "|lid=" << lp->id
				<< "|cseq=" << lp->compileSeq
				<< "|gen=" << lp->generation->load(std::memory_order_relaxed)
				<< "|frs=" << cf.frs.brightness << "," << cf.frs.gamma << "," << cf.frs.vibrancy
				<< "," << cf.frs.gammaThreshold << "," << cf.frs.highlightPower
				<< "|sz=" << cf.image.size.x << "x" << cf.image.size.y;
			if (cat == BrowserCategory::Mapping)
				oss << "|ma=" << static_cast<int>(mapAction) << "|ms=" << mapSlot;
			return oss.str();
		}

		clSize sourceAspectSize(const AppState& app, const BrowserCategory cat, const BrowserEntryItem* entry)
		{
			if (cat == BrowserCategory::Parameters && entry && entry->parameterStack && !entry->parameterStack->layers.empty())
			{
				const auto& f = entry->parameterStack->layers.front().fractal;
				if (f && f->image.size.x > 0 && f->image.size.y > 0)
					return f->image.size;
			}
			if (const FractalLayer* lp = app.frameLayer)
				return lp->cf.image.size;
			if (!app.layers.empty())
				return app.layers[0]->cf.image.size;
			return clSize(1280, 720);
		}

		clSize computeThumbRenderSize(const AppState& app, const BrowserCategory cat, const BrowserEntryItem& entry)
		{
			const clSize src = sourceAspectSize(app, cat, &entry);
			const float maxSide = static_cast<float>(ElementBrowserState::kThumbMaxSide);
			return paramExplorer::computePreviewSize(src, maxSide, maxSide, ElementBrowserState::kThumbMaxSide);
		}

		std::string makeThumbnailKey(const std::string& baseSig, const BrowserEntryItem& entry,
			const clSize& thumbSize, const uint64_t refreshEpoch)
		{
			std::ostringstream oss;
			oss << baseSig
				<< "|f=" << entry.filePath
				<< "|e=" << entry.name << "#" << entry.fragmentEntry
				<< "|sz=" << thumbSize.x << "x" << thumbSize.y
				<< "|ep=" << refreshEpoch;
			return oss.str();
		}

		std::string firstStatusError(const clFractal& cf, const std::string& fallbackFile)
		{
			if (cf.status.fractalFragmentStatus != 0)
				return cf.status.fractalFragmentMessage.empty()
					? ("Formula parse error (code " + std::to_string(cf.status.fractalFragmentStatus) + ")")
					: cf.status.fractalFragmentMessage;
			if (cf.status.outsideColoringFragmentStatus != 0)
				return cf.status.outsideColoringFragmentMessage.empty()
					? ("Outside coloring parse error (code " + std::to_string(cf.status.outsideColoringFragmentStatus) + ")")
					: cf.status.outsideColoringFragmentMessage;
			if (cf.status.insideColoringFragmentStatus != 0)
				return cf.status.insideColoringFragmentMessage.empty()
					? ("Inside coloring parse error (code " + std::to_string(cf.status.insideColoringFragmentStatus) + ")")
					: cf.status.insideColoringFragmentMessage;
			for (size_t i = 0; i < cf.status.mappingFragmentStatuses.size(); ++i)
			{
				if (cf.status.mappingFragmentStatuses[i] != 0)
				{
					const std::string& msg = (i < cf.status.mappingFragmentMessages.size())
						? cf.status.mappingFragmentMessages[i]
						: std::string();
					return msg.empty()
						? ("Mapping parse error (code " + std::to_string(cf.status.mappingFragmentStatuses[i]) + ")")
						: msg;
				}
			}
			return "Could not read fragment file: " + fallbackFile;
		}

		bool prepareLayerPlansForEntry(AppState& app,
			const BrowserCategory cat,
			const BrowserEntryItem& entry,
			const int mapSlot,
			const clSize& wantSize,
			std::vector<BrowserPreviewLayerPlan>& outPlans,
			std::shared_ptr<StackSnapshot>& outStack,
			std::string& outError)
		{
			outPlans.clear();
			outStack.reset();
			outError.clear();

			if (cat == BrowserCategory::Parameters)
			{
				if (!entry.parameterStack || entry.parameterStack->layers.empty())
				{
					outError = "Parameter entry contains no layers.";
					return false;
				}
				outStack = entry.parameterStack;
				const StackSnapshot& stack = *entry.parameterStack;
				std::unordered_map<uint64_t, bool> groupVisible;
				for (const GroupSnapshot& g : stack.groups)
					groupVisible[g.id] = g.visible;

				for (int i = 0; i < static_cast<int>(stack.layers.size()); ++i)
				{
					const LayerSnapshot& ls = stack.layers[static_cast<size_t>(i)];
					if (!ls.visible || !ls.fractal)
						continue;
					if (ls.groupId != 0)
					{
						auto it = groupVisible.find(ls.groupId);
						if (it != groupVisible.end() && !it->second)
							continue;
					}
					clFractal cf(*ls.fractal);
					cf.calcPurpose = 1;
					cf.image.size = wantSize;
					cf.image.updateComplexSubplane();
					const uint32_t maxSamples = (cf.mode >= 1) ? kMaxFlameThumbSamples : kMaxEscapeThumbSamples;
					const uint32_t srcTarget = std::max<uint32_t>(1u, fibonacci_number(cf.image.targetQuality));
					cf.image.resetStatus();
					cf.image.target_sample_count = std::min(srcTarget, maxSamples);

					if (!cf.makeCLCode(SAME_FILES))
					{
						outError = "Layer \"" + ls.name + "\": " + firstStatusError(cf, cf.fractalCLFragmentFile);
						outPlans.clear();
						return false;
					}
					BrowserPreviewLayerPlan plan;
					plan.specFlags = buildSpecializationFlags(cf);
					plan.targetSamples = cf.image.target_sample_count;
					plan.cf = std::make_shared<const clFractal>(std::move(cf));
					plan.stackLayerIndex = i;
					outPlans.push_back(std::move(plan));
				}
				return true;
			}

			const FractalLayer* active = activeLayerPtr(app);
			if (!active)
			{
				outError = "No active layer.";
				return false;
			}

			clFractal previewCf;
			if (!buildSubstitutedPreviewFractal(active->cf, cat, entry.filePath, entry.fragmentEntry,
				app.elementBrowser.mappingAction, mapSlot, previewCf, &outError))
			{
				if (outError.empty())
					outError = "Fragment parse error";
				return false;
			}
			previewCf.calcPurpose = 1;
			previewCf.image.size = wantSize;
			previewCf.image.updateComplexSubplane();
			const uint32_t maxSamples = (previewCf.mode >= 1) ? kMaxFlameThumbSamples : kMaxEscapeThumbSamples;
			const uint32_t mainTarget = std::max<uint32_t>(1u, fibonacci_number(previewCf.image.targetQuality));
			previewCf.image.resetStatus();
			previewCf.image.target_sample_count = std::min(mainTarget, maxSamples);

			BrowserPreviewLayerPlan plan;
			plan.specFlags = buildSpecializationFlags(previewCf);
			plan.targetSamples = previewCf.image.target_sample_count;
			plan.cf = std::make_shared<const clFractal>(std::move(previewCf));
			plan.stackLayerIndex = 0;
			outPlans.push_back(std::move(plan));
			return true;
		}

		void drawHoverPreviewTooltip(AppState& app,
			ElementBrowserState& browser,
			const BrowserCategory cat,
			const BrowserEntryItem& entry,
			const std::string& key,
			const clSize& thumbSize)
		{
			ImGui::BeginTooltip();
			ImGui::TextUnformatted(entry.name.c_str());
			const std::string fileOnly = std::filesystem::path(entry.filePath).filename().string();
			if (cat == BrowserCategory::Parameters)
				ImGui::TextDisabled("%s | %d layer%s", fileOnly.c_str(), entry.layerCount, entry.layerCount == 1 ? "" : "s");
			else
				ImGui::TextDisabled("%s", fileOnly.c_str());

			const clSize srcSize = sourceAspectSize(app, cat, &entry);
			const double aspect = std::clamp(
				static_cast<double>(std::max(1, srcSize.x)) / static_cast<double>(std::max(1, srcSize.y)),
				0.5, 2.2);
			float drawW = 240.f;
			float drawH = static_cast<float>(drawW / aspect);
			if (drawH > 200.f)
			{
				drawH = 200.f;
				drawW = static_cast<float>(drawH * aspect);
			}

			auto it = browser.thumbnails.find(key);
			if (it != browser.thumbnails.end())
			{
				it->second.lastUsedSeq = ++browser.lruCounter;
				if (it->second.hasError)
				{
					ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.f), "Preview error:");
					ImGui::PushTextWrapPos(280.f);
					ImGui::TextUnformatted(it->second.errorMessage.c_str());
					ImGui::PopTextWrapPos();
				}
				else if (it->second.texture != 0)
				{
					ImGui::Image((ImTextureID)(intptr_t)it->second.texture, ImVec2(drawW, drawH));
				}
				else
				{
					ImGui::TextDisabled("Preparing preview...");
				}
			}
			else
			{
				const ImVec2 boxPos = ImGui::GetCursorScreenPos();
				ImGui::Dummy(ImVec2(drawW, drawH));
				ImDrawList* dl = ImGui::GetWindowDrawList();
				const ImVec2 boxMax(boxPos.x + drawW, boxPos.y + drawH);
				dl->AddRectFilled(boxPos, boxMax, IM_COL32(22, 24, 30, 255), 3.f);
				dl->AddRect(boxPos, boxMax, IM_COL32(70, 76, 88, 255), 3.f);
				const char* statusTxt = "Queued...";
				if (browser.activeRenderKey == key)
				{
					statusTxt = (browser.phase == ElementBrowserState::PreviewPhase::Compiling ||
						browser.phase == ElementBrowserState::PreviewPhase::NeedImgKernel)
						? "Compiling..."
						: "Rendering...";
				}
				const ImVec2 ts = ImGui::CalcTextSize(statusTxt);
				dl->AddText(ImVec2(boxPos.x + 0.5f * (drawW - ts.x), boxPos.y + 0.5f * (drawH - ts.y)),
					IM_COL32(170, 178, 190, 255), statusTxt);
			}
			(void)thumbSize;
			ImGui::EndTooltip();
		}

		void drawParameterCollectionModal(AppState& app)
		{
			ElementBrowserState& browser = app.elementBrowser;
			constexpr const char* kPopupId = "Save to Parameter File";
			if (browser.collectionModalOpen && !ImGui::IsPopupOpen(kPopupId))
				ImGui::OpenPopup(kPopupId);

			if (const ImGuiViewport* vp = ImGui::GetMainViewport())
			{
				ImGui::SetNextWindowViewport(vp->ID);
				ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
			}

			bool open = true;
			const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;
			if (ImGui::BeginPopupModal(kPopupId, &open, flags))
			{
				ImGui::TextUnformatted(browser.collectionModalAppend
					? "Enter a name for this fractal entry to append to a .clf parameter file:"
					: "Enter a name for this fractal entry in the new .clf collection file:");
				ImGui::Spacing();
				ImGui::SetNextItemWidth(320.f);
				if (ImGui::IsWindowAppearing())
					ImGui::SetKeyboardFocusHere();
				const bool enterPressed = ImGui::InputText("##entry_name", browser.collectionEntryNameBuf,
					sizeof(browser.collectionEntryNameBuf), ImGuiInputTextFlags_EnterReturnsTrue);
				ImGui::Spacing();
				ImGui::Separator();
				ImGui::Spacing();

				const bool validName = (browser.collectionEntryNameBuf[0] != '\0');
				bool doChooseFile = enterPressed && validName;

				ImGui::BeginDisabled(!validName);
				if (ImGui::Button(browser.collectionModalAppend ? "Choose File..." : "Save As...", ImVec2(120.f, 0.f)))
					doChooseFile = true;
				ImGui::EndDisabled();
				ImGui::SameLine();
				if (ImGui::Button("Cancel", ImVec2(100.f, 0.f)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				{
					browser.collectionModalOpen = false;
					ImGui::CloseCurrentPopup();
				}

				if (doChooseFile)
				{
					const std::string entryName(browser.collectionEntryNameBuf);
					bool success = false;
					std::string path;
					saveFileDialog(path, success, "clf",
						browser.collectionModalAppend ? "GPUtopia Parameter Files (*.clf)" : "GPUtopia Parameter Collection (*.clf)",
						entryName);
					if (success)
					{
						path = ensureClfExtension(path);
						std::string errMsg;
						const bool ok = browser.collectionModalAppend
							? stackFile::appendToParameterFile(app, path, entryName, &errMsg)
							: stackFile::saveCollectionToPath(app, path, entryName, &errMsg);
						if (!ok)
						{
							showErrorMessage("Save parameter file", errMsg.empty() ? ("Could not write " + path) : errMsg);
						}
						else
						{
							BrowserCategoryView& pView = browser.views[static_cast<int>(BrowserCategory::Parameters)];
							if (pView.initialized)
							{
								pView.dirDirty = true;
								if (samePath(pView.selectedMultiFilePath, path) || samePath(pView.selectedFilePath, path))
									selectFile(BrowserCategory::Parameters, pView, path, entryName);
							}
							browser.refreshEpoch++;
							browser.collectionModalOpen = false;
							ImGui::CloseCurrentPopup();
						}
					}
				}

				if (browser.collectionModalOpen && !open)
				{
					browser.collectionModalOpen = false;
					ImGui::CloseCurrentPopup();
				}
				ImGui::EndPopup();
			}
		}
	}

	// =========================================================================
	// Pure helpers
	// =========================================================================

	const char* categoryLabel(const BrowserCategory cat)
	{
		switch (cat)
		{
		case BrowserCategory::Formula:         return "Formula";
		case BrowserCategory::OutsideColoring: return "Outside";
		case BrowserCategory::InsideColoring:  return "Inside";
		case BrowserCategory::Mapping:         return "Mapping";
		case BrowserCategory::Parameters:      return "Parameters";
		case BrowserCategory::Count:           break;
		}
		return "Formula";
	}

	fragment::Kind categoryToFragmentKind(const BrowserCategory cat)
	{
		switch (cat)
		{
		case BrowserCategory::Formula:         return fragment::Kind::Formula;
		case BrowserCategory::OutsideColoring:
		case BrowserCategory::InsideColoring:  return fragment::Kind::Coloring;
		case BrowserCategory::Mapping:         return fragment::Kind::Mapping;
		case BrowserCategory::Parameters:
		case BrowserCategory::Count:           break;
		}
		return fragment::Kind::Formula;
	}

	std::string defaultDirectoryForCategory(const BrowserCategory cat)
	{
		std::error_code ec;
		const auto tryRel = [&](const char* rel) -> std::string {
			if (std::filesystem::exists(rel, ec) && std::filesystem::is_directory(rel, ec))
				return (std::filesystem::current_path(ec) / rel).generic_string();
			return std::filesystem::current_path(ec).generic_string();
		};
		switch (cat)
		{
		case BrowserCategory::Formula:         return tryRel("clFragments/fractalFormulas");
		case BrowserCategory::OutsideColoring:
		case BrowserCategory::InsideColoring:  return tryRel("clFragments/coloringAlgorithms");
		case BrowserCategory::Mapping:         return tryRel("clFragments/mappings");
		case BrowserCategory::Parameters:
		case BrowserCategory::Count:           return std::filesystem::current_path(ec).generic_string();
		}
		return std::filesystem::current_path(ec).generic_string();
	}

	bool buildSubstitutedPreviewFractal(const clFractal& base,
		const BrowserCategory category,
		const std::string& filePath,
		const std::string& fragmentEntry,
		const BrowserMappingAction mappingAction,
		const int mappingSlotIndex,
		clFractal& out,
		std::string* outError)
	{
		out = base;
		out.paramsFractalFile = out.fractalCLFragmentFile;
		out.paramsFractalEntry = out.fractalCLFragmentEntry;
		out.paramsInsideFile = out.insideColoringCLFragmentFile;
		out.paramsInsideEntry = out.insideColoringCLFragmentEntry;
		out.paramsOutsideFile = out.outsideColoringCLFragmentFile;
		out.paramsOutsideEntry = out.outsideColoringCLFragmentEntry;
		for (MappingSlot& s : out.mappings)
		{
			s.paramsFile = s.fragmentFile;
			s.paramsEntry = s.fragmentEntry;
		}

		switch (category)
		{
		case BrowserCategory::Formula:
			out.fractalCLFragmentFile = filePath;
			out.fractalCLFragmentEntry = fragmentEntry;
			break;
		case BrowserCategory::OutsideColoring:
			out.outsideColoringCLFragmentFile = filePath;
			out.outsideColoringCLFragmentEntry = fragmentEntry;
			break;
		case BrowserCategory::InsideColoring:
			out.insideColoringCLFragmentFile = filePath;
			out.insideColoringCLFragmentEntry = fragmentEntry;
			break;
		case BrowserCategory::Mapping:
			if (mappingAction == BrowserMappingAction::Replace &&
				mappingSlotIndex >= 0 &&
				mappingSlotIndex < static_cast<int>(out.mappings.size()))
			{
				out.mappings[static_cast<size_t>(mappingSlotIndex)].fragmentFile = filePath;
				out.mappings[static_cast<size_t>(mappingSlotIndex)].fragmentEntry = fragmentEntry;
				out.mappings[static_cast<size_t>(mappingSlotIndex)].enabled = true;
			}
			else
			{
				MappingSlot slot;
				slot.fragmentFile = filePath;
				slot.fragmentEntry = fragmentEntry;
				slot.enabled = true;
				out.mappings.push_back(std::move(slot));
			}
			break;
		case BrowserCategory::Parameters:
		case BrowserCategory::Count:
			if (outError) *outError = "Unsupported substitution category";
			return false;
		}

		if (!out.makeCLCode(NEW_FILES))
		{
			if (outError)
				*outError = firstStatusError(out, filePath);
			return false;
		}
		return true;
	}

	std::vector<uint8_t> halfImageToSrgbRgba8(const std::vector<HalfColor>& src)
	{
		std::vector<uint8_t> out(src.size() * 4u, 255u);
		for (size_t i = 0; i < src.size(); ++i)
		{
			const color c = halfToColor(src[i]);
			const float a = sat(c.a);
			out[i * 4 + 0] = linearToSrgbByte(c.r * a);
			out[i * 4 + 1] = linearToSrgbByte(c.g * a);
			out[i * 4 + 2] = linearToSrgbByte(c.b * a);
			out[i * 4 + 3] = 255u;
		}
		return out;
	}

	std::vector<uint8_t> compositePreviewStackToRgba8(const StackSnapshot& stack,
		const std::vector<BrowserPreviewLayerPlan>& plans,
		const clSize& size)
	{
		const size_t pixels = static_cast<size_t>(std::max(0, size.x)) * static_cast<size_t>(std::max(0, size.y));
		if (pixels == 0)
			return {};

		std::unordered_map<int, const std::vector<HalfColor>*> planImages;
		for (const BrowserPreviewLayerPlan& p : plans)
		{
			if (p.imageHalf.size() == pixels)
				planImages[p.stackLayerIndex] = &p.imageHalf;
		}

		auto halfToStraight = [pixels](const std::vector<HalfColor>& img) {
			std::vector<PremulPixel> out(pixels);
			for (size_t i = 0; i < pixels; ++i)
			{
				const color c = halfToColor(img[i]);
				out[i] = { c.r, c.g, c.b, c.a };
			}
			return out;
		};

		auto multiplyMask = [pixels](std::vector<float>& accum, bool& hasMask, const std::vector<HalfColor>& img) {
			if (!hasMask)
			{
				accum.resize(pixels);
				for (size_t i = 0; i < pixels; ++i)
					accum[i] = sat(halfToFloat(img[i].a));
				hasMask = true;
			}
			else
			{
				for (size_t i = 0; i < pixels; ++i)
					accum[i] *= sat(halfToFloat(img[i].a));
			}
		};

		std::vector<PremulPixel> accum(pixels);
		const std::vector<StackTopItem> topLevel = buildStackTopLevel(stack);

		std::vector<float> pendingMask;
		bool hasPendingMask = false;

		for (const StackTopItem& item : topLevel)
		{
			if (!item.isGroup)
			{
				const LayerSnapshot& L = stack.layers[static_cast<size_t>(item.layerIndex)];
				if (!L.visible)
					continue;
				auto imgIt = planImages.find(item.layerIndex);
				if (L.isMask)
				{
					if (imgIt != planImages.end())
						multiplyMask(pendingMask, hasPendingMask, *imgIt->second);
					continue;
				}
				if (imgIt != planImages.end())
				{
					const std::vector<PremulPixel> straight = halfToStraight(*imgIt->second);
					blendIntoBuffer(accum, straight, hasPendingMask ? &pendingMask : nullptr,
						static_cast<int>(L.blend), L.opacity, /*srcPremultiplied=*/false);
				}
				hasPendingMask = false;
			}
			else
			{
				const GroupSnapshot& G = stack.groups[static_cast<size_t>(item.groupIndex)];
				if (!G.visible)
				{
					hasPendingMask = false;
					continue;
				}
				std::vector<float> groupOuterMask = hasPendingMask ? pendingMask : std::vector<float>{};
				const bool hasOuterMask = hasPendingMask;
				hasPendingMask = false;

				const bool passThrough = (G.blend == BlendMode::PassThrough);
				std::vector<PremulPixel> grp = passThrough ? accum : std::vector<PremulPixel>(pixels);
				std::vector<float> childMask;
				bool hasChildMask = false;
				for (const int childIdx : item.childLayers)
				{
					const LayerSnapshot& L = stack.layers[static_cast<size_t>(childIdx)];
					if (!L.visible)
						continue;
					auto imgIt = planImages.find(childIdx);
					if (L.isMask)
					{
						if (imgIt != planImages.end())
							multiplyMask(childMask, hasChildMask, *imgIt->second);
						continue;
					}
					if (imgIt != planImages.end())
					{
						const std::vector<PremulPixel> straight = halfToStraight(*imgIt->second);
						blendIntoBuffer(grp, straight, hasChildMask ? &childMask : nullptr,
							static_cast<int>(L.blend), L.opacity, /*srcPremultiplied=*/false);
					}
					hasChildMask = false;
				}

				if (passThrough)
				{
					if (G.opacity < 1.f || hasOuterMask)
					{
						blendIntoBuffer(accum, grp, hasOuterMask ? &groupOuterMask : nullptr,
							/*mode=*/-1, G.opacity, /*srcPremultiplied=*/true);
					}
					else
					{
						accum = std::move(grp);
					}
				}
				else
				{
					blendIntoBuffer(accum, grp, hasOuterMask ? &groupOuterMask : nullptr,
						static_cast<int>(G.blend), G.opacity, /*srcPremultiplied=*/true);
				}
			}
		}

		std::vector<uint8_t> out(pixels * 4u, 255u);
		for (size_t i = 0; i < pixels; ++i)
		{
			out[i * 4 + 0] = linearToSrgbByte(accum[i].r);
			out[i * 4 + 1] = linearToSrgbByte(accum[i].g);
			out[i * 4 + 2] = linearToSrgbByte(accum[i].b);
			out[i * 4 + 3] = 255u;
		}
		return out;
	}

	void scanDirectory(const BrowserCategory cat, BrowserCategoryView& view)
	{
		view.files.clear();
		view.dirDirty = false;
		if (view.currentDir.empty())
			view.currentDir = normalizeDirPath(defaultDirectoryForCategory(cat));
		copyToBuf(view.dirBuf, sizeof(view.dirBuf), view.currentDir);

		std::error_code ec;
		const std::filesystem::path dirPath(view.currentDir);
		if (!std::filesystem::exists(dirPath, ec) || !std::filesystem::is_directory(dirPath, ec))
			return;

		const std::string wantExt = (cat == BrowserCategory::Parameters) ? ".clf" : ".cl";
		const fragment::Kind expectedKind = categoryToFragmentKind(cat);

		std::vector<BrowserFileItem> dirs;
		std::vector<BrowserFileItem> files;

		for (const auto& entry : std::filesystem::directory_iterator(dirPath, std::filesystem::directory_options::skip_permission_denied, ec))
		{
			std::error_code itemEc;
			const bool isDir = entry.is_directory(itemEc);
			if (itemEc) continue;
			const std::string name = entry.path().filename().string();
			if (name.empty() || name[0] == '.')
				continue;

			if (isDir)
			{
				BrowserFileItem item;
				item.name = name;
				item.fullPath = entry.path().generic_string();
				item.isDirectory = true;
				dirs.push_back(std::move(item));
				continue;
			}

			if (!entry.is_regular_file(itemEc) || itemEc)
				continue;
			std::string ext = entry.path().extension().string();
			ext = toLowerAscii(ext);
			if (ext != wantExt)
				continue;

			BrowserFileItem item;
			item.name = name;
			item.fullPath = entry.path().generic_string();
			item.isDirectory = false;

			if (cat == BrowserCategory::Parameters)
			{
				try
				{
					const stackFile::ParameterFileResult res = stackFile::loadParameterFile(item.fullPath);
					item.isMultiEntry = res.isCollection;
					item.entryCount = static_cast<int>(res.entries.size());
					item.compatibleCount = item.entryCount;
					item.entryNames.reserve(res.entries.size());
					for (const auto& pe : res.entries)
						item.entryNames.push_back(pe.name);
				}
				catch (const std::exception&)
				{
					item.hasError = true;
				}
			}
			else
			{
				const std::string src = readCLFragmentFromFile(item.fullPath);
				const fragment::FileIndex idx = fragment::indexFile(src);
				item.isMultiEntry = idx.isMultiEntry;
				item.hasError = (idx.status != fragment::Ok);
				item.entryCount = static_cast<int>(idx.entries.size());
				item.entryNames.reserve(idx.entries.size());
				for (const fragment::FileEntry& fe : idx.entries)
				{
					if (fragment::kindMatches(fe.detectedKind, expectedKind))
						item.compatibleCount++;
					if (!fe.name.empty())
						item.entryNames.push_back(fe.name);
				}
			}
			files.push_back(std::move(item));
		}

		auto alphaLess = [](const BrowserFileItem& a, const BrowserFileItem& b) {
			return toLowerAscii(a.name) < toLowerAscii(b.name);
		};
		std::sort(dirs.begin(), dirs.end(), alphaLess);
		std::sort(files.begin(), files.end(), alphaLess);

		view.files.reserve(dirs.size() + files.size());
		for (auto& d : dirs) view.files.push_back(std::move(d));
		for (auto& f : files) view.files.push_back(std::move(f));
	}

	void populateSingleEntryFiles(const BrowserCategory cat, BrowserCategoryView& view,
		const std::string& preferredFilePath)
	{
		view.selectedMultiFilePath.clear();
		view.entries.clear();
		view.entryWarnings.clear();
		view.entryError.clear();
		view.selectedEntryIndex = -1;
		view.selectedFilePath.clear();

		const fragment::Kind expectedKind = categoryToFragmentKind(cat);
		for (const BrowserFileItem& f : view.files)
		{
			if (f.isDirectory || f.isMultiEntry)
				continue;

			if (cat == BrowserCategory::Parameters)
			{
				if (f.hasError)
					continue;
				try
				{
					stackFile::ParameterFileResult res = stackFile::loadParameterFile(f.fullPath);
					if (res.entries.empty())
						continue;
					BrowserEntryItem item;
					item.name = res.entries[0].name;
					item.filePath = f.fullPath;
					item.compatible = true;
					item.layerCount = static_cast<int>(res.entries[0].stack.layers.size());
					item.parameterStack = std::make_shared<StackSnapshot>(std::move(res.entries[0].stack));
					view.entries.push_back(std::move(item));
				}
				catch (const std::exception&)
				{
					// Skip unreadable single-entry .clf files in folder listing.
				}
			}
			else
			{
				const std::string src = readCLFragmentFromFile(f.fullPath);
				const fragment::FileIndex idx = fragment::indexFile(src);
				BrowserEntryItem item;
				item.name = std::filesystem::path(f.fullPath).stem().string();
				item.filePath = f.fullPath;
				item.fragmentEntry.clear();
				item.detectedKind = (!idx.entries.empty())
					? idx.entries[0].detectedKind
					: fragment::DetectedKind::Unknown;
				item.compatible = (idx.status == fragment::Ok) &&
					fragment::kindMatches(item.detectedKind, expectedKind);
				view.entries.push_back(std::move(item));
			}
		}

		if (view.entries.empty())
			return;

		if (!preferredFilePath.empty())
		{
			for (int i = 0; i < static_cast<int>(view.entries.size()); ++i)
			{
				if (samePath(view.entries[static_cast<size_t>(i)].filePath, preferredFilePath))
				{
					view.selectedEntryIndex = i;
					view.selectedFilePath = view.entries[static_cast<size_t>(i)].filePath;
					return;
				}
			}
		}
		for (int i = 0; i < static_cast<int>(view.entries.size()); ++i)
		{
			if (view.entries[static_cast<size_t>(i)].compatible)
			{
				view.selectedEntryIndex = i;
				view.selectedFilePath = view.entries[static_cast<size_t>(i)].filePath;
				return;
			}
		}
		view.selectedEntryIndex = 0;
		view.selectedFilePath = view.entries[0].filePath;
	}

	bool selectFile(const BrowserCategory cat, BrowserCategoryView& view, const std::string& filePath,
		const std::string& preferredEntry)
	{
		view.entries.clear();
		view.entryWarnings.clear();
		view.entryError.clear();
		view.selectedEntryIndex = -1;
		view.selectedFilePath = filePath;

		if (filePath.empty())
		{
			view.selectedMultiFilePath.clear();
			return false;
		}

		if (cat == BrowserCategory::Parameters)
		{
			try
			{
				stackFile::ParameterFileResult res = stackFile::loadParameterFile(filePath);
				if (!res.isCollection)
				{
					// Single-entry .clf: show all single-entry files in the folder if scanned,
					// highlighting this one.
					view.selectedMultiFilePath.clear();
					bool foundInFolder = false;
					for (const BrowserFileItem& f : view.files)
					{
						if (!f.isDirectory && !f.isMultiEntry && samePath(f.fullPath, filePath))
						{
							foundInFolder = true;
							break;
						}
					}
					if (foundInFolder)
					{
						populateSingleEntryFiles(cat, view, filePath);
						return view.selectedEntryIndex >= 0;
					}
					// Standalone fallback when directory wasn't scanned.
					for (auto& pe : res.entries)
					{
						BrowserEntryItem item;
						item.name = pe.name;
						item.filePath = filePath;
						item.compatible = true;
						item.layerCount = static_cast<int>(pe.stack.layers.size());
						item.parameterStack = std::make_shared<StackSnapshot>(std::move(pe.stack));
						view.entries.push_back(std::move(item));
					}
					if (!view.entries.empty())
						view.selectedEntryIndex = 0;
					return view.selectedEntryIndex >= 0;
				}

				view.selectedMultiFilePath = filePath;
				view.entryWarnings = std::move(res.warnings);
				view.entries.reserve(res.entries.size());
				for (auto& pe : res.entries)
				{
					BrowserEntryItem item;
					item.name = pe.name;
					item.filePath = filePath;
					item.compatible = true;
					item.layerCount = static_cast<int>(pe.stack.layers.size());
					item.parameterStack = std::make_shared<StackSnapshot>(std::move(pe.stack));
					view.entries.push_back(std::move(item));
				}
			}
			catch (const std::exception& e)
			{
				view.selectedMultiFilePath = filePath;
				view.entryError = e.what();
				return false;
			}
		}
		else
		{
			std::ifstream testIn(filePath);
			if (!testIn.good())
			{
				view.selectedMultiFilePath = filePath;
				view.entryError = "Could not open file";
				return false;
			}
			std::stringstream ss;
			ss << testIn.rdbuf();
			const fragment::FileIndex idx = fragment::indexFile(ss.str());
			if (idx.status != fragment::Ok)
			{
				view.selectedMultiFilePath = filePath;
				view.entryWarnings = idx.warnings;
				view.entryError = idx.message.empty() ? "Malformed fragment file" : idx.message;
				return false;
			}

			if (!idx.isMultiEntry)
			{
				// Single-entry .cl: display all single-entry files in the folder with this file selected.
				view.selectedMultiFilePath.clear();
				bool foundInFolder = false;
				for (const BrowserFileItem& f : view.files)
				{
					if (!f.isDirectory && !f.isMultiEntry && samePath(f.fullPath, filePath))
					{
						foundInFolder = true;
						break;
					}
				}
				if (foundInFolder)
				{
					populateSingleEntryFiles(cat, view, filePath);
					return view.selectedEntryIndex >= 0;
				}
				// Standalone fallback when scanDirectory wasn't called.
				const fragment::Kind expectedKind = categoryToFragmentKind(cat);
				const std::string stem = std::filesystem::path(filePath).stem().string();
				BrowserEntryItem item;
				item.name = stem;
				item.filePath = filePath;
				item.fragmentEntry.clear();
				item.detectedKind = !idx.entries.empty() ? idx.entries[0].detectedKind : fragment::DetectedKind::Unknown;
				item.compatible = fragment::kindMatches(item.detectedKind, expectedKind);
				view.entries.push_back(std::move(item));
				view.selectedEntryIndex = 0;
				return true;
			}

			view.selectedMultiFilePath = filePath;
			view.entryWarnings = idx.warnings;
			const fragment::Kind expectedKind = categoryToFragmentKind(cat);
			const std::string stem = std::filesystem::path(filePath).stem().string();
			view.entries.reserve(idx.entries.size());
			for (const fragment::FileEntry& fe : idx.entries)
			{
				BrowserEntryItem item;
				item.name = fe.name.empty() ? stem : fe.name;
				item.filePath = filePath;
				item.fragmentEntry = fe.name;
				item.detectedKind = fe.detectedKind;
				item.compatible = fragment::kindMatches(fe.detectedKind, expectedKind);
				view.entries.push_back(std::move(item));
			}
		}

		if (view.entries.empty())
			return false;

		if (!preferredEntry.empty())
		{
			for (int i = 0; i < static_cast<int>(view.entries.size()); ++i)
			{
				if (view.entries[static_cast<size_t>(i)].name == preferredEntry ||
					view.entries[static_cast<size_t>(i)].fragmentEntry == preferredEntry)
				{
					view.selectedEntryIndex = i;
					view.selectedFilePath = view.entries[static_cast<size_t>(i)].filePath;
					return true;
				}
			}
		}
		for (int i = 0; i < static_cast<int>(view.entries.size()); ++i)
		{
			if (view.entries[static_cast<size_t>(i)].compatible)
			{
				view.selectedEntryIndex = i;
				view.selectedFilePath = view.entries[static_cast<size_t>(i)].filePath;
				return true;
			}
		}
		view.selectedEntryIndex = 0;
		view.selectedFilePath = view.entries[0].filePath;
		return true;
	}

	bool applySelection(AppState& app)
	{
		ElementBrowserState& browser = app.elementBrowser;
		BrowserCategoryView& view = browser.views[static_cast<int>(browser.category)];
		if (view.selectedEntryIndex < 0 ||
			view.selectedEntryIndex >= static_cast<int>(view.entries.size()))
		{
			return false;
		}
		const BrowserEntryItem& entry = view.entries[static_cast<size_t>(view.selectedEntryIndex)];
		if (entry.filePath.empty())
			return false;

		if (browser.category == BrowserCategory::Parameters)
		{
			if (!entry.parameterStack)
				return false;
			StackSnapshot fresh = cloneStackWithFreshIds(*entry.parameterStack);
			if (browser.parameterAction == BrowserParameterAction::ImportAsLayer)
				stackFile::requestImport(app, std::move(fresh));
			else
				stackFile::requestReplace(app, std::move(fresh), true);

			if (!browser.keepOpenAfterApply)
				close(app);
			return true;
		}

		const std::vector<FractalLayer*> selected = targetSelectedLayers(app);
		if (selected.empty())
			return false;

		switch (browser.category)
		{
		case BrowserCategory::Formula:
			for (FractalLayer* lp : selected)
			{
				lp->cf.fractalCLFragmentFile = entry.filePath;
				lp->cf.fractalCLFragmentEntry = entry.fragmentEntry;
			}
			multiEdit::markChangedAll(selected, Change::Fragments);
			break;
		case BrowserCategory::OutsideColoring:
			for (FractalLayer* lp : selected)
			{
				lp->cf.outsideColoringCLFragmentFile = entry.filePath;
				lp->cf.outsideColoringCLFragmentEntry = entry.fragmentEntry;
			}
			multiEdit::markChangedAll(selected, Change::Fragments);
			break;
		case BrowserCategory::InsideColoring:
			for (FractalLayer* lp : selected)
			{
				lp->cf.insideColoringCLFragmentFile = entry.filePath;
				lp->cf.insideColoringCLFragmentEntry = entry.fragmentEntry;
			}
			multiEdit::markChangedAll(selected, Change::Fragments);
			break;
		case BrowserCategory::Mapping:
		{
			const int slotIdx = resolvedMappingSlot(selected);
			if (browser.mappingAction == BrowserMappingAction::Replace && slotIdx >= 0)
			{
				for (FractalLayer* lp : selected)
				{
					lp->cf.mappings[static_cast<size_t>(slotIdx)].fragmentFile = entry.filePath;
					lp->cf.mappings[static_cast<size_t>(slotIdx)].fragmentEntry = entry.fragmentEntry;
					lp->cf.mappings[static_cast<size_t>(slotIdx)].enabled = true;
				}
			}
			else
			{
				for (FractalLayer* lp : selected)
				{
					MappingSlot slot;
					slot.fragmentFile = entry.filePath;
					slot.fragmentEntry = entry.fragmentEntry;
					slot.enabled = true;
					lp->cf.mappings.push_back(std::move(slot));
					lp->selectedMapping = static_cast<int>(lp->cf.mappings.size()) - 1;
				}
			}
			multiEdit::markChangedAll(selected, Change::Fragments);
			break;
		}
		case BrowserCategory::Parameters:
		case BrowserCategory::Count:
			return false;
		}

		if (!browser.keepOpenAfterApply)
			close(app);
		return true;
	}

	// =========================================================================
	// High-level UI entry points
	// =========================================================================

	void open(AppState& app, const BrowserCategory cat,
		const BrowserMappingAction mappingAction, const BrowserParameterAction paramAction)
	{
		ElementBrowserState& browser = app.elementBrowser;
		browser.open = true;
		browser.focusWindow = true;
		browser.category = cat;
		if (cat == BrowserCategory::Mapping)
			browser.mappingAction = mappingAction;
		if (cat == BrowserCategory::Parameters)
			browser.parameterAction = paramAction;

		BrowserCategoryView& view = browser.views[static_cast<int>(cat)];
		ensureCategoryInitialized(cat, view);
		if (view.dirDirty)
			scanDirectory(cat, view);

		if (view.entries.empty())
		{
			std::string curFile, curEntry;
			if (const FractalLayer* active = activeLayerPtr(app))
			{
				if (cat == BrowserCategory::Formula)
				{
					curFile = active->cf.fractalCLFragmentFile;
					curEntry = active->cf.fractalCLFragmentEntry;
				}
				else if (cat == BrowserCategory::OutsideColoring)
				{
					curFile = active->cf.outsideColoringCLFragmentFile;
					curEntry = active->cf.outsideColoringCLFragmentEntry;
				}
				else if (cat == BrowserCategory::InsideColoring)
				{
					curFile = active->cf.insideColoringCLFragmentFile;
					curEntry = active->cf.insideColoringCLFragmentEntry;
				}
				else if (cat == BrowserCategory::Mapping && !active->cf.mappings.empty())
				{
					const int idx = std::clamp(active->selectedMapping, 0, static_cast<int>(active->cf.mappings.size()) - 1);
					curFile = active->cf.mappings[static_cast<size_t>(idx)].fragmentFile;
					curEntry = active->cf.mappings[static_cast<size_t>(idx)].fragmentEntry;
				}
			}
			if (!curFile.empty() && std::filesystem::exists(curFile))
			{
				selectFile(cat, view, curFile, curEntry);
				view.scrollToSelectedFile = true;
				view.scrollToSelectedEntry = true;
			}
			else
			{
				populateSingleEntryFiles(cat, view);
			}
		}
	}

	void openOnFile(AppState& app, const BrowserCategory cat, const std::string& filePath,
		const BrowserMappingAction mappingAction, const BrowserParameterAction paramAction)
	{
		ElementBrowserState& browser = app.elementBrowser;
		browser.open = true;
		browser.focusWindow = true;
		browser.category = cat;
		if (cat == BrowserCategory::Mapping)
			browser.mappingAction = mappingAction;
		if (cat == BrowserCategory::Parameters)
			browser.parameterAction = paramAction;

		BrowserCategoryView& view = browser.views[static_cast<int>(cat)];
		view.initialized = true;
		std::error_code ec;
		const std::filesystem::path absPath = std::filesystem::weakly_canonical(std::filesystem::path(filePath), ec);
		const std::filesystem::path p = ec ? std::filesystem::path(filePath) : absPath;
		if (p.has_parent_path() && !p.parent_path().empty())
			view.currentDir = normalizeDirPath(p.parent_path().string());
		else
			view.currentDir = normalizeDirPath(defaultDirectoryForCategory(cat));
		copyToBuf(view.dirBuf, sizeof(view.dirBuf), view.currentDir);
		scanDirectory(cat, view);
		selectFile(cat, view, p.generic_string());
		view.scrollToSelectedFile = true;
		view.scrollToSelectedEntry = true;
	}

	void close(AppState& app)
	{
		ElementBrowserState& browser = app.elementBrowser;
		browser.open = false;
		browser.hoveredEntryIndex = -1;
		browser.visibleEntryIndices.clear();
		browser.allFilteredEntryIndices.clear();
		releasePreviewGpu(app);
	}

	void openAppendParameterModal(AppState& app)
	{
		ElementBrowserState& browser = app.elementBrowser;
		std::string defaultName = "Untitled";
		if (const FractalLayer* active = activeLayerPtr(app); active && !active->cf.name.empty())
			defaultName = active->cf.name;
		copyToBuf(browser.collectionEntryNameBuf, sizeof(browser.collectionEntryNameBuf), defaultName);
		browser.collectionModalAppend = true;
		browser.collectionModalOpen = true;
		app.viewportNeedsRefresh = true;
	}

	void openSaveCollectionModal(AppState& app)
	{
		ElementBrowserState& browser = app.elementBrowser;
		std::string defaultName = "Untitled";
		if (const FractalLayer* active = activeLayerPtr(app); active && !active->cf.name.empty())
			defaultName = active->cf.name;
		copyToBuf(browser.collectionEntryNameBuf, sizeof(browser.collectionEntryNameBuf), defaultName);
		browser.collectionModalAppend = false;
		browser.collectionModalOpen = true;
		app.viewportNeedsRefresh = true;
	}

	// =========================================================================
	// 2-Column Browser Window UI (Files | List or Thumbnail Grid)
	// =========================================================================

	bool drawBrowserWindow(AppState& app)
	{
		drawParameterCollectionModal(app);

		ElementBrowserState& browser = app.elementBrowser;
		if (!browser.open)
			return false;

		flushPendingGlDeletesAndUploads(browser);

		auto initAndPopulateView = [](const BrowserCategory c, BrowserCategoryView& v) {
			ensureCategoryInitialized(c, v);
			if (v.dirDirty)
			{
				scanDirectory(c, v);
				if (!v.selectedMultiFilePath.empty() && std::filesystem::exists(v.selectedMultiFilePath))
					selectFile(c, v, v.selectedMultiFilePath);
				else
					populateSingleEntryFiles(c, v, v.selectedFilePath);
			}
			else if (v.entries.empty() && v.selectedMultiFilePath.empty() && v.entryError.empty())
			{
				populateSingleEntryFiles(c, v, v.selectedFilePath);
			}
		};

		initAndPopulateView(browser.category, browser.views[static_cast<int>(browser.category)]);

		ImGui::SetNextWindowSize(ImVec2(880.f, 560.f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSizeConstraints(ImVec2(540.f, 340.f), ImVec2(1920.f, 1400.f));
		if (browser.focusWindow)
		{
			ImGui::SetNextWindowFocus();
			browser.focusWindow = false;
		}

		bool windowOpen = true;
		const bool visible = ImGui::Begin("Browser", &windowOpen);
		if (!windowOpen)
		{
			ImGui::End();
			close(app);
			return false;
		}
		if (!visible)
		{
			browser.hoveredEntryIndex = -1;
			browser.visibleEntryIndices.clear();
			ImGui::End();
			return false;
		}

		const bool windowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

		// --- Category tab bar + target summary ---
		{
			for (int c = 0; c < static_cast<int>(BrowserCategory::Count); ++c)
			{
				const BrowserCategory bc = static_cast<BrowserCategory>(c);
				const bool active = (bc == browser.category);
				if (c > 0) ImGui::SameLine();
				if (active)
					ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
				if (ImGui::Button(categoryLabel(bc)))
				{
					browser.category = bc;
					initAndPopulateView(bc, browser.views[c]);
				}
				if (active)
					ImGui::PopStyleColor();
			}

			ImGui::SameLine();
			ImGui::Dummy(ImVec2(12.f, 0.f));
			ImGui::SameLine();

			const std::vector<FractalLayer*> selectedLayers = targetSelectedLayers(app);
			if (browser.category == BrowserCategory::Parameters)
			{
				ImGui::TextDisabled("Target: Current window");
				ImGui::SameLine();
				int act = static_cast<int>(browser.parameterAction);
				if (ImGui::RadioButton("Open", &act, static_cast<int>(BrowserParameterAction::Open)))
					browser.parameterAction = BrowserParameterAction::Open;
				ImGui::SameLine();
				if (ImGui::RadioButton("Import as layer", &act, static_cast<int>(BrowserParameterAction::ImportAsLayer)))
					browser.parameterAction = BrowserParameterAction::ImportAsLayer;
			}
			else
			{
				if (selectedLayers.size() > 1)
					ImGui::TextDisabled("Target: %zu selected layers", selectedLayers.size());
				else if (!selectedLayers.empty())
					ImGui::TextDisabled("Target: %s", selectedLayers[0]->name.c_str());

				if (browser.category == BrowserCategory::Mapping)
				{
					const int slotIdx = resolvedMappingSlot(selectedLayers);
					ImGui::SameLine();
					int act = static_cast<int>(browser.mappingAction);
					if (ImGui::RadioButton("Add", &act, static_cast<int>(BrowserMappingAction::Add)))
						browser.mappingAction = BrowserMappingAction::Add;
					ImGui::SameLine();
					ImGui::BeginDisabled(slotIdx < 0);
					char repLabel[48];
					if (slotIdx >= 0)
						std::snprintf(repLabel, sizeof(repLabel), "Replace #%d", slotIdx + 1);
					else
						std::snprintf(repLabel, sizeof(repLabel), "Replace");
					if (ImGui::RadioButton(repLabel, &act, static_cast<int>(BrowserMappingAction::Replace)))
						browser.mappingAction = BrowserMappingAction::Replace;
					ImGui::EndDisabled();
				}
			}
		}

		BrowserCategoryView& curView = browser.views[static_cast<int>(browser.category)];
		initAndPopulateView(browser.category, curView);

		ImGui::Separator();

		// --- Directory navigation + filter + List/Thumbnails view toggle ---
		bool textInputActive = false;
		{
			auto navigateToDir = [&](const std::string& newDir) {
				curView.currentDir = normalizeDirPath(newDir);
				scanDirectory(browser.category, curView);
				populateSingleEntryFiles(browser.category, curView);
			};

			if (ImGui::Button("Up"))
			{
				const std::filesystem::path cur(curView.currentDir);
				if (cur.has_parent_path() && cur.parent_path() != cur)
					navigateToDir(cur.parent_path().string());
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Go to parent folder");

			ImGui::SameLine();
			const float openBtnW = ImGui::CalcTextSize("Open File...").x + ImGui::GetStyle().FramePadding.x * 2.f;
			const float refreshBtnW = ImGui::CalcTextSize("Refresh").x + ImGui::GetStyle().FramePadding.x * 2.f;
			const float sp = ImGui::GetStyle().ItemSpacing.x;
			ImGui::SetNextItemWidth(std::max(140.f, ImGui::GetContentRegionAvail().x - openBtnW - refreshBtnW - sp * 2.f));
			if (ImGui::InputText("##browser_dir", curView.dirBuf, sizeof(curView.dirBuf), ImGuiInputTextFlags_EnterReturnsTrue))
			{
				std::error_code ec;
				if (std::filesystem::exists(curView.dirBuf, ec) && std::filesystem::is_directory(curView.dirBuf, ec))
					navigateToDir(curView.dirBuf);
				else
					copyToBuf(curView.dirBuf, sizeof(curView.dirBuf), curView.currentDir);
			}
			textInputActive = textInputActive || ImGui::IsItemActive();

			ImGui::SameLine();
			if (ImGui::Button("Refresh"))
			{
				scanDirectory(browser.category, curView);
				if (!curView.selectedMultiFilePath.empty())
				{
					std::string keepEntry;
					if (curView.selectedEntryIndex >= 0 && curView.selectedEntryIndex < static_cast<int>(curView.entries.size()))
						keepEntry = curView.entries[static_cast<size_t>(curView.selectedEntryIndex)].name;
					selectFile(browser.category, curView, curView.selectedMultiFilePath, keepEntry);
				}
				else
				{
					populateSingleEntryFiles(browser.category, curView, curView.selectedFilePath);
				}
				cancelActiveRender(browser);
				clearThumbnailCache(browser);
				browser.refreshEpoch++;
			}

			ImGui::SameLine();
			if (ImGui::Button("Open File..."))
			{
				bool success = false;
				std::string picked;
				const std::string defDir = curView.currentDir.empty() ? std::string() : (curView.currentDir + "/");
				if (browser.category == BrowserCategory::Parameters)
					openFileDialog(picked, success, "clf", "GPUtopia Parameter Files (*.clf)", defDir);
				else
					openFileDialog(picked, success, "cl", "GPUtopia CL Fragments (*.cl)", defDir);
				if (success)
					openOnFile(app, browser.category, picked, browser.mappingAction, browser.parameterAction);
			}

			// Row 2: Filter + Show all kinds + List/Thumbnails mode toggle + size slider
			const bool hasFilter = (curView.filterBuf[0] != '\0');
			const float clearW = hasFilter
				? (ImGui::CalcTextSize("Clear").x + ImGui::GetStyle().FramePadding.x * 2.f + sp)
				: 0.f;
			const float showAllW = (browser.category != BrowserCategory::Parameters)
				? (ImGui::CalcTextSize("Show all kinds").x + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + sp * 2.f)
				: 0.f;
			const float modeBtnsW =
				(ImGui::CalcTextSize("List").x + ImGui::GetStyle().FramePadding.x * 2.f) +
				(ImGui::CalcTextSize("Thumbnails").x + ImGui::GetStyle().FramePadding.x * 2.f) + sp * 2.f;
			const float sizeSliderW = (browser.viewMode == BrowserViewMode::Thumbnails) ? (92.f + sp) : 0.f;

			ImGui::SetNextItemWidth(std::max(120.f, ImGui::GetContentRegionAvail().x - clearW - showAllW - modeBtnsW - sizeSliderW));
			ImGui::InputTextWithHint("##browser_filter", "Filter files & entries...", curView.filterBuf, sizeof(curView.filterBuf));
			textInputActive = textInputActive || ImGui::IsItemActive();

			if (hasFilter)
			{
				ImGui::SameLine();
				if (ImGui::Button("Clear##browser_filter_clear"))
					curView.filterBuf[0] = '\0';
			}
			if (browser.category != BrowserCategory::Parameters)
			{
				ImGui::SameLine();
				ImGui::Checkbox("Show all kinds", &curView.showAllKinds);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Include entries whose sections do not match %s", categoryLabel(browser.category));
			}

			ImGui::SameLine();
			{
				const bool isList = (browser.viewMode == BrowserViewMode::List);
				if (isList) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
				if (ImGui::Button("List"))
					browser.viewMode = BrowserViewMode::List;
				if (isList) ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Text list view with hover previews");

				ImGui::SameLine();
				const bool isThumb = (browser.viewMode == BrowserViewMode::Thumbnails);
				if (isThumb) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
				if (ImGui::Button("Thumbnails"))
					browser.viewMode = BrowserViewMode::Thumbnails;
				if (isThumb) ImGui::PopStyleColor();
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Thumbnail grid with live fractal previews");

				if (isThumb)
				{
					ImGui::SameLine();
					ImGui::SetNextItemWidth(92.f);
					ImGui::SliderFloat("##thumb_size", &browser.thumbnailCardWidth, 120.f, 260.f, "%.0f px");
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Thumbnail card width");
				}
			}
		}

		const std::string filterLower = toLowerAscii(curView.filterBuf);

		// Build visible/filtered entry indices for the right pane.
		std::vector<int> filteredEntries;
		filteredEntries.reserve(curView.entries.size());
		const bool viewingMulti = !curView.selectedMultiFilePath.empty();
		const std::string multiFileName = viewingMulti
			? std::filesystem::path(curView.selectedMultiFilePath).filename().string()
			: std::string();
		for (int i = 0; i < static_cast<int>(curView.entries.size()); ++i)
		{
			const BrowserEntryItem& e = curView.entries[static_cast<size_t>(i)];
			if (browser.category != BrowserCategory::Parameters && !curView.showAllKinds && !e.compatible)
				continue;
			if (!filterLower.empty() && !matchesFilter(e.name, filterLower))
			{
				const std::string fname = viewingMulti
					? multiFileName
					: std::filesystem::path(e.filePath).filename().string();
				if (!matchesFilter(fname, filterLower))
					continue;
			}
			filteredEntries.push_back(i);
		}

		// Reset per-frame preview scheduling hints before drawing panes.
		browser.hoveredEntryIndex = -1;
		browser.visibleEntryIndices.clear();
		browser.allFilteredEntryIndices = filteredEntries;

		const std::vector<FractalLayer*> selectedLayers = targetSelectedLayers(app);
		const int mapSlot = (browser.category == BrowserCategory::Mapping) ? resolvedMappingSlot(selectedLayers) : -1;
		const std::string baseSig = buildBaseSignature(app, browser.category, browser.mappingAction, mapSlot);

		// Compute grid column count up-front (also used for 2D keyboard navigation).
		int gridCols = 1;
		const float footerH = ImGui::GetFrameHeightWithSpacing() + 10.f;
		const float bodyH = std::max(160.f, ImGui::GetContentRegionAvail().y - footerH);
		bool doApply = false;
		bool doClose = false;

		const ImGuiTableFlags splitFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoSavedSettings;
		if (ImGui::BeginTable("##browser_panes", 2, splitFlags, ImVec2(0.f, bodyH)))
		{
			ImGui::TableSetupColumn("Files", ImGuiTableColumnFlags_WidthStretch, 0.30f);
			ImGui::TableSetupColumn("Contents", ImGuiTableColumnFlags_WidthStretch, 0.70f);
			ImGui::TableHeadersRow();
			ImGui::TableNextRow();

			// ---- Left Column: Directories & Files ----
			ImGui::TableSetColumnIndex(0);
			if (ImGui::BeginChild("##browser_files", ImVec2(0.f, -1.f), false))
			{
				const std::filesystem::path curPath(curView.currentDir);
				if (curPath.has_parent_path() && curPath.parent_path() != curPath)
				{
					if (ImGui::Selectable("[..]##parent_dir", false, ImGuiSelectableFlags_AllowDoubleClick))
					{
						if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
						{
							curView.currentDir = normalizeDirPath(curPath.parent_path().string());
							scanDirectory(browser.category, curView);
							populateSingleEntryFiles(browser.category, curView);
						}
					}
				}

				for (size_t i = 0; i < curView.files.size(); ++i)
				{
					const BrowserFileItem& f = curView.files[i];
					if (f.isDirectory)
					{
						if (!filterLower.empty() && !matchesFilter(f.name, filterLower))
							continue;
						ImGui::PushID(static_cast<int>(i));
						const std::string label = "[" + f.name + "]";
						if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick))
						{
							if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
							{
								curView.currentDir = normalizeDirPath(f.fullPath);
								scanDirectory(browser.category, curView);
								populateSingleEntryFiles(browser.category, curView);
								ImGui::PopID();
								break;
							}
						}
						ImGui::PopID();
						continue;
					}

					if (browser.category != BrowserCategory::Parameters && !curView.showAllKinds &&
						!f.hasError && f.entryCount > 0 && f.compatibleCount == 0)
					{
						continue;
					}

					if (!filterLower.empty())
					{
						bool hit = matchesFilter(f.name, filterLower);
						if (!hit)
						{
							for (const std::string& en : f.entryNames)
							{
								if (matchesFilter(en, filterLower)) { hit = true; break; }
							}
						}
						if (!hit)
							continue;
					}

					const bool isSel = viewingMulti
						? samePath(f.fullPath, curView.selectedMultiFilePath)
						: samePath(f.fullPath, curView.selectedFilePath);
					ImGui::PushID(static_cast<int>(i));
					std::string label = f.name;
					if (f.isMultiEntry)
						label += " (" + std::to_string(f.entryCount) + ")";
					else if (f.hasError)
						label += " [!]";

					if (ImGui::Selectable(label.c_str(), isSel, ImGuiSelectableFlags_AllowDoubleClick))
					{
						selectFile(browser.category, curView, f.fullPath);
						curView.scrollToSelectedEntry = true;
						if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !f.isMultiEntry && curView.selectedEntryIndex >= 0)
							doApply = true;
					}
					if (isSel && curView.scrollToSelectedFile)
					{
						ImGui::SetScrollHereY();
						curView.scrollToSelectedFile = false;
					}
					if (ImGui::IsItemHovered())
					{
						if (f.isMultiEntry)
							ImGui::SetTooltip("%s\n%d entries", f.fullPath.c_str(), f.entryCount);
						else
							ImGui::SetTooltip("%s", f.fullPath.c_str());
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();

			// ---- Right Column: List View (with hover preview) OR Thumbnail Grid ----
			ImGui::TableSetColumnIndex(1);
			if (ImGui::BeginChild("##browser_contents", ImVec2(0.f, -1.f), false))
			{
				// Right-pane context header
				const bool folderHasSingles = hasAnySingleEntryFiles(curView);
				if (viewingMulti)
				{
					if (folderHasSingles)
					{
						if (ImGui::SmallButton("< Folder"))
							populateSingleEntryFiles(browser.category, curView);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("Show all single-entry files in this folder");
						ImGui::SameLine();
					}
					ImGui::Text("%s", multiFileName.c_str());
					ImGui::SameLine();
					ImGui::TextDisabled("(%zu entr%s)", filteredEntries.size(), filteredEntries.size() == 1 ? "y" : "ies");
				}
				else
				{
					ImGui::TextDisabled("Single-entry files in folder (%zu)", filteredEntries.size());
				}

				// Show subtle thumbnail rendering progress when in Thumbnails mode and busy
				if (browser.viewMode == BrowserViewMode::Thumbnails && !filteredEntries.empty())
				{
					int readyCount = 0;
					for (const int idx : filteredEntries)
					{
						const BrowserEntryItem& e = curView.entries[static_cast<size_t>(idx)];
						const clSize tsz = computeThumbRenderSize(app, browser.category, e);
						const std::string key = makeThumbnailKey(baseSig, e, tsz, browser.refreshEpoch);
						auto it = browser.thumbnails.find(key);
						if (it != browser.thumbnails.end() && (it->second.hasImage || it->second.hasError))
							readyCount++;
					}
					if (readyCount < static_cast<int>(filteredEntries.size()))
					{
						ImGui::SameLine();
						ImGui::TextDisabled("| Previews %d/%zu", readyCount, filteredEntries.size());
					}
				}

				if (!curView.entryWarnings.empty())
				{
					ImGui::SameLine();
					ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.f),
						"(%zu warning%s)",
						curView.entryWarnings.size(),
						curView.entryWarnings.size() == 1 ? "" : "s");
					if (ImGui::IsItemHovered())
					{
						std::string tip;
						const size_t maxShow = std::min<size_t>(curView.entryWarnings.size(), 8);
						for (size_t w = 0; w < maxShow; ++w)
						{
							if (w > 0) tip += '\n';
							tip += curView.entryWarnings[w];
						}
						ImGui::SetTooltip("%s", tip.c_str());
					}
				}

				ImGui::Separator();

				if (!curView.entryError.empty())
				{
					ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.f), "Parse error:");
					ImGui::TextWrapped("%s", curView.entryError.c_str());
				}
				else if (filteredEntries.empty())
				{
					if (!viewingMulti && !folderHasSingles)
						ImGui::TextDisabled("Select a multi-entry file on the left to view its entries.");
					else
						ImGui::TextDisabled("No matching entries.");
				}
				else if (browser.viewMode == BrowserViewMode::List)
				{
					// --- List view (text rows + live preview tooltip on hover) ---
					for (const int idx : filteredEntries)
					{
						const BrowserEntryItem& e = curView.entries[static_cast<size_t>(idx)];
						const bool isSel = (idx == curView.selectedEntryIndex);
						ImGui::PushID(idx);
						if (!e.compatible)
							ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));

						std::string rowLabel = e.name;
						if (browser.category == BrowserCategory::Parameters && e.layerCount > 1)
							rowLabel += " (" + std::to_string(e.layerCount) + " layers)";
						else if (browser.category != BrowserCategory::Parameters && !e.compatible)
							rowLabel += std::string(" [") + detectedKindBadge(e.detectedKind) + "]";

						if (ImGui::Selectable(rowLabel.c_str(), isSel, ImGuiSelectableFlags_AllowDoubleClick))
						{
							curView.selectedEntryIndex = idx;
							curView.selectedFilePath = e.filePath;
							if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
								doApply = true;
						}
						if (isSel && curView.scrollToSelectedEntry)
						{
							ImGui::SetScrollHereY();
							curView.scrollToSelectedEntry = false;
						}
						if (ImGui::IsItemHovered())
						{
							browser.hoveredEntryIndex = idx;
							const clSize tsz = computeThumbRenderSize(app, browser.category, e);
							const std::string key = makeThumbnailKey(baseSig, e, tsz, browser.refreshEpoch);
							drawHoverPreviewTooltip(app, browser, browser.category, e, key, tsz);
						}
						if (!e.compatible)
							ImGui::PopStyleColor();
						ImGui::PopID();
					}
				}
				else
				{
					// --- Thumbnail grid view ---
					const float cardSpacing = 8.f;
					const float innerPad = 6.f;
					const float availW = std::max(120.f, ImGui::GetContentRegionAvail().x);
					const float cardW = std::clamp(browser.thumbnailCardWidth, 120.f, 260.f);
					gridCols = std::max(1, static_cast<int>(std::floor((availW + cardSpacing) / (cardW + cardSpacing))));
					const float actualCardW = std::floor((availW - cardSpacing * static_cast<float>(gridCols - 1)) / static_cast<float>(gridCols));
					const float thumbW = std::max(48.f, actualCardW - innerPad * 2.f);

					const clSize refAspectSz = sourceAspectSize(app, browser.category,
						&curView.entries[static_cast<size_t>(filteredEntries[0])]);
					const double aspect = std::clamp(
						static_cast<double>(std::max(1, refAspectSz.x)) / static_cast<double>(std::max(1, refAspectSz.y)),
						0.5, 2.2);
					const float thumbH = std::max(40.f, std::round(thumbW / static_cast<float>(aspect)));
					const float labelH = ImGui::GetTextLineHeight();
					const float cardH = innerPad + thumbH + 5.f + labelH + innerPad;
					const float rowStride = cardH + cardSpacing;
					const int totalItems = static_cast<int>(filteredEntries.size());
					const int totalRows = (totalItems + gridCols - 1) / gridCols;

					if (curView.scrollToSelectedEntry && curView.selectedEntryIndex >= 0)
					{
						for (int pos = 0; pos < totalItems; ++pos)
						{
							if (filteredEntries[static_cast<size_t>(pos)] == curView.selectedEntryIndex)
							{
								const int targetRow = pos / gridCols;
								const float rowTop = static_cast<float>(targetRow) * rowStride;
								const float scrollY = ImGui::GetScrollY();
								const float visH = ImGui::GetWindowHeight();
								if (rowTop < scrollY)
									ImGui::SetScrollY(rowTop);
								else if (rowTop + cardH > scrollY + visH)
									ImGui::SetScrollY(rowTop + cardH - visH);
								break;
							}
						}
						curView.scrollToSelectedEntry = false;
					}

					ImDrawList* dl = ImGui::GetWindowDrawList();
					const ImU32 cardBg = IM_COL32(28, 31, 38, 255);
					const ImU32 cardBgSel = IM_COL32(42, 54, 72, 255);
					const ImU32 cardBgHover = IM_COL32(36, 40, 50, 255);
					const ImU32 borderNormal = IM_COL32(58, 63, 74, 255);
					const ImU32 borderSel = IM_COL32(100, 185, 255, 255);
					const ImU32 thumbBg = IM_COL32(16, 18, 22, 255);
					const ImU32 textCol = ImGui::GetColorU32(ImGuiCol_Text);
					const ImU32 mutedCol = ImGui::GetColorU32(ImGuiCol_TextDisabled);

					ImGuiListClipper clipper;
					clipper.Begin(totalRows, rowStride);
					while (clipper.Step())
					{
						for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
						{
							const float rowStartX = ImGui::GetCursorPosX();
							const float rowStartY = ImGui::GetCursorPosY();
							for (int col = 0; col < gridCols; ++col)
							{
								const int pos = row * gridCols + col;
								if (pos >= totalItems)
									break;
								const int idx = filteredEntries[static_cast<size_t>(pos)];
								browser.visibleEntryIndices.push_back(idx);

								const BrowserEntryItem& e = curView.entries[static_cast<size_t>(idx)];
								const bool isSel = (idx == curView.selectedEntryIndex);
								const clSize tsz = computeThumbRenderSize(app, browser.category, e);
								const std::string key = makeThumbnailKey(baseSig, e, tsz, browser.refreshEpoch);

								ImGui::SetCursorPos(ImVec2(rowStartX + static_cast<float>(col) * (actualCardW + cardSpacing), rowStartY));
								ImGui::PushID(idx);
								const bool clicked = ImGui::InvisibleButton("##thumb_card", ImVec2(actualCardW, cardH));
								const bool hovered = ImGui::IsItemHovered();
								if (hovered)
									browser.hoveredEntryIndex = idx;
								if (clicked)
								{
									curView.selectedEntryIndex = idx;
									curView.selectedFilePath = e.filePath;
								}
								if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
								{
									curView.selectedEntryIndex = idx;
									curView.selectedFilePath = e.filePath;
									doApply = true;
								}

								const ImVec2 cMin = ImGui::GetItemRectMin();
								const ImVec2 cMax = ImGui::GetItemRectMax();
								dl->AddRectFilled(cMin, cMax, isSel ? cardBgSel : (hovered ? cardBgHover : cardBg), 4.f);

								const ImVec2 tMin(cMin.x + innerPad, cMin.y + innerPad);
								const ImVec2 tMax(tMin.x + thumbW, tMin.y + thumbH);
								dl->AddRectFilled(tMin, tMax, thumbBg, 2.f);

								auto tIt = browser.thumbnails.find(key);
								if (tIt != browser.thumbnails.end())
								{
									tIt->second.lastUsedSeq = ++browser.lruCounter;
									if (tIt->second.hasError)
									{
										dl->AddRectFilled(tMin, tMax, IM_COL32(55, 22, 22, 255), 2.f);
										const char* errTxt = "Error";
										const ImVec2 es = ImGui::CalcTextSize(errTxt);
										dl->AddText(ImVec2(tMin.x + 0.5f * (thumbW - es.x), tMin.y + 0.5f * (thumbH - es.y)),
											IM_COL32(245, 115, 105, 255), errTxt);
									}
									else if (tIt->second.texture != 0 && tIt->second.texW > 0 && tIt->second.texH > 0)
									{
										// Preserve the thumbnail's own aspect ratio inside the card box.
										const float imgAspect = static_cast<float>(tIt->second.texW) / static_cast<float>(tIt->second.texH);
										float dw = thumbW;
										float dh = dw / imgAspect;
										if (dh > thumbH)
										{
											dh = thumbH;
											dw = dh * imgAspect;
										}
										const ImVec2 iMin(tMin.x + 0.5f * (thumbW - dw), tMin.y + 0.5f * (thumbH - dh));
										const ImVec2 iMax(iMin.x + dw, iMin.y + dh);
										dl->AddImage((ImTextureID)(intptr_t)tIt->second.texture, iMin, iMax);
									}
									else
									{
										const char* txt = "Uploading...";
										const ImVec2 ts = ImGui::CalcTextSize(txt);
										dl->AddText(ImVec2(tMin.x + 0.5f * (thumbW - ts.x), tMin.y + 0.5f * (thumbH - ts.y)),
											mutedCol, txt);
									}
								}
								else
								{
									const char* statusTxt = "Queued";
									if (browser.activeRenderKey == key)
									{
										statusTxt = (browser.phase == ElementBrowserState::PreviewPhase::Compiling ||
											browser.phase == ElementBrowserState::PreviewPhase::NeedImgKernel)
											? "Compiling..."
											: "Rendering...";
									}
									const ImVec2 ts = ImGui::CalcTextSize(statusTxt);
									dl->AddText(ImVec2(tMin.x + 0.5f * (thumbW - ts.x), tMin.y + 0.5f * (thumbH - ts.y)),
										mutedCol, statusTxt);
								}

								// Label below thumbnail
								std::string lbl = e.name;
								if (browser.category == BrowserCategory::Parameters && e.layerCount > 1)
									lbl += " (" + std::to_string(e.layerCount) + "L)";
								const ImVec2 lMin(cMin.x + innerPad, tMax.y + 5.f);
								const ImVec2 lMax(cMax.x - innerPad, cMax.y - innerPad + 2.f);
								const ImVec2 ls = ImGui::CalcTextSize(lbl.c_str());
								const float textX = (ls.x < (lMax.x - lMin.x))
									? (lMin.x + 0.5f * ((lMax.x - lMin.x) - ls.x))
									: lMin.x;
								dl->PushClipRect(lMin, lMax, true);
								dl->AddText(ImVec2(textX, lMin.y), e.compatible ? textCol : mutedCol, lbl.c_str());
								dl->PopClipRect();

								dl->AddRect(cMin, cMax, isSel ? borderSel : borderNormal, 4.f, 0, isSel ? 2.f : 1.f);

								if (hovered)
								{
									if (tIt != browser.thumbnails.end() && tIt->second.hasError)
										ImGui::SetTooltip("%s\n%s\n\nError: %s", e.name.c_str(), e.filePath.c_str(), tIt->second.errorMessage.c_str());
									else if (browser.category == BrowserCategory::Parameters)
										ImGui::SetTooltip("%s (%d layer%s)\n%s", e.name.c_str(), e.layerCount, e.layerCount == 1 ? "" : "s", e.filePath.c_str());
									else
										ImGui::SetTooltip("%s\n%s", e.name.c_str(), e.filePath.c_str());
								}
								ImGui::PopID();
							}
							ImGui::SetCursorPos(ImVec2(rowStartX, rowStartY + rowStride));
						}
					}
				}
			}
			ImGui::EndChild();

			ImGui::EndTable();
		}

		// Keyboard navigation across filtered entries (1D in List mode, 2D in Thumbnails mode).
		if (windowFocused && !textInputActive && !filteredEntries.empty())
		{
			int visPos = -1;
			for (int i = 0; i < static_cast<int>(filteredEntries.size()); ++i)
			{
				if (filteredEntries[static_cast<size_t>(i)] == curView.selectedEntryIndex)
				{
					visPos = i;
					break;
				}
			}
			int nextVis = -1;
			const int maxPos = static_cast<int>(filteredEntries.size()) - 1;
			const int step = (browser.viewMode == BrowserViewMode::Thumbnails) ? std::max(1, gridCols) : 1;
			if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
				nextVis = (visPos < 0) ? 0 : std::min(visPos + step, maxPos);
			else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
				nextVis = (visPos < 0) ? maxPos : std::max(visPos - step, 0);
			else if (browser.viewMode == BrowserViewMode::Thumbnails && ImGui::IsKeyPressed(ImGuiKey_RightArrow))
				nextVis = (visPos < 0) ? 0 : std::min(visPos + 1, maxPos);
			else if (browser.viewMode == BrowserViewMode::Thumbnails && ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
				nextVis = (visPos < 0) ? maxPos : std::max(visPos - 1, 0);
			else if (ImGui::IsKeyPressed(ImGuiKey_Home))
				nextVis = 0;
			else if (ImGui::IsKeyPressed(ImGuiKey_End))
				nextVis = maxPos;

			if (nextVis >= 0)
			{
				curView.selectedEntryIndex = filteredEntries[static_cast<size_t>(nextVis)];
				curView.selectedFilePath = curView.entries[static_cast<size_t>(curView.selectedEntryIndex)].filePath;
				curView.scrollToSelectedEntry = true;
			}
		}

		// --- Footer: keep-open toggle + Apply / Close ---
		ImGui::Separator();
		const bool hasValidSelection = (curView.selectedEntryIndex >= 0 &&
			curView.selectedEntryIndex < static_cast<int>(curView.entries.size()));

		ImGui::Checkbox("Keep open after applying", &browser.keepOpenAfterApply);

		const float btnW = 100.f;
		const float buttonsW = btnW * 2.f + ImGui::GetStyle().ItemSpacing.x;
		ImGui::SameLine(std::max(ImGui::GetCursorPosX(),
			ImGui::GetCursorStartPos().x + ImGui::GetContentRegionAvail().x - buttonsW));

		ImGui::BeginDisabled(!hasValidSelection);
		const char* applyLabel = "Apply";
		if (browser.category == BrowserCategory::Parameters)
			applyLabel = (browser.parameterAction == BrowserParameterAction::ImportAsLayer) ? "Import" : "Open";
		if (ImGui::Button(applyLabel, ImVec2(btnW, 0.f)))
			doApply = true;
		ImGui::EndDisabled();

		ImGui::SameLine();
		if (ImGui::Button("Close", ImVec2(btnW, 0.f)))
			doClose = true;

		if (windowFocused && !textInputActive)
		{
			if (hasValidSelection && ImGui::IsKeyPressed(ImGuiKey_Enter, false))
				doApply = true;
			else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				doClose = true;
		}

		ImGui::End();

		if (doApply)
			applySelection(app);
		else if (doClose)
			close(app);

		return windowFocused;
	}

	// =========================================================================
	// Progressive Multi-Thumbnail GPU Preview Scheduler
	// =========================================================================

	void applyGpuResult(AppState& app, GpuResult& r)
	{
		ElementBrowserState& browser = app.elementBrowser;
		if (r.kind == GpuJob::Kind::Release)
			return;
		if (browser.jobsInFlight > 0)
			browser.jobsInFlight--;

		if (r.kind == GpuJob::Kind::CompileImg)
		{
			browser.imgKernelReady = r.build.ok();
			if (!browser.imgKernelReady && !browser.activeRenderKey.empty())
			{
				BrowserThumbnailEntry& te = browser.thumbnails[browser.activeRenderKey];
				te.key = browser.activeRenderKey;
				te.hasError = true;
				te.errorMessage = r.build.buildLog.empty()
					? "Failed to compile image kernel"
					: r.build.buildLog;
				te.lastUsedSeq = ++browser.lruCounter;
				evictThumbnailsIfNeeded(browser, browser.activeRenderKey);
				browser.activeRenderKey.clear();
				browser.phase = ElementBrowserState::PreviewPhase::Idle;
			}
			else if (browser.open && browser.phase == ElementBrowserState::PreviewPhase::NeedImgKernel)
			{
				browser.phase = ElementBrowserState::PreviewPhase::Compiling;
			}
			return;
		}

		const uint64_t liveGen = browser.generation->load(std::memory_order_relaxed);
		if (r.cancelled || !browser.open || r.generation != liveGen)
		{
			app.gpu.recycleImage(std::move(r.image));
			return;
		}

		if (r.kind == GpuJob::Kind::CompileFractal)
		{
			if (r.compileSeq != browser.compileSeq)
				return;
			if (!r.build.ok())
			{
				browser.compiledCode.clear();
				browser.compiledSpecFlags.clear();
				if (!browser.activeRenderKey.empty())
				{
					BrowserThumbnailEntry& te = browser.thumbnails[browser.activeRenderKey];
					te.key = browser.activeRenderKey;
					te.hasError = true;
					te.errorMessage = r.build.buildLog.empty()
						? "OpenCL kernel failed to compile"
						: r.build.buildLog;
					te.lastUsedSeq = ++browser.lruCounter;
					evictThumbnailsIfNeeded(browser, browser.activeRenderKey);
				}
				browser.activeRenderKey.clear();
				browser.layerPlans.clear();
				browser.previewStack.reset();
				browser.phase = ElementBrowserState::PreviewPhase::Idle;
				return;
			}
			if (browser.currentPlanIndex >= 0 &&
				browser.currentPlanIndex < static_cast<int>(browser.layerPlans.size()))
			{
				const BrowserPreviewLayerPlan& plan = browser.layerPlans[static_cast<size_t>(browser.currentPlanIndex)];
				browser.compiledCode = plan.cf->fullCLcode;
				browser.compiledSpecFlags = plan.specFlags;
				browser.compiledUseDouble = plan.cf->useDouble;
			}
			browser.phase = ElementBrowserState::PreviewPhase::Rendering;
			return;
		}

		if (r.kind == GpuJob::Kind::Render)
		{
			if (browser.activeRenderKey.empty() ||
				browser.currentPlanIndex < 0 ||
				browser.currentPlanIndex >= static_cast<int>(browser.layerPlans.size()))
			{
				app.gpu.recycleImage(std::move(r.image));
				return;
			}
			BrowserPreviewLayerPlan& plan = browser.layerPlans[static_cast<size_t>(browser.currentPlanIndex)];
			const clSize sz = browser.activeRenderSize;
			const size_t expectedPixels = static_cast<size_t>(std::max(0, sz.x)) * static_cast<size_t>(std::max(0, sz.y));
			if (r.image.size() != expectedPixels || expectedPixels == 0)
			{
				app.gpu.recycleImage(std::move(r.image));
				return;
			}

			plan.currentSamples = r.samplesDone;
			while (plan.nextUpdateSample <= plan.currentSamples)
				plan.nextUpdateSample *= 2;
			if (plan.nextUpdateSample > plan.targetSamples)
				plan.nextUpdateSample = plan.targetSamples;

			std::vector<HalfColor> old = std::move(plan.imageHalf);
			plan.imageHalf = std::move(r.image);
			if (!old.empty())
				app.gpu.recycleImage(std::move(old));

			// Store updated thumbnail RGBA8 into cache and flag for GL upload.
			BrowserThumbnailEntry& te = browser.thumbnails[browser.activeRenderKey];
			te.key = browser.activeRenderKey;
			te.size = sz;
			if (browser.previewStack && browser.layerPlans.size() > 1)
				te.rgba8 = compositePreviewStackToRgba8(*browser.previewStack, browser.layerPlans, sz);
			else
				te.rgba8 = halfImageToSrgbRgba8(plan.imageHalf);
			te.hasError = false;
			te.errorMessage.clear();
			te.textureDirty = true;
			te.lastUsedSeq = ++browser.lruCounter;
			browser.anyTextureDirty = true;

			if (plan.currentSamples >= plan.targetSamples)
			{
				browser.currentPlanIndex++;
				if (browser.currentPlanIndex < static_cast<int>(browser.layerPlans.size()))
				{
					browser.phase = ElementBrowserState::PreviewPhase::Compiling;
				}
				else
				{
					te.hasImage = true;
					const std::string doneKey = browser.activeRenderKey;
					evictThumbnailsIfNeeded(browser, doneKey);
					browser.activeRenderKey.clear();
					browser.layerPlans.clear();
					browser.previewStack.reset();
					browser.phase = ElementBrowserState::PreviewPhase::Idle;
				}
			}
		}
	}

	void stepPreview(AppState& app)
	{
		ElementBrowserState& browser = app.elementBrowser;
		if (!browser.open)
		{
			if (!browser.hasReleasedGpu)
				releasePreviewGpu(app);
			return;
		}

		const BrowserCategory cat = browser.category;
		const BrowserCategoryView& view = browser.views[static_cast<int>(cat)];
		const int entryCount = static_cast<int>(view.entries.size());

		// Build priority-ordered list of entry indices that need thumbnails.
		std::vector<int> candidates;
		std::unordered_set<int> added;
		std::unordered_set<std::string> highPriorityKeys;
		auto pushCandidate = [&](const int idx) {
			if (idx >= 0 && idx < entryCount && added.insert(idx).second)
				candidates.push_back(idx);
		};

		const std::vector<FractalLayer*> selected = targetSelectedLayers(app);
		const int mapSlot = (cat == BrowserCategory::Mapping) ? resolvedMappingSlot(selected) : -1;
		const std::string baseSig = buildBaseSignature(app, cat, browser.mappingAction, mapSlot);

		auto keyForIdx = [&](const int idx) -> std::pair<std::string, clSize> {
			const BrowserEntryItem& entry = view.entries[static_cast<size_t>(idx)];
			const clSize tsz = computeThumbRenderSize(app, cat, entry);
			return { makeThumbnailKey(baseSig, entry, tsz, browser.refreshEpoch), tsz };
		};

		if (browser.viewMode == BrowserViewMode::List)
		{
			// List view renders on-demand ONLY for the hovered item.
			pushCandidate(browser.hoveredEntryIndex);
			if (browser.hoveredEntryIndex >= 0 && browser.hoveredEntryIndex < entryCount)
				highPriorityKeys.insert(keyForIdx(browser.hoveredEntryIndex).first);
		}
		else
		{
			// Thumbnail view: hovered card first (for next-up priority), then selected
			// (if visible), then all visible cards in row-major order, then remaining filtered cards.
			pushCandidate(browser.hoveredEntryIndex);
			if (std::find(browser.visibleEntryIndices.begin(), browser.visibleEntryIndices.end(),
				view.selectedEntryIndex) != browser.visibleEntryIndices.end())
			{
				pushCandidate(view.selectedEntryIndex);
			}
			for (const int idx : browser.visibleEntryIndices)
			{
				pushCandidate(idx);
				if (idx >= 0 && idx < entryCount)
					highPriorityKeys.insert(keyForIdx(idx).first);
			}
			for (const int idx : browser.allFilteredEntryIndices)
				pushCandidate(idx);
		}

		// If a visible (high-priority) thumbnail is already compiling/rendering in
		// Thumbnail mode, let it finish instead of thrashing when the cursor drifts
		// across other cards. Preempt immediately if the active key is no longer
		// needed or is an off-screen prefetch while visible cards wait.
		const bool keepActive = !browser.activeRenderKey.empty() &&
			highPriorityKeys.count(browser.activeRenderKey) > 0;

		// Pick the highest-priority candidate not yet completed (or errored) in cache.
		int targetIdx = -1;
		std::string targetKey;
		clSize targetSize = { 0, 0 };

		if (keepActive)
		{
			targetIdx = 0; // sentinel: continue active render
			targetKey = browser.activeRenderKey;
			targetSize = browser.activeRenderSize;
		}
		else
		{
			for (const int idx : candidates)
			{
				const BrowserEntryItem& entry = view.entries[static_cast<size_t>(idx)];
				const auto [key, tsz] = keyForIdx(idx);
				auto it = browser.thumbnails.find(key);
				if (it != browser.thumbnails.end() && (it->second.hasImage || it->second.hasError))
					continue;

				// If this entry fails to parse synchronously, cache the error immediately
				// and keep scanning so one bad file never stalls other thumbnails.
				if (key != browser.activeRenderKey)
				{
					std::vector<BrowserPreviewLayerPlan> plans;
					std::shared_ptr<StackSnapshot> stackPtr;
					std::string errMsg;
					if (!prepareLayerPlansForEntry(app, cat, entry, mapSlot, tsz, plans, stackPtr, errMsg))
					{
						BrowserThumbnailEntry& te = browser.thumbnails[key];
						te.key = key;
						te.size = tsz;
						te.hasError = true;
						te.errorMessage = errMsg.empty() ? "Parse error" : errMsg;
						te.lastUsedSeq = ++browser.lruCounter;
						evictThumbnailsIfNeeded(browser, key);
						continue;
					}
					if (plans.empty())
					{
						// All layers hidden in a parameter stack -> blank black thumbnail immediately.
						BrowserThumbnailEntry& te = browser.thumbnails[key];
						te.key = key;
						te.size = tsz;
						te.rgba8.assign(static_cast<size_t>(tsz.x) * static_cast<size_t>(tsz.y) * 4u, 0u);
						for (size_t i = 3; i < te.rgba8.size(); i += 4)
							te.rgba8[i] = 255u;
						te.hasImage = true;
						te.textureDirty = true;
						te.lastUsedSeq = ++browser.lruCounter;
						browser.anyTextureDirty = true;
						evictThumbnailsIfNeeded(browser, key);
						continue;
					}
					// Valid candidate ready to become the active thumbnail render.
					cancelActiveRender(browser);
					browser.activeRenderKey = key;
					browser.activeRenderSize = tsz;
					browser.layerPlans = std::move(plans);
					browser.previewStack = std::move(stackPtr);
					browser.currentPlanIndex = 0;
					browser.phase = browser.imgKernelReady
						? ElementBrowserState::PreviewPhase::Compiling
						: ElementBrowserState::PreviewPhase::NeedImgKernel;
				}

				targetIdx = idx;
				targetKey = key;
				targetSize = tsz;
				break;
			}
		}

		browser.hasPendingThumbnails = (targetIdx >= 0);

		if (targetIdx < 0)
		{
			if (browser.phase != ElementBrowserState::PreviewPhase::Idle)
				cancelActiveRender(browser);
			return;
		}

		if (browser.jobsInFlight > 0)
			return;

		if (browser.phase == ElementBrowserState::PreviewPhase::NeedImgKernel)
		{
			if (browser.previewLayerId == 0)
				browser.previewLayerId = newLayerId();
			GpuJob job;
			job.kind = GpuJob::Kind::CompileImg;
			job.layer = browser.previewLayerId;
			browser.imgKernelRequested = true;
			browser.hasReleasedGpu = false;
			browser.jobsInFlight++;
			app.gpu.submitPriority(std::move(job));
			return;
		}

		if (browser.phase == ElementBrowserState::PreviewPhase::Compiling)
		{
			if (browser.currentPlanIndex < 0 ||
				browser.currentPlanIndex >= static_cast<int>(browser.layerPlans.size()))
			{
				browser.phase = ElementBrowserState::PreviewPhase::Idle;
				browser.activeRenderKey.clear();
				return;
			}
			const BrowserPreviewLayerPlan& plan = browser.layerPlans[static_cast<size_t>(browser.currentPlanIndex)];
			if (!browser.compiledCode.empty() &&
				browser.compiledCode == plan.cf->fullCLcode &&
				browser.compiledSpecFlags == plan.specFlags &&
				browser.compiledUseDouble == plan.cf->useDouble)
			{
				browser.phase = ElementBrowserState::PreviewPhase::Rendering;
			}
			else
			{
				if (browser.previewLayerId == 0)
					browser.previewLayerId = newLayerId();
				browser.compiledCode.clear();
				browser.compiledSpecFlags.clear();
				GpuJob job;
				job.kind = GpuJob::Kind::CompileFractal;
				job.layer = browser.previewLayerId;
				job.token = browser.generation;
				job.generation = browser.generation->load(std::memory_order_relaxed);
				job.compileSeq = ++browser.compileSeq;
				job.code = plan.cf->fullCLcode;
				job.specFlags = plan.specFlags;
				job.useDouble = plan.cf->useDouble;
				browser.hasReleasedGpu = false;
				browser.jobsInFlight++;
				app.gpu.submitPriority(std::move(job));
				return;
			}
		}

		if (browser.phase == ElementBrowserState::PreviewPhase::Rendering)
		{
			if (browser.currentPlanIndex < 0 ||
				browser.currentPlanIndex >= static_cast<int>(browser.layerPlans.size()))
			{
				browser.phase = ElementBrowserState::PreviewPhase::Idle;
				browser.activeRenderKey.clear();
				return;
			}
			const BrowserPreviewLayerPlan& plan = browser.layerPlans[static_cast<size_t>(browser.currentPlanIndex)];
			if (plan.currentSamples >= plan.targetSamples)
			{
				browser.phase = ElementBrowserState::PreviewPhase::Idle;
				browser.activeRenderKey.clear();
				return;
			}

			GpuJob job;
			job.kind = GpuJob::Kind::Render;
			job.layer = browser.previewLayerId;
			job.token = browser.generation;
			job.generation = browser.generation->load(std::memory_order_relaxed);
			job.fractal = plan.cf;
			job.sampleStart = plan.currentSamples;
			job.sampleEnd = plan.targetSamples;
			if (plan.cf->mode >= 1)
			{
				job.nextPreviewSample = plan.targetSamples;
				job.minPreviewSeconds = 0.025;
				job.maxSeconds = 0.08;
			}
			else
			{
				job.maxSeconds = 0.15;
			}
			job.samplesPerRun = 1;
			job.frs = plan.cf->frs;

			browser.hasReleasedGpu = false;
			browser.jobsInFlight++;
			app.gpu.submitPriority(std::move(job));
		}
		(void)targetKey;
		(void)targetSize;
	}

	void releaseTextures(ElementBrowserState& browser)
	{
		clearThumbnailCache(browser);
		if (!browser.texturesToDelete.empty())
		{
			glDeleteTextures(static_cast<GLsizei>(browser.texturesToDelete.size()), browser.texturesToDelete.data());
			browser.texturesToDelete.clear();
		}
	}
}
