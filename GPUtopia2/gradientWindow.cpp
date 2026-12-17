#include "gradientWindow.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "app_state.h"
#include "clipboard_ops.h"
#include "fractal_layer.h"
#include "gradient_browser.h"
#include "selectFile.h"
#include "test_gradients.h" // built-in gradients offered in the preset combo

namespace
{
	struct GradientEditorState
	{
		bool initialized = false;
		uint64_t layerId = 0;
		Gradient workGradient;
		int activeNode = 0;
		std::vector<int> selectedNodes;
		int highlightedGroupId = 0;
		int editingGroupId = 0;
		char editingGroupName[64] = {};
		bool editingGradientName = false;
		char gradientNameBuf[128] = {};

		// Drag state across the 4 RGBA channel strips.
		int dragChannel = -1; // -1 = none, 0 = R, 1 = G, 2 = B, 3 = A
		int dragNode = -1;
		bool dragModified = false;
		ImVec2 dragGrabOffset = ImVec2(0.f, 0.f);

		// Continuous edit state for sliders / color pickers.
		bool sliderModified = false;

		// Persistent 1D gradient textures (RGBA and opaque RGB) plus a 2x2 repeating
		// checkerboard for alpha previewing.
		GLuint gradientTex = 0;
		GLuint gradientTexOpaque = 0;
		GLuint checkerTex = 0;
		int gradientTexWidth = 0;
		bool textureDirty = true;

		int presetIndex = 3;
		int randomNodeCount = 4;
		int testNodeCount = 4;
	};

	ImU32 groupPaletteColor(int groupId, uint8_t alpha = 255)
	{
		static const uint8_t kPalette[8][3] = {
			{  56, 215, 255 }, // cyan
			{ 255, 152,  48 }, // orange
			{ 235,  90, 220 }, // magenta
			{ 115, 235,  95 }, // lime
			{ 170, 125, 255 }, // violet
			{ 255, 220,  65 }, // gold
			{  95, 165, 255 }, // sky blue
			{ 255, 105, 115 }, // coral
		};
		const int idx = (groupId > 0) ? ((groupId - 1) % 8) : 0;
		return IM_COL32(kPalette[idx][0], kPalette[idx][1], kPalette[idx][2], alpha);
	}

	bool isNodeSelected(const GradientEditorState& state, int idx)
	{
		return std::binary_search(state.selectedNodes.begin(), state.selectedNodes.end(), idx);
	}

	void sanitizeSelection(GradientEditorState& state)
	{
		const int n = state.workGradient.nodeCount;
		state.selectedNodes.erase(
			std::remove_if(state.selectedNodes.begin(), state.selectedNodes.end(),
				[n](int idx) { return idx < 0 || idx >= n; }),
			state.selectedNodes.end());
		std::sort(state.selectedNodes.begin(), state.selectedNodes.end());
		state.selectedNodes.erase(
			std::unique(state.selectedNodes.begin(), state.selectedNodes.end()),
			state.selectedNodes.end());
		if (state.activeNode < 0 || state.activeNode >= n)
			state.activeNode = state.selectedNodes.empty() ? -1 : state.selectedNodes.back();
		state.workGradient.nodeHighlight = state.activeNode;
	}

	void setSingleSelection(GradientEditorState& state, int idx)
	{
		state.selectedNodes.clear();
		if (idx >= 0 && idx < state.workGradient.nodeCount)
		{
			state.selectedNodes.push_back(idx);
			state.activeNode = idx;
		}
		else
		{
			state.activeNode = -1;
		}
		state.workGradient.nodeHighlight = state.activeNode;
	}

	void toggleNodeSelection(GradientEditorState& state, int idx)
	{
		if (idx < 0 || idx >= state.workGradient.nodeCount)
			return;
		auto it = std::lower_bound(state.selectedNodes.begin(), state.selectedNodes.end(), idx);
		if (it != state.selectedNodes.end() && *it == idx)
		{
			state.selectedNodes.erase(it);
			if (state.activeNode == idx)
				state.activeNode = state.selectedNodes.empty() ? -1 : state.selectedNodes.back();
		}
		else
		{
			state.selectedNodes.insert(it, idx);
			state.activeNode = idx;
		}
		state.workGradient.nodeHighlight = state.activeNode;
	}

	void remapEditorIndices(GradientEditorState& state, const std::vector<int>& oldToNew)
	{
		const int n = static_cast<int>(oldToNew.size());
		auto mapIdx = [&](int idx) -> int {
			return (idx >= 0 && idx < n) ? oldToNew[idx] : -1;
		};
		state.activeNode = mapIdx(state.activeNode);
		state.dragNode = mapIdx(state.dragNode);
		for (int& idx : state.selectedNodes)
			idx = mapIdx(idx);
		sanitizeSelection(state);
	}

	void removeNodeFromSelection(GradientEditorState& state, int removedIdx)
	{
		std::vector<int> updated;
		updated.reserve(state.selectedNodes.size());
		for (int idx : state.selectedNodes)
		{
			if (idx == removedIdx)
				continue;
			updated.push_back((idx > removedIdx) ? (idx - 1) : idx);
		}
		state.selectedNodes = std::move(updated);
		if (state.activeNode == removedIdx)
			state.activeNode = state.selectedNodes.empty()
				? std::min(removedIdx, state.workGradient.nodeCount - 1)
				: state.selectedNodes.back();
		else if (state.activeNode > removedIdx)
			state.activeNode--;
		sanitizeSelection(state);
	}

	bool selectionMatchesSingleGroup(const Gradient& grad, const std::vector<int>& sel)
	{
		if (sel.size() < 2)
			return false;
		const int gid = grad.groupOfNode(sel[0]);
		if (gid <= 0)
			return false;
		for (int idx : sel)
		{
			if (grad.groupOfNode(idx) != gid)
				return false;
		}
		return grad.groupMembers(gid).size() == sel.size();
	}

	float getChannel(const color& c, int ch)
	{
		if (ch == 0) return c.r;
		if (ch == 1) return c.g;
		if (ch == 2) return c.b;
		return c.a;
	}

