#include "info.h"
#include "layer_manager.h"
#include "selectFile.h"
#include "log.h"

// Helper function to compute statistics
void ComputeStatistics(const std::vector<float>& timings, float& average, float& median, float& stddev)
{
	if (timings.empty())
	{
		average = median = stddev = 0.0f;
		return;
	}

	// Average
	float sum = std::accumulate(timings.begin(), timings.end(), 0.0f);
	average = sum / static_cast<float>(timings.size());

	// Median (compute using a sorted copy)
	std::vector<float> sorted = timings;
	std::sort(sorted.begin(), sorted.end());
	size_t n = sorted.size();
	if (n % 2 == 0)
	{
		median = (sorted[n / 2 - 1] + sorted[n / 2]) / 2.0f;
	}
	else
	{
		median = sorted[n / 2];
	}

	// Standard deviation
	float variance = 0.0f;
	for (float t : timings)
	{
		variance += (t - average) * (t - average);
	}
	variance /= static_cast<float>(timings.size());
	stddev = std::sqrt(variance);
}

// Helper function to create binned histogram data
std::vector<float> CreateBinnedHistogram(const std::vector<float>& timings, int numBins, float& outMin, float& outMax)
{
	std::vector<float> bins(numBins, 0.0f);
	if (timings.empty())
		return bins;

	outMin = *std::min_element(timings.begin(), timings.end());
	outMax = *std::max_element(timings.begin(), timings.end());

	// Avoid division by zero if all values are equal.
	float range = (outMax - outMin);
	if (range <= 0.0f)
	{
		// In this case, put all counts into the first bin.
		bins[0] = static_cast<float>(timings.size());
		return bins;
	}

	float binWidth = range / numBins;
	for (float t : timings)
	{
		int bin = static_cast<int>((t - outMin) / binWidth);
		if (bin >= numBins) // Just in case t == outMax
			bin = numBins - 1;
		bins[bin] += 1.0f;
	}
	return bins;
}

namespace
{
	bool isLayerInProgress(const FractalLayer& L, const bool effectivelyVisible)
	{
		if (L.pendingRemoval)
			return false;
		if (L.compiling())
			return true;
		if (L.hasError())
			return false;
		if (!effectivelyVisible)
			return L.jobsInFlight > 0 && !L.renderTimer.finished;
		if (L.needsStartup)
			return true;
		return L.cf.image.current_sample_count < L.cf.image.target_sample_count;
	}

