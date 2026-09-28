#include "stack_file.h"

#include <algorithm>
#include <stdexcept>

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
	}

	json toJson(AppState& app)
	{
		json layers = json::array();
		int active = 0;
		for (int i = 0; i < (int)app.layers.size(); i++)
		{
			FractalLayer& L = *app.layers[i];
			if (L.pendingRemoval)
				continue;
			if (i == app.activeLayer)
				active = (int)layers.size();
			json layer;
			layer["name"] = L.name;
			layer["visible"] = L.visible;
			layer["opacity"] = L.opacity;
			layer["blend"] = blendModeNames[(int)L.blend];
			layer["linkedNavigation"] = L.linkedNavigation;
			layer["fractal"] = L.cf.toExport();
			layers.push_back(std::move(layer));
		}
		json j;
		j["format"] = "GPUtopia2 layer stack";
		j["version"] = 2;
		j["activeLayer"] = active;
		j["layers"] = std::move(layers);
		return j;
	}

	StackSnapshot fromJson(const json& j, const std::string& name)
	{
		StackSnapshot stack;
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
		for (const json& l : j.at("layers"))
		{
			LayerSnapshot layer;
			layer.key = newLayerId();
			layer.fractal = std::make_shared<const clFractalContainer>(l.at("fractal").get<clFractalContainer>());
			layer.name = l.value("name", name);
			layer.visible = l.value("visible", true);
			layer.opacity = std::clamp(l.value("opacity", 1.f), 0.f, 1.f);
			layer.blend = blendFromName(l.value("blend", std::string("Normal")));
			layer.linkedNavigation = l.value("linkedNavigation", true);
			stack.layers.push_back(std::move(layer));
		}
		if (stack.layers.empty())
			throw std::runtime_error("the file holds no layers");
		const int active = std::clamp(j.value("activeLayer", (int)stack.layers.size() - 1),
			0, (int)stack.layers.size() - 1);
		stack.activeKey = stack.layers[active].key;
		return stack;
	}

	void requestReplace(AppState& app, StackSnapshot stack)
	{
		app.stackRequest = { StackRequest::Kind::Replace, std::move(stack) };
	}

	void requestImport(AppState& app, StackSnapshot stack)
	{
		app.stackRequest = { StackRequest::Kind::Import, std::move(stack) };
	}

	void requestNew(AppState& app)
	{
		app.stackRequest = { StackRequest::Kind::New, {} };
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
			logErr(LogLevel::Trace) << "[FILE] replaced the stack with " << app.layers.size() << " layer(s)\n";
			break;
		case StackRequest::Kind::Import:
		{
			// Added on top, at the size of the stack they join.
			const clSize size = app.layers.empty() ? clSize(1280, 720) : app.layers[0]->cf.image.size;
			for (const LayerSnapshot& snapshot : request.stack.layers)
			{
				auto L = std::make_unique<FractalLayer>();
				L->historyKey = snapshot.key;
				L->cf = clFractal(*snapshot.fractal);
				L->cf.image.size = size;
				L->startFromDefaults = false;
				L->historyDirty = true; // the import is a step
				L->name = layers::uniqueLayerName(app, snapshot.name);
				L->visible = snapshot.visible;
				L->opacity = snapshot.opacity;
				L->blend = snapshot.blend;
				L->linkedNavigation = snapshot.linkedNavigation;
				app.layers.push_back(std::move(L));
			}
			app.activeLayer = (int)app.layers.size() - 1;
			app.compositeDirty = true;
			logErr(LogLevel::Trace) << "[FILE] imported " << request.stack.layers.size() << " layer(s)\n";
			break;
		}
		case StackRequest::Kind::New:
		{
			for (auto& lp : app.layers)
				scheduler::releaseLayer(app, *lp);
			app.layers.clear();
			// Its startup loads the default fragments, which records the step.
			auto L = std::make_unique<FractalLayer>();
			L->cf.image.size = clSize(1280, 720);
			app.layers.push_back(std::move(L));
			app.activeLayer = 0;
			app.compositeDirty = true;
			break;
		}
		}
	}
}
