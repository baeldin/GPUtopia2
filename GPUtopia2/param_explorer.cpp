#include "param_explorer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

#include "imgui_internal.h"

#include "app_state.h"
#include "fractal_layer.h"
#include "log.h"

namespace paramExplorer
{
	namespace
	{
		constexpr int kMaxPreviewSide = 400;
		constexpr int kMaxMainViewPreviewSide = 640;
		constexpr uint32_t kMaxEscapePreviewSamples = 13;
		constexpr uint32_t kMaxFlamePreviewSamples = 144;
		constexpr double kMinUnitsPerPixelDouble = 1e-13;
		constexpr double kMaxUnitsPerPixel = 1e12;
		constexpr double kMinUnitsPerPixelInt = 0.02;

		bool g_useMainViewPref = false;

		void* settingsReadOpen(ImGuiContext*, ImGuiSettingsHandler*, const char* name)
		{
			if (std::strcmp(name, "Settings") == 0)
				return reinterpret_cast<void*>(1);
			return nullptr;
		}

		void settingsReadLine(ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line)
		{
			if (!entry) return;
			int val = 0;
			if (std::sscanf(line, "UseMainView=%d", &val) == 1)
				g_useMainViewPref = (val != 0);
		}

		void settingsWriteAll(ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buf)
		{
			buf->appendf("[%s][Settings]\n", handler->TypeName);
			buf->appendf("UseMainView=%d\n\n", g_useMainViewPref ? 1 : 0);
		}

		bool previewActive(const ParamExplorerState& ex)
		{
			return ex.open && (ex.useMainView || ex.previewOpen);
		}

		bool valuesDiffer(const Complex<double>& a, const Complex<double>& b, const ParamRef& ref)
		{
			if (ref.builtin == BuiltinParam::ColorDensity)
				return sanitizeColorDensity(static_cast<float>(a.x)) != sanitizeColorDensity(static_cast<float>(b.x));
			if (ref.kind == ParamKind::Int)
				return std::llround(a.x) != std::llround(b.x);
			if (ref.kind == ParamKind::Real)
				return a.x != b.x;
			return a.x != b.x || a.y != b.y;
		}

		const char* sectionLabel(ParamSection sec)
		{
			switch (sec)
			{
			case ParamSection::Formula: return "Formula";
			case ParamSection::Inside:  return "Inside";
			case ParamSection::Outside: return "Outside";
			case ParamSection::Mapping: return "Mapping";
			}
			return "";
		}

		// Snap `x` to the nearest multiple of `step`.
		double snapToStep(double x, double step)
		{
			if (!(step > 0.0) || !std::isfinite(step)) return x;
			return std::round(x / step) * step;
		}

		// Return the mantissa (1, 2, or 5) of a nice 1-2-5 step.
		int stepMantissa(double step)
		{
			if (!(step > 0.0) || !std::isfinite(step)) return 1;
			const double exp10 = std::floor(std::log10(step) + 1e-9);
			const double norm = step / std::pow(10.0, exp10);
			if (norm < 1.5) return 1;
			if (norm < 3.5) return 2;
			return 5;
		}

		// Reset in-flight preview render state and cancel any queued preview job.
		void cancelPreviewRender(ParamExplorerState& ex)
		{
			ex.generation->fetch_add(1, std::memory_order_relaxed);
			ex.renderSnapshot.reset();
			ex.currentSamples = 0;
			ex.nextUpdateSample = 1;
			ex.hasRenderedState = false;
		}

