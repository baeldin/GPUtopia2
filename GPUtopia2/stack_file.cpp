#include "stack_file.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

#include "history.h"
#include "layer_manager.h"
#include "layer_scheduler.h"
#include "log.h"

namespace stackFile
{
	namespace
	{
		BlendMode blendFromName(const std::string& name)
		{
			for (int m = 0; m < (int)BlendMode::Count; m++)
				if (name == blendModeNames[m])
					return (BlendMode)m;
			return BlendMode::Normal;
		}

		BlendMode groupBlendFromName(const std::string& name)
		{
			if (name == "Pass Through")
				return BlendMode::PassThrough;
			return blendFromName(name);
		}
	}

	json layerToJson(FractalLayer& L)
	{
		json layer;
		layer["name"] = L.name;
		layer["visible"] = L.visible;
		layer["opacity"] = L.opacity;
		layer["blend"] = blendModeName(L.blend);
		layer["linkedNavigation"] = L.linkedNavigation;
		if (L.isMask)
			layer["isMask"] = true;
		layer["fractal"] = L.cf.toExport();
		return layer;
	}

	LayerSnapshot layerFromJson(const json& l, const std::string& fallbackName, const uint64_t groupId)
	{
		LayerSnapshot layer;
		layer.key = newLayerId();
		layer.fractal = std::make_shared<const clFractalContainer>(l.at("fractal").get<clFractalContainer>());
		layer.name = l.value("name", fallbackName);
		layer.visible = l.value("visible", true);
		layer.opacity = std::clamp(l.value("opacity", 1.f), 0.f, 1.f);
		layer.blend = blendFromName(l.value("blend", std::string("Normal")));
		layer.linkedNavigation = l.value("linkedNavigation", true);
		layer.groupId = groupId;
		layer.isMask = l.value("isMask", false);
		return layer;
	}

	json groupToJson(AppState& app, const uint64_t groupId)
	{
		const std::vector<layers::TopLevelItem> topLevel = layers::buildTopLevel(app);
		for (const layers::TopLevelItem& item : topLevel)
		{
			if (!item.isGroup)
				continue;
			const LayerGroup& G = app.groups[item.groupIndex];
			if (G.id != groupId || G.pendingRemoval)
				continue;
			json group;
			group["type"] = "group";
			group["name"] = G.name;
			group["visible"] = G.visible;
			group["opacity"] = G.opacity;
			group["blend"] = blendModeName(G.blend);
			group["expanded"] = G.expanded;
			json children = json::array();
			for (const int childIdx : item.childLayers)
			{
				FractalLayer& L = *app.layers[childIdx];
				if (L.pendingRemoval)
					continue;
				children.push_back(layerToJson(L));
			}
			group["layers"] = std::move(children);
			return group;
		}
		throw std::runtime_error("layer group not found");
	}

	void groupFromJson(const json& entry, GroupSnapshot& outGroup, std::vector<LayerSnapshot>& outChildren)
	{
		if (!entry.is_object() || entry.value("type", std::string()) != "group")
			throw std::runtime_error("JSON does not describe a layer group");
		outGroup = GroupSnapshot{};
		outGroup.id = newLayerId();
		outGroup.name = entry.value("name", std::string("Group"));
		outGroup.visible = entry.value("visible", true);
		outGroup.opacity = std::clamp(entry.value("opacity", 1.f), 0.f, 1.f);
		outGroup.blend = groupBlendFromName(entry.value("blend", std::string("Pass Through")));
		outGroup.expanded = entry.value("expanded", true);
		outChildren.clear();
		if (entry.contains("layers"))
		{
			if (!entry.at("layers").is_array())
				throw std::runtime_error("group \"layers\" must be an array");
			for (const json& child : entry.at("layers"))
				outChildren.push_back(layerFromJson(child, "Layer", outGroup.id));
		}
	}