	void drawLayerProgressBar(const FractalLayer& li, const bool effectivelyVisible,
		const bool isActive, const bool multiLayer, const RenderTimer::TimePoint now)
	{
		const clFractalImage& img = li.cf.image;
		const RenderTimer& timer = li.renderTimer;
		const float progress = (img.target_sample_count > 0)
			? std::clamp(static_cast<float>(img.current_sample_count) / img.target_sample_count, 0.0f, 1.0f)
			: 0.0f;

		std::string overlay;
		ImVec4 barColor(0.20f, 0.44f, 0.72f, 0.90f); // rendering: legible blue
		if (li.compiling())
		{
			overlay = "Compiling...";
			barColor = ImVec4(0.45f, 0.38f, 0.18f, 0.90f);
		}
		else if (li.hasError())
		{
			overlay = "Error";
			barColor = ImVec4(0.62f, 0.20f, 0.20f, 0.90f);
		}
		else if (timer.finished)
		{
			overlay = std::to_string(img.current_sample_count) + "/" +
				std::to_string(img.target_sample_count) + "  |  Total " +
				formatDuration(timer.finalSeconds);
			barColor = ImVec4(0.19f, 0.48f, 0.28f, 0.90f); // done: legible green
		}
		else if (timer.started)
		{
			const std::string elapsedStr = formatDuration(timer.elapsed(now));
			if (timer.running)
			{
				const auto est = timer.estimatedTotal(now);
				const std::string estStr = est ? ("~" + formatDuration(*est)) : "--";
				overlay = std::to_string(img.current_sample_count) + "/" +
					std::to_string(img.target_sample_count) + "  |  " +
					elapsedStr + " / " + estStr;
			}
			else
			{
				overlay = std::to_string(img.current_sample_count) + "/" +
					std::to_string(img.target_sample_count) + "  |  " +
					elapsedStr + " (paused)";
				barColor = ImVec4(0.35f, 0.35f, 0.38f, 0.90f);
			}
		}
		else
		{
			overlay = std::to_string(img.current_sample_count) + "/" +
				std::to_string(img.target_sample_count) + "  |  " +
				(effectivelyVisible ? "queued" : "hidden");
			barColor = ImVec4(0.35f, 0.35f, 0.38f, 0.90f);
		}

		ImGui::PushStyleColor(ImGuiCol_PlotHistogram, barColor);
		ImGui::ProgressBar(li.compiling() ? 0.0f : progress, ImVec2(-FLT_MIN, 0.0f), overlay.c_str());
		ImGui::PopStyleColor();

		if (ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			if (multiLayer)
				ImGui::Text("%s%s", li.name.c_str(), isActive ? " (active)" : "");
			ImGui::Text("Samples: %u / %u (%.1f%%)",
				img.current_sample_count, img.target_sample_count, progress * 100.0f);
			if (li.compiling())
				ImGui::TextUnformatted("Status: Compiling kernel...");
			else if (li.hasError())
				ImGui::TextUnformatted("Status: Error");
			else if (timer.finished)
				ImGui::Text("Total: %s", formatDuration(timer.finalSeconds).c_str());
			else if (timer.started)
			{
				const auto est = timer.estimatedTotal(now);
				ImGui::Text("Elapsed: %s%s", formatDuration(timer.elapsed(now)).c_str(),
					timer.running ? "" : " (paused)");
				ImGui::Text("Est. total: %s", est ? formatDuration(*est).c_str() : "--");
			}
			else
				ImGui::Text("Status: %s", effectivelyVisible ? "Queued" : "Hidden");
			ImGui::EndTooltip();
		}
	}

