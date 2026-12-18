#include "multi_edit.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

#include "imgui_internal.h"

namespace multiEdit
{
	namespace
	{
		std::string normalizePathString(const std::string& p)
		{
			if (p.empty())
				return {};
			std::string s = p;
			std::replace(s.begin(), s.end(), '\\', '/');
			std::error_code ec;
			const std::filesystem::path canon = std::filesystem::weakly_canonical(std::filesystem::path(s), ec);
			if (!ec)
				return canon.generic_string();
			return std::filesystem::path(s).lexically_normal().generic_string();
		}

		// Persistent in-progress buffer for whichever mixed InputText currently has focus.
		struct MixedTextState
		{
			ImGuiID activeId = 0;
			char buf[64] = {};
		};
		MixedTextState g_mixedText;

		// Render an empty InputText for a mixed numeric field. Keeps in-progress edits
		// alive across frames without prematurely switching back to a typed widget,
		// and writes the committed text into `outCommitted` on Enter or deactivation.
		bool mixedNumericTextInput(const char* label, const ImGuiInputTextFlags charFlags,
			char (&outCommitted)[64])
		{
			const ImGuiID id = ImGui::GetID(label);
			char buf[64] = {};
			if (g_mixedText.activeId == id)
				std::memcpy(buf, g_mixedText.buf, sizeof(buf));

			const ImGuiInputTextFlags flags = charFlags | ImGuiInputTextFlags_EnterReturnsTrue;
			const bool enterPressed = ImGui::InputText(label, buf, sizeof(buf), flags);
			const bool deactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
			const bool active = ImGui::IsItemActive();

			if (enterPressed || deactivatedAfterEdit)
			{
				if (g_mixedText.activeId == id)
					g_mixedText.activeId = 0;
				std::memcpy(outCommitted, buf, sizeof(buf));
				return true;
			}
			if (active)
			{
				g_mixedText.activeId = id;
				std::memcpy(g_mixedText.buf, buf, sizeof(buf));
			}
			else if (g_mixedText.activeId == id)
			{
				g_mixedText.activeId = 0;
			}
			return false;
		}

		const char* skipSpaces(const char* p)
		{
			while (*p && std::isspace(static_cast<unsigned char>(*p)))
				++p;
			return p;
		}
	}

	bool sameFragmentFile(const std::string& a, const std::string& b)
	{
		if (a == b)
			return true;
		if (a.empty() || b.empty())
			return false;
		return normalizePathString(a) == normalizePathString(b);
	}

	bool sameFragmentRef(const std::string& fileA, const std::string& entryA,
		const std::string& fileB, const std::string& entryB)
	{
		return sameFragmentFile(fileA, fileB) && entryA == entryB;
	}

	bool allSameMappingSequence(const std::vector<FractalLayer*>& layers)
	{
		if (layers.size() <= 1)
			return true;
		const auto& first = layers[0]->cf.mappings;
		for (size_t i = 1; i < layers.size(); ++i)
		{
			const auto& other = layers[i]->cf.mappings;
			if (other.size() != first.size())
				return false;
			for (size_t m = 0; m < first.size(); ++m)
			{
				if (!sameFragmentRef(first[m].fragmentFile, first[m].fragmentEntry,
					other[m].fragmentFile, other[m].fragmentEntry))
					return false;
			}
		}
		return true;
	}

	void markChangedAll(const std::vector<FractalLayer*>& layers, const unsigned changes)
	{
		for (FractalLayer* lp : layers)
			if (lp) lp->markChanged(changes);
	}

	void markHistoryDirtyAll(const std::vector<FractalLayer*>& layers)
	{
		for (FractalLayer* lp : layers)
			if (lp) lp->historyDirty = true;
	}

	void clearActiveEdit()
	{
		g_mixedText.activeId = 0;
		g_mixedText.buf[0] = '\0';
		if (ImGuiContext* ctx = ImGui::GetCurrentContext())
		{
			ImGui::ClearActiveID();
			ctx->TempInputId = 0;
		}
	}

	bool parseIntText(const char* text, int& out)
	{
		if (!text) return false;
		const char* start = skipSpaces(text);
		if (*start == '\0') return false;
		errno = 0;
		char* end = nullptr;
		const long long val = std::strtoll(start, &end, 10);
		if (end == start || errno == ERANGE)
			return false;
		if (*skipSpaces(end) != '\0')
			return false;
		if (val < std::numeric_limits<int>::min() || val > std::numeric_limits<int>::max())
			return false;
		out = static_cast<int>(val);
		return true;
	}

