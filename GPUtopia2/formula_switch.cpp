#include "formula_switch.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>

#include "app_state.h"
#include "cl_core.h"
#include "cl_handler.h"
#include "layer_manager.h"
#include "log.h"
#include "param_explorer.h"

std::string SwitchValidationResult::formattedErrors() const
{
	std::string out;
	for (size_t i = 0; i < errors.size(); ++i)
	{
		if (i > 0) out += "\n";
		out += errors[i];
	}
	return out;
}

namespace formulaSwitch
{
	namespace
	{
		constexpr int kMaxPreviewSide = 400;
		constexpr uint32_t kMaxEscapePreviewSamples = 13;
		constexpr uint32_t kMaxFlamePreviewSamples = 144;
		constexpr double kDefaultSwitchZoom = 0.75;

		const fragment::Prefixes kFormulaPrefixes{ "fPar_", "fVar_", "fFunc_" };

		bool fileExists(const std::string& path)
		{
			if (path.empty()) return false;
			std::ifstream f(path);
			return f.good();
		}

		std::string readTextFile(const std::string& path)
		{
			std::ifstream f(path);
			std::ostringstream ss;
			ss << f.rdbuf();
			return ss.str();
		}

		std::string switchedDocumentName(const AppState& sourceDoc, const std::string& targetFormulaName)
		{
			std::string base;
			if (sourceDoc.frameLayer)
				base = sourceDoc.frameLayer->cf.name;
			else if (sourceDoc.activeLayer >= 0 && sourceDoc.activeLayer < static_cast<int>(sourceDoc.layers.size()))
				base = sourceDoc.layers[sourceDoc.activeLayer]->cf.name;
			else if (!sourceDoc.layers.empty())
				base = sourceDoc.layers[0]->cf.name;

			const std::string suffix = targetFormulaName.empty() ? std::string("Switch") : targetFormulaName;
			if (base.empty() || base == "Untitled")
				return suffix;
			return base + " - " + suffix;
		}

		void cancelPreviewRender(SwitchModeState& sw)
		{
			sw.generation->fetch_add(1, std::memory_order_relaxed);
			sw.renderSnapshot.reset();
			sw.currentSamples = 0;
			sw.nextUpdateSample = 1;
			sw.hasRenderedState = false;
		}

		void uploadPreviewTexture(SwitchModeState& sw)
		{
			const int w = sw.imageHalfSize.x;
			const int h = sw.imageHalfSize.y;
			const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
			if (w <= 0 || h <= 0 || sw.imageHalf.size() != pixels)
				return;

			sw.uploadRgba8.resize(pixels * 4);
			uint8_t* dst = sw.uploadRgba8.data();
			for (size_t i = 0; i < pixels; ++i)
			{
				const color c = halfToColor(sw.imageHalf[i]);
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
			if (sw.previewTex == 0)
			{
				glGenTextures(1, &sw.previewTex);
				glBindTexture(GL_TEXTURE_2D, sw.previewTex);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			}
			else
			{
				glBindTexture(GL_TEXTURE_2D, sw.previewTex);
			}
#if defined(GL_UNPACK_ROW_LENGTH) && !defined(__EMSCRIPTEN__)
			glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
#endif
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			if (sw.previewTexW != w || sw.previewTexH != h)
			{
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, dst);
				sw.previewTexW = w;
				sw.previewTexH = h;
			}
			else
			{
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, dst);
			}
			glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
			glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
			sw.textureDirty = false;
		}

		std::string pickedParamLabel(const fragment::SwitchSpec& spec)
		{
			std::string names;
			for (const fragment::SwitchMapping& m : spec.mappings)
			{
				if (!m.usesPickedZ) continue;
				if (!names.empty()) names += ", ";
				names += m.targetParam;
			}
			return names.empty() ? std::string("z") : names;
		}

		Complex<double> initialPickedDefault(const clFractal& switchedBase, const fragment::SwitchSpec& spec)
		{
			for (const fragment::SwitchMapping& m : spec.mappings)
			{
				if (!m.usesPickedZ) continue;
				const auto it = switchedBase.params.fractalParameterMaps.complexParameters.find(m.targetParam);
				if (it != switchedBase.params.fractalParameterMaps.complexParameters.end())
					return it->second.first;
			}
			return Complex<double>(0.0, 0.0);
		}

		const FractalLayer* findSourceLayer(const AppState* sourceDoc, const uint64_t layerId)
		{
			if (!sourceDoc) return nullptr;
			for (const auto& lp : sourceDoc->layers)
				if (lp && lp->id == layerId && !lp->pendingRemoval)
					return lp.get();
			return nullptr;
		}