	void drawLayerProgressList(AppState& app, const std::vector<int>& indices,
		const char* tableId, const bool multiLayer, const RenderTimer::TimePoint now)
	{
		if (indices.empty())
			return;
		if (!multiLayer)
		{
			const int idx = indices.front();
			const FractalLayer& li = *app.layers[idx];
			drawLayerProgressBar(li, layers::isEffectivelyVisible(app, li), idx == app.activeLayer, false, now);
			return;
		}

		float nameColWidth = 64.0f;
		for (const int idx : indices)
			nameColWidth = std::max(nameColWidth, ImGui::CalcTextSize(app.layers[idx]->name.c_str()).x + 12.0f);
		nameColWidth = std::clamp(nameColWidth, 64.0f, 130.0f);

		if (ImGui::BeginTable(tableId, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoBordersInBody))
		{
			ImGui::TableSetupColumn("Layer", ImGuiTableColumnFlags_WidthFixed, nameColWidth);
			ImGui::TableSetupColumn("Progress", ImGuiTableColumnFlags_WidthStretch);
			for (const int idx : indices)
			{
				const FractalLayer& li = *app.layers[idx];
				const bool isActive = (idx == app.activeLayer);
				const bool effVis = layers::isEffectivelyVisible(app, li);
				ImGui::PushID(static_cast<int>(li.id));
				ImGui::TableNextRow();

				ImGui::TableSetColumnIndex(0);
				ImGui::AlignTextToFramePadding();
				if (ImGui::Selectable(li.name.c_str(), isActive))
				{
					app.activeLayer = idx;
					app.selectedGroupId = 0;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s%s", li.name.c_str(), isActive ? " (active)" : " (click to select)");

				ImGui::TableSetColumnIndex(1);
				drawLayerProgressBar(li, effVis, isActive, true, now);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
	}
}

bool infoWindow(AppState& app, ImFont* font_mono)
{
	app.infoWindowVisible = ImGui::Begin("Info");
	if (!app.infoWindowVisible)
	{
		ImGui::End();
		return false;
	}
	FractalLayer& L = app.active();
	fractalNavigationParameters& nav = app.nav;
	clFractal& cf = L.cf;
	// 1. Compact per-layer render progress and timers
	{
		const auto now = RenderTimer::Clock::now();
		std::vector<int> inProgress;
		std::vector<int> idle;
		int liveLayerCount = 0;
		for (int i = static_cast<int>(app.layers.size()) - 1; i >= 0; --i)
		{
			const FractalLayer& li = *app.layers[i];
			if (li.pendingRemoval) continue;
			liveLayerCount++;
			const bool effVis = layers::isEffectivelyVisible(app, li);
			if (isLayerInProgress(li, effVis))
				inProgress.push_back(i);
			else
				idle.push_back(i);
		}

		const bool multiLayer = (liveLayerCount > 1);
		if (!inProgress.empty())
		{
			drawLayerProgressList(app, inProgress, "##render_active", multiLayer, now);
			if (!idle.empty())
			{
				char label[64];
				std::snprintf(label, sizeof(label), "Idle / Completed (%zu)###idle_layers", idle.size());
				if (ImGui::TreeNode(label))
				{
					drawLayerProgressList(app, idle, "##render_idle", multiLayer, now);
					ImGui::TreePop();
				}
			}
		}
		else if (!idle.empty())
		{
			// Nothing is currently rendering: keep the active layer visible so its
			// final render total stays on screen, and collapse any remaining layers.
			std::vector<int> primary;
			std::vector<int> others;
			for (const int idx : idle)
			{
				if (idx == app.activeLayer)
					primary.push_back(idx);
				else
					others.push_back(idx);
			}
			if (primary.empty())
			{
				primary.push_back(others.front());
				others.erase(others.begin());
			}
			drawLayerProgressList(app, primary, "##render_primary", multiLayer, now);
			if (!others.empty())
			{
				char label[64];
				std::snprintf(label, sizeof(label), "Other layers (%zu)###idle_layers", others.size());
				if (ImGui::TreeNode(label))
				{
					drawLayerProgressList(app, others, "##render_idle", multiLayer, now);
					ImGui::TreePop();
				}
			}
		}
	}
	{
		bool traceLogging = (g_logLevel >= LogLevel::Trace);
		if (ImGui::Checkbox("Trace logging", &traceLogging))
			g_logLevel = traceLogging ? LogLevel::Trace : LogLevel::Warn;
	}
	if (ImGui::TreeNode("Benchmarking"))
	{
		// Cache derived timing statistics/histogram across frames until the
		// active layer, render generation, or timing count changes.
		struct BenchCache
		{
			uint64_t layerId = 0;
			uint64_t generation = 0;
			size_t count = 0;
			float lastValue = 0.0f;
			float maxTime = 0.0f;
			float average = 0.0f;
			float median = 0.0f;
			float stddev = 0.0f;
			float maxBinCount = 0.0f;
			std::vector<float> histogramBins;
		};
		static BenchCache benchCache;

		if (!cf.timings.empty())
		{
			const uint64_t gen = L.generation ? L.generation->load(std::memory_order_relaxed) : 0;
			const float lastVal = cf.timings.back();
			if (benchCache.layerId != L.id || benchCache.generation != gen ||
				benchCache.count != cf.timings.size() || benchCache.lastValue != lastVal)
			{
				benchCache.layerId = L.id;
				benchCache.generation = gen;
				benchCache.count = cf.timings.size();
				benchCache.lastValue = lastVal;
				benchCache.maxTime = *std::max_element(cf.timings.begin(), cf.timings.end());
				float dataMin = 0.0f, dataMax = 0.0f;
				benchCache.histogramBins = CreateBinnedHistogram(cf.timings, 50, dataMin, dataMax);
				benchCache.maxBinCount = benchCache.histogramBins.empty()
					? 0.0f
					: *std::max_element(benchCache.histogramBins.begin(), benchCache.histogramBins.end());
				ComputeStatistics(cf.timings, benchCache.average, benchCache.median, benchCache.stddev);
			}
		}

		// 2. Line plot for all timings
		if (!cf.timings.empty())
		{
			ImGui::Text("Line Plot of Timings:");
			ImGui::PlotLines("Timings", (float*)cf.timings.data(), static_cast<int>(cf.timings.size()),
				0, "Time (s)", 0.f, benchCache.maxTime, ImVec2(0, 100), sizeof(float));
		}
		else
		{
			ImGui::Text("No timing data available for line plot.");
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		// 3. Histogram of timings (binned frequency distribution)
		if (!cf.timings.empty())
		{
			if (!benchCache.histogramBins.empty())
			{
				ImGui::Text("Histogram of cf.timings (binned):");
				ImGui::PlotHistogram("Timing Frequency", benchCache.histogramBins.data(),
					static_cast<int>(benchCache.histogramBins.size()),
					0, "Frequency", 0, benchCache.maxBinCount, ImVec2(0, 80), sizeof(float));
			}
			ImGui::Text("Average: %.6f s", benchCache.average);
			ImGui::Text("Median: %.6f s", benchCache.median);
			ImGui::Text("Std. Dev.: %.6f s", benchCache.stddev);
		}
		else
		{
			ImGui::Text("No timing data available for histogram.");
		}

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();

		// 4. Export statistics and timings to a text file
		if (ImGui::Button("Export Statistics"))
		{
			if (!cf.timings.empty())
			{
				float average = 0.0f, median = 0.0f, stddev = 0.0f;
				{
					ComputeStatistics(cf.timings, average, median, stddev);
				}
				std::string fileName;
				bool success = false;
				saveFileDialog(fileName, success);
				if (success)
				{
					// Write the statistics to a text file.
					std::ofstream ofs(fileName);
					if (ofs.is_open())
					{
						ofs << "Timings Statistics\n";
						ofs << "------------------\n";
						ofs << "Average: " << average << " s\n";
						ofs << "Median: " << median << " s\n";
						ofs << "Standard Deviation: " << stddev << " s\n";
						ofs << "\nIndividual Timings:\n";
						for (size_t i = 0; i < cf.timings.size(); ++i)
						{
							ofs << "Execution " << (i + 1) << ": " << cf.timings[i] << " s\n";
						}
						ofs.close();
					}
					else
					{
						// Optionally report an error if file cannot be opened.
						ImGui::OpenPopup("Error");
					}
				}
				else
				{
					ImGui::OpenPopup("Cannot save file.");
				}
			}
			else
			{
				// Optionally inform the user that no data is available.
				ImGui::OpenPopup("No Data");
			}
		}
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Full OpenCL Code"))
	{
		// Using a static vector to hold the text buffer
		static std::vector<char> textBuffer;

		if (ImGui::Button("reload"))
		{
			std::stringstream issCode;
			uint32_t lineNumber = 0;
			std::istringstream issCodeRaw(cf.fullCLcode);
			for (std::string line; std::getline(issCodeRaw, line); )
			{
				lineNumber++;
				issCode << std::setw(5) << std::setfill(' ') << lineNumber << " " << line << "\n";
			}
			std::string strCode = issCode.str();

			// Resize buffer to fit new string, including null terminator.
			textBuffer.resize(strCode.size() + 1);
			memcpy(textBuffer.data(), strCode.c_str(), strCode.size() + 1);
		}

		// If textBuffer is empty, initialize it to an empty string.
		if (textBuffer.empty())
			textBuffer.push_back('\0');

		// If you want it to be read-only, add the read-only flag.
		static ImGuiInputTextFlags flags = ImGuiInputTextFlags_ReadOnly;

		ImGui::PushFont(font_mono);
		ImGui::InputTextMultiline("##source", textBuffer.data(), textBuffer.size(),
			ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 30), flags);
		ImGui::PopFont();
		ImGui::TreePop();
	}
	bool ret = false;
	if (ImGui::TreeNode("Fractal Status"))
	{
		ImGui::BulletText(
			"Fractal Status:\n"
			"- Pending changes = 0x%x\n"
			"- Kernel builds in flight = %d\n"
			"- GPU jobs in flight = %d\n"
			"- Fractal kernel ready = %d\n"
			"- Image kernel ready = %d\n"
			"- Tonemap pending = %d\n"
			"- Done = %d\n\n"
			"Image Status:\n"
			"- Image targetQuality= %d\n"
			"- Image currentQuality = %d\n"
			"- Image current_sample_count = %d\n"
			"- Image next_update_sample_count = %d\n"
			"- Image target_sample_count = %d",
			L.pendingChanges,
			L.compilesInFlight,
			L.jobsInFlight,
			L.fractalKernelReady,
			L.imgKernelReady,
			L.tonemapPending,
			cf.status.done,
			cf.image.targetQuality,
			cf.image.currentQuality,
			cf.image.current_sample_count,
			cf.image.next_update_sample_count,
			cf.image.target_sample_count
		);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Fractal Navigation"))
	{
		ImGui::BulletText(
			"General:\n"
			"- dragStart.x = %d\n"
			"- dragStart.y = %d\n"
			"- dragOffset.x = %d\n"
			"- dragOffset.y = %d\n"
			"- coursorPos.x = %f\n"
			"- coursorPos.y = %f\n"
			"- coursorPosIO.x = %f\n"
			"- coursorPosIO.y = %f\n"
			"- coursorPosInImage.x = %f\n"
			"- coursorPosInImage.y = %f\n"
			"- complexMousePos.x = %f\n"
			"- complexMousePos.y = %f\n"
			"Panning:\n"
			"- draggingCenter = %d \n"
			"- centerOffset.x = %f\n"
			"- centerOffset.y = %f\n"
			"Zooming:\n"
			"- draggingZoom = %d \n"
			"- imgDisplayCenter.x = %d \n"
			"- imgDisplayCenter.y = %d \n"
			"- dragCenterDistance.x = %f\n"
			"- dragCenterDistance.y = %f\n"
			"- dragZoomFactor = %f \n"
			"- newImgCenter.x = %f\n"
			"- newImgCenter.y = %f\n"
			"- nav.newSubplaneCenter.x = %f\n"
			"- nav.newSubplaneCenter.y = %f\n"
			"Rotating:"
			"- nav.mouseToCenterX = %f\n"
			"- nav.mouseToCenterY = %f\n"
			"- nav.mouseStartToCenterX = %f\n"
			"- nav.mouseStartToCenterY = %f\n"
			"- nav.startangle = %f\n"
			"- nav.dragAngle = %f\n",
			// general
			nav.dragStart.x,
			nav.dragStart.y,
			nav.dragOffset.x,
			nav.dragOffset.y,
			nav.coursorPos.x,
			nav.coursorPos.y,
			nav.MousePos.x,
			nav.MousePos.y,
			nav.MousePosInImage.x,
			nav.MousePosInImage.y,
			nav.complexMousePos.x,
			nav.complexMousePos.y,
			// pan
			nav.draggingCenter,
			nav.centerOffset.x,
			nav.centerOffset.y,
			// zoom
			nav.draggingZoom,
			nav.imgDisplayCenter.x,
			nav.imgDisplayCenter.y,
			nav.dragCenterDistance.x,
			nav.dragCenterDistance.y,
			nav.dragZoomFactor,
			nav.newImgCenter.x,
			nav.newImgCenter.y,
			nav.newSubplaneCenter.x,
			nav.newSubplaneCenter.y,
			nav.mouseToCenterX,
			nav.mouseToCenterY,
			nav.mouseStartToCenterX,
			nav.mouseStartToCenterY,
			nav.startAngle * 180.f / CL_M_PI,
			nav.dragAngle * 180.f / CL_M_PI
			);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Sample Timings"))
	{
		for (double t : cf.timings)
		{
			const std::string num = std::to_string(t);
			ImGui::TextUnformatted(num.c_str());
		}
		ImGui::TreePop();
	}
	const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	ImGui::End();
	return focused;
}