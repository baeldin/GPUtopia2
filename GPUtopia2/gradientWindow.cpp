#include "gradientWindow.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "clipboard_ops.h"
#include "fractal_layer.h"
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

		// Drag state across the 3 RGB channel strips.
		int dragChannel = -1; // -1 = none, 0 = R, 1 = G, 2 = B
		int dragNode = -1;
		bool dragModified = false;
		ImVec2 dragGrabOffset = ImVec2(0.f, 0.f);

		// Continuous edit state for sliders / color pickers.
		bool sliderModified = false;

		// Single persistent 1D gradient texture (fineLength x 1), updated in-place.
		GLuint gradientTex = 0;
		int gradientTexWidth = 0;
		bool textureDirty = true;

		int presetIndex = 3;
		int randomNodeCount = 4;
		int testNodeCount = 4;
	};

	float getChannel(const color& c, int ch)
	{
		if (ch == 0) return c.r;
		if (ch == 1) return c.g;
		return c.b;
	}

	void setChannel(color& c, int ch, float v)
	{
		v = std::clamp(v, 0.f, 1.f);
		if (ch == 0) c.r = v;
		else if (ch == 1) c.g = v;
		else c.b = v;
	}

	void updateGradientTexture(GLuint& texture, int& texWidth, const Gradient& grad)
	{
		if (grad.fineColors.empty())
			return;
		const int width = static_cast<int>(grad.fineColors.size());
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
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, 1, 0, GL_RGBA, GL_FLOAT, grad.fineColors.data());
			texWidth = width;
		}
		else
		{
			glBindTexture(GL_TEXTURE_2D, texture);
			if (texWidth != width)
			{
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, 1, 0, GL_RGBA, GL_FLOAT, grad.fineColors.data());
				texWidth = width;
			}
			else
			{
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, 1, GL_RGBA, GL_FLOAT, grad.fineColors.data());
			}
		}
	}

	void adoptGradient(GradientEditorState& state, const Gradient& src, uint64_t layerId)
	{
		state.workGradient = src;
		state.layerId = layerId;
		state.activeNode = (state.workGradient.nodeCount > 0) ? 0 : -1;
		state.workGradient.nodeHighlight = state.activeNode;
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

	void drawNodeHandle(ImDrawList* dl, const ImVec2& center, bool isActive, bool isHovered)
	{
		const float half = isActive ? 5.0f : (isHovered ? 4.5f : 3.5f);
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

	void drawChannelStrip(GradientEditorState& state, FractalLayer& L, int ch, float totalW, float totalH, bool& openContextMenu)
	{
		static const char* const kLabels[3] = { "R", "G", "B" };
		static const ImU32 kLabelColors[3] = {
			IM_COL32(255, 110, 110, 255),
			IM_COL32(110, 240, 120, 255),
			IM_COL32(120, 175, 255, 255)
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

		auto locToX = [&](int loc) -> float {
			return plotMin.x + (static_cast<float>(loc) / gradLenF) * plotW;
		};
		auto valToY = [&](float val) -> float {
			return plotMax.y - std::clamp(val, 0.f, 1.f) * plotH;
		};
		auto xToLoc = [&](float sx) -> int {
			const float t = (sx - plotMin.x) / plotW;
			return std::clamp(static_cast<int>(std::round(t * gradLenF)), 0, maxLoc);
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

		// Left-click: grab existing node, or add a new node in empty space.
		if (isHovered && state.dragChannel == -1 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			if (hoveredNode >= 0)
			{
				state.activeNode = hoveredNode;
				grad.nodeHighlight = hoveredNode;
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
				color newCol = grad.get_color(static_cast<float>(newLoc) / gradLenF);
				setChannel(newCol, ch, newVal);
				newCol.a = 1.f;
				const int inserted = grad.addNode(newLoc, newCol);
				state.activeNode = inserted;
				grad.nodeHighlight = inserted;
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
				const int newLoc = xToLoc(target.x);
				const float newVal = yToVal(target.y);
				color curCol = grad.nodeColors[state.dragNode];
				const int curLoc = grad.nodeLocations[state.dragNode];
				const float curVal = getChannel(curCol, ch);
				if (newLoc != curLoc || std::fabs(newVal - curVal) > 1e-4f)
				{
					setChannel(curCol, ch, newVal);
					const int movedIdx = grad.moveNode(state.dragNode, newLoc, curCol);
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
					if (state.activeNode == hoveredNode)
						state.activeNode = std::min(hoveredNode, grad.nodeCount - 1);
					else if (state.activeNode > hoveredNode)
						state.activeNode--;
					grad.nodeHighlight = state.activeNode;
					hoveredNode = -1;
					commitGradient(state, L, true);
				}
			}
			else
			{
				openContextMenu = true;
			}
		}

		if (isHovered && state.dragChannel == -1 && hoveredNode >= 0)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

		// Flush texture before rendering this strip so edits show with zero frame lag.
		if (state.textureDirty)
		{
			updateGradientTexture(state.gradientTex, state.gradientTexWidth, grad);
			state.textureDirty = false;
		}

		ImDrawList* dl = ImGui::GetWindowDrawList();
		dl->AddRectFilled(rectMin, rectMax, IM_COL32(28, 28, 30, 255));

		// Gradient background aligned horizontally with [plotMin.x, plotMax.x].
		if (state.gradientTex != 0 && state.gradientTexWidth > 0)
		{
			const float halfTexel = 0.5f / static_cast<float>(state.gradientTexWidth);
			dl->AddImage(
				(ImTextureID)(intptr_t)state.gradientTex,
				ImVec2(plotMin.x, rectMin.y + 1.f),
				ImVec2(plotMax.x, rectMax.y - 1.f),
				ImVec2(halfTexel, 0.f),
				ImVec2(1.f + halfTexel, 1.f));
		}
		dl->AddRect(rectMin, rectMax, IM_COL32(70, 70, 75, 255));

		// Faint vertical guide marking the active node's x position across all 3 channels.
		if (state.activeNode >= 0 && state.activeNode < grad.nodeCount)
		{
			const float activeX = locToX(grad.nodeLocations[state.activeNode]);
			dl->AddLine(
				ImVec2(activeX, rectMin.y + 1.f),
				ImVec2(activeX, rectMax.y - 1.f),
				IM_COL32(255, 255, 255, 90), 1.0f);
		}

		// Channel curve polyline with dark outline for visibility over any background.
		const int sampleCount = std::clamp(static_cast<int>(plotW * 0.5f), 64, 400);
		static std::vector<ImVec2> curvePts;
		curvePts.resize(static_cast<size_t>(sampleCount) + 1);
		const float invSamples = 1.f / static_cast<float>(sampleCount);
		for (int i = 0; i <= sampleCount; ++i)
		{
			const float t = static_cast<float>(i) * invSamples;
			const color c = grad.get_color(t);
			curvePts[i] = ImVec2(plotMin.x + t * plotW, valToY(getChannel(c, ch)));
		}
		dl->AddPolyline(curvePts.data(), static_cast<int>(curvePts.size()), IM_COL32(0, 0, 0, 195), ImDrawFlags_None, 3.0f);
		dl->AddPolyline(curvePts.data(), static_cast<int>(curvePts.size()), IM_COL32(255, 255, 255, 235), ImDrawFlags_None, 1.5f);

		// Draw non-highlighted nodes first, then hovered and active on top.
		for (int i = 0; i < grad.nodeCount; ++i)
		{
			if (i == state.activeNode || i == hoveredNode)
				continue;
			const ImVec2 pos(locToX(grad.nodeLocations[i]), valToY(getChannel(grad.nodeColors[i], ch)));
			drawNodeHandle(dl, pos, false, false);
		}
		if (hoveredNode >= 0 && hoveredNode < grad.nodeCount && hoveredNode != state.activeNode)
		{
			const ImVec2 pos(locToX(grad.nodeLocations[hoveredNode]), valToY(getChannel(grad.nodeColors[hoveredNode], ch)));
			drawNodeHandle(dl, pos, false, true);
		}
		if (state.activeNode >= 0 && state.activeNode < grad.nodeCount)
		{
			const ImVec2 pos(locToX(grad.nodeLocations[state.activeNode]), valToY(getChannel(grad.nodeColors[state.activeNode], ch)));
			drawNodeHandle(dl, pos, true, state.activeNode == hoveredNode);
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
			ImGui::SetTooltip("Node %d | Loc: %d | %s: %.3f (%.0f)\nRGB: (%.0f, %.0f, %.0f)",
				tipNode, loc, kLabels[ch], getChannel(c, ch), getChannel(c, ch) * 255.f,
				c.r * 255.f, c.g * 255.f, c.b * 255.f);
		}

		ImGui::PopID();
	}
}

bool gradientWindow(FractalLayer& L)
{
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
	else if (state.layerId != L.id || cf.gradient != state.workGradient)
	{
		// Replaced underneath us (layer switch, file load, undo/redo, paste).
		adoptGradient(state, cf.gradient, L.id);
	}

	bool openContextMenu = false;

	if (ImGui::TreeNodeEx("RGB", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextDisabled("Drag: move | Click empty: add | Right-click node: remove | Right-click empty: menu");
		const float plotW = std::max(100.f, ImGui::GetContentRegionAvail().x);
		const float plotH = 84.f;
		for (int ch = 0; ch < 3; ++ch)
			drawChannelStrip(state, L, ch, plotW, plotH, openContextMenu);
		ImGui::TreePop();
	}
	else if (state.dragChannel != -1 && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
	{
		if (state.dragModified)
			L.historyDirty = true;
		state.dragChannel = -1;
		state.dragNode = -1;
		state.dragModified = false;
	}

	if (state.workGradient.nodeCount > 0)
	{
		state.activeNode = std::clamp(state.activeNode, 0, state.workGradient.nodeCount - 1);
		state.workGradient.nodeHighlight = state.activeNode;
		int nodeLocationEdit = state.workGradient.nodeLocations[state.activeNode];
		color nodeColorEdit = state.workGradient.nodeColors[state.activeNode];

		if (ImGui::SliderInt("Active Node Location", &nodeLocationEdit, 0, std::max(0, state.workGradient.length - 1)))
		{
			state.activeNode = state.workGradient.moveNode(state.activeNode, nodeLocationEdit, nodeColorEdit);
			state.workGradient.nodeHighlight = state.activeNode;
			state.sliderModified = true;
			commitGradient(state, L, false);
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}

		if (ImGui::ColorEdit3("Active Node Color", &nodeColorEdit.r))
		{
			state.activeNode = state.workGradient.moveNode(
				state.activeNode, state.workGradient.nodeLocations[state.activeNode], nodeColorEdit);
			state.workGradient.nodeHighlight = state.activeNode;
			state.sliderModified = true;
			commitGradient(state, L, false);
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}

		if (ImGui::ColorEdit3("Active Node Color HSV", &nodeColorEdit.r, ImGuiColorEditFlags_DisplayHSV))
		{
			state.activeNode = state.workGradient.moveNode(
				state.activeNode, state.workGradient.nodeLocations[state.activeNode], nodeColorEdit);
			state.workGradient.nodeHighlight = state.activeNode;
			state.sliderModified = true;
			commitGradient(state, L, false);
		}
		if (ImGui::IsItemDeactivatedAfterEdit() && state.sliderModified)
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}
		if (state.sliderModified && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
		{
			L.historyDirty = true;
			state.sliderModified = false;
		}
	}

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
		adoptGradient(state, presets[state.presetIndex], L.id);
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

	// Flush texture if RGB tree was collapsed or a preset/random button changed the gradient.
	if (state.textureDirty)
	{
		updateGradientTexture(state.gradientTex, state.gradientTexWidth, state.workGradient);
		state.textureDirty = false;
	}
	if (state.gradientTex != 0 && state.gradientTexWidth > 0)
	{
		const float barW = std::max(100.f, ImGui::GetContentRegionAvail().x);
		const float halfTexel = 0.5f / static_cast<float>(state.gradientTexWidth);
		ImGui::Image(
			(ImTextureID)(intptr_t)state.gradientTex,
			ImVec2(barW, 20.f),
			ImVec2(halfTexel, 0.f),
			ImVec2(1.f + halfTexel, 1.f));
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
		if (ImGui::MenuItem("Invert"))
		{
			state.workGradient.invert();
			commitGradient(state, L, true);
		}
		if (ImGui::MenuItem("Reverse"))
		{
			state.workGradient.reverse();
			if (state.activeNode >= 0 && state.activeNode < state.workGradient.nodeCount)
				state.activeNode = state.workGradient.nodeHighlight;
			commitGradient(state, L, true);
		}
		ImGui::EndPopup();
	}

	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	ImGui::End(); // Gradient
	return focused;
}