		// Convert linear RGBA16F preview pixels into sRGB RGBA8 matching
		// compositor.cpp's encodeFragmentShader and upload to GL texture.
		void uploadPreviewTexture(ParamExplorerState& ex)
		{
			const int w = ex.imageHalfSize.x;
			const int h = ex.imageHalfSize.y;
			const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
			if (w <= 0 || h <= 0 || ex.imageHalf.size() != pixels)
				return;

			ex.uploadRgba8.resize(pixels * 4);
			uint8_t* dst = ex.uploadRgba8.data();
			for (size_t i = 0; i < pixels; ++i)
			{
				const color c = halfToColor(ex.imageHalf[i]);
				const float a = (c.a > 0.f) ? std::min(c.a, 1.f) : 0.f;
				dst[4 * i + 0] = transferLUT.toSRGB8[transferLUTIndex(c.r * a)];
				dst[4 * i + 1] = transferLUT.toSRGB8[transferLUTIndex(c.g * a)];
				dst[4 * i + 2] = transferLUT.toSRGB8[transferLUTIndex(c.b * a)];
				dst[4 * i + 3] = 255;
			}

			GLint prevTex = 0;
			GLint prevUnpackAlign = 4;
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
			glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpackAlign);
			if (ex.previewTex == 0)
			{
				glGenTextures(1, &ex.previewTex);
				glBindTexture(GL_TEXTURE_2D, ex.previewTex);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}
			else
			{
				glBindTexture(GL_TEXTURE_2D, ex.previewTex);
			}
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
			glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			if (ex.previewTexW != w || ex.previewTexH != h)
			{
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, dst);
				ex.previewTexW = w;
				ex.previewTexH = h;
			}
			else
			{
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, dst);
			}
			glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
			glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
			ex.textureDirty = false;
		}

		void draw2DIconGlyph(ImDrawList* dl, const ImVec2& bMin, const ImVec2& bMax, bool active)
		{
			const float pad = 4.f;
			const float x0 = std::floor(bMin.x + pad) + 0.5f;
			const float y0 = std::floor(bMin.y + pad) + 0.5f;
			const float x1 = std::ceil(bMax.x - pad) - 0.5f;
			const float y1 = std::ceil(bMax.y - pad) - 0.5f;
			const float xm = std::floor(0.5f * (x0 + x1)) + 0.5f;
			const float ym = std::floor(0.5f * (y0 + y1)) + 0.5f;

			const ImU32 gridCol = active ? IM_COL32(150, 200, 235, 190) : IM_COL32(140, 150, 168, 175);
			const ImU32 axisCol = active ? IM_COL32(220, 240, 255, 245) : IM_COL32(205, 215, 230, 235);
			const ImU32 dotCol = IM_COL32(255, 205, 70, 255);

			dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), gridCol, 0.f, 0, 1.f);
			// Crosshair axes
			dl->AddLine(ImVec2(x0, ym), ImVec2(x1, ym), axisCol, 1.f);
			dl->AddLine(ImVec2(xm, y0), ImVec2(xm, y1), axisCol, 1.f);
			// Highlighted sample point in upper-right quadrant
			const ImVec2 pt(x0 + (x1 - x0) * 0.72f, y0 + (y1 - y0) * 0.28f);
			dl->AddCircleFilled(pt, 2.2f, dotCol);
		}

		void draw1DIconGlyph(ImDrawList* dl, const ImVec2& bMin, const ImVec2& bMax, bool active)
		{
			const float padX = 3.5f;
			const float x0 = std::floor(bMin.x + padX) + 0.5f;
			const float x1 = std::ceil(bMax.x - padX) - 0.5f;
			const float yBase = std::floor(bMin.y + (bMax.y - bMin.y) * 0.68f) + 0.5f;
			const float w = std::max(1.f, x1 - x0);

			const ImU32 lineCol = active ? IM_COL32(220, 240, 255, 245) : IM_COL32(205, 215, 230, 235);
			const ImU32 tickCol = active ? IM_COL32(165, 215, 245, 225) : IM_COL32(160, 170, 188, 215);
			const ImU32 ptrCol = IM_COL32(255, 205, 70, 255);

			dl->AddLine(ImVec2(x0, yBase), ImVec2(x1, yBase), lineCol, 1.2f);
			for (int i = 0; i <= 4; ++i)
			{
				const float tx = std::floor(x0 + w * (static_cast<float>(i) / 4.f)) + 0.5f;
				const float h = (i == 0 || i == 2 || i == 4) ? 5.f : 3.f;
				dl->AddLine(ImVec2(tx, yBase), ImVec2(tx, yBase - h), tickCol, 1.f);
			}
			// Small pointer triangle above the ruler
			const float px = x0 + w * 0.65f;
			const float py = yBase - 6.5f;
			dl->AddTriangleFilled(
				ImVec2(px, py + 3.5f),
				ImVec2(px - 2.6f, py - 0.8f),
				ImVec2(px + 2.6f, py - 0.8f),
				ptrCol);
		}

		void drawPickCrosshairGlyph(ImDrawList* dl, const ImVec2& bMin, const ImVec2& bMax, bool active)
		{
			const float cx = std::floor(0.5f * (bMin.x + bMax.x)) + 0.5f;
			const float cy = std::floor(0.5f * (bMin.y + bMax.y)) + 0.5f;
			const float r = std::max(3.f, 0.5f * std::min(bMax.x - bMin.x, bMax.y - bMin.y) - 5.f);
			const float outer = r + 2.5f;
			const float inner = std::max(1.8f, r - 2.2f);

			const ImU32 ringCol = active ? IM_COL32(130, 235, 255, 255) : IM_COL32(195, 210, 228, 230);
			const ImU32 dotCol = IM_COL32(255, 205, 70, 255);

			dl->AddCircle(ImVec2(cx, cy), r, ringCol, 16, 1.2f);
			dl->AddLine(ImVec2(cx - outer, cy), ImVec2(cx - inner, cy), ringCol, 1.2f);
			dl->AddLine(ImVec2(cx + inner, cy), ImVec2(cx + outer, cy), ringCol, 1.2f);
			dl->AddLine(ImVec2(cx, cy - outer), ImVec2(cx, cy - inner), ringCol, 1.2f);
			dl->AddLine(ImVec2(cx, cy + inner), ImVec2(cx, cy + outer), ringCol, 1.2f);
			dl->AddCircleFilled(ImVec2(cx, cy), 1.8f, dotCol);
		}

		bool drawScalarComponentSelector(ScalarPickComponent& comp)
		{
			static const char* const kItems[] = { "Re(z)", "Im(z)", "|z|" };
			int cur = static_cast<int>(comp);
			ImGui::SetNextItemWidth(68.f);
			if (ImGui::Combo("##pick_comp", &cur, kItems, IM_ARRAYSIZE(kItems)))
			{
				comp = static_cast<ScalarPickComponent>(cur);
				return true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Which component of the hovered fractal coordinate z to extract");
			return false;
		}

		// Render the interactive 2D complex-plane grid inside the Explorer window.
		void drawComplexPlaneCanvas(ParamExplorerState& ex, FractalLayer& L, const Complex<double>& curVal)
		{
			const ImVec2 avail = ImGui::GetContentRegionAvail();
			const float footerH = ImGui::GetTextLineHeightWithSpacing() + 4.f;
			const ImVec2 canvasSize(std::max(160.f, avail.x), std::max(160.f, avail.y - footerH));

			if (ex.pendingInitialSpan > 0.0)
			{
				const float minDim = std::max(100.f, std::min(canvasSize.x, canvasSize.y));
				ex.unitsPerPixel = ex.pendingInitialSpan / static_cast<double>(minDim);
				ex.pendingInitialSpan = 0.0;
			}

			ImGui::InvisibleButton("##complex_plane_canvas", canvasSize,
				ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);

			const bool isHovered = ImGui::IsItemHovered();
			const ImVec2 cMin = ImGui::GetItemRectMin();
			const ImVec2 cMax = ImGui::GetItemRectMax();
			const ImVec2 cCenter(0.5f * (cMin.x + cMax.x), 0.5f * (cMin.y + cMax.y));
			const ImVec2 mousePos = ImGui::GetIO().MousePos;
			const float wheel = ImGui::GetIO().MouseWheel;

			// Zoom around cursor with mouse wheel.
			if (isHovered && wheel != 0.0f)
			{
				const double zoomFactor = std::pow(1.18, -static_cast<double>(wheel));
				zoomViewAt(ex.viewCenter, ex.unitsPerPixel, mousePos, cCenter, zoomFactor, true, false);
			}

			// Pan with right or middle mouse button drag.
			if (isHovered && !ex.panning &&
				(ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
			{
				ex.panning = true;
				ex.panStartMouse = mousePos;
				ex.panStartCenter = ex.viewCenter;
			}
			if (ex.panning)
			{
				if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle))
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
					const double dx = static_cast<double>(mousePos.x - ex.panStartMouse.x) * ex.unitsPerPixel;
					const double dy = static_cast<double>(mousePos.y - ex.panStartMouse.y) * ex.unitsPerPixel;
					ex.viewCenter = Complex<double>(ex.panStartCenter.x - dx, ex.panStartCenter.y + dy);
				}
				else
				{
					ex.panning = false;
				}
			}

			// Grid spacing: target ~80 pixels between major grid lines.
			const double majorStep = niceGridStep(ex.unitsPerPixel * 80.0);
			const int minorSub = minorSubdivisionsForStep(majorStep, false);
			const double minorStep = majorStep / static_cast<double>(minorSub);
			const bool effectiveSnap = ex.snapToGrid ^ ImGui::GetIO().KeyCtrl;

			// Hover updates preview parameter value.
			if (isHovered && !ex.panning)
			{
				Complex<double> val = screenToComplex(mousePos, cCenter, ex.viewCenter, ex.unitsPerPixel);
				if (effectiveSnap)
				{
					val.x = snapToStep(val.x, minorStep);
					val.y = snapToStep(val.y, minorStep);
				}
				val = applyComplexAxisLock(val, curVal, ex.axisLock);
				ex.hoveredValue = val;
				ex.hasHoveredValue = true;

				// Left-click applies hovered value to the main fractal.
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				{
					if (writeParamValue(L.cf, ex.target, ex.hoveredValue))
					{
						readParamValue(L.cf, ex.target, ex.lastKnownCurrentValue);
						L.markChanged(Change::Render);
					}
				}
			}

			// --- Draw the gridded complex plane ---
			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->PushClipRect(cMin, cMax, true);

			dl->AddRectFilled(cMin, cMax, IM_COL32(20, 22, 27, 255));

			const Complex<double> topLeft = screenToComplex(cMin, cCenter, ex.viewCenter, ex.unitsPerPixel);
			const Complex<double> botRight = screenToComplex(cMax, cCenter, ex.viewCenter, ex.unitsPerPixel);
			const double reMin = std::min(topLeft.x, botRight.x);
			const double reMax = std::max(topLeft.x, botRight.x);
			const double imMin = std::min(topLeft.y, botRight.y);
			const double imMax = std::max(topLeft.y, botRight.y);

			// Minor grid lines (guard line count for numerical safety).
			const ImU32 minorCol = IM_COL32(38, 42, 52, 255);
			if (minorStep / ex.unitsPerPixel >= 6.0)
			{
				const double rxStart = std::floor(reMin / minorStep) * minorStep;
				for (int i = 0; i < 400; ++i)
				{
					const double rx = rxStart + i * minorStep;
					if (rx > reMax) break;
					const float sx = std::floor(complexToScreen({ rx, 0.0 }, cCenter, ex.viewCenter, ex.unitsPerPixel).x) + 0.5f;
					if (sx >= cMin.x && sx <= cMax.x)
						dl->AddLine(ImVec2(sx, cMin.y), ImVec2(sx, cMax.y), minorCol, 1.f);
				}
				const double iyStart = std::floor(imMin / minorStep) * minorStep;
				for (int i = 0; i < 400; ++i)
				{
					const double iy = iyStart + i * minorStep;
					if (iy > imMax) break;
					const float sy = std::floor(complexToScreen({ 0.0, iy }, cCenter, ex.viewCenter, ex.unitsPerPixel).y) + 0.5f;
					if (sy >= cMin.y && sy <= cMax.y)
						dl->AddLine(ImVec2(cMin.x, sy), ImVec2(cMax.x, sy), minorCol, 1.f);
				}
			}

			// Major grid lines.
			const ImU32 majorCol = IM_COL32(66, 73, 88, 255);
			const double rxMajorStart = std::floor(reMin / majorStep) * majorStep;
			const double iyMajorStart = std::floor(imMin / majorStep) * majorStep;
			for (int i = 0; i < 120; ++i)
			{
				const double rx = rxMajorStart + i * majorStep;
				if (rx > reMax) break;
				const float sx = std::floor(complexToScreen({ rx, 0.0 }, cCenter, ex.viewCenter, ex.unitsPerPixel).x) + 0.5f;
				if (sx >= cMin.x && sx <= cMax.x)
					dl->AddLine(ImVec2(sx, cMin.y), ImVec2(sx, cMax.y), majorCol, 1.f);
			}
			for (int i = 0; i < 120; ++i)
			{
				const double iy = iyMajorStart + i * majorStep;
				if (iy > imMax) break;
				const float sy = std::floor(complexToScreen({ 0.0, iy }, cCenter, ex.viewCenter, ex.unitsPerPixel).y) + 0.5f;
				if (sy >= cMin.y && sy <= cMax.y)
					dl->AddLine(ImVec2(cMin.x, sy), ImVec2(cMax.x, sy), majorCol, 1.f);
			}

			// Real and imaginary axes (Im = 0 and Re = 0).
			const ImVec2 originPx = complexToScreen({ 0.0, 0.0 }, cCenter, ex.viewCenter, ex.unitsPerPixel);
			const ImU32 axisCol = IM_COL32(125, 150, 185, 225);
			if (originPx.y >= cMin.y && originPx.y <= cMax.y)
			{
				const float ay = std::floor(originPx.y) + 0.5f;
				dl->AddLine(ImVec2(cMin.x, ay), ImVec2(cMax.x, ay), axisCol, 1.5f);
			}
			if (originPx.x >= cMin.x && originPx.x <= cMax.x)
			{
				const float ax = std::floor(originPx.x) + 0.5f;
				dl->AddLine(ImVec2(ax, cMin.y), ImVec2(ax, cMax.y), axisCol, 1.5f);
			}

			// Subtle translucent axis label strips along bottom (Re) and left (Im).
			const float textH = ImGui::GetTextLineHeight();
			const float bottomStripH = textH + 4.f;
			dl->AddRectFilled(ImVec2(cMin.x, cMax.y - bottomStripH), cMax, IM_COL32(16, 18, 22, 195));

			const ImU32 labelCol = IM_COL32(185, 195, 212, 235);
			float lastLabelRightX = cMin.x - 100.f;
			for (int i = 0; i < 120; ++i)
			{
				const double rx = rxMajorStart + i * majorStep;
				if (rx > reMax) break;
				const float sx = complexToScreen({ rx, 0.0 }, cCenter, ex.viewCenter, ex.unitsPerPixel).x;
				if (sx < cMin.x + 28.f || sx > cMax.x - 24.f) continue;
				const std::string txt = formatTickLabel(rx, majorStep);
				const ImVec2 sz = ImGui::CalcTextSize(txt.c_str());
				const float lx = sx - 0.5f * sz.x;
				if (lx > lastLabelRightX + 6.f)
				{
					dl->AddText(ImVec2(lx, cMax.y - bottomStripH + 2.f), labelCol, txt.c_str());
					lastLabelRightX = lx + sz.x;
				}
			}

			float lastLabelTopY = cMax.y + 100.f;
			for (int i = 0; i < 120; ++i)
			{
				const double iy = iyMajorStart + i * majorStep;
				if (iy > imMax) break;
				const float sy = complexToScreen({ 0.0, iy }, cCenter, ex.viewCenter, ex.unitsPerPixel).y;
				if (sy < cMin.y + 18.f || sy > cMax.y - bottomStripH - 10.f) continue;
				const std::string txt = formatTickLabel(iy, majorStep);
				const ImVec2 sz = ImGui::CalcTextSize(txt.c_str());
				const float ly = sy - 0.5f * sz.y;
				if (ly + sz.y + 4.f < lastLabelTopY)
				{
					dl->AddRectFilled(
						ImVec2(cMin.x + 2.f, ly - 1.f),
						ImVec2(cMin.x + 6.f + sz.x, ly + sz.y + 1.f),
						IM_COL32(16, 18, 22, 185), 2.f);
					dl->AddText(ImVec2(cMin.x + 4.f, ly), labelCol, txt.c_str());
					lastLabelTopY = ly;
				}
			}

			// Axis name badges ("Im" top-left, "Re" bottom-right).
			const ImU32 axisNameCol = IM_COL32(140, 175, 220, 230);
			dl->AddText(ImVec2(cMin.x + 5.f, cMin.y + 3.f), axisNameCol, "Im");
			const ImVec2 reSz = ImGui::CalcTextSize("Re");
			dl->AddText(ImVec2(cMax.x - reSz.x - 5.f, cMax.y - bottomStripH + 2.f), axisNameCol, "Re");

			// Locked-axis guide rail through the current value.
			const ImVec2 curPx = complexToScreen(curVal, cCenter, ex.viewCenter, ex.unitsPerPixel);
			if (ex.axisLock == ComplexAxisLock::Real && curPx.x >= cMin.x && curPx.x <= cMax.x)
			{
				const float lx = std::floor(curPx.x) + 0.5f;
				dl->AddLine(ImVec2(lx, cMin.y), ImVec2(lx, cMax.y - bottomStripH), IM_COL32(255, 200, 55, 130), 1.5f);
			}
			else if (ex.axisLock == ComplexAxisLock::Imag && curPx.y >= cMin.y && curPx.y <= cMax.y - bottomStripH)
			{
				const float ly = std::floor(curPx.y) + 0.5f;
				dl->AddLine(ImVec2(cMin.x, ly), ImVec2(cMax.x, ly), IM_COL32(255, 200, 55, 130), 1.5f);
			}

			// Hovered crosshair + delta connector.
			if (ex.hasHoveredValue)
			{
				const ImVec2 hovPx = complexToScreen(ex.hoveredValue, cCenter, ex.viewCenter, ex.unitsPerPixel);
				if (isHovered && !ex.panning)
				{
					if (ex.axisLock != ComplexAxisLock::Real)
						dl->AddLine(ImVec2(hovPx.x, cMin.y), ImVec2(hovPx.x, cMax.y - bottomStripH), IM_COL32(140, 215, 255, 85), 1.f);
					if (ex.axisLock != ComplexAxisLock::Imag)
						dl->AddLine(ImVec2(cMin.x, hovPx.y), ImVec2(cMax.x, hovPx.y), IM_COL32(140, 215, 255, 85), 1.f);
				}
				dl->AddLine(curPx, hovPx, IM_COL32(255, 205, 70, 95), 1.2f);
				dl->AddCircle(hovPx, 5.5f, IM_COL32(105, 220, 255, 245), 16, 1.8f);
				dl->AddCircleFilled(hovPx, 2.2f, IM_COL32(105, 220, 255, 245));
			}

			// Current parameter value marker (gold dot, or clamped edge indicator if panned out).
			const bool curInBounds =
				curPx.x >= cMin.x && curPx.x <= cMax.x &&
				curPx.y >= cMin.y && curPx.y <= cMax.y;
			if (curInBounds)
			{
				dl->AddCircleFilled(curPx, 5.f, IM_COL32(255, 200, 55, 255));
				dl->AddCircle(curPx, 5.5f, IM_COL32(15, 15, 18, 245), 16, 1.5f);
			}
			else
			{
				const ImVec2 clamped(
					std::clamp(curPx.x, cMin.x + 8.f, cMax.x - 8.f),
					std::clamp(curPx.y, cMin.y + 8.f, cMax.y - bottomStripH - 8.f));
				dl->AddCircle(clamped, 5.f, IM_COL32(255, 200, 55, 210), 12, 1.5f);
			}

			dl->PopClipRect();
			dl->AddRect(cMin, cMax, IM_COL32(75, 82, 96, 255));
		}

		// Render the interactive 1D horizontal ruler inside the Explorer window.
		void drawScalarRulerCanvas(ParamExplorerState& ex, FractalLayer& L, const Complex<double>& curVal)
		{
			const bool isInt = (ex.target.kind == ParamKind::Int);
			const ImVec2 avail = ImGui::GetContentRegionAvail();
			const float footerH = ImGui::GetTextLineHeightWithSpacing() + 4.f;
			const ImVec2 canvasSize(std::max(200.f, avail.x), std::max(72.f, avail.y - footerH));

			if (ex.pendingInitialSpan > 0.0)
			{
				ex.unitsPerPixel = ex.pendingInitialSpan / static_cast<double>(std::max(120.f, canvasSize.x));
				ex.pendingInitialSpan = 0.0;
			}

			ImGui::InvisibleButton("##scalar_ruler_canvas", canvasSize,
				ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);

			const bool isHovered = ImGui::IsItemHovered();
			const ImVec2 cMin = ImGui::GetItemRectMin();
			const ImVec2 cMax = ImGui::GetItemRectMax();
			const float cCenterX = 0.5f * (cMin.x + cMax.x);
			const ImVec2 cCenter(cCenterX, 0.5f * (cMin.y + cMax.y));
			const ImVec2 mousePos = ImGui::GetIO().MousePos;
			const float wheel = ImGui::GetIO().MouseWheel;

			// Horizontal cursor-anchored zoom with mouse wheel.
			if (isHovered && wheel != 0.0f)
			{
				const double zoomFactor = std::pow(1.18, -static_cast<double>(wheel));
				zoomViewAt(ex.viewCenter, ex.unitsPerPixel, mousePos, cCenter, zoomFactor, false, isInt);
			}

			// Horizontal pan with right or middle mouse drag.
			if (isHovered && !ex.panning &&
				(ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)))
			{
				ex.panning = true;
				ex.panStartMouse = mousePos;
				ex.panStartCenter = ex.viewCenter;
			}
			if (ex.panning)
			{
				if (ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle))
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
					const double dx = static_cast<double>(mousePos.x - ex.panStartMouse.x) * ex.unitsPerPixel;
					ex.viewCenter.x = ex.panStartCenter.x - dx;
				}
				else
				{
					ex.panning = false;
				}
			}

			// Major & minor ruler ticks.
			double majorStep = niceGridStep(ex.unitsPerPixel * 90.0);
			if (isInt) majorStep = std::max(1.0, std::round(majorStep));
			int minorSub = minorSubdivisionsForStep(majorStep, true);
			double minorStep = majorStep / static_cast<double>(minorSub);
			if (isInt && minorStep < 1.0)
			{
				minorSub = std::max(1, static_cast<int>(std::llround(majorStep)));
				minorStep = majorStep / static_cast<double>(minorSub);
			}
			const bool effectiveSnap = isInt || (ex.snapToGrid ^ ImGui::GetIO().KeyCtrl);

			// Hover updates preview scalar value.
			if (isHovered && !ex.panning)
			{
				double x = screenToScalar(mousePos.x, cCenterX, ex.viewCenter.x, ex.unitsPerPixel);
				if (isInt)
					x = std::round(x);
				else if (effectiveSnap)
					x = snapToStep(x, minorStep);
				ex.hoveredValue = Complex<double>(x, 0.0);
				ex.hasHoveredValue = true;

				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
				{
					if (writeParamValue(L.cf, ex.target, ex.hoveredValue))
					{
						readParamValue(L.cf, ex.target, ex.lastKnownCurrentValue);
						L.markChanged(Change::Render);
					}
				}
			}

			// --- Draw the ruler ---
			ImDrawList* dl = ImGui::GetWindowDrawList();
			dl->PushClipRect(cMin, cMax, true);

			dl->AddRectFilled(cMin, cMax, IM_COL32(20, 22, 27, 255));

			const float h = cMax.y - cMin.y;
			const float textH = ImGui::GetTextLineHeight();
			const float spineY = std::floor(cMin.y + std::clamp(h * 0.24f, 12.f, 24.f)) + 0.5f;
			const float majorTickBot = std::min(cMax.y - textH - 6.f, spineY + std::max(18.f, h * 0.34f));
			const float medTickBot = spineY + (majorTickBot - spineY) * 0.68f;
			const float minorTickBot = spineY + (majorTickBot - spineY) * 0.40f;

			const double xMin = screenToScalar(cMin.x, cCenterX, ex.viewCenter.x, ex.unitsPerPixel);
			const double xMax = screenToScalar(cMax.x, cCenterX, ex.viewCenter.x, ex.unitsPerPixel);

			// Translucent delta band between current value and hovered value.
			const float curX = scalarToScreen(curVal.x, cCenterX, ex.viewCenter.x, ex.unitsPerPixel);
			if (ex.hasHoveredValue)
			{
				const float hovX = scalarToScreen(ex.hoveredValue.x, cCenterX, ex.viewCenter.x, ex.unitsPerPixel);
				dl->AddRectFilled(
					ImVec2(std::min(curX, hovX), spineY),
					ImVec2(std::max(curX, hovX), cMax.y - 1.f),
					IM_COL32(100, 215, 255, 28));
			}

			// Ruler spine line.
			dl->AddLine(ImVec2(cMin.x, spineY), ImVec2(cMax.x, spineY), IM_COL32(115, 128, 148, 220), 1.5f);

			// Zero reference line if visible.
			const float zeroX = std::floor(scalarToScreen(0.0, cCenterX, ex.viewCenter.x, ex.unitsPerPixel)) + 0.5f;
			if (zeroX >= cMin.x && zeroX <= cMax.x)
				dl->AddLine(ImVec2(zeroX, cMin.y), ImVec2(zeroX, cMax.y), IM_COL32(120, 150, 190, 130), 1.5f);

			// Minor and medium ticks.
			const ImU32 minorTickCol = IM_COL32(90, 98, 114, 210);
			const ImU32 medTickCol = IM_COL32(130, 140, 160, 225);
			const double minorPxSpacing = minorStep / ex.unitsPerPixel;
			if (minorSub > 1 && minorPxSpacing >= 4.0)
			{
				const double startMajor = std::floor(xMin / majorStep) * majorStep;
				for (int m = 0; m < 100; ++m)
				{
					const double base = startMajor + m * majorStep;
					if (base > xMax + majorStep) break;
					for (int s = 1; s < minorSub; ++s)
					{
						const double xv = base + s * minorStep;
						if (xv < xMin || xv > xMax) continue;
						const float sx = std::floor(scalarToScreen(xv, cCenterX, ex.viewCenter.x, ex.unitsPerPixel)) + 0.5f;
						const bool isMid = (minorSub % 2 == 0) && (s == minorSub / 2);
						dl->AddLine(ImVec2(sx, spineY), ImVec2(sx, isMid ? medTickBot : minorTickBot),
							isMid ? medTickCol : minorTickCol, 1.f);
					}
				}
			}

			// Major ticks and numeric labels.
			const ImU32 majorTickCol = IM_COL32(185, 195, 212, 240);
			const ImU32 labelCol = IM_COL32(195, 205, 220, 240);
			const double startMajor = std::floor(xMin / majorStep) * majorStep;
			float lastLabelRightX = cMin.x - 100.f;
			for (int m = 0; m < 120; ++m)
			{
				const double xv = startMajor + m * majorStep;
				if (xv > xMax) break;
				const float sx = std::floor(scalarToScreen(xv, cCenterX, ex.viewCenter.x, ex.unitsPerPixel)) + 0.5f;
				if (sx < cMin.x || sx > cMax.x) continue;
				dl->AddLine(ImVec2(sx, spineY), ImVec2(sx, majorTickBot), majorTickCol, 1.2f);
				const std::string txt = formatTickLabel(xv, majorStep);
				const ImVec2 sz = ImGui::CalcTextSize(txt.c_str());
				const float lx = sx - 0.5f * sz.x;
				if (lx > lastLabelRightX + 6.f && lx >= cMin.x + 2.f && lx + sz.x <= cMax.x - 2.f)
				{
					dl->AddText(ImVec2(lx, majorTickBot + 3.f), labelCol, txt.c_str());
					lastLabelRightX = lx + sz.x;
				}
			}

			// Current parameter value pin (gold vertical line + top downward triangle).
			if (curX >= cMin.x && curX <= cMax.x)
			{
				const float px = std::floor(curX) + 0.5f;
				dl->AddLine(ImVec2(px, cMin.y + 2.f), ImVec2(px, cMax.y - 2.f), IM_COL32(255, 200, 55, 235), 2.f);
				dl->AddTriangleFilled(
					ImVec2(px, spineY),
					ImVec2(px - 6.f, cMin.y + 2.f),
					ImVec2(px + 6.f, cMin.y + 2.f),
					IM_COL32(255, 200, 55, 255));
			}
			else
			{
				const float edgeX = (curX < cMin.x) ? (cMin.x + 7.f) : (cMax.x - 7.f);
				const float dir = (curX < cMin.x) ? -1.f : 1.f;
				dl->AddTriangleFilled(
					ImVec2(edgeX + 5.f * dir, spineY),
					ImVec2(edgeX - 3.f * dir, spineY - 5.f),
					ImVec2(edgeX - 3.f * dir, spineY + 5.f),
					IM_COL32(255, 200, 55, 215));
			}

			// Hovered value needle (cyan vertical line + bottom pointer).
			if (ex.hasHoveredValue)
			{
				const float hx = std::floor(scalarToScreen(ex.hoveredValue.x, cCenterX, ex.viewCenter.x, ex.unitsPerPixel)) + 0.5f;
				if (hx >= cMin.x && hx <= cMax.x)
				{
					dl->AddLine(ImVec2(hx, cMin.y + 1.f), ImVec2(hx, cMax.y - 1.f), IM_COL32(105, 220, 255, 240), 1.6f);
					dl->AddTriangleFilled(
						ImVec2(hx, cMax.y - 9.f),
						ImVec2(hx - 5.f, cMax.y - 1.f),
						ImVec2(hx + 5.f, cMax.y - 1.f),
						IM_COL32(105, 220, 255, 255));
				}
			}

			dl->PopClipRect();
			dl->AddRect(cMin, cMax, IM_COL32(75, 82, 96, 255));
		}
		bool mappingTargetEnabled(const clFractal& cf, const ParamRef& ref)
		{
			if (ref.section != ParamSection::Mapping)
				return true;
			return ref.mappingIndex >= 0 &&
				ref.mappingIndex < static_cast<int>(cf.mappings.size()) &&
				cf.mappings[ref.mappingIndex].enabled;
		}
	}

	// =======================================================================
	// Pure math & parameter-access helpers
	// =======================================================================

	parameterMaps* sectionParamsPtr(clFractal& cf, const ParamRef& ref)
	{
		switch (ref.section)
		{
		case ParamSection::Formula: return &cf.params.fractalParameterMaps;
		case ParamSection::Inside:  return &cf.params.insideColoringParameterMaps;
		case ParamSection::Outside: return &cf.params.outsideColoringParameterMaps;
		case ParamSection::Mapping:
			if (ref.mappingIndex < 0 || ref.mappingIndex >= static_cast<int>(cf.mappings.size()))
				return nullptr;
			return &cf.mappings[ref.mappingIndex].params;
		}
		return nullptr;
	}

	const parameterMaps* sectionParamsPtr(const clFractal& cf, const ParamRef& ref)
	{
		switch (ref.section)
		{
		case ParamSection::Formula: return &cf.params.fractalParameterMaps;
		case ParamSection::Inside:  return &cf.params.insideColoringParameterMaps;
		case ParamSection::Outside: return &cf.params.outsideColoringParameterMaps;
		case ParamSection::Mapping:
			if (ref.mappingIndex < 0 || ref.mappingIndex >= static_cast<int>(cf.mappings.size()))
				return nullptr;
			return &cf.mappings[ref.mappingIndex].params;
		}
		return nullptr;
	}

	bool readParamValue(const clFractal& cf, const ParamRef& ref, Complex<double>& outVal)
	{
		if (ref.builtin == BuiltinParam::ColorDensity)
		{
			if (ref.section == ParamSection::Inside)
			{
				outVal = Complex<double>(static_cast<double>(cf.insideColorDensity), 0.0);
				return true;
			}
			if (ref.section == ParamSection::Outside)
			{
				outVal = Complex<double>(static_cast<double>(cf.outsideColorDensity), 0.0);
				return true;
			}
			return false;
		}
		const parameterMaps* pm = sectionParamsPtr(cf, ref);
		if (!pm) return false;
		switch (ref.kind)
		{
		case ParamKind::Int:
		{
			auto it = pm->integerParameters.find(ref.name);
			if (it == pm->integerParameters.end()) return false;
			outVal = Complex<double>(static_cast<double>(it->second.first), 0.0);
			return true;
		}
		case ParamKind::Real:
		{
			auto it = pm->realParameters.find(ref.name);
			if (it == pm->realParameters.end()) return false;
			outVal = Complex<double>(it->second.first, 0.0);
			return true;
		}
		case ParamKind::Complex:
		{
			auto it = pm->complexParameters.find(ref.name);
			if (it == pm->complexParameters.end()) return false;
			outVal = it->second.first;
			return true;
		}
		}
		return false;
	}

	bool writeParamValue(clFractal& cf, const ParamRef& ref, const Complex<double>& val)
	{
		if (ref.builtin == BuiltinParam::ColorDensity)
		{
			if (ref.section == ParamSection::Inside)
			{
				cf.insideColorDensity = sanitizeColorDensity(static_cast<float>(val.x));
				return true;
			}
			if (ref.section == ParamSection::Outside)
			{
				cf.outsideColorDensity = sanitizeColorDensity(static_cast<float>(val.x));
				return true;
			}
			return false;
		}
		parameterMaps* pm = sectionParamsPtr(cf, ref);
		if (!pm) return false;
		switch (ref.kind)
		{
		case ParamKind::Int:
		{
			auto it = pm->integerParameters.find(ref.name);
			if (it == pm->integerParameters.end()) return false;
			it->second.first = static_cast<int>(std::llround(val.x));
			return true;
		}
		case ParamKind::Real:
		{
			auto it = pm->realParameters.find(ref.name);
			if (it == pm->realParameters.end()) return false;
			it->second.first = val.x;
			return true;
		}
		case ParamKind::Complex:
		{
			auto it = pm->complexParameters.find(ref.name);
			if (it == pm->complexParameters.end()) return false;
			it->second.first = val;
			return true;
		}
		}
		return false;
	}

	double niceGridStep(double rawStep)
	{
		if (!(rawStep > 0.0) || !std::isfinite(rawStep))
			return 1.0;
		const double exp10 = std::floor(std::log10(rawStep));
		const double base = std::pow(10.0, exp10);
		const double frac = rawStep / base;
		if (frac < 1.5) return 1.0 * base;
		if (frac < 3.5) return 2.0 * base;
		if (frac < 7.5) return 5.0 * base;
		return 10.0 * base;
	}

	int minorSubdivisionsForStep(double majorStep, bool is1DRuler)
	{
		const int m = stepMantissa(majorStep);
		if (is1DRuler)
		{
			if (m == 1) return 10;
			if (m == 2) return 4;
			return 5;
		}
		return (m == 2) ? 4 : 5;
	}

	double niceInitialSpan(double magnitude, bool isInt)
	{
		if (!std::isfinite(magnitude)) magnitude = 0.0;
		magnitude = std::fabs(magnitude);
		if (isInt)
			return std::max(20.0, niceGridStep(std::max(10.0, 2.5 * magnitude)));
		if (magnitude < 1e-12)
			return 4.0;
		return niceGridStep(2.5 * magnitude);
	}

	Complex<double> screenToComplex(const ImVec2& screenPos, const ImVec2& canvasCenter,
		const Complex<double>& viewCenter, double unitsPerPixel)
	{
		return Complex<double>(
			viewCenter.x + static_cast<double>(screenPos.x - canvasCenter.x) * unitsPerPixel,
			viewCenter.y - static_cast<double>(screenPos.y - canvasCenter.y) * unitsPerPixel);
	}

	ImVec2 complexToScreen(const Complex<double>& z, const ImVec2& canvasCenter,
		const Complex<double>& viewCenter, double unitsPerPixel)
	{
		return ImVec2(
			canvasCenter.x + static_cast<float>((z.x - viewCenter.x) / unitsPerPixel),
			canvasCenter.y - static_cast<float>((z.y - viewCenter.y) / unitsPerPixel));
	}

	ComplexAxisLock toggleComplexAxisLock(ComplexAxisLock current, ComplexAxisLock clicked)
	{
		if (clicked == ComplexAxisLock::None)
			return ComplexAxisLock::None;
		return (current == clicked) ? ComplexAxisLock::None : clicked;
	}

	Complex<double> applyComplexAxisLock(const Complex<double>& candidate,
		const Complex<double>& lockedRef, ComplexAxisLock lock)
	{
		switch (lock)
		{
		case ComplexAxisLock::Real:
			return Complex<double>(lockedRef.x, candidate.y);
		case ComplexAxisLock::Imag:
			return Complex<double>(candidate.x, lockedRef.y);
		case ComplexAxisLock::None:
		default:
			return candidate;
		}
	}

	Complex<double> projectPickedComplex(const Complex<double>& pickedZ, const ParamKind kind,
		const ScalarPickComponent component, const Complex<double>& currentVal, const ComplexAxisLock axisLock)
	{
		if (kind == ParamKind::Complex)
			return applyComplexAxisLock(pickedZ, currentVal, axisLock);

		double scalar = pickedZ.x;
		switch (component)
		{
		case ScalarPickComponent::Real:
			scalar = pickedZ.x;
			break;
		case ScalarPickComponent::Imag:
			scalar = pickedZ.y;
			break;
		case ScalarPickComponent::Magnitude:
			scalar = std::hypot(pickedZ.x, pickedZ.y);
			break;
		}
		if (kind == ParamKind::Int)
			scalar = std::round(scalar);
		return Complex<double>(scalar, 0.0);
	}

	const char* scalarPickComponentLabel(const ScalarPickComponent component)
	{
		switch (component)
		{
		case ScalarPickComponent::Real:      return "Re(z)";
		case ScalarPickComponent::Imag:      return "Im(z)";
		case ScalarPickComponent::Magnitude: return "|z|";
		}
		return "Re(z)";
	}

	double screenToScalar(float screenX, float canvasCenterX, double viewCenterX, double unitsPerPixel)
	{
		return viewCenterX + static_cast<double>(screenX - canvasCenterX) * unitsPerPixel;
	}

	float scalarToScreen(double x, float canvasCenterX, double viewCenterX, double unitsPerPixel)
	{
		return canvasCenterX + static_cast<float>((x - viewCenterX) / unitsPerPixel);
	}

	void zoomViewAt(Complex<double>& viewCenter, double& unitsPerPixel,
		const ImVec2& anchorScreen, const ImVec2& canvasCenter,
		double zoomFactor, bool is2D, bool isInt)
	{
		if (!(zoomFactor > 0.0) || !std::isfinite(zoomFactor)) return;
		const double minScale = isInt ? kMinUnitsPerPixelInt : kMinUnitsPerPixelDouble;
		const double newScale = std::clamp(unitsPerPixel * zoomFactor, minScale, kMaxUnitsPerPixel);
		if (is2D)
		{
			const Complex<double> anchorVal = screenToComplex(anchorScreen, canvasCenter, viewCenter, unitsPerPixel);
			unitsPerPixel = newScale;
			viewCenter.x = anchorVal.x - static_cast<double>(anchorScreen.x - canvasCenter.x) * newScale;
			viewCenter.y = anchorVal.y + static_cast<double>(anchorScreen.y - canvasCenter.y) * newScale;
		}
		else
		{
			const double anchorVal = screenToScalar(anchorScreen.x, canvasCenter.x, viewCenter.x, unitsPerPixel);
			unitsPerPixel = newScale;
			viewCenter.x = anchorVal - static_cast<double>(anchorScreen.x - canvasCenter.x) * newScale;
		}
	}

	clSize computePreviewSize(const clSize& mainSize, float availW, float availH, int maxSide)
	{
		const int srcW = std::max(1, mainSize.x);
		const int srcH = std::max(1, mainSize.y);
		const double aspect = static_cast<double>(srcW) / static_cast<double>(srcH);

		double fitW = std::max(64.0, static_cast<double>(availW));
		double fitH = std::max(64.0, static_cast<double>(availH));
		if (fitW / fitH > aspect)
			fitW = fitH * aspect;
		else
			fitH = fitW / aspect;

		const double cap = static_cast<double>(std::max(64, maxSide));
		const double longest = std::max(fitW, fitH);
		if (longest > cap)
		{
			const double s = cap / longest;
			fitW *= s;
			fitH *= s;
		}

		// Quantize to multiples of 8 (OpenCL WG_X/WG_Y) to match workgroup tiles
		// and avoid reallocating buffers on 1-pixel window resizes.
		auto quantize8 = [](double v) -> int {
			int q = static_cast<int>(std::lround(v / 8.0)) * 8;
			return std::max(32, q);
		};
		return clSize(quantize8(fitW), quantize8(fitH));
	}

	std::string formatTickLabel(double value, double step)
	{
		if (!std::isfinite(value)) return "0";
		if (std::fabs(value) < std::max(step * 1e-6, 1e-15))
			value = 0.0;
		char buf[64];
		if ((std::fabs(value) >= 1e6 || (std::fabs(value) > 0.0 && step < 1e-4)))
		{
			std::snprintf(buf, sizeof(buf), "%.2e", value);
			return buf;
		}
		int decimals = std::clamp(
			(step > 0.0) ? static_cast<int>(std::ceil(-std::log10(step) - 1e-9)) : 0,
			0, 8);
		if (step > 0.0)
		{
			double scale = std::pow(10.0, decimals);
			while (decimals < 8 && std::fabs(step * scale - std::round(step * scale)) > 1e-5)
			{
				decimals++;
				scale *= 10.0;
			}
		}
		std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
		return buf;
	}

	std::string formatParamValue(const Complex<double>& val, ParamKind kind, double precisionHint)
	{
		char buf[128];
		if (kind == ParamKind::Int)
		{
			std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(std::llround(val.x)));
			return buf;
		}
		const double hint = (precisionHint > 0.0 && std::isfinite(precisionHint)) ? precisionHint : 1e-3;
		const int decimals = std::clamp(
			static_cast<int>(std::ceil(-std::log10(hint) - 1e-9)) + 1,
			2, 10);
		if (kind == ParamKind::Real)
		{
			if (std::fabs(val.x) >= 1e7 || (std::fabs(val.x) > 0.0 && hint < 1e-6))
				std::snprintf(buf, sizeof(buf), "%.5e", val.x);
			else
				std::snprintf(buf, sizeof(buf), "%.*f", decimals, val.x);
			return buf;
		}
		const char sign = (val.y < 0.0) ? '-' : '+';
		const double absY = std::fabs(val.y);
		if (std::max(std::fabs(val.x), absY) >= 1e7 || hint < 1e-6)
			std::snprintf(buf, sizeof(buf), "%.4e %c %.4ei", val.x, sign, absY);
		else
			std::snprintf(buf, sizeof(buf), "%.*f %c %.*fi", decimals, val.x, sign, decimals, absY);
		return buf;
	}

	// =======================================================================
	// UI & GPU lifecycle
	// =======================================================================

	void beginPanels(AppState& app)
	{
		ParamExplorerState& ex = app.paramExplorer;
		ex.editingWidgetActiveThisFrame = false;
		ex.editingIconHoveredThisFrame = false;
		if (app.layerChanged)
		{
			ex.editingParam = {};
			if (ex.open)
				close(app);
		}
	}

	bool drawExploreIconButton(ParamExplorerState& explorer, FractalLayer& L,
		const ParamRef& ref, const ImVec2& widgetMin, const ImVec2& widgetMax, bool widgetActive)
	{
		if (widgetActive)
		{
			explorer.editingParam = ref;
			explorer.editingWidgetActiveThisFrame = true;
		}

		const float btnSize = ImGui::GetFrameHeight();
		const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
		const ImVec2 hoverMax(widgetMax.x + 2.f * (spacing + btnSize) + 4.f, widgetMax.y);
		const bool winHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		const bool rowHovered = winHovered && ImGui::IsMouseHoveringRect(widgetMin, hoverMax, false);
		const bool isTarget = explorer.open && (explorer.target == ref);
		const bool isGridExplored = isTarget && explorer.explorerWindowOpen;
		const bool isFractalPicking = isTarget && explorer.pickFromFractal;
		const bool isEditing = (explorer.editingParam == ref);

		if (!(widgetActive || isEditing || rowHovered || isTarget))
			return false;

		ImGui::SameLine(0.f, spacing);
		const float rowHeight = widgetMax.y - widgetMin.y;
		if (rowHeight > btnSize + 1.f)
			ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 0.5f * (rowHeight - btnSize));

		ImGui::PushID(static_cast<int>(ref.section));
		ImGui::PushID(static_cast<int>(ref.builtin));
		ImGui::PushID(ref.mappingIndex);
		ImGui::PushID(ref.name.c_str());

		// Button 1: Gridded 2D/1D Parameter Explorer
		if (isGridExplored)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.44f, 0.62f, 1.f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.54f, 0.74f, 1.f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.14f, 0.36f, 0.52f, 1.f));
		}
		const bool exploreClicked = ImGui::Button("##explore_param", ImVec2(btnSize, btnSize));
		if (isGridExplored)
			ImGui::PopStyleColor(3);

		const ImVec2 bMin = ImGui::GetItemRectMin();
		const ImVec2 bMax = ImGui::GetItemRectMax();
		ImDrawList* dl = ImGui::GetWindowDrawList();
		if (ref.kind == ParamKind::Complex)
			draw2DIconGlyph(dl, bMin, bMax, isGridExplored);
		else
			draw1DIconGlyph(dl, bMin, bMax, isGridExplored);

		if (ImGui::IsItemHovered())
		{
			explorer.editingIconHoveredThisFrame = true;
			ImGui::SetTooltip("Explore '%s' (%s)",
				ref.name.c_str(),
				ref.kind == ParamKind::Complex ? "2D complex plane" : "1D scale");
		}

		// Button 2: Pick directly from any open fractal viewport
		ImGui::SameLine(0.f, spacing);
		if (isFractalPicking)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.50f, 0.56f, 1.f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.60f, 0.68f, 1.f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.10f, 0.40f, 0.46f, 1.f));
		}
		const bool pickClicked = ImGui::Button("##pick_from_fractal_param", ImVec2(btnSize, btnSize));
		if (isFractalPicking)
			ImGui::PopStyleColor(3);

		const ImVec2 pMin = ImGui::GetItemRectMin();
		const ImVec2 pMax = ImGui::GetItemRectMax();
		drawPickCrosshairGlyph(dl, pMin, pMax, isFractalPicking);

		if (ImGui::IsItemHovered())
		{
			explorer.editingIconHoveredThisFrame = true;
			if (isFractalPicking)
				ImGui::SetTooltip("Picking '%s' from open fractal windows (click to stop)", ref.name.c_str());
			else
				ImGui::SetTooltip("Pick '%s' from any open fractal window", ref.name.c_str());
		}

		ImGui::PopID();
		ImGui::PopID();
		ImGui::PopID();
		ImGui::PopID();

		if (exploreClicked)
			open(explorer, L, ref);
		else if (pickClicked)
			openFractalPicker(explorer, L, ref);
		return exploreClicked || pickClicked;
	}

	namespace
	{
		bool initExplorerTarget(ParamExplorerState& explorer, const FractalLayer& L, const ParamRef& ref)
		{
			Complex<double> curVal;
			if (!readParamValue(L.cf, ref, curVal))
				return false;

			if (explorer.previewLayerId == 0)
				explorer.previewLayerId = newLayerId();

			const bool switchingParam = !explorer.open || !(explorer.target == ref);
			if (switchingParam)
			{
				explorer.target = ref;
				explorer.viewCenter = curVal;
				const double mag = (ref.kind == ParamKind::Complex)
					? std::hypot(curVal.x, curVal.y)
					: std::fabs(curVal.x);
				explorer.pendingInitialSpan = niceInitialSpan(mag, ref.kind == ParamKind::Int);
				explorer.hasHoveredValue = false;
				explorer.hoveredValue = curVal;
				explorer.lastKnownCurrentValue = curVal;
				explorer.axisLock = ComplexAxisLock::None;
				explorer.panning = false;
				explorer.hoveredSourceDocId = 0;
				explorer.mouseOverSourceViewport = false;
				explorer.desiredPreviewSize = computePreviewSize(L.cf.image.size, 360.f, 250.f, kMaxPreviewSide);
				explorer.imageHalf.clear();
				explorer.textureDirty = false;
				explorer.hasPreviewTexParam = false;
				cancelPreviewRender(explorer);
			}
			return true;
		}
	}

	void open(ParamExplorerState& explorer, const FractalLayer& L, const ParamRef& ref)
	{
		const bool switchingParam = !explorer.open || !(explorer.target == ref);
		if (!initExplorerTarget(explorer, L, ref))
			return;

		if (switchingParam)
			explorer.pickFromFractal = false;

		explorer.open = true;
		explorer.explorerWindowOpen = true;
		explorer.focusExplorer = true;
		if (explorer.useMainView)
		{
			explorer.previewOpen = false;
			explorer.focusPreview = false;
		}
		else
		{
			explorer.previewOpen = true;
			explorer.focusPreview = true;
		}
	}

	void openFractalPicker(ParamExplorerState& explorer, const FractalLayer& L, const ParamRef& ref)
	{
		// Clicking the active crosshair icon again toggles picking off.
		if (explorer.open && explorer.pickFromFractal && explorer.target == ref)
		{
			explorer.pickFromFractal = false;
			explorer.mouseOverSourceViewport = false;
			explorer.hoveredSourceDocId = 0;
			if (!explorer.explorerWindowOpen)
			{
				explorer.open = false;
				explorer.previewOpen = false;
				explorer.hasHoveredValue = false;
				explorer.imageHalf.clear();
				explorer.textureDirty = false;
				explorer.hasPreviewTexParam = false;
				cancelPreviewRender(explorer);
			}
			return;
		}

		if (!initExplorerTarget(explorer, L, ref))
			return;

		explorer.open = true;
		explorer.pickFromFractal = true;
		explorer.explorerWindowOpen = false;
		explorer.focusExplorer = false;
		if (explorer.useMainView)
		{
			explorer.previewOpen = false;
			explorer.focusPreview = false;
		}
		else
		{
			explorer.previewOpen = true;
			explorer.focusPreview = true;
		}
	}

	void close(AppState& app)
	{
		ParamExplorerState& ex = app.paramExplorer;
		ex.open = false;
		ex.explorerWindowOpen = false;
		ex.previewOpen = false;
		ex.pickFromFractal = false;
		ex.hoveredSourceDocId = 0;
		ex.mouseOverSourceViewport = false;
		ex.panning = false;
		ex.hasHoveredValue = false;
		ex.axisLock = ComplexAxisLock::None;
		ex.imageHalf.clear();
		ex.textureDirty = false;
		ex.hasPreviewTexParam = false;
		cancelPreviewRender(ex);

		if (!ex.hasReleasedGpu && ex.previewLayerId != 0)
		{
			GpuJob job;
			job.kind = GpuJob::Kind::Release;
			job.layer = ex.previewLayerId;
			app.gpu.submit(std::move(job));
			ex.hasReleasedGpu = true;
		}
	}

	bool drawExplorerWindow(AppState& app)
	{
		ParamExplorerState& ex = app.paramExplorer;

		// Clear the remembered editing parameter when the user clicks elsewhere.
		if (!ex.editingWidgetActiveThisFrame &&
			!ex.editingIconHoveredThisFrame &&
			ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			ex.editingParam = {};
		}

		if (!ex.open)
			return false;

		FractalLayer& L = app.active();
		Complex<double> curVal;
		if (ex.target.layerId != L.id || !readParamValue(L.cf, ex.target, curVal) ||
			!mappingTargetEnabled(L.cf, ex.target))
		{
			close(app);
			return false;
		}

		// If the parameter was edited outside the explorer (e.g. typed in the
		// settings panel or undone), sync the preview to the new current value.
		if (valuesDiffer(curVal, ex.lastKnownCurrentValue, ex.target))
		{
			ex.lastKnownCurrentValue = curVal;
			ex.hoveredValue = curVal;
			ex.hasHoveredValue = false;
		}

		if (!ex.explorerWindowOpen)
			return false;

		const bool is2D = (ex.target.kind == ParamKind::Complex);
		const ImGuiViewport* vp = ImGui::GetMainViewport();
		if (is2D)
		{
			ImGui::SetNextWindowSize(ImVec2(380.f, 440.f), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 120.f, vp->WorkPos.y + 90.f), ImGuiCond_FirstUseEver);
		}
		else
		{
			ImGui::SetNextWindowSize(ImVec2(540.f, 200.f), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 120.f, vp->WorkPos.y + 90.f), ImGuiCond_FirstUseEver);
		}
		if (ex.focusExplorer)
		{
			ImGui::SetNextWindowFocus();
			ex.focusExplorer = false;
		}

		const std::string secStr = (ex.target.section == ParamSection::Mapping && ex.target.mappingIndex >= 0)
			? ("Mapping #" + std::to_string(ex.target.mappingIndex + 1))
			: std::string(sectionLabel(ex.target.section));
		const std::string title = "Explore " + ex.target.name + " (" + secStr + ")"
			+ (is2D ? "###Parameter Explorer 2D" : "###Parameter Explorer 1D");

		bool keepOpen = ex.open;
		if (ImGui::Begin(title.c_str(), &keepOpen))
		{
			// Toolbar: center, reset zoom, snap, reopen preview if closed.
			if (ImGui::SmallButton("Center"))
				ex.viewCenter = curVal;
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Center the view on the current parameter value");
			ImGui::SameLine();
			if (ImGui::SmallButton("Reset"))
			{
				ex.viewCenter = curVal;
				const double mag = is2D ? std::hypot(curVal.x, curVal.y) : std::fabs(curVal.x);
				ex.pendingInitialSpan = niceInitialSpan(mag, ex.target.kind == ParamKind::Int);
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Reset zoom and center on the current parameter value");

			if (ex.target.kind != ParamKind::Int)
			{
				ImGui::SameLine();
				ImGui::Checkbox("Snap", &ex.snapToGrid);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Snap hovered value to minor grid ticks (or hold Ctrl)");
			}

			if (is2D)
			{
				const ComplexAxisLock prevLock = ex.axisLock;
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("Lock:");
				ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
				bool lockRe = (ex.axisLock == ComplexAxisLock::Real);
				if (ImGui::Checkbox("Re##lock_re", &lockRe))
					ex.axisLock = toggleComplexAxisLock(ex.axisLock, ComplexAxisLock::Real);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Lock the real component (Re) in place");
				ImGui::SameLine();
				bool lockIm = (ex.axisLock == ComplexAxisLock::Imag);
				if (ImGui::Checkbox("Im##lock_im", &lockIm))
					ex.axisLock = toggleComplexAxisLock(ex.axisLock, ComplexAxisLock::Imag);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Lock the imaginary component (Im) in place");

				if (ex.axisLock != prevLock && ex.hasHoveredValue)
					ex.hoveredValue = applyComplexAxisLock(ex.hoveredValue, curVal, ex.axisLock);
			}

			{
				const float cbW = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
					ImGui::CalcTextSize("Use main view").x;
				const float nextX = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + cbW;
				const float maxX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
				if (nextX <= maxX)
					ImGui::SameLine();
				if (ImGui::Checkbox("Use main view", &ex.useMainView))
				{
					setUseMainViewPreference(ex.useMainView);
					if (ex.useMainView)
					{
						ex.previewOpen = false;
						ex.focusPreview = false;
					}
					else
					{
						ex.previewOpen = true;
						ex.focusPreview = true;
					}
					cancelPreviewRender(ex);
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Hide the small preview window and preview in the Main View instead");
			}

			{
				const float cbW = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
					ImGui::CalcTextSize("Pick from fractal").x;
				const float nextX = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + cbW;
				const float maxX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
				if (nextX <= maxX)
					ImGui::SameLine();
				if (ImGui::Checkbox("Pick from fractal", &ex.pickFromFractal))
				{
					if (!ex.pickFromFractal)
					{
						ex.mouseOverSourceViewport = false;
						ex.hoveredSourceDocId = 0;
					}
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Hover over any open fractal window to preview its coordinate and click to apply");

				if (ex.pickFromFractal && !is2D)
				{
					ImGui::SameLine();
					drawScalarComponentSelector(ex.scalarPickComponent);
				}
			}

			if (!ex.useMainView && !ex.previewOpen)
			{
				const float btnW = ImGui::CalcTextSize("Show Preview").x + ImGui::GetStyle().FramePadding.x * 2.f;
				const float nextX = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + btnW;
				const float maxX = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
				if (nextX <= maxX)
					ImGui::SameLine();
				if (ImGui::SmallButton("Show Preview"))
				{
					ex.previewOpen = true;
					ex.focusPreview = true;
				}
			}

			// Value readout bar.
			const double prec = ex.unitsPerPixel;
			const std::string curStr = formatParamValue(curVal, ex.target.kind, prec);
			const std::string hovStr = ex.hasHoveredValue
				? formatParamValue(ex.hoveredValue, ex.target.kind, prec)
				: curStr;
			ImGui::TextColored(ImVec4(1.0f, 0.80f, 0.25f, 1.f), "Current: %s", curStr.c_str());
			ImGui::SameLine();
			ImGui::TextDisabled("|");
			ImGui::SameLine();
			ImGui::TextColored(ImVec4(0.45f, 0.86f, 1.0f, 1.f), "Hover: %s", hovStr.c_str());

			if (is2D)
				drawComplexPlaneCanvas(ex, L, curVal);
			else
				drawScalarRulerCanvas(ex, L, curVal);

			ImGui::TextDisabled(ex.target.kind == ParamKind::Int
				? "Hover: preview | Click: apply | Right-drag: pan | Wheel: zoom"
				: "Hover: preview | Click: apply | Right-drag: pan | Wheel: zoom | Ctrl: snap");
		}
		const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		ImGui::End();

		if (!keepOpen)
			close(app);
		return focused;
	}

	bool drawPreviewWindow(AppState& app)
	{
		ParamExplorerState& ex = app.paramExplorer;
		if (!ex.open || ex.useMainView || !ex.previewOpen)
			return false;

		FractalLayer& L = app.active();
		Complex<double> curVal;
		if (ex.target.layerId != L.id || !readParamValue(L.cf, ex.target, curVal) ||
			!mappingTargetEnabled(L.cf, ex.target))
			return false;

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::SetNextWindowSize(ImVec2(380.f, 290.f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 520.f, vp->WorkPos.y + 90.f), ImGuiCond_FirstUseEver);
		if (ex.focusPreview)
		{
			ImGui::SetNextWindowFocus();
			ex.focusPreview = false;
		}

		const std::string title = "Preview: " + ex.target.name + "###Parameter Preview";
		bool keepPreviewOpen = ex.previewOpen;
		if (ImGui::Begin(title.c_str(), &keepPreviewOpen))
		{
			const Complex<double> shownVal = ex.hasHoveredValue ? ex.hoveredValue : curVal;
			const double precHint = ex.pickFromFractal ? 1e-4 : ex.unitsPerPixel;
			const std::string valStr = formatParamValue(shownVal, ex.target.kind, precHint);
			ImGui::Text("%s = %s", ex.target.name.c_str(), valStr.c_str());
			ImGui::SameLine();
			if (L.compiling())
				ImGui::TextDisabled("(compiling...)");
			else if (L.hasError())
				ImGui::TextColored(ImVec4(1.f, 0.45f, 0.45f, 1.f), "(kernel error)");
			else if (ex.currentSamples > 0)
				ImGui::TextDisabled("(%u/%u)", ex.currentSamples, ex.targetSamples);
			else
				ImGui::TextDisabled("(rendering...)");

			const bool directFractalPick = ex.pickFromFractal && !ex.explorerWindowOpen;
			if (directFractalPick)
			{
				if (ex.target.kind != ParamKind::Complex)
				{
					drawScalarComponentSelector(ex.scalarPickComponent);
					ImGui::SameLine();
				}
				else
				{
					bool lockRe = (ex.axisLock == ComplexAxisLock::Real);
					if (ImGui::Checkbox("Lock Re##prev_lock_re", &lockRe))
						ex.axisLock = toggleComplexAxisLock(ex.axisLock, ComplexAxisLock::Real);
					ImGui::SameLine();
					bool lockIm = (ex.axisLock == ComplexAxisLock::Imag);
					if (ImGui::Checkbox("Lock Im##prev_lock_im", &lockIm))
						ex.axisLock = toggleComplexAxisLock(ex.axisLock, ComplexAxisLock::Imag);
					ImGui::SameLine();
				}

				if (ImGui::Checkbox("Use main view##prev_main", &ex.useMainView))
				{
					setUseMainViewPreference(ex.useMainView);
					if (ex.useMainView)
					{
						ex.previewOpen = false;
						ex.focusPreview = false;
					}
					cancelPreviewRender(ex);
				}
				ImGui::SameLine();
				if (ImGui::SmallButton("Grid"))
				{
					ex.explorerWindowOpen = true;
					ex.focusExplorer = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open the gridded Parameter Explorer window");
				ImGui::SameLine();
				if (ImGui::SmallButton("Done"))
					keepPreviewOpen = false;
			}

			const float footerH = directFractalPick ? (ImGui::GetTextLineHeightWithSpacing() + 2.f) : 0.f;
			const ImVec2 avail = ImGui::GetContentRegionAvail();
			const float imgAvailH = std::max(32.f, avail.y - footerH);
			if (avail.x >= 32.f && imgAvailH >= 32.f)
			{
				ex.desiredPreviewSize = computePreviewSize(L.cf.image.size, avail.x, imgAvailH, kMaxPreviewSide);

				if (ex.textureDirty)
					uploadPreviewTexture(ex);

				if (L.hasError())
				{
					ImGui::TextDisabled("Preview unavailable while the layer has a compile/parse error.");
				}
				else if (ex.previewTex != 0 && ex.previewTexW > 0 && ex.previewTexH > 0)
				{
					const double aspect = static_cast<double>(std::max(1, L.cf.image.size.x)) /
						static_cast<double>(std::max(1, L.cf.image.size.y));
					float drawW = avail.x;
					float drawH = static_cast<float>(drawW / aspect);
					if (drawH > imgAvailH)
					{
						drawH = imgAvailH;
						drawW = static_cast<float>(drawH * aspect);
					}
					const ImVec2 cur = ImGui::GetCursorPos();
					ImGui::SetCursorPos(ImVec2(
						cur.x + std::max(0.f, 0.5f * (avail.x - drawW)),
						cur.y + std::max(0.f, 0.5f * (imgAvailH - drawH))));
					ImGui::Image((ImTextureID)(intptr_t)ex.previewTex, ImVec2(drawW, drawH));
					if (directFractalPick)
						ImGui::SetCursorPosY(cur.y + imgAvailH + 2.f);
				}
				else if (directFractalPick)
				{
					ImGui::Dummy(ImVec2(avail.x, imgAvailH));
				}
			}
			if (directFractalPick)
				ImGui::TextDisabled("Hover any open fractal window to preview | Click: apply | Esc: done");
		}
		const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		ImGui::End();

		if (!keepPreviewOpen)
		{
			if (!ex.explorerWindowOpen)
				close(app);
			else
			{
				ex.previewOpen = false;
				cancelPreviewRender(ex);
			}
		}
		return focused;
	}

	GLuint mainViewPreviewTexture(AppState& app)
	{
		ParamExplorerState& ex = app.paramExplorer;
		if (!ex.open || !ex.useMainView)
			return 0;
		if (app.nav.draggingCenter || app.nav.draggingZoom || app.nav.draggingRotate)
			return 0;
		if (!app.frameLayer)
			return 0;

		const FractalLayer& L = *app.frameLayer;
		if (ex.target.layerId != L.id || L.hasError())
			return 0;

		Complex<double> curVal;
		if (!readParamValue(L.cf, ex.target, curVal) ||
			!mappingTargetEnabled(L.cf, ex.target))
			return 0;

		if (ex.textureDirty)
			uploadPreviewTexture(ex);

		if (ex.previewTex == 0 || ex.previewTexW <= 0 || ex.previewTexH <= 0 || !ex.hasPreviewTexParam)
			return 0;

		const bool previewingDifferent = ex.hasHoveredValue && valuesDiffer(ex.hoveredValue, curVal, ex.target);
		// Right after left-clicking to apply, hold the already-rendered preview of the
		// newly applied value until the main render delivers sample 1 so the viewport
		// does not flash back to the pre-click image.
		const bool holdingJustApplied = (L.cf.image.current_sample_count == 0) &&
			!valuesDiffer(ex.previewTexParamValue, curVal, ex.target);

		if (!previewingDifferent && !holdingJustApplied)
			return 0;
		return ex.previewTex;
	}

	void drawMainViewPreviewOverlay(const AppState& app, const ImVec2& imgOrigin, const ImVec2& imgSize)
	{
		const ParamExplorerState& ex = app.paramExplorer;
		if (!ex.open || !ex.useMainView || !app.frameLayer)
			return;
		const FractalLayer& L = *app.frameLayer;
		Complex<double> curVal;
		if (!readParamValue(L.cf, ex.target, curVal))
			return;

		const Complex<double> shownVal = ex.hasHoveredValue ? ex.hoveredValue : curVal;
		const double precHint = ex.pickFromFractal ? 1e-4 : ex.unitsPerPixel;
		const std::string valStr = formatParamValue(shownVal, ex.target.kind, precHint);
		char statusBuf[256];
		if (ex.pickFromFractal)
		{
			if (ex.target.kind != ParamKind::Complex)
			{
				std::snprintf(statusBuf, sizeof(statusBuf),
					"Picking %s (%s) = %s | Click any fractal window | Esc: done",
					ex.target.name.c_str(), scalarPickComponentLabel(ex.scalarPickComponent), valStr.c_str());
			}
			else
			{
				std::snprintf(statusBuf, sizeof(statusBuf),
					"Picking %s = %s | Click any fractal window | Esc: done",
					ex.target.name.c_str(), valStr.c_str());
			}
		}
		else if (L.compiling())
			std::snprintf(statusBuf, sizeof(statusBuf), "Preview: %s = %s (compiling...)", ex.target.name.c_str(), valStr.c_str());
		else if (ex.currentSamples > 0)
			std::snprintf(statusBuf, sizeof(statusBuf), "Preview: %s = %s (%u/%u)",
				ex.target.name.c_str(), valStr.c_str(), ex.currentSamples, ex.targetSamples);
		else
			std::snprintf(statusBuf, sizeof(statusBuf), "Preview: %s = %s", ex.target.name.c_str(), valStr.c_str());

		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 winMin = ImGui::GetWindowContentRegionMin();
		const ImVec2 winPos = ImGui::GetWindowPos();
		const ImVec2 visibleOrigin(
			std::max(imgOrigin.x, winPos.x + winMin.x),
			std::max(imgOrigin.y, winPos.y + winMin.y));
		const ImVec2 pad(8.f, 4.f);
		const ImVec2 textSize = ImGui::CalcTextSize(statusBuf);
		const ImVec2 boxMin(visibleOrigin.x + 8.f, visibleOrigin.y + 8.f);
		const ImVec2 boxMax(boxMin.x + textSize.x + pad.x * 2.f, boxMin.y + textSize.y + pad.y * 2.f);

		dl->PushClipRect(imgOrigin, ImVec2(imgOrigin.x + imgSize.x, imgOrigin.y + imgSize.y), true);
		dl->AddRectFilled(boxMin, boxMax, IM_COL32(14, 18, 24, 200), 4.f);
		dl->AddRect(boxMin, boxMax, IM_COL32(100, 215, 255, 160), 4.f);
		dl->AddText(ImVec2(boxMin.x + pad.x, boxMin.y + pad.y), IM_COL32(230, 245, 255, 255), statusBuf);
		dl->PopClipRect();
	}

	void drawFractalPickSourceOverlay(const AppState& targetApp, const uint64_t sourceDocId,
		const ImVec2& imgOrigin, const ImVec2& imgSize)
	{
		const ParamExplorerState& ex = targetApp.paramExplorer;
		if (!ex.open || !ex.pickFromFractal)
			return;

		const bool hoveringThisViewport = ex.mouseOverSourceViewport && (ex.hoveredSourceDocId == sourceDocId);
		if (!hoveringThisViewport)
			return;

		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 imgMax(imgOrigin.x + imgSize.x, imgOrigin.y + imgSize.y);
		dl->PushClipRect(imgOrigin, imgMax, true);

		const float hx = std::floor(ex.hoveredSourceScreenPos.x) + 0.5f;
		const float hy = std::floor(ex.hoveredSourceScreenPos.y) + 0.5f;
		dl->AddLine(ImVec2(hx, imgOrigin.y), ImVec2(hx, imgMax.y), IM_COL32(105, 220, 255, 110), 1.f);
		dl->AddLine(ImVec2(imgOrigin.x, hy), ImVec2(imgMax.x, hy), IM_COL32(105, 220, 255, 110), 1.f);
		dl->AddCircle(ImVec2(hx, hy), 6.5f, IM_COL32(105, 220, 255, 245), 20, 1.8f);
		dl->AddCircleFilled(ImVec2(hx, hy), 2.2f, IM_COL32(255, 210, 80, 255));

		// Only draw the source pill if this viewport is not already drawing the
		// target's main-view overlay pill in the same corner.
		const bool alreadyHasTargetPill = (sourceDocId == targetApp.documentId) && ex.useMainView;
		if (!alreadyHasTargetPill)
		{
			const std::string valStr = formatParamValue(ex.hoveredValue, ex.target.kind, 1e-4);
			char statusBuf[256];
			if (ex.target.kind != ParamKind::Complex)
			{
				std::snprintf(statusBuf, sizeof(statusBuf),
					"Pick %s (%s) = %s | Click: apply | Esc: done",
					ex.target.name.c_str(), scalarPickComponentLabel(ex.scalarPickComponent), valStr.c_str());
			}
			else
			{
				std::snprintf(statusBuf, sizeof(statusBuf),
					"Pick %s = %s | Click: apply | Esc: done",
					ex.target.name.c_str(), valStr.c_str());
			}

			const ImVec2 winMin = ImGui::GetWindowContentRegionMin();
			const ImVec2 winPos = ImGui::GetWindowPos();
			const ImVec2 visibleOrigin(
				std::max(imgOrigin.x, winPos.x + winMin.x),
				std::max(imgOrigin.y, winPos.y + winMin.y));
			const ImVec2 pad(8.f, 4.f);
			const ImVec2 textSize = ImGui::CalcTextSize(statusBuf);
			const ImVec2 boxMin(visibleOrigin.x + 8.f, visibleOrigin.y + 8.f);
			const ImVec2 boxMax(boxMin.x + textSize.x + pad.x * 2.f, boxMin.y + textSize.y + pad.y * 2.f);

			dl->AddRectFilled(boxMin, boxMax, IM_COL32(14, 18, 24, 210), 4.f);
			dl->AddRect(boxMin, boxMax, IM_COL32(100, 215, 255, 180), 4.f);
			dl->AddText(ImVec2(boxMin.x + pad.x, boxMin.y + pad.y), IM_COL32(230, 245, 255, 255), statusBuf);
		}
		dl->PopClipRect();
	}

	void registerSettingsHandler()
	{
		ImGuiSettingsHandler handler;
		handler.TypeName = "ParamExplorer";
		handler.TypeHash = ImHashStr("ParamExplorer");
		handler.ReadOpenFn = settingsReadOpen;
		handler.ReadLineFn = settingsReadLine;
		handler.WriteAllFn = settingsWriteAll;
		ImGui::AddSettingsHandler(&handler);
	}

	bool useMainViewPreference()
	{
		return g_useMainViewPref;
	}

	void setUseMainViewPreference(bool enabled)
	{
		if (g_useMainViewPref == enabled)
			return;
		g_useMainViewPref = enabled;
		if (ImGui::GetCurrentContext() != nullptr)
			ImGui::MarkIniSettingsDirty();
	}

	void applyGpuResult(AppState& app, GpuResult& r)
	{
		ParamExplorerState& ex = app.paramExplorer;
		if (r.kind == GpuJob::Kind::Release)
			return;
		if (ex.jobsInFlight > 0)
			ex.jobsInFlight--;
		if (r.cancelled || !previewActive(ex) ||
			r.generation != ex.generation->load(std::memory_order_relaxed))
		{
			app.gpu.recycleImage(std::move(r.image));
			return;
		}
		if (r.kind == GpuJob::Kind::Render)
		{
			const clSize snapSize = ex.renderSnapshot ? ex.renderSnapshot->image.size : ex.renderedSize;
			const size_t expectedPixels = static_cast<size_t>(std::max(0, snapSize.x)) *
				static_cast<size_t>(std::max(0, snapSize.y));
			if (r.image.size() != expectedPixels || expectedPixels == 0)
			{
				app.gpu.recycleImage(std::move(r.image));
				return;
			}
			ex.currentSamples = r.samplesDone;
			while (ex.nextUpdateSample <= ex.currentSamples)
				ex.nextUpdateSample *= 2;
			if (ex.nextUpdateSample > ex.targetSamples)
				ex.nextUpdateSample = ex.targetSamples;

			if (ex.renderSnapshot)
			{
				Complex<double> snapVal;
				if (readParamValue(*ex.renderSnapshot, ex.target, snapVal))
				{
					ex.previewTexParamValue = snapVal;
					ex.hasPreviewTexParam = true;
				}
			}

			std::vector<HalfColor> old = std::move(ex.imageHalf);
			ex.imageHalf = std::move(r.image);
			ex.imageHalfSize = snapSize;
			ex.textureDirty = true;
			if (!old.empty())
				app.gpu.recycleImage(std::move(old));
		}
	}

	void stepPreview(AppState& app)
	{
		ParamExplorerState& ex = app.paramExplorer;
		if (!ex.open)
		{
			if (!ex.hasReleasedGpu && ex.previewLayerId != 0)
			{
				GpuJob job;
				job.kind = GpuJob::Kind::Release;
				job.layer = ex.previewLayerId;
				app.gpu.submit(std::move(job));
				ex.hasReleasedGpu = true;
			}
			return;
		}
		if (!previewActive(ex))
			return;
		if (!app.frameLayer)
			return;

		FractalLayer& L = *app.frameLayer;
		if (ex.target.layerId != L.id)
			return;
		if (L.needsStartup || !L.fractalKernelReady || !L.imgKernelReady || L.hasError())
			return;

		Complex<double> curVal;
		if (!readParamValue(L.cf, ex.target, curVal) ||
			!mappingTargetEnabled(L.cf, ex.target))
			return;

		if (ex.useMainView && (!ex.hasHoveredValue || !valuesDiffer(ex.hoveredValue, curVal, ex.target)))
		{
			// In main-view mode the viewport already shows (or is rendering) curVal at
			// full resolution, so do not compete for GPU time with a redundant preview.
			if (ex.hasRenderedState || ex.jobsInFlight > 0)
				cancelPreviewRender(ex);
			return;
		}

		const Complex<double> desiredVal = ex.hasHoveredValue ? ex.hoveredValue : curVal;
		const uint64_t srcGen = L.generation->load(std::memory_order_relaxed);
		const clSize wantSize = ex.useMainView
			? computePreviewSize(L.cf.image.size,
				static_cast<float>(L.cf.image.size.x),
				static_cast<float>(L.cf.image.size.y),
				kMaxMainViewPreviewSide)
			: ex.desiredPreviewSize;

		const bool stateChanged =
			!ex.hasRenderedState ||
			ex.renderedSourceLayerId != L.id ||
			ex.renderedSourceCompileSeq != L.compileSeq ||
			ex.renderedSourceGeneration != srcGen ||
			ex.renderedFrs != L.cf.frs ||
			ex.renderedSize != wantSize ||
			valuesDiffer(ex.renderedParamValue, desiredVal, ex.target);

		if (stateChanged)
		{
			cancelPreviewRender(ex);
			// Record desired state immediately so we only bump generation once
			// per change while waiting for any in-flight job to abort.
			ex.renderedSourceLayerId = L.id;
			ex.renderedSourceCompileSeq = L.compileSeq;
			ex.renderedSourceGeneration = srcGen;
			ex.renderedFrs = L.cf.frs;
			ex.renderedSize = wantSize;
			ex.renderedParamValue = desiredVal;
			ex.hasRenderedState = true;
		}

		if (ex.jobsInFlight > 0)
			return;

		if (ex.currentSamples == 0 || !ex.renderSnapshot)
		{
			clFractal previewCf = L.cf;
			previewCf.image.size = wantSize;
			previewCf.image.updateComplexSubplane();
			const uint32_t maxSamples = (previewCf.mode >= 1) ? kMaxFlamePreviewSamples : kMaxEscapePreviewSamples;
			const uint32_t mainTarget = std::max<uint32_t>(1u, previewCf.image.target_sample_count);
			previewCf.image.resetStatus();
			previewCf.image.target_sample_count = std::min(mainTarget, maxSamples);
			if (!writeParamValue(previewCf, ex.target, desiredVal))
				return;

			ex.renderSnapshot = std::make_shared<const clFractal>(std::move(previewCf));
			ex.targetSamples = ex.renderSnapshot->image.target_sample_count;
			ex.currentSamples = 0;
			ex.nextUpdateSample = 1;
		}

		if (ex.currentSamples >= ex.targetSamples)
			return;

		if (ex.previewLayerId == 0)
			ex.previewLayerId = newLayerId();

		GpuJob job;
		job.kind = GpuJob::Kind::Render;
		job.layer = ex.previewLayerId;
		job.kernelSourceLayer = L.id;
		job.token = ex.generation;
		job.generation = ex.generation->load(std::memory_order_relaxed);
		job.fractal = ex.renderSnapshot;
		job.sampleStart = ex.currentSamples;
		if (ex.currentSamples == 0)
		{
			if (ex.renderSnapshot->mode >= 1)
			{
				// Flame mode: accumulate ~25ms of samples on the first batch so
				// the initial preview is legible rather than sparse single dots.
				job.sampleEnd = ex.targetSamples;
				job.nextPreviewSample = 1;
				job.minPreviewSeconds = 0.025;
				job.maxSeconds = 0.06;
			}
			else
			{
				// Escape time: return the first sample immediately for instant feedback.
				job.sampleEnd = 1;
				job.maxSeconds = 0.1;
			}
		}
		else
		{
			job.sampleEnd = ex.targetSamples;
			job.nextPreviewSample = std::min(ex.nextUpdateSample, ex.targetSamples);
			job.minPreviewSeconds = 0.05;
			job.maxSeconds = 0.25;
		}
		job.samplesPerRun = 1;
		job.frs = ex.renderSnapshot->frs;

		ex.jobsInFlight++;
		ex.hasReleasedGpu = false;
		app.gpu.submitPriority(std::move(job));
	}

	bool isPreviewRendering(const ParamExplorerState& ex)
	{
		if (!previewActive(ex))
			return false;
		if (ex.jobsInFlight > 0)
			return true;
		return ex.hasRenderedState && ex.currentSamples < ex.targetSamples;
	}
}