	void setChannel(color& c, int ch, float v)
	{
		v = std::clamp(v, 0.f, 1.f);
		if (ch == 0) c.r = v;
		else if (ch == 1) c.g = v;
		else if (ch == 2) c.b = v;
		else c.a = v;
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

	void drawCheckerRect(ImDrawList* dl, GLuint checkerTex, const ImVec2& pMin, const ImVec2& pMax, float tilePx = 8.f)
	{
		if (checkerTex == 0)
			return;
		const float period = std::max(2.f, tilePx * 2.f);
		const ImVec2 uvMax((pMax.x - pMin.x) / period, (pMax.y - pMin.y) / period);
		dl->AddImage((ImTextureID)(intptr_t)checkerTex, pMin, pMax, ImVec2(0.f, 0.f), uvMax);
	}

	void upload1DGradientTex(GLuint& texture, int& texWidth, int width, const color* data)
	{
		if (texture == 0)
		{
			glGenTextures(1, &texture);
			glBindTexture(GL_TEXTURE_2D, texture);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
			glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, 1, 0, GL_RGBA, GL_FLOAT, data);
		}
		else
		{
			glBindTexture(GL_TEXTURE_2D, texture);
			if (texWidth != width)
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, 1, 0, GL_RGBA, GL_FLOAT, data);
			else
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, 1, GL_RGBA, GL_FLOAT, data);
		}
	}

	void updateGradientTexture(GradientEditorState& state)
	{
		const Gradient& grad = state.workGradient;
		if (grad.fineColors.empty())
			return;
		ensureCheckerTexture(state.checkerTex);
		// Oversample 4x with texel-center lookup so integer-boundary sharp cuts
		// align to exact texel boundaries and render crisply in the UI strips.
		const int width = std::max(static_cast<int>(grad.fineColors.size()) * 4, 1600);
		static std::vector<color> texBuf;
		static std::vector<color> opaqueBuf;
		texBuf.resize(static_cast<size_t>(width));
		opaqueBuf.resize(static_cast<size_t>(width));
		const float invW = 1.f / static_cast<float>(width);
		for (int i = 0; i < width; ++i)
		{
			const color c = grad.get_color((static_cast<float>(i) + 0.5f) * invW);
			texBuf[i] = c;
			opaqueBuf[i] = color(c.r, c.g, c.b, 1.f);
		}

		upload1DGradientTex(state.gradientTex, state.gradientTexWidth, width, texBuf.data());
		upload1DGradientTex(state.gradientTexOpaque, state.gradientTexWidth, width, opaqueBuf.data());
		state.gradientTexWidth = width;
	}

	void adoptGradient(GradientEditorState& state, const Gradient& src, uint64_t layerId)
	{
		state.workGradient = src;
		state.layerId = layerId;
		setSingleSelection(state, (state.workGradient.nodeCount > 0) ? 0 : -1);
		state.highlightedGroupId = 0;
		state.editingGroupId = 0;
		state.editingGroupName[0] = '\0';
		state.editingGradientName = false;
		std::snprintf(state.gradientNameBuf, sizeof(state.gradientNameBuf), "%s", state.workGradient.name.c_str());
		state.dragChannel = -1;
		state.dragNode = -1;
		state.dragModified = false;
		state.sliderModified = false;
		state.textureDirty = true;
	}

	void commitGradient(GradientEditorState& state, FractalLayer& L, bool recordHistory)
	{
		L.cf.gradient = state.workGradient;
		L.cf.gradient.isNew = false;
		L.markChanged(recordHistory ? Change::Render : (Change::Render | Change::NoHistory));
		state.textureDirty = true;
	}

	// Sync group metadata changes (create/rename/ungroup) without restarting GPU rendering.
	void commitGradientMetadata(GradientEditorState& state, FractalLayer& L)
	{
		L.cf.gradient = state.workGradient;
		L.cf.gradient.isNew = false;
		L.historyDirty = true;
	}

	void drawNodeHandle(ImDrawList* dl, const ImVec2& center, bool isActive, bool isSelected, bool isHovered, int groupId)
	{
		const float half = isActive ? 5.0f : ((isSelected || isHovered) ? 4.5f : 3.5f);

		// Selection halo drawn behind/around multi-selected handles so selection is
		// unmistakably visible on both ungrouped squares and grouped diamonds.
		if (isSelected)
		{
			const float halo = half + 2.5f;
			if (groupId > 0)
			{
				const ImVec2 pts[4] = {
					ImVec2(center.x, center.y - halo - 1.0f),
					ImVec2(center.x + halo + 1.0f, center.y),
					ImVec2(center.x, center.y + halo + 1.0f),
					ImVec2(center.x - halo - 1.0f, center.y)
				};
				dl->AddPolyline(pts, 4, IM_COL32(0, 0, 0, 235), ImDrawFlags_Closed, 3.0f);
				dl->AddPolyline(pts, 4, IM_COL32(255, 255, 255, 255), ImDrawFlags_Closed, 1.5f);
			}
			else
			{
				const ImVec2 h0(center.x - halo, center.y - halo);
				const ImVec2 h1(center.x + halo, center.y + halo);
				dl->AddRect(h0, h1, IM_COL32(0, 0, 0, 235), 0.f, 0, 3.0f);
				dl->AddRect(h0, h1, IM_COL32(255, 255, 255, 255), 0.f, 0, 1.5f);
			}
		}

		if (groupId > 0)
		{
			const float r = half + 1.0f;
			const ImVec2 pts[4] = {
				ImVec2(center.x, center.y - r),
				ImVec2(center.x + r, center.y),
				ImVec2(center.x, center.y + r),
				ImVec2(center.x - r, center.y)
			};
			const ImU32 fillCol = groupPaletteColor(groupId, 255);
			dl->AddConvexPolyFilled(pts, 4, fillCol);
			dl->AddPolyline(pts, 4, IM_COL32(0, 0, 0, 245), ImDrawFlags_Closed, isActive ? 2.0f : 1.5f);
			if (isActive)
			{
				const float ir = std::max(1.5f, r - 2.8f);
				const ImVec2 ipts[4] = {
					ImVec2(center.x, center.y - ir),
					ImVec2(center.x + ir, center.y),
					ImVec2(center.x, center.y + ir),
					ImVec2(center.x - ir, center.y)
				};
				dl->AddConvexPolyFilled(ipts, 4, IM_COL32(255, 255, 255, 235));
			}
			return;
		}

		const ImVec2 p0(center.x - half, center.y - half);
		const ImVec2 p1(center.x + half, center.y + half);
		if (isActive)
		{
			dl->AddRectFilled(p0, p1, IM_COL32(255, 255, 255, 255));
			dl->AddRect(ImVec2(p0.x - 1.f, p0.y - 1.f), ImVec2(p1.x + 1.f, p1.y + 1.f), IM_COL32(0, 0, 0, 240), 0.f, 0, 1.5f);
			dl->AddRect(ImVec2(p0.x + 1.5f, p0.y + 1.5f), ImVec2(p1.x - 1.5f, p1.y - 1.5f), IM_COL32(20, 20, 20, 240), 0.f, 0, 1.0f);
		}
		else if (isHovered)
		{
			dl->AddRectFilled(p0, p1, IM_COL32(255, 240, 160, 255));
			dl->AddRect(p0, p1, IM_COL32(0, 0, 0, 240), 0.f, 0, 1.5f);
		}
		else
		{
			dl->AddRectFilled(p0, p1, IM_COL32(210, 210, 210, 235));
			dl->AddRect(p0, p1, IM_COL32(0, 0, 0, 230), 0.f, 0, 1.0f);
		}
	}

	void drawChannelStrip(GradientEditorState& state, FractalLayer& L, int ch, float totalW, float totalH, bool& openContextMenu, int& nextHighlightedGroup)
	{
		static const char* const kLabels[4] = { "R", "G", "B", "A" };
		static const ImU32 kLabelColors[4] = {
			IM_COL32(255, 110, 110, 255),
			IM_COL32(110, 240, 120, 255),
			IM_COL32(120, 175, 255, 255),
			IM_COL32(235, 235, 235, 255)
		};

		Gradient& grad = state.workGradient;
		const float padX = 6.f;
		const float padY = 6.f;

		ImGui::PushID(ch);
		ImGui::InvisibleButton("##channel_plot", ImVec2(totalW, totalH),
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

		const bool isHovered = ImGui::IsItemHovered();
		const ImVec2 rectMin = ImGui::GetItemRectMin();
		const ImVec2 rectMax = ImGui::GetItemRectMax();
		const ImVec2 plotMin(rectMin.x + padX, rectMin.y + padY);
		const ImVec2 plotMax(rectMax.x - padX, rectMax.y - padY);
		const float plotW = std::max(1.f, plotMax.x - plotMin.x);
		const float plotH = std::max(1.f, plotMax.y - plotMin.y);
		const float gradLenF = static_cast<float>(std::max(1, grad.length));
		const int maxLoc = std::max(0, grad.length - 1);
		const float shiftCoord = Gradient::wrapShift(grad.shift) * gradLenF;
		const float shiftFrac = shiftCoord - std::floor(shiftCoord);

		auto authoredToDisplay = [&](float authoredX) -> float {
			float d = authoredX + shiftCoord;
			d -= std::floor(d / gradLenF) * gradLenF;
			if (d >= gradLenF || d < 0.f)
				d = 0.f;
			return d;
		};
		auto displayToX = [&](float dispCoord) -> float {
			return plotMin.x + (dispCoord / gradLenF) * plotW;
		};
		auto locToX = [&](int loc) -> float {
			return displayToX(authoredToDisplay(static_cast<float>(loc)));
		};
		auto valToY = [&](float val) -> float {
			return plotMax.y - std::clamp(val, 0.f, 1.f) * plotH;
		};
		auto wrapIntLoc = [&](int rawLoc) -> int {
			if (grad.length <= 1)
				return 0;
			int r = rawLoc % grad.length;
			if (r < 0)
				r += grad.length;
			return r;
		};
		auto xToDisplay = [&](float sx) -> float {
			const float t = (sx - plotMin.x) / plotW;
			return std::clamp(t * gradLenF, shiftFrac, static_cast<float>(maxLoc) + shiftFrac);
		};
		auto xToLoc = [&](float sx) -> int {
			const float disp = xToDisplay(sx);
			const int raw = static_cast<int>(std::round(disp - shiftCoord));
			return (shiftCoord == 0.f) ? std::clamp(raw, 0, maxLoc) : wrapIntLoc(raw);
		};
		auto yToVal = [&](float sy) -> float {
			return std::clamp((plotMax.y - sy) / plotH, 0.f, 1.f);
		};

		const ImVec2 mousePos = ImGui::GetIO().MousePos;

		// Hit-test nodes on this channel when hovered and not dragging another channel.
		int hoveredNode = -1;
		if (isHovered && (state.dragChannel == -1 || state.dragChannel == ch))
		{
			constexpr float hitRadiusSq = 9.0f * 9.0f;
			float bestDistSq = hitRadiusSq;
			for (int i = 0; i < grad.nodeCount; ++i)
			{
				const float dx = mousePos.x - locToX(grad.nodeLocations[i]);
				const float dy = mousePos.y - valToY(getChannel(grad.nodeColors[i], ch));
				const float d2 = dx * dx + dy * dy;
				if (d2 <= hitRadiusSq && (hoveredNode < 0 || d2 < bestDistSq || (d2 == bestDistSq && i == state.activeNode)))
				{
					bestDistSq = d2;
					hoveredNode = i;
				}
			}
		}

		// Left-click:
		//   Shift+click on a node toggles its selection without starting a drag.
		//   Plain click on a node selects it and starts dragging (moving its group if grouped).
		//   Plain click on empty space adds a new node.
		if (isHovered && state.dragChannel == -1 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			const bool shiftHeld = ImGui::GetIO().KeyShift;
			if (shiftHeld)
			{
				if (hoveredNode >= 0)
					toggleNodeSelection(state, hoveredNode);
			}
			else if (hoveredNode >= 0)
			{
				setSingleSelection(state, hoveredNode);
				state.dragChannel = ch;
				state.dragNode = hoveredNode;
				state.dragModified = false;
				const ImVec2 nodePos(
					locToX(grad.nodeLocations[hoveredNode]),
					valToY(getChannel(grad.nodeColors[hoveredNode], ch)));
				state.dragGrabOffset = ImVec2(nodePos.x - mousePos.x, nodePos.y - mousePos.y);
			}
			else
			{
				const int newLoc = xToLoc(mousePos.x);
				const float newVal = yToVal(mousePos.y);
				color newCol = grad.get_color_cubic_at(static_cast<float>(newLoc), false);
				setChannel(newCol, ch, newVal);
				const int inserted = grad.addNode(newLoc, newCol);
				setSingleSelection(state, inserted);
				state.dragChannel = ch;
				state.dragNode = inserted;
				state.dragModified = true;
				state.dragGrabOffset = ImVec2(0.f, 0.f);
				commitGradient(state, L, false);
			}
		}

		// Active drag: stays active even if the cursor leaves the plot rectangle.
		if (state.dragChannel == ch)
		{
			if (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
				state.dragNode >= 0 && state.dragNode < grad.nodeCount)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
				const ImVec2 target(mousePos.x + state.dragGrabOffset.x, mousePos.y + state.dragGrabOffset.y);
				const float newVal = yToVal(target.y);
				color curCol = grad.nodeColors[state.dragNode];
				const int curLoc = grad.nodeLocations[state.dragNode];
				const float curVal = getChannel(curCol, ch);

				// Compute the effective location after group boundary clamping so
				// resting against a boundary does not trigger redundant re-renders.
				int newLoc = xToLoc(target.x);
				int effectiveLoc = newLoc;
				const int dragGid = grad.groupOfNode(state.dragNode);
				if (dragGid > 0)
				{
					const float curDisp = authoredToDisplay(static_cast<float>(curLoc));
					const float targetDisp = std::clamp(((target.x - plotMin.x) / plotW) * gradLenF, 0.f, gradLenF);
					newLoc = curLoc + static_cast<int>(std::round(targetDisp - curDisp));
					effectiveLoc = newLoc;
					int minGrp = 0, maxGrp = 0;
					if (grad.groupBounds(dragGid, minGrp, maxGrp))
						effectiveLoc = curLoc + std::clamp(newLoc - curLoc, -minGrp, maxLoc - maxGrp);
				}

				if (effectiveLoc != curLoc || std::fabs(newVal - curVal) > 1e-4f)
				{
					setChannel(curCol, ch, newVal);
					std::vector<int> remap;
					const int movedIdx = grad.moveNode(state.dragNode, newLoc, curCol, &remap);
					remapEditorIndices(state, remap);
					state.dragNode = movedIdx;
					state.activeNode = movedIdx;
					grad.nodeHighlight = movedIdx;
					state.dragModified = true;
					commitGradient(state, L, false);
				}
				hoveredNode = state.dragNode;
			}
			else
			{
				if (state.dragModified)
					L.historyDirty = true;
				state.dragChannel = -1;
				state.dragNode = -1;
				state.dragModified = false;
			}
		}

		// Right-click: remove existing node, or open gradient context menu on empty space.
		if (isHovered && state.dragChannel == -1 && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
		{
			if (hoveredNode >= 0)
			{
				if (grad.nodeCount > 1)
				{
					grad.removeNode(hoveredNode);
					removeNodeFromSelection(state, hoveredNode);
					hoveredNode = -1;
					commitGradient(state, L, true);
				}
			}
			else
			{
				openContextMenu = true;
			}
		}

		if (hoveredNode >= 0)
		{
			const int hGid = grad.groupOfNode(hoveredNode);
			if (hGid > 0)
				nextHighlightedGroup = hGid;
		}
		if (state.dragChannel == ch && state.dragNode >= 0)
		{
			const int dGid = grad.groupOfNode(state.dragNode);
			if (dGid > 0)
				nextHighlightedGroup = dGid;
		}

		if (isHovered && state.dragChannel == -1 && hoveredNode >= 0)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

		// Flush texture before rendering this strip so edits show with zero frame lag.
		if (state.textureDirty)
		{
			updateGradientTexture(state);
			state.textureDirty = false;
		}

		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(rectMin, rectMax, IM_COL32(28, 28, 30, 255));

		// Gradient background aligned horizontally with [plotMin.x, plotMax.x].
		const ImVec2 bgMin(plotMin.x, rectMin.y + 1.f);
		const ImVec2 bgMax(plotMax.x, rectMax.y - 1.f);
		if (ch == 3)
		{
			drawCheckerRect(dl, state.checkerTex, bgMin, bgMax);
			if (state.gradientTex != 0 && state.gradientTexWidth > 0)
			{
				dl->AddImage(
					(ImTextureID)(intptr_t)state.gradientTex,
					bgMin, bgMax, ImVec2(0.f, 0.f), ImVec2(1.f, 1.f));
			}
		}
		else if (state.gradientTexOpaque != 0 && state.gradientTexWidth > 0)
		{
			dl->AddImage(
				(ImTextureID)(intptr_t)state.gradientTexOpaque,
				bgMin, bgMax, ImVec2(0.f, 0.f), ImVec2(1.f, 1.f));
		}
		dl->AddRect(rectMin, rectMax, IM_COL32(70, 70, 75, 255));

		// Group span bars along the top edge and vertical member guides for the highlighted/active group.
		const int activeGroupId = (state.highlightedGroupId > 0)
			? state.highlightedGroupId
			: ((state.activeNode >= 0) ? grad.groupOfNode(state.activeNode) : 0);
		for (size_t gi = 0; gi < grad.groups.size(); ++gi)
		{
			const GradientNodeGroup& grp = grad.groups[gi];
			int minGrp = 0, maxGrp = 0;
			if (!grad.groupBounds(grp.id, minGrp, maxGrp))
				continue;
			const bool isHighlightedGrp = (grp.id == activeGroupId);
			const float barY = rectMin.y + 2.5f + static_cast<float>(gi % 3) * 3.0f;
			const float disp0 = authoredToDisplay(static_cast<float>(minGrp));
			const float disp1 = authoredToDisplay(static_cast<float>(maxGrp));
			const float x0 = displayToX(disp0);
			const float x1 = displayToX(disp1);
			const ImU32 barCol = groupPaletteColor(grp.id, isHighlightedGrp ? 245 : 175);
			if (minGrp == maxGrp || disp0 <= disp1)
			{
				dl->AddLine(ImVec2(x0, barY), ImVec2(x1, barY), IM_COL32(0, 0, 0, 170), 3.5f);
				dl->AddLine(ImVec2(x0, barY), ImVec2(x1, barY), barCol, 2.0f);
			}
			else
			{
				dl->AddLine(ImVec2(x0, barY), ImVec2(plotMax.x, barY), IM_COL32(0, 0, 0, 170), 3.5f);
				dl->AddLine(ImVec2(x0, barY), ImVec2(plotMax.x, barY), barCol, 2.0f);
				dl->AddLine(ImVec2(plotMin.x, barY), ImVec2(x1, barY), IM_COL32(0, 0, 0, 170), 3.5f);
				dl->AddLine(ImVec2(plotMin.x, barY), ImVec2(x1, barY), barCol, 2.0f);
			}
			for (int i = 0; i < grad.nodeCount; ++i)
			{
				if (grad.groupOfNode(i) != grp.id)
					continue;
				const float mx = locToX(grad.nodeLocations[i]);
				dl->AddLine(ImVec2(mx, barY - 1.5f), ImVec2(mx, barY + 3.5f), barCol, 1.5f);
				if (isHighlightedGrp)
				{
					dl->AddLine(
						ImVec2(mx, rectMin.y + 1.f),
						ImVec2(mx, rectMax.y - 1.f),
						groupPaletteColor(grp.id, 105), 1.0f);
				}
			}
		}

		// Faint vertical guide marking the active node's x position across all 3 channels.
		if (state.activeNode >= 0 && state.activeNode < grad.nodeCount)
		{
			const float activeX = locToX(grad.nodeLocations[state.activeNode]);
			dl->AddLine(
				ImVec2(activeX, rectMin.y + 1.f),
				ImVec2(activeX, rectMax.y - 1.f),
				IM_COL32(255, 255, 255, 90), 1.0f);
		}

		// Channel curve polyline split at every unique shifted node location so
		// coincident nodes draw as crisp vertical steps and every node lies
		// exactly on the curve, even under fractional shifts.
		const int sampleCount = std::clamp(static_cast<int>(plotW * 0.5f), 64, 400);
		const float maxStep = gradLenF / static_cast<float>(sampleCount);
		struct CurveSplit
		{
			float disp;
			float authored;
			bool exactNode;
		};
		static std::vector<CurveSplit> splits;
		splits.clear();
		for (int i = 0; i < grad.nodeCount; ++i)
		{
			const float aPos = static_cast<float>(grad.nodeLocations[i]);
			splits.push_back({ authoredToDisplay(aPos), aPos, true });
		}
		std::sort(splits.begin(), splits.end(), [](const CurveSplit& lhs, const CurveSplit& rhs) {
			return lhs.disp < rhs.disp;
		});
		{
			std::vector<CurveSplit> uniqueSplits;
			uniqueSplits.reserve(splits.size() + 2);
			for (const CurveSplit& sp : splits)
			{
				if (uniqueSplits.empty() || sp.disp - uniqueSplits.back().disp > 1e-4f)
					uniqueSplits.push_back(sp);
			}
			splits = std::move(uniqueSplits);
		}
		if (splits.empty() || splits.front().disp > 1e-4f)
			splits.insert(splits.begin(), CurveSplit{ 0.f, -shiftCoord, false });
		else
			splits.front().disp = 0.f;
		const float endAuthored = splits.front().exactNode
			? splits.front().authored
			: (gradLenF - shiftCoord);
		splits.push_back(CurveSplit{ gradLenF, endAuthored, splits.front().exactNode });

		static std::vector<ImVec2> curvePts;
		curvePts.clear();
		for (size_t si = 0; si + 1 < splits.size(); ++si)
		{
			const CurveSplit& spA = splits[si];
			const CurveSplit& spB = splits[si + 1];
			const float span = spB.disp - spA.disp;
			if (span <= 1e-5f)
				continue;
			const int subSteps = std::max(1, static_cast<int>(std::ceil(span / maxStep)));
			for (int s = 0; s <= subSteps; ++s)
			{
				const float disp = (s == 0)
					? spA.disp
					: ((s == subSteps)
						? spB.disp
						: (spA.disp + span * (static_cast<float>(s) / static_cast<float>(subSteps))));
				const float authoredX = (s == 0)
					? spA.authored
					: ((s == subSteps)
						? spB.authored
						: (disp - shiftCoord));
				const color c = grad.get_color_cubic_at(authoredX, s == subSteps);
				const ImVec2 pt(displayToX(disp), valToY(getChannel(c, ch)));
				if (!curvePts.empty() &&
					std::fabs(curvePts.back().x - pt.x) < 1e-4f &&
					std::fabs(curvePts.back().y - pt.y) < 1e-4f)
					continue;
				curvePts.push_back(pt);
			}
		}
		if (curvePts.size() >= 2)
		{
			dl->AddPolyline(curvePts.data(), static_cast<int>(curvePts.size()), IM_COL32(0, 0, 0, 195), ImDrawFlags_None, 3.0f);
			dl->AddPolyline(curvePts.data(), static_cast<int>(curvePts.size()), IM_COL32(255, 255, 255, 235), ImDrawFlags_None, 1.5f);
		}

		// Draw unselected nodes first, then multi-selected, hovered, and active on top.
		for (int i = 0; i < grad.nodeCount; ++i)
		{
			if (i == state.activeNode || i == hoveredNode || isNodeSelected(state, i))
				continue;
			const ImVec2 pos(locToX(grad.nodeLocations[i]), valToY(getChannel(grad.nodeColors[i], ch)));
			drawNodeHandle(dl, pos, false, false, false, grad.groupOfNode(i));
		}
		for (int idx : state.selectedNodes)
		{
			if (idx < 0 || idx >= grad.nodeCount || idx == state.activeNode || idx == hoveredNode)
				continue;
			const ImVec2 pos(locToX(grad.nodeLocations[idx]), valToY(getChannel(grad.nodeColors[idx], ch)));
			drawNodeHandle(dl, pos, false, true, false, grad.groupOfNode(idx));
		}
		if (hoveredNode >= 0 && hoveredNode < grad.nodeCount && hoveredNode != state.activeNode)
		{
			const ImVec2 pos(locToX(grad.nodeLocations[hoveredNode]), valToY(getChannel(grad.nodeColors[hoveredNode], ch)));
			drawNodeHandle(dl, pos, false, isNodeSelected(state, hoveredNode), true, grad.groupOfNode(hoveredNode));
		}
		if (state.activeNode >= 0 && state.activeNode < grad.nodeCount)
		{
			const ImVec2 pos(locToX(grad.nodeLocations[state.activeNode]), valToY(getChannel(grad.nodeColors[state.activeNode], ch)));
			drawNodeHandle(dl, pos, true, isNodeSelected(state, state.activeNode), state.activeNode == hoveredNode, grad.groupOfNode(state.activeNode));
		}

		// Channel badge in top-left corner.
		const ImVec2 badgeMin(rectMin.x + 3.f, rectMin.y + 3.f);
		const ImVec2 badgeMax(badgeMin.x + 16.f, badgeMin.y + 16.f);
		dl->AddRectFilled(badgeMin, badgeMax, IM_COL32(0, 0, 0, 150), 2.0f);
		dl->AddText(ImVec2(badgeMin.x + 4.f, badgeMin.y + 1.f), kLabelColors[ch], kLabels[ch]);

		// Compact tooltip when hovering or dragging a node.
		const int tipNode = (state.dragChannel == ch) ? state.dragNode : (isHovered ? hoveredNode : -1);
		if (tipNode >= 0 && tipNode < grad.nodeCount)
		{
			const int loc = grad.nodeLocations[tipNode];
			const color& c = grad.nodeColors[tipNode];
			const int tipGid = grad.groupOfNode(tipNode);
			const GradientNodeGroup* grp = grad.findGroup(tipGid);
			const bool tipSelected = isNodeSelected(state, tipNode);
			if (grp)
			{
				ImGui::SetTooltip("Node %d | Loc: %d | Group: %s%s\n%s: %.3f (%.0f) | RGBA: (%.0f, %.0f, %.0f, %.0f)",
					tipNode, loc, grp->name.c_str(), tipSelected ? " [Selected]" : "",
					kLabels[ch], getChannel(c, ch), getChannel(c, ch) * 255.f,
					c.r * 255.f, c.g * 255.f, c.b * 255.f, c.a * 255.f);
			}
			else
			{
				ImGui::SetTooltip("Node %d | Loc: %d%s\n%s: %.3f (%.0f) | RGBA: (%.0f, %.0f, %.0f, %.0f)",
					tipNode, loc, tipSelected ? " [Selected]" : "",
					kLabels[ch], getChannel(c, ch), getChannel(c, ch) * 255.f,
					c.r * 255.f, c.g * 255.f, c.b * 255.f, c.a * 255.f);
			}
		}

		ImGui::PopID();
	}
}