	json toJson(AppState& app)
	{
		json entries = json::array();
		int active = 0;
		int flatIndex = 0;
		const std::vector<layers::TopLevelItem> topLevel = layers::buildTopLevel(app);
		for (const layers::TopLevelItem& item : topLevel)
		{
			if (!item.isGroup)
			{
				FractalLayer& L = *app.layers[item.layerIndex];
				if (L.pendingRemoval)
					continue;
				if (item.layerIndex == app.activeLayer)
					active = flatIndex;
				entries.push_back(layerToJson(L));
				flatIndex++;
			}
			else
			{
				const LayerGroup& G = app.groups[item.groupIndex];
				if (G.pendingRemoval)
					continue;
				json group;
				group["type"] = "group";
				group["name"] = G.name;
				group["visible"] = G.visible;
				group["opacity"] = G.opacity;
				group["blend"] = blendModeName(G.blend);
				group["expanded"] = G.expanded;
				json children = json::array();
				for (const int childIdx : item.childLayers)
				{
					FractalLayer& L = *app.layers[childIdx];
					if (L.pendingRemoval)
						continue;
					if (childIdx == app.activeLayer)
						active = flatIndex;
					children.push_back(layerToJson(L));
					flatIndex++;
				}
				group["layers"] = std::move(children);
				entries.push_back(std::move(group));
			}
		}
		json j;
		j["format"] = "GPUtopia2 layer stack";
		j["version"] = 3;
		j["activeLayer"] = active;
		j["blueNoiseDither"] = app.blueNoiseDither;
		j["layers"] = std::move(entries);
		return j;
	}

	StackSnapshot fromJson(const json& j, const std::string& name)
	{
		StackSnapshot stack;
		stack.fractalName = name.empty() ? std::string("Untitled") : name;
		if (!(j.is_object() && j.contains("layers")))
		{
			// a single fractal
			LayerSnapshot layer;
			layer.key = newLayerId();
			layer.fractal = std::make_shared<const clFractalContainer>(j.get<clFractalContainer>());
			layer.name = name;
			stack.layers.push_back(std::move(layer));
			stack.activeKey = stack.layers[0].key;
			return stack;
		}
		for (const json& entry : j.at("layers"))
		{
			if (entry.is_object() && entry.value("type", std::string("layer")) == "group")
			{
				GroupSnapshot gs;
				gs.id = newLayerId();
				gs.name = entry.value("name", std::string("Group"));
				gs.visible = entry.value("visible", true);
				gs.opacity = std::clamp(entry.value("opacity", 1.f), 0.f, 1.f);
				gs.blend = groupBlendFromName(entry.value("blend", std::string("Pass Through")));
				gs.expanded = entry.value("expanded", true);
				gs.insertPos = (int)stack.layers.size();
				if (entry.contains("layers") && entry.at("layers").is_array())
				{
					for (const json& child : entry.at("layers"))
						stack.layers.push_back(layerFromJson(child, name, gs.id));
				}
				stack.groups.push_back(std::move(gs));
			}
			else
			{
				stack.layers.push_back(layerFromJson(entry, name, 0));
			}
		}
		if (stack.layers.empty())
			throw std::runtime_error("the file holds no layers");
		const int active = std::clamp(j.value("activeLayer", (int)stack.layers.size() - 1),
			0, (int)stack.layers.size() - 1);
		stack.activeKey = stack.layers[active].key;
		stack.blueNoiseDither = j.value("blueNoiseDither", true);
		return stack;
	}

	namespace
	{
		constexpr const char* kCollectionFormat = "GPUtopia2 parameter collection";

		std::string stemOrUntitled(const std::string& path)
		{
			const std::string stem = std::filesystem::path(path).stem().string();
			return stem.empty() ? std::string("Untitled") : stem;
		}
	}

	bool isCollectionJson(const json& j)
	{
		if (!j.is_object())
			return false;
		if (j.contains("format") && j["format"].is_string() &&
			j["format"].get<std::string>() == kCollectionFormat)
		{
			return j.contains("entries") && j["entries"].is_array();
		}
		return !j.contains("layers") && j.contains("entries") && j["entries"].is_array();
	}

	ParameterFileResult loadParameterFileJson(const json& j, const std::string& fallbackName)
	{
		ParameterFileResult res;
		const std::string fallback = fallbackName.empty() ? std::string("Untitled") : fallbackName;
		if (!isCollectionJson(j))
		{
			res.isCollection = false;
			ParameterEntry entry;
			entry.name = fallback;
			entry.stack = fromJson(j, fallback);
			res.entries.push_back(std::move(entry));
			return res;
		}

		res.isCollection = true;
		const json& arr = j.at("entries");
		for (size_t i = 0; i < arr.size(); ++i)
		{
			const json& item = arr[i];
			if (!item.is_object())
			{
				res.warnings.push_back("Entry #" + std::to_string(i + 1) + " is not a JSON object");
				continue;
			}
			std::string entryName = item.value("name", std::string());
			if (entryName.empty())
				entryName = "Entry " + std::to_string(i + 1);
			try
			{
				const json& payload = (item.contains("stack") && item["stack"].is_object())
					? item.at("stack")
					: item;
				ParameterEntry entry;
				entry.name = entryName;
				entry.stack = fromJson(payload, entryName);
				res.entries.push_back(std::move(entry));
			}
			catch (const std::exception& e)
			{
				res.warnings.push_back("Entry \"" + entryName + "\": " + e.what());
			}
		}
		if (res.entries.empty())
			throw std::runtime_error("parameter collection holds no valid entries");
		return res;
	}