	bool parseFloatText(const char* text, float& out)
	{
		if (!text) return false;
		const char* start = skipSpaces(text);
		if (*start == '\0') return false;
		errno = 0;
		char* end = nullptr;
		const float val = std::strtof(start, &end);
		if (end == start || errno == ERANGE || !std::isfinite(val))
			return false;
		if (*skipSpaces(end) != '\0')
			return false;
		out = val;
		return true;
	}

	bool parseDoubleText(const char* text, double& out)
	{
		if (!text) return false;
		const char* start = skipSpaces(text);
		if (*start == '\0') return false;
		errno = 0;
		char* end = nullptr;
		const double val = std::strtod(start, &end);
		if (end == start || errno == ERANGE || !std::isfinite(val))
			return false;
		if (*skipSpaces(end) != '\0')
			return false;
		out = val;
		return true;
	}

	void drawMultiEditBanner(const size_t selectedCount)
	{
		if (selectedCount > 1)
		{
			ImGui::TextDisabled("Editing %zu layers", selectedCount);
			ImGui::Separator();
		}
	}

	bool checkbox(const char* label, const std::optional<bool>& shared, bool& outValue)
	{
		if (shared.has_value())
		{
			bool v = *shared;
			if (ImGui::Checkbox(label, &v))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
		bool v = false;
		const bool clicked = ImGui::Checkbox(label, &v);
		ImGui::PopItemFlag();
		if (clicked)
		{
			outValue = true;
			return true;
		}
		return false;
	}

	bool combo(const char* label, const std::optional<int>& shared,
		const char* const* items, const int itemCount, int& outValue)
	{
		if (shared.has_value())
		{
			int v = *shared;
			if (ImGui::Combo(label, &v, items, itemCount))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		bool changed = false;
		if (ImGui::BeginCombo(label, ""))
		{
			for (int i = 0; i < itemCount; ++i)
			{
				if (ImGui::Selectable(items[i], false))
				{
					outValue = i;
					changed = true;
				}
			}
			ImGui::EndCombo();
		}
		return changed;
	}

	bool inputInt(const char* label, const std::optional<int>& shared, int& outValue,
		const int step, const int stepFast)
	{
		if (shared.has_value())
		{
			int v = *shared;
			if (ImGui::InputInt(label, &v, step, stepFast))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		char committed[64] = {};
		if (mixedNumericTextInput(label, ImGuiInputTextFlags_CharsDecimal, committed))
		{
			int parsed = 0;
			if (parseIntText(committed, parsed))
			{
				outValue = parsed;
				return true;
			}
		}
		return false;
	}

	bool inputFloat(const char* label, const std::optional<float>& shared, float& outValue,
		const float step, const float stepFast, const char* format)
	{
		if (shared.has_value())
		{
			float v = *shared;
			if (ImGui::InputFloat(label, &v, step, stepFast, format))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		char committed[64] = {};
		if (mixedNumericTextInput(label, ImGuiInputTextFlags_CharsScientific, committed))
		{
			float parsed = 0.f;
			if (parseFloatText(committed, parsed))
			{
				outValue = parsed;
				return true;
			}
		}
		return false;
	}

	bool inputDouble(const char* label, const std::optional<double>& shared, double& outValue,
		const double step, const double stepFast, const char* format)
	{
		if (shared.has_value())
		{
			double v = *shared;
			if (ImGui::InputDouble(label, &v, step, stepFast, format))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		char committed[64] = {};
		if (mixedNumericTextInput(label, ImGuiInputTextFlags_CharsScientific, committed))
		{
			double parsed = 0.0;
			if (parseDoubleText(committed, parsed))
			{
				outValue = parsed;
				return true;
			}
		}
		return false;
	}

	bool dragInt(const char* label, const std::optional<int>& shared, int& outValue,
		const float vSpeed, const int vMin, const int vMax)
	{
		if (shared.has_value())
		{
			int v = *shared;
			if (ImGui::DragInt(label, &v, vSpeed, vMin, vMax))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		char committed[64] = {};
		if (mixedNumericTextInput(label, ImGuiInputTextFlags_CharsDecimal, committed))
		{
			int parsed = 0;
			if (parseIntText(committed, parsed))
			{
				if (vMin < vMax)
					parsed = std::clamp(parsed, vMin, vMax);
				outValue = parsed;
				return true;
			}
		}
		return false;
	}

	bool dragFloat(const char* label, const std::optional<float>& shared, float& outValue,
		const float vSpeed, const float vMin, const float vMax, const char* format)
	{
		if (shared.has_value())
		{
			float v = *shared;
			if (ImGui::DragFloat(label, &v, vSpeed, vMin, vMax, format))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		char committed[64] = {};
		if (mixedNumericTextInput(label, ImGuiInputTextFlags_CharsScientific, committed))
		{
			float parsed = 0.f;
			if (parseFloatText(committed, parsed))
			{
				if (vMin < vMax)
					parsed = std::clamp(parsed, vMin, vMax);
				outValue = parsed;
				return true;
			}
		}
		return false;
	}

	bool sliderInt(const char* label, const std::optional<int>& shared, int& outValue,
		const int vMin, const int vMax)
	{
		if (shared.has_value())
		{
			int v = *shared;
			if (ImGui::SliderInt(label, &v, vMin, vMax))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		int v = vMin;
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.f, 0.f, 0.f, 0.f));
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.f, 0.f, 0.f, 0.f));
		const bool edited = ImGui::SliderInt(label, &v, vMin, vMax, "");
		ImGui::PopStyleColor(2);
		if (edited)
		{
			outValue = v;
			return true;
		}
		return false;
	}

	bool sliderFloat(const char* label, const std::optional<float>& shared, float& outValue,
		const float vMin, const float vMax, const char* format)
	{
		if (shared.has_value())
		{
			float v = *shared;
			if (ImGui::SliderFloat(label, &v, vMin, vMax, format))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		float v = vMin;
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.f, 0.f, 0.f, 0.f));
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.f, 0.f, 0.f, 0.f));
		const bool edited = ImGui::SliderFloat(label, &v, vMin, vMax, "");
		ImGui::PopStyleColor(2);
		if (edited)
		{
			outValue = v;
			return true;
		}
		return false;
	}

	bool sliderDouble(const char* label, const std::optional<double>& shared, double& outValue,
		const double vMin, const double vMax, const char* format)
	{
		if (shared.has_value())
		{
			double v = *shared;
			if (ImGui::SliderScalar(label, ImGuiDataType_Double, &v, &vMin, &vMax, format))
			{
				outValue = v;
				return true;
			}
			return false;
		}
		double v = 0.5 * (vMin + vMax);
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0.f, 0.f, 0.f, 0.f));
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0.f, 0.f, 0.f, 0.f));
		const bool edited = ImGui::SliderScalar(label, ImGuiDataType_Double, &v, &vMin, &vMax, "");
		ImGui::PopStyleColor(2);
		if (edited)
		{
			outValue = v;
			return true;
		}
		return false;
	}

	bool colorEdit4(const char* label, const std::optional<color>& shared, color& outValue,
		const ImGuiColorEditFlags flags, const char* popupId)
	{
		const bool popupOpen = ImGui::IsPopupOpen(popupId);
		if (shared.has_value() && !popupOpen)
		{
			color v = *shared;
			if (ImGui::ColorEdit4(label, &v.r, flags))
			{
				outValue = clamp(v);
				return true;
			}
			return false;
		}

		static color s_pickerColor(0.f, 0.f, 0.f, 1.f);
		const float frameH = ImGui::GetFrameHeight();
		ImGui::BeginGroup();
		const std::string btnId = std::string("##mixed_color_") + label;
		if (ImGui::Button(btnId.c_str(), ImVec2(frameH, frameH)))
		{
			s_pickerColor = shared.value_or(color(0.f, 0.f, 0.f, 1.f));
			ImGui::OpenPopup(popupId);
		}
		ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
		ImGui::AlignTextToFramePadding();
		const char* labelEnd = ImGui::FindRenderedTextEnd(label);
		ImGui::TextUnformatted(label, labelEnd);
		ImGui::EndGroup();

		bool changed = false;
		if (ImGui::BeginPopup(popupId))
		{
			if (ImGui::ColorPicker4("##picker", &s_pickerColor.r, flags))
			{
				s_pickerColor = clamp(s_pickerColor);
				outValue = s_pickerColor;
				changed = true;
			}
			ImGui::EndPopup();
		}
		return changed;
	}
}