		int countLiveLayers(const AppState* doc)
		{
			if (!doc) return 0;
			int n = 0;
			for (const auto& lp : doc->layers)
				if (lp && !lp->pendingRemoval) ++n;
			return n;
		}
	}

	// =======================================================================
	// Pure validation & fractal construction helpers
	// =======================================================================

	std::string formulaDisplayName(const std::string& path)
	{
		if (path.empty()) return "unknown";
		const size_t slash = path.find_last_of("/\\");
		const std::string filename = (slash == std::string::npos) ? path : path.substr(slash + 1);
		const std::string stem = std::filesystem::path(filename).stem().string();
		return stem.empty() ? filename : stem;
	}

	std::string resolveSwitchFormulaPath(const std::string& currentFormulaPath, const std::string& targetSpec)
	{
		if (targetSpec.empty()) return {};
		if (fileExists(targetSpec))
			return targetSpec;

		namespace fs = std::filesystem;
		if (!currentFormulaPath.empty())
		{
			const fs::path sibling = fs::path(currentFormulaPath).parent_path() / targetSpec;
			if (fileExists(sibling.string()))
				return sibling.string();
		}

		const size_t slash = targetSpec.find_last_of("/\\");
		const std::string fileName = (slash == std::string::npos) ? targetSpec : targetSpec.substr(slash + 1);
		const fs::path inFormulas = fs::path("clFragments") / "fractalFormulas" / fileName;
		if (fileExists(inFormulas.string()))
			return inFormulas.string();

		return {};
	}

	SwitchValidationResult validateSwitchFromSources(
		const std::string& sourceFormulaName,
		const std::string& sourceCode,
		const std::string& targetFormulaName,
		const std::string& targetCode)
	{
		SwitchValidationResult res;
		res.sourceFormulaName = sourceFormulaName;
		res.targetFormulaName = targetFormulaName;

		const fragment::Result srcParsed = fragment::parse(sourceCode, fragment::Kind::Formula, kFormulaPrefixes);
		if (srcParsed.status != fragment::Ok)
		{
			res.errors.push_back("Current formula \"" + sourceFormulaName + "\" failed to parse: " + srcParsed.message);
			return res;
		}
		res.spec = srcParsed.switchSpec;
		res.sourceParameters = srcParsed.parameters;

		if (!res.spec.present)
		{
			res.errors.push_back("Formula \"" + sourceFormulaName + "\" does not have a __switch: section.");
			return res;
		}
		if (!res.spec.errors.empty())
		{
			for (const std::string& e : res.spec.errors)
				res.errors.push_back("In \"" + sourceFormulaName + "\" __switch: " + e);
			return res;
		}

		const fragment::Result dstParsed = fragment::parse(targetCode, fragment::Kind::Formula, kFormulaPrefixes);
		if (dstParsed.status != fragment::Ok)
		{
			res.errors.push_back("Switch formula \"" + targetFormulaName + "\" failed to parse: " + dstParsed.message);
			return res;
		}
		res.targetParameters = dstParsed.parameters;

		std::unordered_map<std::string, const fragment::Parameter*> srcMap;
		for (const fragment::Parameter& p : res.sourceParameters)
			srcMap[p.name] = &p;

		std::unordered_map<std::string, const fragment::Parameter*> dstMap;
		for (const fragment::Parameter& p : res.targetParameters)
			dstMap[p.name] = &p;

		for (const fragment::SwitchMapping& m : res.spec.mappings)
		{
			const auto dstIt = dstMap.find(m.targetParam);
			const fragment::Parameter* dstParam = (dstIt != dstMap.end()) ? dstIt->second : nullptr;

			if (!dstParam)
			{
				res.errors.push_back(
					"Switch formula \"" + targetFormulaName + "\" is missing parameter \"" + m.targetParam +
					"\" (mapped from \"" + sourceFormulaName + "\").");
			}

			if (m.usesPickedZ)
			{
				if (dstParam && dstParam->type != fragment::ParameterType::Complex)
				{
					res.errors.push_back(
						"Switch formula \"" + targetFormulaName + "\" expects \"" + m.targetParam +
						"\" as " + fragment::parameterTypeName(dstParam->type) +
						", but this formula (\"" + sourceFormulaName + "\") hands it as complex (z).");
				}
			}
			else
			{
				const auto srcIt = srcMap.find(m.sourceParam);
				const fragment::Parameter* srcParam = (srcIt != srcMap.end()) ? srcIt->second : nullptr;
				if (!srcParam)
				{
					res.errors.push_back(
						"This formula (\"" + sourceFormulaName + "\") is missing parameter \"@" + m.sourceParam +
						"\" required for switch parameter \"" + m.targetParam + "\" of \"" + targetFormulaName + "\".");
				}
				else if (dstParam && srcParam->type != dstParam->type)
				{
					res.errors.push_back(
						"Switch formula \"" + targetFormulaName + "\" expects \"" + m.targetParam +
						"\" as " + fragment::parameterTypeName(dstParam->type) +
						", but this formula (\"" + sourceFormulaName + "\") hands it as " +
						fragment::parameterTypeName(srcParam->type) + ".");
				}
			}
		}

		res.ok = res.errors.empty();
		return res;
	}

	SwitchValidationResult validateSwitch(const clFractal& src)
	{
		SwitchValidationResult res;
		res.sourceFormulaName = src.fractalCLFragmentEntry.empty()
			? formulaDisplayName(src.fractalCLFragmentFile)
			: src.fractalCLFragmentEntry;

		if (!fileExists(src.fractalCLFragmentFile))
		{
			res.errors.push_back("Current formula file \"" + src.fractalCLFragmentFile + "\" could not be read.");
			return res;
		}
		const std::string srcCode = readTextFile(src.fractalCLFragmentFile);
		const fragment::Result srcParsed = fragment::parse(
			srcCode, fragment::Kind::Formula, kFormulaPrefixes, src.fractalCLFragmentEntry);
		if (srcParsed.status != fragment::Ok)
		{
			res.errors.push_back("Current formula \"" + res.sourceFormulaName + "\" failed to parse: " + srcParsed.message);
			return res;
		}
		res.spec = srcParsed.switchSpec;
		res.sourceParameters = srcParsed.parameters;

		if (!res.spec.present)
		{
			res.errors.push_back("Formula \"" + res.sourceFormulaName + "\" does not have a __switch: section.");
			return res;
		}
		if (!res.spec.errors.empty())
		{
			for (const std::string& e : res.spec.errors)
				res.errors.push_back("In \"" + res.sourceFormulaName + "\" __switch: " + e);
			return res;
		}

		const std::string resolvedTarget = resolveSwitchFormulaPath(src.fractalCLFragmentFile, res.spec.targetFormula);
		if (resolvedTarget.empty())
		{
			res.targetFormulaName = formulaDisplayName(res.spec.targetFormula);
			res.errors.push_back("Switch formula \"" + res.spec.targetFormula + "\" could not be found.");
			return res;
		}

		const std::string targetName = formulaDisplayName(resolvedTarget);
		const std::string dstCode = readTextFile(resolvedTarget);
		std::string effectiveSrcCode = srcCode;
		if (!src.fractalCLFragmentEntry.empty())
		{
			const fragment::FileIndex idx = fragment::indexFile(srcCode);
			for (const fragment::FileEntry& entry : idx.entries)
			{
				if (entry.name == src.fractalCLFragmentEntry)
				{
					effectiveSrcCode = entry.body;
					break;
				}
			}
		}
		res = validateSwitchFromSources(res.sourceFormulaName, effectiveSrcCode, targetName, dstCode);
		res.targetFormulaPath = resolvedTarget;
		return res;
	}

	void resetViewLocation(clFractalImage& img)
	{
		img.center = Complex<double>(0.0, 0.0);
		img.zoom = kDefaultSwitchZoom;
		img.angle = 0.0f;
		img.updateComplexSubplane();
	}

	bool applySwitchParameters(clFractal& dst, const clFractal& src,
		const fragment::SwitchSpec& spec, const Complex<double>* pickedZ)
	{
		const parameterMaps& srcParams = src.params.fractalParameterMaps;
		parameterMaps& dstParams = dst.params.fractalParameterMaps;
		bool allApplied = true;

		for (const fragment::SwitchMapping& m : spec.mappings)
		{
			if (m.usesPickedZ)
			{
				if (pickedZ)
				{
					auto it = dstParams.complexParameters.find(m.targetParam);
					if (it != dstParams.complexParameters.end())
						it->second.first = *pickedZ;
					else
						allApplied = false;
				}
				continue;
			}

			bool matched = false;
			if (auto sIt = srcParams.integerParameters.find(m.sourceParam); sIt != srcParams.integerParameters.end())
			{
				if (auto dIt = dstParams.integerParameters.find(m.targetParam); dIt != dstParams.integerParameters.end())
				{
					dIt->second.first = sIt->second.first;
					matched = true;
				}
			}
			else if (auto sIt = srcParams.boolParameters.find(m.sourceParam); sIt != srcParams.boolParameters.end())
			{
				if (auto dIt = dstParams.boolParameters.find(m.targetParam); dIt != dstParams.boolParameters.end())
				{
					dIt->second.first = sIt->second.first;
					matched = true;
				}
			}
			else if (auto sIt = srcParams.realParameters.find(m.sourceParam); sIt != srcParams.realParameters.end())
			{
				if (auto dIt = dstParams.realParameters.find(m.targetParam); dIt != dstParams.realParameters.end())
				{
					dIt->second.first = sIt->second.first;
					matched = true;
				}
			}
			else if (auto sIt = srcParams.complexParameters.find(m.sourceParam); sIt != srcParams.complexParameters.end())
			{
				if (auto dIt = dstParams.complexParameters.find(m.targetParam); dIt != dstParams.complexParameters.end())
				{
					dIt->second.first = sIt->second.first;
					matched = true;
				}
			}
			else if (auto sIt = srcParams.colorParameters.find(m.sourceParam); sIt != srcParams.colorParameters.end())
			{
				if (auto dIt = dstParams.colorParameters.find(m.targetParam); dIt != dstParams.colorParameters.end())
				{
					dIt->second.first = sIt->second.first;
					matched = true;
				}
			}
			else if (auto sIt = srcParams.enumParameters.find(m.sourceParam); sIt != srcParams.enumParameters.end())
			{
				if (auto dIt = dstParams.enumParameters.find(m.targetParam); dIt != dstParams.enumParameters.end())
				{
					const int maxVal = std::max(0, static_cast<int>(dIt->second.first.labels.size()) - 1);
					dIt->second.first.value = std::clamp(sIt->second.first.value, 0, maxVal);
					matched = true;
				}
			}
			else if (auto sIt = srcParams.funcParameters.find(m.sourceParam); sIt != srcParams.funcParameters.end())
			{
				if (auto dIt = dstParams.funcParameters.find(m.targetParam); dIt != dstParams.funcParameters.end())
				{
					dIt->second.value = fragment::sanitizeBuiltinFunction(sIt->second.value);
					matched = true;
				}
			}

			if (!matched)
				allApplied = false;
		}
		return allApplied;
	}

	void applyPickedCoordinate(clFractal& dst, const fragment::SwitchSpec& spec, const Complex<double>& pickedZ)
	{
		parameterMaps& dstParams = dst.params.fractalParameterMaps;
		for (const fragment::SwitchMapping& m : spec.mappings)
		{
			if (!m.usesPickedZ) continue;
			auto it = dstParams.complexParameters.find(m.targetParam);
			if (it != dstParams.complexParameters.end())
				it->second.first = pickedZ;
		}
	}

	bool buildSwitchedFractal(const clFractal& src, const SwitchValidationResult& validated,
		const Complex<double>* pickedZ, clFractal& outDst)
	{
		if (!validated.ok || validated.targetFormulaPath.empty())
			return false;

		outDst = src;
		outDst.fractalCLFragmentFile = validated.targetFormulaPath;
		outDst.fractalCLFragmentEntry.clear();
		resetViewLocation(outDst.image);
		outDst.image.resetStatus();
		outDst.timings.clear();

		// NEW_FILES resets only the changed formula's parameters to the target's
		// defaults while keeping inside/outside coloring and mapping parameters.
		if (!outDst.makeCLCode(NEW_FILES))
			return false;

		applySwitchParameters(outDst, src, validated.spec, pickedZ);
		return true;
	}

	StackSnapshot buildSwitchedStack(const AppState& sourceDoc,
		const SwitchValidationResult& activeValidation,
		const Complex<double>* pickedZ, const SwitchScope scope)
	{
		StackSnapshot stack;
		stack.fractalName = switchedDocumentName(sourceDoc, activeValidation.targetFormulaName);
		stack.blueNoiseDither = sourceDoc.blueNoiseDither;

		const FractalLayer* activeLayerPtr = sourceDoc.frameLayer;
		if (!activeLayerPtr && sourceDoc.activeLayer >= 0 &&
			sourceDoc.activeLayer < static_cast<int>(sourceDoc.layers.size()))
		{
			activeLayerPtr = sourceDoc.layers[sourceDoc.activeLayer].get();
		}
		if (!activeLayerPtr && !sourceDoc.layers.empty())
			activeLayerPtr = sourceDoc.layers[0].get();
		if (!activeLayerPtr)
			return stack;

		if (scope == SwitchScope::ActiveLayerOnly)
		{
			clFractal switched;
			if (!buildSwitchedFractal(activeLayerPtr->cf, activeValidation, pickedZ, switched))
				return stack;
			switched.name = stack.fractalName;

			LayerSnapshot ls;
			ls.key = newLayerId();
			ls.fractal = std::make_shared<const clFractalContainer>(switched.toExport());
			ls.name = activeLayerPtr->name;
			ls.visible = true;
			ls.opacity = 1.0f;
			ls.blend = BlendMode::Normal;
			ls.linkedNavigation = true;
			ls.groupId = 0;
			ls.isMask = false;
			stack.activeKey = ls.key;
			stack.layers.push_back(std::move(ls));
			return stack;
		}

		// FullStack: clone all live layers and groups, switching the active layer
		// and any other layer that defines a valid __switch: section, and resetting
		// every layer's view location so the switched stack stays aligned.
		const std::vector<layers::TopLevelItem> topLevel = layers::buildTopLevel(sourceDoc);
		auto makeLayerSnap = [&](const FractalLayer& srcLayer, const uint64_t newGroupId) -> LayerSnapshot {
			clFractal dstCf;
			if (&srcLayer == activeLayerPtr)
			{
				buildSwitchedFractal(srcLayer.cf, activeValidation, pickedZ, dstCf);
			}
			else
			{
				const SwitchValidationResult otherVal = validateSwitch(srcLayer.cf);
				if (otherVal.ok)
				{
					buildSwitchedFractal(srcLayer.cf, otherVal,
						otherVal.spec.needsCoordinatePick() ? pickedZ : nullptr, dstCf);
				}
				else
				{
					dstCf = srcLayer.cf;
					resetViewLocation(dstCf.image);
					dstCf.image.resetStatus();
					dstCf.timings.clear();
				}
			}
			dstCf.name = stack.fractalName;

			LayerSnapshot ls;
			ls.key = newLayerId();
			ls.fractal = std::make_shared<const clFractalContainer>(dstCf.toExport());
			ls.name = srcLayer.name;
			ls.visible = srcLayer.visible;
			ls.opacity = srcLayer.opacity;
			ls.blend = srcLayer.blend;
			ls.linkedNavigation = srcLayer.linkedNavigation;
			ls.groupId = newGroupId;
			ls.isMask = srcLayer.isMask;
			if (&srcLayer == activeLayerPtr)
				stack.activeKey = ls.key;
			return ls;
		};

		for (const layers::TopLevelItem& item : topLevel)
		{
			if (!item.isGroup)
			{
				const FractalLayer& L = *sourceDoc.layers[item.layerIndex];
				if (L.pendingRemoval) continue;
				stack.layers.push_back(makeLayerSnap(L, 0));
			}
			else
			{
				const LayerGroup& G = sourceDoc.groups[item.groupIndex];
				if (G.pendingRemoval) continue;
				GroupSnapshot gs;
				gs.id = newLayerId();
				gs.name = G.name;
				gs.visible = G.visible;
				gs.opacity = G.opacity;
				gs.blend = G.blend;
				gs.expanded = G.expanded;
				gs.insertPos = static_cast<int>(stack.layers.size());
				for (const int childIdx : item.childLayers)
				{
					const FractalLayer& L = *sourceDoc.layers[childIdx];
					if (L.pendingRemoval) continue;
					stack.layers.push_back(makeLayerSnap(L, gs.id));
				}
				stack.groups.push_back(std::move(gs));
			}
		}

		if (stack.activeKey == 0 && !stack.layers.empty())
			stack.activeKey = stack.layers.back().key;
		return stack;
	}

	// =======================================================================
	// Interactive Switch Mode UI & GPU lifecycle
	// =======================================================================

	bool activate(SwitchModeState& sw, AppState& sourceDoc, const SwitchScope scope,
		StackSnapshot& outImmediateStack, bool& outOpenImmediate)
	{
		outOpenImmediate = false;
		if (!sourceDoc.frameLayer)
			return false;

		const FractalLayer& L = *sourceDoc.frameLayer;
		SwitchValidationResult validation = validateSwitch(L.cf);
		if (!validation.ok)
		{
			sw.errorTitle = "Switch Formula Error";
			sw.errorMessage = validation.formattedErrors();
			sw.errorPopupOpen = true;
			logErr(LogLevel::Warn) << "[SWITCH] Validation failed for " << validation.sourceFormulaName
				<< ":\n" << sw.errorMessage << "\n";
			return false;
		}

		if (!validation.spec.needsCoordinatePick())
		{
			outImmediateStack = buildSwitchedStack(sourceDoc, validation, nullptr, scope);
			outOpenImmediate = !outImmediateStack.layers.empty();
			if (sw.active)
				cancel(sw, sourceDoc.gpu);
			return outOpenImmediate;
		}

		// Close parameter explorer on the source document so the two preview modes
		// don't compete for screen space or GPU priority.
		if (sourceDoc.paramExplorer.open)
			paramExplorer::close(sourceDoc);

		clFractal baseCf;
		if (!buildSwitchedFractal(L.cf, validation, nullptr, baseCf))
		{
			sw.errorTitle = "Switch Formula Error";
			sw.errorMessage = "Could not build OpenCL code for switch formula \"" + validation.targetFormulaName + "\".";
			sw.errorPopupOpen = true;
			logErr(LogLevel::Warn) << "[SWITCH] " << sw.errorMessage << "\n";
			return false;
		}

		if (sw.previewLayerId == 0)
			sw.previewLayerId = newLayerId();

		cancelPreviewRender(sw);
		sw.active = true;
		sw.sourceDocId = sourceDoc.documentId;
		sw.sourceLayerId = L.id;
		sw.scope = scope;
		sw.validation = std::move(validation);
		sw.previewBaseCf = std::move(baseCf);
		sw.previewBaseCf.calcPurpose = 2;
		sw.initialDefaultZ = initialPickedDefault(sw.previewBaseCf, sw.validation.spec);
		sw.hoveredZ = sw.initialDefaultZ;
		sw.hasHoveredZ = false;
		sw.mouseOverSourceViewport = false;
		sw.focusPreview = true;
		sw.desiredPreviewSize = paramExplorer::computePreviewSize(L.cf.image.size, 360.f, 250.f, kMaxPreviewSide);
		sw.imageHalf.clear();
		sw.textureDirty = false;
		sw.renderedSourceCompileSeq = 0;
		sw.renderedSourceGeneration = 0;

		return true;
	}

	void cancel(SwitchModeState& sw, GpuWorker& gpu)
	{
		sw.active = false;
		sw.sourceDocId = 0;
		sw.sourceLayerId = 0;
		sw.hasHoveredZ = false;
		sw.mouseOverSourceViewport = false;
		sw.focusPreview = false;
		sw.imageHalf.clear();
		sw.textureDirty = false;
		cancelPreviewRender(sw);

		if (!sw.hasReleasedGpu && sw.previewLayerId != 0)
		{
			GpuJob job;
			job.kind = GpuJob::Kind::Release;
			job.layer = sw.previewLayerId;
			gpu.submit(std::move(job));
			sw.hasReleasedGpu = true;
			sw.imgKernelRequested = false;
			sw.imgKernelReady = false;
			sw.fractalKernelReady = false;
			sw.compiledCode.clear();
		}
	}

	bool applyGpuResult(SwitchModeState& sw, GpuWorker& gpu, GpuResult& r)
	{
		if (sw.previewLayerId == 0 || r.layer != sw.previewLayerId)
			return false;

		if (r.kind == GpuJob::Kind::Release)
			return true;

		if (sw.jobsInFlight > 0)
			sw.jobsInFlight--;

		switch (r.kind)
		{
		case GpuJob::Kind::CompileImg:
			sw.imgBuild = std::move(r.build);
			sw.imgKernelReady = sw.imgBuild.ok();
			return true;
		case GpuJob::Kind::CompileFractal:
			if (sw.compilesInFlight > 0)
				sw.compilesInFlight--;
			if (r.compileSeq != sw.compileSeq)
				return true;
			sw.fractalBuild = std::move(r.build);
			sw.fractalKernelReady = sw.fractalBuild.ok();
			return true;
		case GpuJob::Kind::Render:
		case GpuJob::Kind::Tonemap:
		{
			if (r.cancelled || !sw.active ||
				r.generation != sw.generation->load(std::memory_order_relaxed))
			{
				gpu.recycleImage(std::move(r.image));
				return true;
			}
			const clSize snapSize = sw.renderSnapshot ? sw.renderSnapshot->image.size : sw.renderedSize;
			const size_t expectedPixels = static_cast<size_t>(std::max(0, snapSize.x)) *
				static_cast<size_t>(std::max(0, snapSize.y));
			if (r.image.size() != expectedPixels || expectedPixels == 0)
			{
				gpu.recycleImage(std::move(r.image));
				return true;
			}
			sw.currentSamples = r.samplesDone;
			while (sw.nextUpdateSample <= sw.currentSamples)
				sw.nextUpdateSample *= 2;
			if (sw.nextUpdateSample > sw.targetSamples)
				sw.nextUpdateSample = sw.targetSamples;

			std::vector<HalfColor> old = std::move(sw.imageHalf);
			sw.imageHalf = std::move(r.image);
			sw.imageHalfSize = snapSize;
			sw.textureDirty = true;
			if (!old.empty())
				gpu.recycleImage(std::move(old));
			return true;
		}
		case GpuJob::Kind::Release:
			return true;
		}
		return true;
	}

	void stepPreview(SwitchModeState& sw, AppState* sourceDoc, GpuWorker& gpu)
	{
		if (!sw.active)
			return;

		const FractalLayer* L = findSourceLayer(sourceDoc, sw.sourceLayerId);
		if (!L || L->cf.fractalCLFragmentFile.empty())
		{
			cancel(sw, gpu);
			return;
		}

		// If the user switched the source layer to a different formula, cancel Switch Mode.
		if (formulaDisplayName(L->cf.fractalCLFragmentFile) != sw.validation.sourceFormulaName)
		{
			cancel(sw, gpu);
			return;
		}

		if (sw.previewLayerId == 0)
			sw.previewLayerId = newLayerId();

		// Ensure imgKernel is compiled on previewLayerId.
		if (!sw.imgKernelRequested)
		{
			sw.imgKernelRequested = true;
			sw.imgKernelReady = false;
			sw.imgBuild = {};
			sw.jobsInFlight++;
			sw.hasReleasedGpu = false;
			GpuJob job;
			job.kind = GpuJob::Kind::CompileImg;
			job.layer = sw.previewLayerId;
			gpu.submit(std::move(job));
		}

		const uint64_t srcGen = L->generation ? L->generation->load(std::memory_order_relaxed) : 0;
		const bool sourceChanged =
			!sw.hasRenderedState ||
			sw.renderedSourceCompileSeq != L->compileSeq ||
			sw.renderedSourceGeneration != srcGen ||
			sw.renderedFrs != L->cf.frs;

		if (sourceChanged)
		{
			clFractal refreshed;
			if (buildSwitchedFractal(L->cf, sw.validation, nullptr, refreshed))
			{
				sw.previewBaseCf = std::move(refreshed);
				sw.previewBaseCf.calcPurpose = 2;
			}
		}

		// Recompile preview fractal kernel if code or precision changed (including first compile).
		const bool needCompile =
			(!sw.fractalKernelReady && sw.compilesInFlight == 0 && sw.fractalBuild.ok()) ||
			(sw.previewBaseCf.fullCLcode != sw.compiledCode) ||
			(sw.previewBaseCf.useDouble != sw.compiledUseDouble);

		if (needCompile && !sw.previewBaseCf.fullCLcode.empty())
		{
			cancelPreviewRender(sw);
			sw.compiledCode = sw.previewBaseCf.fullCLcode;
			sw.compiledUseDouble = sw.previewBaseCf.useDouble;
			sw.compileSeq++;
			sw.compilesInFlight++;
			sw.jobsInFlight++;
			sw.fractalKernelReady = false;
			sw.fractalBuild = {};
			sw.hasReleasedGpu = false;

			// Compile with initialDefaultZ (or current hoveredZ) so complex specializations are sensible.
			clFractal compileCf = sw.previewBaseCf;
			const Complex<double> z = sw.hasHoveredZ ? sw.hoveredZ : sw.initialDefaultZ;
			applyPickedCoordinate(compileCf, sw.validation.spec, z);

			GpuJob job;
			job.kind = GpuJob::Kind::CompileFractal;
			job.layer = sw.previewLayerId;
			job.compileSeq = sw.compileSeq;
			job.code = compileCf.fullCLcode;
			job.specFlags = buildSpecializationFlags(compileCf);
			job.useDouble = compileCf.useDouble;
			gpu.submit(std::move(job));
			return;
		}

		if (!sw.fractalKernelReady || !sw.imgKernelReady || sw.hasError())
			return;

		const Complex<double> desiredZ = sw.hasHoveredZ ? sw.hoveredZ : sw.initialDefaultZ;
		const clSize wantSize = sw.desiredPreviewSize;

		const bool stateChanged =
			sourceChanged ||
			sw.renderedSize != wantSize ||
			sw.renderedZ.x != desiredZ.x ||
			sw.renderedZ.y != desiredZ.y;

		if (stateChanged)
		{
			cancelPreviewRender(sw);
			sw.renderedSourceCompileSeq = L->compileSeq;
			sw.renderedSourceGeneration = srcGen;
			sw.renderedFrs = L->cf.frs;
			sw.renderedSize = wantSize;
			sw.renderedZ = desiredZ;
			sw.hasRenderedState = true;
		}

		if (sw.jobsInFlight > 0)
			return;

		if (sw.currentSamples == 0 || !sw.renderSnapshot)
		{
			clFractal previewCf = sw.previewBaseCf;
			previewCf.image.size = wantSize;
			previewCf.image.updateComplexSubplane();
			const uint32_t maxSamples = (previewCf.mode >= 1) ? kMaxFlamePreviewSamples : kMaxEscapePreviewSamples;
			const uint32_t mainTarget = std::max<uint32_t>(1u, previewCf.image.target_sample_count);
			previewCf.image.resetStatus();
			previewCf.image.target_sample_count = std::min(mainTarget, maxSamples);
			applyPickedCoordinate(previewCf, sw.validation.spec, desiredZ);

			sw.targetSamples = previewCf.image.target_sample_count;
			sw.currentSamples = 0;
			sw.nextUpdateSample = 1;
			sw.renderSnapshot = std::make_shared<const clFractal>(std::move(previewCf));
		}

		if (sw.currentSamples >= sw.targetSamples)
			return;

		GpuJob job;
		job.kind = GpuJob::Kind::Render;
		job.layer = sw.previewLayerId;
		job.token = sw.generation;
		job.generation = sw.generation->load(std::memory_order_relaxed);
		job.fractal = sw.renderSnapshot;
		job.sampleStart = sw.currentSamples;
		if (sw.currentSamples == 0)
		{
			job.sampleEnd = std::min(sw.nextUpdateSample, sw.targetSamples);
		}
		else
		{
			job.sampleEnd = sw.targetSamples;
			job.nextPreviewSample = std::min(sw.nextUpdateSample, sw.targetSamples);
			job.minPreviewSeconds = 0.03;
		}
		job.samplesPerRun = sw.renderSnapshot->samples_per_kernel_run;
		job.maxSeconds = 0.25;
		job.frs = sw.renderSnapshot->frs;
		sw.jobsInFlight++;
		sw.hasReleasedGpu = false;
		gpu.submitPriority(std::move(job));
	}

	bool isPreviewRendering(const SwitchModeState& sw)
	{
		if (!sw.active)
			return false;
		if (sw.jobsInFlight > 0 || sw.compiling())
			return true;
		return sw.hasRenderedState && sw.currentSamples < sw.targetSamples;
	}

	void drawSourceViewportOverlay(const SwitchModeState& sw, const ImVec2& imgOrigin, const ImVec2& imgSize)
	{
		if (!sw.active)
			return;

		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 imgMax(imgOrigin.x + imgSize.x, imgOrigin.y + imgSize.y);
		dl->PushClipRect(imgOrigin, imgMax, true);

		// Crosshair at hovered screen position over the main view.
		if (sw.mouseOverSourceViewport && sw.hasHoveredZ)
		{
			const float hx = std::floor(sw.hoveredScreenPos.x) + 0.5f;
			const float hy = std::floor(sw.hoveredScreenPos.y) + 0.5f;
			dl->AddLine(ImVec2(hx, imgOrigin.y), ImVec2(hx, imgMax.y), IM_COL32(105, 220, 255, 110), 1.f);
			dl->AddLine(ImVec2(imgOrigin.x, hy), ImVec2(imgMax.x, hy), IM_COL32(105, 220, 255, 110), 1.f);
			dl->AddCircle(ImVec2(hx, hy), 6.5f, IM_COL32(105, 220, 255, 245), 20, 1.8f);
			dl->AddCircleFilled(ImVec2(hx, hy), 2.2f, IM_COL32(255, 210, 80, 255));
		}

		// Translucent status pill in the top-left corner of the visible viewport.
		const Complex<double> shownZ = sw.hasHoveredZ ? sw.hoveredZ : sw.initialDefaultZ;
		const std::string zStr = paramExplorer::formatParamValue(shownZ, ParamKind::Complex, 1e-4);
		const std::string paramLabel = pickedParamLabel(sw.validation.spec);
		char statusBuf[256];
		std::snprintf(statusBuf, sizeof(statusBuf),
			"Switch -> %s | %s = %s | Click: open window | Esc: cancel",
			sw.validation.targetFormulaName.c_str(), paramLabel.c_str(), zStr.c_str());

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
		dl->PopClipRect();
	}

	bool drawPreviewWindow(SwitchModeState& sw, const AppState* sourceDoc, GpuWorker& gpu)
	{
		if (!sw.active)
			return false;

		const FractalLayer* L = findSourceLayer(sourceDoc, sw.sourceLayerId);
		if (!L)
		{
			cancel(sw, gpu);
			return false;
		}

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::SetNextWindowSize(ImVec2(400.f, 320.f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 520.f, vp->WorkPos.y + 90.f), ImGuiCond_FirstUseEver);
		if (sw.focusPreview)
		{
			ImGui::SetNextWindowFocus();
			sw.focusPreview = false;
		}

		const std::string title = "Switch Preview: " + sw.validation.targetFormulaName + "###Switch Preview";
		bool keepOpen = true;
		bool focused = false;
		if (ImGui::Begin(title.c_str(), &keepOpen))
		{
			const Complex<double> shownZ = sw.hasHoveredZ ? sw.hoveredZ : sw.initialDefaultZ;
			const std::string paramLabel = pickedParamLabel(sw.validation.spec);
			const std::string valStr = paramExplorer::formatParamValue(shownZ, ParamKind::Complex, 1e-4);

			ImGui::Text("%s = %s", paramLabel.c_str(), valStr.c_str());
			ImGui::SameLine();
			if (sw.compiling())
				ImGui::TextDisabled("(compiling...)");
			else if (sw.hasError())
				ImGui::TextColored(ImVec4(1.f, 0.45f, 0.45f, 1.f), "(kernel error)");
			else if (sw.currentSamples > 0)
				ImGui::TextDisabled("(%u/%u)", sw.currentSamples, sw.targetSamples);
			else
				ImGui::TextDisabled("(rendering...)");

			if (countLiveLayers(sourceDoc) > 1)
			{
				bool fullStack = (sw.scope == SwitchScope::FullStack);
				if (ImGui::Checkbox("Clone full layer stack", &fullStack))
					sw.scope = fullStack ? SwitchScope::FullStack : SwitchScope::ActiveLayerOnly;
				ImGui::SameLine();
			}
			ImGui::Checkbox("Keep open after click", &sw.keepOpenAfterClick);

			const float footerH = ImGui::GetTextLineHeightWithSpacing() + 4.f;
			const ImVec2 avail = ImGui::GetContentRegionAvail();
			const float imgAvailH = std::max(32.f, avail.y - footerH);
			if (avail.x >= 32.f && imgAvailH >= 32.f)
			{
				sw.desiredPreviewSize = paramExplorer::computePreviewSize(
					L->cf.image.size, avail.x, imgAvailH, kMaxPreviewSide);

				if (sw.textureDirty)
					uploadPreviewTexture(sw);

				if (sw.hasError())
				{
					ImGui::TextColored(ImVec4(1.f, 0.45f, 0.45f, 1.f),
						"Could not compile switch formula '%s'.",
						sw.validation.targetFormulaName.c_str());
					if (!sw.fractalBuild.buildLog.empty())
						ImGui::TextWrapped("%s", sw.fractalBuild.buildLog.c_str());
				}
				else if (sw.previewTex != 0 && sw.previewTexW > 0 && sw.previewTexH > 0)
				{
					const double aspect = static_cast<double>(std::max(1, L->cf.image.size.x)) /
						static_cast<double>(std::max(1, L->cf.image.size.y));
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
					ImGui::Image((ImTextureID)(intptr_t)sw.previewTex, ImVec2(drawW, drawH));
					ImGui::SetCursorPosY(cur.y + imgAvailH + 2.f);
				}
				else
				{
					ImGui::Dummy(ImVec2(avail.x, imgAvailH));
				}
			}
			ImGui::TextDisabled("Hover main view to preview | Click main view to open | Esc to cancel");
			focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		}
		ImGui::End();

		if (!keepOpen)
			cancel(sw, gpu);
		return focused;
	}

	void drawErrorPopup(SwitchModeState& sw)
	{
		constexpr const char* kPopupId = "Switch Formula Error###SwitchErrorModal";
		if (sw.errorPopupOpen && !ImGui::IsPopupOpen(kPopupId))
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
			ImGui::PushTextWrapPos(ImGui::GetFontSize() * 38.0f);
			ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "Cannot activate Switch Mode:");
			ImGui::Spacing();
			ImGui::TextUnformatted(sw.errorMessage.c_str());
			ImGui::PopTextWrapPos();
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();

			if (ImGui::Button("OK", ImVec2(100.0f, 0.0f)) ||
				!open ||
				ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
				ImGui::IsKeyPressed(ImGuiKey_Enter, false))
			{
				sw.errorPopupOpen = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::SetItemDefaultFocus();
			ImGui::EndPopup();
		}
	}
}