	ParameterFileResult loadParameterFile(const std::string& path)
	{
		std::ifstream inFile(path);
		if (!inFile.good())
			throw std::runtime_error("could not open file");
		std::stringstream strStream;
		strStream << inFile.rdbuf();
		return loadParameterFileJson(json::parse(strStream.str()), stemOrUntitled(path));
	}

	json toCollectionEntryJson(AppState& app, const std::string& entryName)
	{
		std::string name = entryName;
		if (name.empty())
		{
			if (app.frameLayer != nullptr && !app.frameLayer->cf.name.empty())
				name = app.frameLayer->cf.name;
			else if (!app.layers.empty() && !app.layers[0]->cf.name.empty())
				name = app.layers[0]->cf.name;
			else
				name = "Untitled";
		}
		json entry = json::object();
		entry["name"] = name;
		entry["stack"] = toJson(app);
		return entry;
	}

	bool saveCollectionToPath(AppState& app, const std::string& path, const std::string& entryName,
		std::string* outError)
	{
		json doc = json::object();
		doc["format"] = kCollectionFormat;
		doc["version"] = 1;
		doc["entries"] = json::array({ toCollectionEntryJson(app, entryName) });

		std::ofstream outFile(path);
		outFile << doc.dump(4);
		outFile.flush();
		if (!outFile)
		{
			if (outError) *outError = "Could not write " + path;
			return false;
		}
		return true;
	}

	bool appendToParameterFile(AppState& app, const std::string& path, const std::string& entryName,
		std::string* outError)
	{
		json doc;
		std::error_code ec;
		const bool exists = std::filesystem::exists(path, ec) && !ec &&
			std::filesystem::file_size(path, ec) > 0 && !ec;

		if (exists)
		{
			std::ifstream inFile(path);
			if (!inFile.good())
			{
				if (outError) *outError = "Could not read existing file " + path;
				return false;
			}
			std::stringstream ss;
			ss << inFile.rdbuf();
			try
			{
				json existing = json::parse(ss.str());
				if (isCollectionJson(existing))
				{
					doc = std::move(existing);
					if (!doc.contains("format"))
						doc["format"] = kCollectionFormat;
					if (!doc.contains("version"))
						doc["version"] = 1;
				}
				else
				{
					// Validate that the existing file is a valid single-fractal/stack .clf
					// before upgrading it to a multi-entry collection.
					const std::string existingName = stemOrUntitled(path);
					(void)fromJson(existing, existingName);
					json firstEntry = json::object();
					firstEntry["name"] = existingName;
					firstEntry["stack"] = std::move(existing);
					doc = json::object();
					doc["format"] = kCollectionFormat;
					doc["version"] = 1;
					doc["entries"] = json::array({ std::move(firstEntry) });
				}
			}
			catch (const std::exception& e)
			{
				if (outError) *outError = std::string("Existing file is not a valid .clf file: ") + e.what();
				return false;
			}
		}
		else
		{
			doc = json::object();
			doc["format"] = kCollectionFormat;
			doc["version"] = 1;
			doc["entries"] = json::array();
		}

		doc["entries"].push_back(toCollectionEntryJson(app, entryName));

		std::ofstream outFile(path);
		outFile << doc.dump(4);
		outFile.flush();
		if (!outFile)
		{
			if (outError) *outError = "Could not write " + path;
			return false;
		}
		return true;
	}

	void requestReplace(AppState& app, StackSnapshot stack, const bool markClean)
	{
		app.stackRequest = { StackRequest::Kind::Replace, std::move(stack), markClean };
	}

	void requestImport(AppState& app, StackSnapshot stack)
	{
		app.stackRequest = { StackRequest::Kind::Import, std::move(stack), false };
	}