bool gradientWindow(AppState& app)
{
	FractalLayer& L = app.active();
	clFractal& cf = L.cf;
	static GradientEditorState state;

	if (!ImGui::Begin("Gradient", nullptr))
	{
		// If the user somehow collapsed the panel mid-drag/slider, flush pending
		// history once the mouse button is released.
		if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			if (state.dragChannel != -1)
			{
				if (state.dragModified)
					L.historyDirty = true;
				state.dragChannel = -1;
				state.dragNode = -1;
				state.dragModified = false;
			}
			if (state.sliderModified)
			{
				L.historyDirty = true;
				state.sliderModified = false;
			}
		}
		ImGui::End();
		return false;
	}

	if (!state.initialized)
	{
		cf.gradient.isNew = false;
		adoptGradient(state, cf.gradient, L.id);
		state.initialized = true;
	}
	else if (cf.gradient.isNew)
	{
		// Cleared before adopting so the flag cannot re-arm on subsequent frames.
		cf.gradient.isNew = false;
		adoptGradient(state, cf.gradient, L.id);
	}
	else if (state.layerId != L.id || cf.gradient != state.workGradient || cf.gradient.name != state.workGradient.name)
	{
		// Replaced underneath us (layer switch, file load, undo/redo, paste, gradient import).
		adoptGradient(state, cf.gradient, L.id);
	}

	bool openContextMenu = false;
	int nextHighlightedGroup = 0;

	// Gradient name + Ultra Fractal (.ugr) file import/export toolbar.
	{
		const float importW = ImGui::CalcTextSize("Import...").x + ImGui::GetStyle().FramePadding.x * 2.f;
		const float exportW = ImGui::CalcTextSize("Export...").x + ImGui::GetStyle().FramePadding.x * 2.f;
		const float labelW = ImGui::CalcTextSize("Name").x;
		const float spacing = ImGui::GetStyle().ItemSpacing.x;
		const float inputW = std::max(80.f, ImGui::GetContentRegionAvail().x - labelW - importW - exportW - spacing * 3.f);

		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Name");
		ImGui::SameLine();
		if (!state.editingGradientName)
			std::snprintf(state.gradientNameBuf, sizeof(state.gradientNameBuf), "%s", state.workGradient.name.c_str());
		ImGui::SetNextItemWidth(inputW);
		if (ImGui::InputText("##grad_name", state.gradientNameBuf, sizeof(state.gradientNameBuf)))
			state.editingGradientName = true;
		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			std::string newName(state.gradientNameBuf);
			if (newName.empty())
				newName = "Unnamed Gradient";
			state.editingGradientName = false;
			if (newName != state.workGradient.name)
			{
				state.workGradient.name = std::move(newName);
				commitGradientMetadata(state, L);
			}
		}
		else if (state.editingGradientName && !ImGui::IsItemActive())
		{
			state.editingGradientName = false;
		}

		ImGui::SameLine();
		if (ImGui::Button("Import..."))
			gradientBrowser::openImportDialog(app);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Import gradient(s) from an Ultra Fractal (.ugr) file.\nMulti-gradient files open a preview browser.");

		ImGui::SameLine();
		if (ImGui::Button("Export..."))
			gradientBrowser::exportGradientDialog(app);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Export the current gradient to an Ultra Fractal (.ugr) file.\nRight-click the gradient panel to append to an existing .ugr file.");
	}

	// Whole-gradient cyclic shift (non-destructive; applies to the entire layer).
	// Placed above the RGB/Alpha strips so edits flush into the channel textures
	// and curve polylines on the exact same frame with zero lag.
	{
		float shiftEdit = state.workGradient.shift;
		const float resetW = ImGui::CalcTextSize("Reset").x + ImGui::GetStyle().FramePadding.x * 2.f;
		const float labelW = ImGui::CalcTextSize("Gradient Shift").x;
		const float pad = ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().ItemInnerSpacing.x;
		ImGui::SetNextItemWidth(std::max(80.f, ImGui::GetContentRegionAvail().x - labelW - resetW - pad));
		if (ImGui::SliderFloat("Gradient Shift", &shiftEdit, 0.f, 1.f, "%.3f"))
		{
			shiftEdit = Gradient::normalizeShift(shiftEdit);
			if (shiftEdit != state.workGradient.shift)
			{
				state.workGradient.setShift(shiftEdit);
				state.sliderModified = true;
				commitGradient(state, L, false);
			}
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Shift the entire gradient cyclically (0.0 to 1.0).\nApplies to the whole layer (inside and outside).\nCtrl+click to enter an exact value.");
		ImGui::SameLine();
		ImGui::BeginDisabled(state.workGradient.shift == 0.f);
		if (ImGui::SmallButton("Reset##grad_shift"))
		{
			state.workGradient.setShift(0.f);
			state.sliderModified = false;
			commitGradient(state, L, true);
		}
		ImGui::EndDisabled();
	}

	bool drewActiveDragChannel = false;
	const float stripPlotH = 84.f;
	if (ImGui::TreeNodeEx("RGB", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("Drag: move | Shift+Click: select | Click empty: add | Right-click node: remove");
		const float plotW = std::max(100.f, ImGui::GetContentRegionAvail().x);
		for (int ch = 0; ch < 3; ++ch)
		{
			drawChannelStrip(state, L, ch, plotW, stripPlotH, openContextMenu, nextHighlightedGroup);
			if (state.dragChannel == ch)
				drewActiveDragChannel = true;
		}
		ImGui::TreePop();
	}

	if (ImGui::TreeNodeEx("Alpha", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const float plotW = std::max(100.f, ImGui::GetContentRegionAvail().x);
		drawChannelStrip(state, L, 3, plotW, stripPlotH, openContextMenu, nextHighlightedGroup);
		if (state.dragChannel == 3)
			drewActiveDragChannel = true;
		ImGui::TreePop();
	}

	if (state.dragChannel != -1 && !drewActiveDragChannel && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		if (state.dragModified)
			L.historyDirty = true;
		state.dragChannel = -1;
		state.dragNode = -1;
		state.dragModified = false;
	}

	sanitizeSelection(state);

	if (state.workGradient.nodeCount > 0 && state.activeNode >= 0 && state.activeNode < state.workGradient.nodeCount)
	{
		state.workGradient.nodeHighlight = state.activeNode;
		int nodeLocationEdit = state.workGradient.nodeLocations[state.activeNode];
		color nodeColorEdit = state.workGradient.nodeColors[state.activeNode];
		const int maxLoc = std::max(0, state.workGradient.length - 1);

		const int activeGid = state.workGradient.groupOfNode(state.activeNode);
		if (const GradientNodeGroup* activeGrp = state.workGradient.findGroup(activeGid))
		{
			ImGui::TextDisabled("Active Node %d (in %s - moves with group)", state.activeNode, activeGrp->name.c_str());
		}

		if (ImGui::SliderInt("Active Node Location", &nodeLocationEdit, 0, maxLoc))
		{
			const int curLoc = state.workGradient.nodeLocations[state.activeNode];
			int effectiveLoc = nodeLocationEdit;
			if (activeGid > 0)
			{
				int minGrp = 0, maxGrp = 0;
				if (state.workGradient.groupBounds(activeGid, minGrp, maxGrp))
					effectiveLoc = curLoc + std::clamp(nodeLocationEdit - curLoc, -minGrp, maxLoc - maxGrp);
			}
			if (effectiveLoc != curLoc)
			{
				std::vector<int> remap;
				const int moved = state.workGradient.moveNode(state.activeNode, nodeLocationEdit, nodeColorEdit, &remap);
				remapEditorIndices(state, remap);
				state.activeNode = moved;
				state.workGradient.nodeHighlight = state.activeNode;
				state.sliderModified = true;
				commitGradient(state, L, false);
			}
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}

		const ImGuiColorEditFlags alphaColorFlags = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_AlphaPreviewHalf;
		if (ImGui::ColorEdit4("Active Node Color", &nodeColorEdit.r, alphaColorFlags))
		{
			std::vector<int> remap;
			const int moved = state.workGradient.moveNode(
				state.activeNode, state.workGradient.nodeLocations[state.activeNode], nodeColorEdit, &remap);
			remapEditorIndices(state, remap);
			state.activeNode = moved;
			state.workGradient.nodeHighlight = state.activeNode;
			state.sliderModified = true;
			commitGradient(state, L, false);
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}

		if (ImGui::ColorEdit4("Active Node Color HSV", &nodeColorEdit.r, ImGuiColorEditFlags_DisplayHSV | alphaColorFlags))
		{
			std::vector<int> remap;
			const int moved = state.workGradient.moveNode(
				state.activeNode, state.workGradient.nodeLocations[state.activeNode], nodeColorEdit, &remap);
			remapEditorIndices(state, remap);
			state.activeNode = moved;
			state.workGradient.nodeHighlight = state.activeNode;
			state.sliderModified = true;
			commitGradient(state, L, false);
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}
	}
	else if (state.workGradient.nodeCount > 0)
	{
		ImGui::TextDisabled("No active node selected (click or Shift+click a node).");
	}

	const bool canGroupSelected = state.selectedNodes.size() >= 2
		&& !selectionMatchesSingleGroup(state.workGradient, state.selectedNodes);
	const bool canUngroupSelected = std::any_of(state.selectedNodes.begin(), state.selectedNodes.end(),
		[&](int idx) { return state.workGradient.groupOfNode(idx) > 0; });

	if (ImGui::TreeNodeEx("Node Groups", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (state.selectedNodes.empty())
			ImGui::TextDisabled("Selected: none (Shift+click nodes to multi-select)");
		else
			ImGui::Text("Selected: %zu node%s", state.selectedNodes.size(), state.selectedNodes.size() == 1 ? "" : "s");

		ImGui::BeginDisabled(!canGroupSelected);
		if (ImGui::Button("Group Selected"))
		{
			if (state.workGradient.createGroup(state.selectedNodes) > 0)
				commitGradientMetadata(state, L);
		}
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !canGroupSelected)
		{
			if (state.selectedNodes.size() < 2)
				ImGui::SetTooltip("Shift+click at least 2 nodes to create a group.");
			else
				ImGui::SetTooltip("Selected nodes already form a single group.");
		}

		ImGui::SameLine();
		ImGui::BeginDisabled(!canUngroupSelected);
		if (ImGui::Button("Ungroup Selected"))
		{
			if (state.workGradient.ungroupNodes(state.selectedNodes))
				commitGradientMetadata(state, L);
		}
		ImGui::EndDisabled();

		if (!state.selectedNodes.empty())
		{
			ImGui::SameLine();
			if (ImGui::Button("Clear Sel"))
				setSingleSelection(state, -1);
		}

		if (state.workGradient.groups.empty())
		{
			ImGui::TextDisabled("No node groups. Grouped nodes move together while keeping independent colors.");
		}
		else
		{
			ImGui::Separator();
			const int maxLoc = std::max(0, state.workGradient.length - 1);
			std::vector<int> groupIds;
			groupIds.reserve(state.workGradient.groups.size());
			for (const auto& grp : state.workGradient.groups)
				groupIds.push_back(grp.id);

			for (int gid : groupIds)
			{
				const GradientNodeGroup* grp = state.workGradient.findGroup(gid);
				if (!grp)
					continue;
				const std::vector<int> members = state.workGradient.groupMembers(gid);
				int minGrp = 0, maxGrp = 0;
				const bool hasBounds = state.workGradient.groupBounds(gid, minGrp, maxGrp);
				const int span = hasBounds ? (maxGrp - minGrp) : 0;
				const int maxStart = std::max(0, maxLoc - span);

				ImGui::PushID(gid);
				bool rowHovered = false;

				// Color swatch matching this group's markers on the RGB strips.
				const ImVec4 swatchCol = ImGui::ColorConvertU32ToFloat4(groupPaletteColor(gid, 255));
				ImGui::ColorButton("##swatch", swatchCol,
					ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoDragDrop,
					ImVec2(14.f, 14.f));
				rowHovered |= ImGui::IsItemHovered();

				// Inline editable group name.
				ImGui::SameLine();
				char nameBuf[64];
				if (state.editingGroupId == gid)
					std::snprintf(nameBuf, sizeof(nameBuf), "%s", state.editingGroupName);
				else
					std::snprintf(nameBuf, sizeof(nameBuf), "%s", grp->name.c_str());
				ImGui::SetNextItemWidth(105.f);
				if (ImGui::InputText("##grp_name", nameBuf, sizeof(nameBuf)))
				{
					state.editingGroupId = gid;
					std::snprintf(state.editingGroupName, sizeof(state.editingGroupName), "%s", nameBuf);
				}
				rowHovered |= ImGui::IsItemHovered();
				if (ImGui::IsItemDeactivatedAfterEdit())
				{
					const std::string finalName = (state.editingGroupId == gid)
						? std::string(state.editingGroupName)
						: std::string(nameBuf);
					state.editingGroupId = 0;
					if (state.workGradient.renameGroup(gid, finalName))
						commitGradientMetadata(state, L);
				}
				else if (state.editingGroupId == gid && !ImGui::IsItemActive())
				{
					state.editingGroupId = 0;
				}

				ImGui::SameLine();
				ImGui::TextDisabled("(%zu)", members.size());
				if (ImGui::IsItemHovered())
				{
					rowHovered = true;
					std::string tip = grp->name + " nodes:";
					for (int m : members)
					{
						tip += "\n  Node " + std::to_string(m) + " @ " + std::to_string(state.workGradient.nodeLocations[m]);
					}
					ImGui::SetTooltip("%s", tip.c_str());
				}

				ImGui::SameLine();
				if (ImGui::SmallButton("Select"))
				{
					state.selectedNodes = members;
					state.activeNode = members.empty() ? -1 : members.front();
					sanitizeSelection(state);
				}
				rowHovered |= ImGui::IsItemHovered();

				const bool canAddSel = std::any_of(state.selectedNodes.begin(), state.selectedNodes.end(),
					[&](int idx) { return state.workGradient.groupOfNode(idx) != gid; });
				ImGui::SameLine();
				ImGui::BeginDisabled(!canAddSel);
				if (ImGui::SmallButton("+Sel"))
				{
					if (state.workGradient.addNodesToGroup(gid, state.selectedNodes))
						commitGradientMetadata(state, L);
				}
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					rowHovered = true;
					ImGui::SetTooltip("Add currently selected nodes to this group");
				}

				ImGui::SameLine();
				if (ImGui::SmallButton("Ungroup"))
				{
					if (state.workGradient.deleteGroup(gid))
					{
						if (state.editingGroupId == gid)
							state.editingGroupId = 0;
						commitGradientMetadata(state, L);
					}
					ImGui::PopID();
					continue;
				}
				rowHovered |= ImGui::IsItemHovered();

				// Group position slider: shifts all members together while preserving spacing.
				ImGui::Indent(18.f);
				int groupStart = minGrp;
				ImGui::BeginDisabled(!hasBounds || maxStart == 0);
				ImGui::SetNextItemWidth(std::max(100.f, ImGui::GetContentRegionAvail().x - 68.f));
				if (ImGui::SliderInt("##grp_pos", &groupStart, 0, maxStart, "Pos: %d"))
				{
					std::vector<int> remap;
					if (state.workGradient.setGroupStartLocation(gid, groupStart, &remap))
					{
						remapEditorIndices(state, remap);
						state.sliderModified = true;
						commitGradient(state, L, false);
					}
				}
				if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
				{
					L.historyDirty = true;
					state.sliderModified = false;
				}
				ImGui::EndDisabled();
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					rowHovered = true;
					ImGui::SetTooltip("Move all nodes in '%s' together (preserving distances)", grp->name.c_str());
				}
				ImGui::SameLine();
				ImGui::TextDisabled("Span %d", span);
				rowHovered |= ImGui::IsItemHovered();
				ImGui::Unindent(18.f);

				if (rowHovered)
					nextHighlightedGroup = gid;

				ImGui::PopID();
			}
		}
		ImGui::TreePop();
	}

	if (state.sliderModified && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
	{
		L.historyDirty = true;
		state.sliderModified = false;
	}
	state.highlightedGroupId = nextHighlightedGroup;

	if (ImGui::Button("Print Gradient Details"))
	{
		state.workGradient.print();
	}

	ImGui::InputInt("Nodes in gradient", &state.randomNodeCount);
	state.randomNodeCount = std::clamp(state.randomNodeCount, 1, 256);
	if (ImGui::Button("Generate random"))
	{
		adoptGradient(state, randomGradient(state.randomNodeCount), L.id);
		commitGradient(state, L, true);
	}

	const char* items[] = {
		"UF Default", "UF Default Muted", "Volcano Under a Glacier",
		"Volcano Under a Glacier2", "Undo Error", "Jet",
		"CBR_coldhot", "nice_random", "Test"
	};
	static const std::vector<Gradient> presets = {
		uf_default, standard_muted, volcano_under_a_glacier,
		volcano_under_a_glacier2, undo_error, jet,
		CBR_coldhot, nice_random, test
	};
	if (ImGui::Combo("Gradient", &state.presetIndex, items, IM_ARRAYSIZE(items)))
	{
		Gradient chosen = presets[state.presetIndex];
		if (chosen.name.empty() || chosen.name == "Unnamed Gradient")
			chosen.name = items[state.presetIndex];
		adoptGradient(state, chosen, L.id);
		commitGradient(state, L, true);
	}

	ImGui::DragInt("Gradient Nodes", &state.testNodeCount, 1, 1, 64);
	state.testNodeCount = std::clamp(state.testNodeCount, 1, 256);
	if (ImGui::Button("Test Gradient"))
	{
		adoptGradient(state, randomGradient(state.testNodeCount), L.id);
		state.workGradient.print();
		commitGradient(state, L, true);
	}

	// Flush texture if RGB/Alpha trees were collapsed or a preset/random button changed the gradient.
	if (state.textureDirty)
	{
		updateGradientTexture(state);
		state.textureDirty = false;
	}
	if (state.gradientTex != 0 && state.gradientTexWidth > 0)
	{
		const float barW = std::max(100.f, ImGui::GetContentRegionAvail().x);
		ImGui::InvisibleButton("##gradient_preview_bar", ImVec2(barW, 20.f), ImGuiButtonFlags_MouseButtonRight);
		const ImVec2 pMin = ImGui::GetItemRectMin();
		const ImVec2 pMax = ImGui::GetItemRectMax();
		ImDrawList* dl = ImGui::GetWindowDrawList();
		drawCheckerRect(dl, state.checkerTex, pMin, pMax, 6.f);
		dl->AddImage(
			(ImTextureID)(intptr_t)state.gradientTex,
			pMin, pMax, ImVec2(0.f, 0.f), ImVec2(1.f, 1.f));
		dl->AddRect(pMin, pMax, IM_COL32(70, 70, 75, 255));
		if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
			openContextMenu = true;
	}

	if (ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByPopup) &&
		!ImGui::IsAnyItemHovered() &&
		ImGui::IsMouseClicked(ImGuiMouseButton_Right))
	{
		openContextMenu = true;
	}

	if (openContextMenu)
		ImGui::OpenPopup("GradientContextMenu");

	if (ImGui::BeginPopup("GradientContextMenu"))
	{
		static clipboardOps::ContentKind cachedClipKind = clipboardOps::ContentKind::None;
		if (ImGui::IsWindowAppearing())
			cachedClipKind = clipboardOps::inspectClipboard();

		if (ImGui::MenuItem("Copy Gradient", "Ctrl+C"))
			clipboardOps::copyGradient(state.workGradient);
		const bool canPaste = (cachedClipKind == clipboardOps::ContentKind::Gradient);
		if (ImGui::MenuItem("Paste Gradient", "Ctrl+V", false, canPaste))
		{
			if (clipboardOps::pasteGradient(L, true))
				adoptGradient(state, L.cf.gradient, L.id);
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Import Gradient..."))
			gradientBrowser::openImportDialog(app);
		if (ImGui::MenuItem("Export Gradient..."))
			gradientBrowser::exportGradientDialog(app);
		if (ImGui::MenuItem("Append Gradient to .ugr..."))
			gradientBrowser::appendGradientDialog(app);
		ImGui::Separator();
		if (ImGui::MenuItem("Invert"))
		{
			state.workGradient.invert();
			commitGradient(state, L, true);
		}
		if (ImGui::MenuItem("Invert Alpha"))
		{
			state.workGradient.invertAlpha();
			commitGradient(state, L, true);
		}
		if (ImGui::MenuItem("Reset Alpha"))
		{
			state.workGradient.resetAlpha(1.f);
			commitGradient(state, L, true);
		}
		if (ImGui::MenuItem("Reset Shift", nullptr, false, state.workGradient.shift != 0.f))
		{
			state.workGradient.setShift(0.f);
			commitGradient(state, L, true);
		}
		if (ImGui::MenuItem("Reverse"))
		{
			const int n = state.workGradient.nodeCount;
			state.workGradient.reverse();
			for (int& idx : state.selectedNodes)
				idx = (n - 1) - idx;
			state.activeNode = state.workGradient.nodeHighlight;
			sanitizeSelection(state);
			commitGradient(state, L, true);
		}
		if (canGroupSelected || canUngroupSelected || !state.workGradient.groups.empty())
		{
			ImGui::Separator();
			if (ImGui::MenuItem("Group Selected Nodes", nullptr, false, canGroupSelected))
			{
				if (state.workGradient.createGroup(state.selectedNodes) > 0)
					commitGradientMetadata(state, L);
			}
			if (ImGui::MenuItem("Ungroup Selected Nodes", nullptr, false, canUngroupSelected))
			{
				if (state.workGradient.ungroupNodes(state.selectedNodes))
					commitGradientMetadata(state, L);
			}
			if (ImGui::MenuItem("Ungroup All", nullptr, false, !state.workGradient.groups.empty()))
			{
				state.editingGroupId = 0;
				state.workGradient.clearGroups();
				commitGradientMetadata(state, L);
			}
		}
		ImGui::EndPopup();
	}

	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	ImGui::End(); // Gradient
	return focused;
}