	void requestNew(AppState& app)
	{
		app.stackRequest = { StackRequest::Kind::New, {}, true };
	}

	void applyRequest(AppState& app)
	{
		StackRequest request = std::move(app.stackRequest);
		app.stackRequest = {};
		switch (request.kind)
		{
		case StackRequest::Kind::None:
			return;
		case StackRequest::Kind::Replace:
			setLayerStack(app, request.stack, request.stack.activeKey);
			// every layer takes the image size of the selected one
			app.layers[app.activeLayer]->markChanged(Change::Size | Change::NoHistory);
			app.history.recordRequested = true;
			if (request.markClean)
				app.history.markNextStepSaved = true;
			logErr(LogLevel::Trace) << "[FILE] replaced the stack with " << app.layers.size() << " layer(s)\n";
			break;
		case StackRequest::Kind::Import:
		{
			// Added on top, at the size of the stack they join.
			const clSize size = app.layers.empty() ? clSize(1280, 720) : app.layers[0]->cf.image.size;
			const std::string fractalName = app.layers.empty() ? std::string("Untitled") : app.layers[0]->cf.name;
			const int baseLayerCount = (int)app.layers.size();
			std::unordered_map<uint64_t, uint64_t> remappedGroups;
			for (const GroupSnapshot& gs : request.stack.groups)
			{
				LayerGroup G;
				G.id = newLayerId();
				remappedGroups[gs.id] = G.id;
				G.name = layers::uniqueGroupName(app, gs.name);
				G.visible = gs.visible;
				G.opacity = gs.opacity;
				G.blend = gs.blend;
				G.expanded = gs.expanded;
				G.insertPos = baseLayerCount + gs.insertPos;
				app.groups.push_back(std::move(G));
			}
			for (const LayerSnapshot& snapshot : request.stack.layers)
			{
				auto L = std::make_unique<FractalLayer>();
				L->historyKey = snapshot.key;
				L->cf = clFractal(*snapshot.fractal);
				L->cf.name = fractalName;
				L->cf.image.size = size;
				L->startFromDefaults = false;
				L->historyDirty = true; // the import is a step
				L->name = layers::uniqueLayerName(app, snapshot.name);
				L->visible = snapshot.visible;
				L->opacity = snapshot.opacity;
				L->blend = snapshot.blend;
				L->linkedNavigation = snapshot.linkedNavigation;
				L->isMask = snapshot.isMask;
				if (snapshot.groupId != 0)
				{
					auto it = remappedGroups.find(snapshot.groupId);
					if (it != remappedGroups.end())
						L->groupId = it->second;
				}
				app.layers.push_back(std::move(L));
			}
			app.activeLayer = (int)app.layers.size() - 1;
			app.selectedGroupId = 0;
			app.compositeDirty = true;
			logErr(LogLevel::Trace) << "[FILE] imported " << request.stack.layers.size() << " layer(s)\n";
			break;
		}
		case StackRequest::Kind::New:
		{
			for (auto& lp : app.layers)
				scheduler::releaseLayer(app, *lp);
			app.layers.clear();
			app.groups.clear();
			// Its startup loads the default fragments, which records the step.
			auto L = std::make_unique<FractalLayer>();
			L->cf.image.size = clSize(1280, 720);
			app.layers.push_back(std::move(L));
			app.activeLayer = 0;
			app.selectedGroupId = 0;
			app.blueNoiseDither = true;
			app.compositeDirty = true;
			app.history.markNextStepSaved = true;
			break;
		}
		}
	}

	bool loadStartupFile(AppState& app, const std::string& path)
	{
		std::ifstream inFile(path);
		if (!inFile.good())
			return false;
		std::stringstream strStream;
		strStream << inFile.rdbuf();
		try
		{
			StackSnapshot stack = fromJson(json::parse(strStream.str()), "Untitled");
			setLayerStack(app, stack, stack.activeKey);
			app.layers[app.activeLayer]->markChanged(Change::Size | Change::NoHistory);
			app.history.recordRequested = true;
			app.history.markNextStepSaved = true;
			logErr(LogLevel::Trace) << "[FILE] loaded startup file " << path
				<< " (" << app.layers.size() << " layer(s))\n";
			return true;
		}
		catch (const std::exception& e)
		{
			logErr(LogLevel::Warn) << "[FILE] could not load startup file " << path
				<< ": " << e.what() << "\n";
			return false;
		}
	}
}
