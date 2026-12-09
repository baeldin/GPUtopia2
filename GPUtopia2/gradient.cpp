#include "gradient.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace
{
	inline int clampLocation(int loc, int length)
	{
		return std::clamp(loc, 0, std::max(0, length - 1));
	}

	inline color clampColor(const color& c)
	{
		return color(
			std::clamp(c.r, 0.f, 1.f),
			std::clamp(c.g, 0.f, 1.f),
			std::clamp(c.b, 0.f, 1.f),
			std::clamp(c.a, 0.f, 1.f));
	}

	inline int floorDiv(int a, int b)
	{
		return (a >= 0) ? (a / b) : -((-a + b - 1) / b);
	}

	void sanitizeGroups(Gradient& g)
	{
		g.nodeGroups.resize(g.nodeCount, 0);
		for (int& gid : g.nodeGroups)
		{
			if (gid < 0)
				gid = 0;
		}

		// Deduplicate and drop non-positive group IDs.
		std::vector<GradientNodeGroup> validGroups;
		validGroups.reserve(g.groups.size());
		for (const auto& grp : g.groups)
		{
			if (grp.id <= 0)
				continue;
			const bool dup = std::any_of(validGroups.begin(), validGroups.end(),
				[&](const GradientNodeGroup& existing) { return existing.id == grp.id; });
			if (!dup)
			{
				GradientNodeGroup copy = grp;
				if (copy.name.empty())
					copy.name = "Group " + std::to_string(copy.id);
				validGroups.push_back(std::move(copy));
			}
		}

		// Ensure every positive node group ID has a corresponding group entry.
		for (int gid : g.nodeGroups)
		{
			if (gid <= 0)
				continue;
			const bool exists = std::any_of(validGroups.begin(), validGroups.end(),
				[&](const GradientNodeGroup& grp) { return grp.id == gid; });
			if (!exists)
				validGroups.push_back(GradientNodeGroup{ gid, "Group " + std::to_string(gid) });
		}

		// Prune groups that have no member nodes.
		validGroups.erase(
			std::remove_if(validGroups.begin(), validGroups.end(), [&](const GradientNodeGroup& grp) {
				return std::none_of(g.nodeGroups.begin(), g.nodeGroups.end(),
					[&](int gid) { return gid == grp.id; });
			}),
			validGroups.end());

		g.groups = std::move(validGroups);
	}

	void syncIdentityIndices(Gradient& g)
	{
		g.nodeCount = static_cast<int>(g.nodeLocations.size());
		g.nodeIndex.resize(g.nodeCount);
		g.fillOrder.resize(g.nodeCount);
		g.nodeGroups.resize(g.nodeCount, 0);
		for (int i = 0; i < g.nodeCount; ++i)
		{
			g.nodeIndex[i] = i;
			g.fillOrder[i] = i;
		}
		g.nodeLocationsOld = g.nodeLocations;
		if (g.nodeCount == 0)
			g.nodeHighlight = -1;
		else
			g.nodeHighlight = std::clamp(g.nodeHighlight, 0, g.nodeCount - 1);
	}

	void sortNodesByLocation(Gradient& g, std::vector<int>* remapOut = nullptr)
	{
		const size_t n = std::min(g.nodeColors.size(), g.nodeLocations.size());
		g.nodeColors.resize(n);
		g.nodeLocations.resize(n);
		g.nodeGroups.resize(n, 0);
		std::vector<size_t> perm(n);
		std::iota(perm.begin(), perm.end(), 0);
		std::stable_sort(perm.begin(), perm.end(), [&](size_t a, size_t b) {
			return g.nodeLocations[a] < g.nodeLocations[b];
		});
		std::vector<int> sortedLocs(n);
		std::vector<color> sortedCols(n);
		std::vector<int> sortedGroups(n);
		std::vector<int> oldToNew(n);
		for (size_t i = 0; i < n; ++i)
		{
			sortedLocs[i] = clampLocation(g.nodeLocations[perm[i]], g.length);
			sortedCols[i] = clampColor(g.nodeColors[perm[i]]);
			sortedGroups[i] = g.nodeGroups[perm[i]];
			oldToNew[perm[i]] = static_cast<int>(i);
		}
		if (g.nodeHighlight >= 0 && g.nodeHighlight < static_cast<int>(n))
			g.nodeHighlight = oldToNew[g.nodeHighlight];
		g.nodeLocations = std::move(sortedLocs);
		g.nodeColors = std::move(sortedCols);
		g.nodeGroups = std::move(sortedGroups);
		syncIdentityIndices(g);
		sanitizeGroups(g);
		if (remapOut)
			*remapOut = std::move(oldToNew);
	}

	void fillIdentityRemap(std::vector<int>* remapOut, int count)
	{
		if (!remapOut)
			return;
		remapOut->resize(static_cast<size_t>(std::max(0, count)));
		std::iota(remapOut->begin(), remapOut->end(), 0);
	}
}

bool pixelInImage(const int x, const int y, const int sizeX, const int sizeY)
{
	return (x >= 0 && x < sizeX && y >= 0 && y < sizeY);
}

int Gradient::getIndex(const std::vector<int>& v, const int K) const
{
	auto it = std::find(v.begin(), v.end(), K);
	return static_cast<int>(it - v.begin());
}

Gradient::Gradient(int length_, std::vector<color> colors_, std::vector<int> locations_)
{
	length = std::max(1, length_);
	const size_t n = std::min(colors_.size(), locations_.size());
	nodeColors.assign(colors_.begin(), colors_.begin() + n);
	nodeLocations.assign(locations_.begin(), locations_.begin() + n);
	sortNodesByLocation(*this);
	fill();
}

float Gradient::normalizeShift(float s)
{
	if (!std::isfinite(s))
		return 0.f;
	if (s >= 0.f && s <= 1.f)
		return (s == 0.f) ? 0.f : s; // avoid -0.f
	return wrapShift(s);
}

float Gradient::wrapShift(float s)
{
	if (!std::isfinite(s))
		return 0.f;
	s -= std::floor(s);
	if (s >= 1.f || s < 0.f)
		s = 0.f;
	return s;
}

void Gradient::setShift(float newShift)
{
	shift = normalizeShift(newShift);
}

Gradient::Gradient(const gradientContainer& gc)
{
	name = gc.name;
	length = std::max(1, gc.length);
	shift = normalizeShift(gc.shift);
	const size_t n = std::min(gc.colors.size(), gc.indices.size());
	nodeColors.reserve(n);
	nodeLocations.reserve(n);
	nodeGroups.assign(n, 0);
	for (size_t ii = 0; ii < n; ii++)
	{
		color c(static_cast<uint32_t>(gc.colors[ii]));
		if (ii < gc.alphas.size())
			c.a = std::clamp(gc.alphas[ii], 0.f, 1.f);
		nodeColors.push_back(c);
		nodeLocations.push_back(gc.indices[ii]);
		if (ii < gc.nodeGroups.size())
			nodeGroups[ii] = gc.nodeGroups[ii];
	}
	groups = gc.groups;
	sortNodesByLocation(*this);
	fill();
}

std::vector<int> Gradient::getFillOrder(const std::vector<int>& locs)
{
	const int n = static_cast<int>(locs.size());
	std::vector<int> order(n);
	std::iota(order.begin(), order.end(), 0);
	std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
		return locs[a] < locs[b];
	});
	std::vector<int> rank(n);
	for (int i = 0; i < n; ++i)
		rank[order[i]] = i;
	return rank;
}

void Gradient::fill()
{
	fine_indices.resize(fineLength);
	fineColors.resize(fineLength);
	fineColorsEnd.resize(fineLength);
	const float scale = (fineLength > 0) ? (static_cast<float>(length) / static_cast<float>(fineLength)) : 0.f;
	for (int ii = 0; ii < fineLength; ii++)
	{
		fine_indices[ii] = ii;
		const float xStart = static_cast<float>(ii) * scale;
		const float xEnd = (ii + 1 == fineLength) ? static_cast<float>(length) : (static_cast<float>(ii + 1) * scale);
		fineColors[ii] = get_color_cubic_at(xStart, false);
		fineColorsEnd[ii] = get_color_cubic_at(xEnd, true);
	}
}

int Gradient::addNode(int location, const color& col)
{
	location = clampLocation(location, length);
	const color c = clampColor(col);
	nodeGroups.resize(nodeLocations.size(), 0);
	auto it = std::upper_bound(nodeLocations.begin(), nodeLocations.end(), location);
	const int insertIdx = static_cast<int>(it - nodeLocations.begin());
	nodeLocations.insert(it, location);
	nodeColors.insert(nodeColors.begin() + insertIdx, c);
	nodeGroups.insert(nodeGroups.begin() + insertIdx, 0);
	if (nodeHighlight >= insertIdx)
		nodeHighlight++;
	syncIdentityIndices(*this);
	fill();
	return insertIdx;
}

bool Gradient::removeNode(int index)
{
	if (nodeCount <= 1 || index < 0 || index >= nodeCount)
		return false;
	nodeGroups.resize(nodeCount, 0);
	nodeLocations.erase(nodeLocations.begin() + index);
	nodeColors.erase(nodeColors.begin() + index);
	nodeGroups.erase(nodeGroups.begin() + index);
	if (nodeHighlight == index)
		nodeHighlight = std::min(index, nodeCount - 2);
	else if (nodeHighlight > index)
		nodeHighlight--;
	syncIdentityIndices(*this);
	sanitizeGroups(*this);
	fill();
	return true;
}

int Gradient::moveNode(int index, int newLocation, const color& newColor, std::vector<int>* remapOut)
{
	if (index < 0 || index >= nodeCount)
	{
		fillIdentityRemap(remapOut, nodeCount);
		return index;
	}
	nodeGroups.resize(nodeCount, 0);
	nodeColors[index] = clampColor(newColor);

	const int gid = nodeGroups[index];
	if (gid <= 0)
	{
		nodeLocations[index] = clampLocation(newLocation, length);
	}
	else
	{
		int minLoc = 0;
		int maxLoc = 0;
		if (groupBounds(gid, minLoc, maxLoc))
		{
			const int maxAllowed = std::max(0, length - 1);
			const int delta = std::clamp(newLocation - nodeLocations[index], -minLoc, maxAllowed - maxLoc);
			if (delta != 0)
			{
				for (int i = 0; i < nodeCount; ++i)
				{
					if (nodeGroups[i] == gid)
						nodeLocations[i] += delta;
				}
			}
		}
	}

	int movedIndex = index;
	if (!std::is_sorted(nodeLocations.begin(), nodeLocations.end()))
	{
		std::vector<int> oldToNew;
		sortNodesByLocation(*this, &oldToNew);
		movedIndex = oldToNew[index];
		if (remapOut)
			*remapOut = std::move(oldToNew);
	}
	else
	{
		fillIdentityRemap(remapOut, nodeCount);
		nodeLocationsOld = nodeLocations;
	}
	fill();
	return movedIndex;
}

int Gradient::groupOfNode(int index) const
{
	if (index < 0 || index >= nodeCount || index >= static_cast<int>(nodeGroups.size()))
		return 0;
	return nodeGroups[index];
}

const GradientNodeGroup* Gradient::findGroup(int groupId) const
{
	if (groupId <= 0)
		return nullptr;
	for (const auto& grp : groups)
	{
		if (grp.id == groupId)
			return &grp;
	}
	return nullptr;
}

GradientNodeGroup* Gradient::findGroup(int groupId)
{
	if (groupId <= 0)
		return nullptr;
	for (auto& grp : groups)
	{
		if (grp.id == groupId)
			return &grp;
	}
	return nullptr;
}

std::vector<int> Gradient::groupMembers(int groupId) const
{
	std::vector<int> members;
	if (groupId <= 0)
		return members;
	const int n = std::min(nodeCount, static_cast<int>(nodeGroups.size()));
	for (int i = 0; i < n; ++i)
	{
		if (nodeGroups[i] == groupId)
			members.push_back(i);
	}
	return members;
}

bool Gradient::groupBounds(int groupId, int& minLoc, int& maxLoc) const
{
	if (groupId <= 0)
		return false;
	const int n = std::min(nodeCount, static_cast<int>(nodeGroups.size()));
	bool found = false;
	for (int i = 0; i < n; ++i)
	{
		if (nodeGroups[i] != groupId)
			continue;
		const int loc = nodeLocations[i];
		if (!found)
		{
			minLoc = loc;
			maxLoc = loc;
			found = true;
		}
		else
		{
			minLoc = std::min(minLoc, loc);
			maxLoc = std::max(maxLoc, loc);
		}
	}
	return found;
}

int Gradient::createGroup(const std::vector<int>& nodeIndices, const std::string& groupName)
{
	nodeGroups.resize(nodeCount, 0);
	std::vector<int> uniqueValid;
	uniqueValid.reserve(nodeIndices.size());
	for (int idx : nodeIndices)
	{
		if (idx >= 0 && idx < nodeCount)
			uniqueValid.push_back(idx);
	}
	std::sort(uniqueValid.begin(), uniqueValid.end());
	uniqueValid.erase(std::unique(uniqueValid.begin(), uniqueValid.end()), uniqueValid.end());
	if (uniqueValid.size() < 2)
		return 0;

	int nextId = 1;
	for (const auto& grp : groups)
		nextId = std::max(nextId, grp.id + 1);
	for (int gid : nodeGroups)
		nextId = std::max(nextId, gid + 1);

	const std::string resolvedName = groupName.empty()
		? ("Group " + std::to_string(nextId))
		: groupName;
	groups.push_back(GradientNodeGroup{ nextId, resolvedName });
	for (int idx : uniqueValid)
		nodeGroups[idx] = nextId;
	sanitizeGroups(*this);
	return nextId;
}

bool Gradient::addNodesToGroup(int groupId, const std::vector<int>& nodeIndices)
{
	if (!findGroup(groupId))
		return false;
	nodeGroups.resize(nodeCount, 0);
	bool changed = false;
	for (int idx : nodeIndices)
	{
		if (idx >= 0 && idx < nodeCount && nodeGroups[idx] != groupId)
		{
			nodeGroups[idx] = groupId;
			changed = true;
		}
	}
	if (changed)
		sanitizeGroups(*this);
	return changed;
}

bool Gradient::ungroupNodes(const std::vector<int>& nodeIndices)
{
	nodeGroups.resize(nodeCount, 0);
	bool changed = false;
	for (int idx : nodeIndices)
	{
		if (idx >= 0 && idx < nodeCount && nodeGroups[idx] != 0)
		{
			nodeGroups[idx] = 0;
			changed = true;
		}
	}
	if (changed)
		sanitizeGroups(*this);
	return changed;
}

bool Gradient::deleteGroup(int groupId)
{
	if (groupId <= 0)
		return false;
	nodeGroups.resize(nodeCount, 0);
	bool found = false;
	for (int& gid : nodeGroups)
	{
		if (gid == groupId)
		{
			gid = 0;
			found = true;
		}
	}
	const size_t before = groups.size();
	groups.erase(
		std::remove_if(groups.begin(), groups.end(),
			[&](const GradientNodeGroup& grp) { return grp.id == groupId; }),
		groups.end());
	return found || groups.size() != before;
}

bool Gradient::renameGroup(int groupId, const std::string& newName)
{
	GradientNodeGroup* grp = findGroup(groupId);
	if (!grp)
		return false;
	const std::string resolved = newName.empty()
		? ("Group " + std::to_string(groupId))
		: newName;
	if (grp->name == resolved)
		return false;
	grp->name = resolved;
	return true;
}

void Gradient::clearGroups()
{
	nodeGroups.assign(nodeCount, 0);
	groups.clear();
}

bool Gradient::moveGroup(int groupId, int delta, std::vector<int>* remapOut)
{
	int minLoc = 0;
	int maxLoc = 0;
	if (!groupBounds(groupId, minLoc, maxLoc))
	{
		fillIdentityRemap(remapOut, nodeCount);
		return false;
	}
	const int maxAllowed = std::max(0, length - 1);
	const int clampedDelta = std::clamp(delta, -minLoc, maxAllowed - maxLoc);
	if (clampedDelta == 0)
	{
		fillIdentityRemap(remapOut, nodeCount);
		return false;
	}
	for (int i = 0; i < nodeCount; ++i)
	{
		if (nodeGroups[i] == groupId)
			nodeLocations[i] += clampedDelta;
	}
	if (!std::is_sorted(nodeLocations.begin(), nodeLocations.end()))
	{
		sortNodesByLocation(*this, remapOut);
	}
	else
	{
		fillIdentityRemap(remapOut, nodeCount);
		nodeLocationsOld = nodeLocations;
	}
	fill();
	return true;
}

bool Gradient::setGroupStartLocation(int groupId, int newMinLocation, std::vector<int>* remapOut)
{
	int minLoc = 0;
	int maxLoc = 0;
	if (!groupBounds(groupId, minLoc, maxLoc))
	{
		fillIdentityRemap(remapOut, nodeCount);
		return false;
	}
	return moveGroup(groupId, newMinLocation - minLoc, remapOut);
}

void Gradient::invert()
{
	for (int i = 0; i < nodeCount; ++i)
	{
		nodeColors[i] = color(
			1.f - std::clamp(nodeColors[i].r, 0.f, 1.f),
			1.f - std::clamp(nodeColors[i].g, 0.f, 1.f),
			1.f - std::clamp(nodeColors[i].b, 0.f, 1.f),
			std::clamp(nodeColors[i].a, 0.f, 1.f));
	}
	fill();
}

void Gradient::invertAlpha()
{
	for (int i = 0; i < nodeCount; ++i)
	{
		nodeColors[i].a = 1.f - std::clamp(nodeColors[i].a, 0.f, 1.f);
	}
	fill();
}

void Gradient::resetAlpha(float alpha)
{
	const float a = std::clamp(alpha, 0.f, 1.f);
	for (int i = 0; i < nodeCount; ++i)
	{
		nodeColors[i].a = a;
	}
	fill();
}

void Gradient::reverse()
{
	if (nodeCount <= 0)
		return;
	const int maxLoc = std::max(0, length - 1);
	for (int i = 0; i < nodeCount; ++i)
		nodeLocations[i] = std::clamp(maxLoc - nodeLocations[i], 0, maxLoc);
	std::reverse(nodeLocations.begin(), nodeLocations.end());
	std::reverse(nodeColors.begin(), nodeColors.end());
	nodeGroups.resize(nodeCount, 0);
	std::reverse(nodeGroups.begin(), nodeGroups.end());
	if (nodeHighlight >= 0 && nodeHighlight < nodeCount)
		nodeHighlight = (nodeCount - 1) - nodeHighlight;
	const float wrappedShift = wrapShift(shift);
	shift = (wrappedShift > 0.f) ? (1.f - wrappedShift) : 0.f;
	syncIdentityIndices(*this);
	fill();
}

void Gradient::print() const
{
	std::cout << "Printing gradient indices and colors:\n";
	std::cout << "=====================================\n";
	if (shift != 0.f)
		std::cout << "Shift: " << shift << "\n";
	std::cout << "Index, Location, (r, g, b, a)\n";
	for (int ii = 0; ii < nodeCount; ii++)
	{
		std::cout << ii << ", " << nodeLocations[ii] << ", ("
			<< nodeColors[ii].r << ", " << nodeColors[ii].g << ", " << nodeColors[ii].b << ", " << nodeColors[ii].a << ")\n";
	}
	std::cout << "=====================================\n";
}

void Gradient::print_fine() const
{
	std::cout << "Printing gradient indices and colors:\n";
	std::cout << "=====================================\n";
	for (size_t ii = 0; ii < fine_indices.size(); ++ii)
	{
		std::cout << fine_indices[ii] << ": (" << fineColors[ii].r << ", " << fineColors[ii].g << ", " << fineColors[ii].b << ", " << fineColors[ii].a << ")\n";
	}
	std::cout << "=====================================\n";
}

void Gradient::checkNodeOrder()
{
	bool needsSort = (static_cast<int>(nodeLocations.size()) != nodeCount)
		|| (nodeLocations.size() != nodeLocationsOld.size());
	if (!needsSort)
	{
		for (int ii = 0; ii < nodeCount; ii++)
		{
			if (nodeLocations[ii] != nodeLocationsOld[ii] ||
				(ii + 1 < nodeCount && nodeLocations[ii] > nodeLocations[ii + 1]))
			{
				needsSort = true;
				break;
			}
		}
	}
	if (needsSort)
		sortNodesByLocation(*this);
}

std::vector<color> Gradient::draw(const int sizeX, const int sizeY) const
{
	std::vector<color> gradient_picture(sizeX * sizeY);
	if (sizeX <= 0 || sizeY <= 0)
		return gradient_picture;
	std::vector<color> row(sizeX);
	const float invX = 1.f / static_cast<float>(sizeX);
	for (int ii = 0; ii < sizeX; ii++)
		row[ii] = get_color(static_cast<float>(ii) * invX);
	for (int jj = 0; jj < sizeY; jj++)
		std::copy(row.begin(), row.end(), gradient_picture.begin() + static_cast<size_t>(jj) * sizeX);
	return gradient_picture;
}

std::vector<std::vector<int>> Gradient::getClickDotCoordinates(const int sizeX, const int sizeY) const
{
	std::vector<std::vector<int>> gradientPictureClickZones = {
		std::vector<int>(sizeX * sizeY, -1),
		std::vector<int>(sizeX * sizeY, -1),
		std::vector<int>(sizeX * sizeY, -1) };
	if (sizeX <= 0 || sizeY <= 0 || length <= 0)
		return gradientPictureClickZones;
	const float scaleX = static_cast<float>(sizeX) / static_cast<float>(length);
	for (int jj = 0; jj < nodeCount; jj++)
	{
		const int dotYValues[3] = {
			std::clamp(static_cast<int>((1.f - nodeColors[jj].r) * (sizeY - 1)), 0, sizeY - 1),
			std::clamp(static_cast<int>((1.f - nodeColors[jj].g) * (sizeY - 1)), 0, sizeY - 1),
			std::clamp(static_cast<int>((1.f - nodeColors[jj].b) * (sizeY - 1)), 0, sizeY - 1) };
		const int dotXValue = static_cast<int>(nodeLocations[jj] * scaleX);
		const int dotHalfSize = 3;
		for (int x = -dotHalfSize; x <= dotHalfSize; x++)
		{
			for (int y = -dotHalfSize; y <= dotHalfSize; y++)
			{
				for (int kk = 0; kk < 3; kk++)
				{
					if (pixelInImage(dotXValue + x, dotYValues[kk] + y, sizeX, sizeY))
					{
						const int pixelIndex = sizeX * (dotYValues[kk] + y) + dotXValue + x;
						gradientPictureClickZones[kk][pixelIndex] = jj;
					}
				}
			}
		}
	}
	return gradientPictureClickZones;
}

std::vector<std::vector<color>> Gradient::drawWithRGBlines(const int sizeX, const int sizeY) const
{
	std::vector<std::vector<color>> gradientPictures = {
		std::vector<color>(sizeX * sizeY),
		std::vector<color>(sizeX * sizeY),
		std::vector<color>(sizeX * sizeY) };
	if (sizeX <= 0 || sizeY <= 0 || length <= 0)
		return gradientPictures;
	const float scaleX = static_cast<float>(sizeX) / static_cast<float>(length);
	const float invX = 1.f / static_cast<float>(sizeX);
	for (int ii = 0; ii < sizeX; ii++)
	{
		const color current_color = get_color(static_cast<float>(ii) * invX);
		const int curveValues[3] = {
			std::clamp(static_cast<int>((1.f - current_color.r) * (sizeY - 1)), 0, sizeY - 1),
			std::clamp(static_cast<int>((1.f - current_color.g) * (sizeY - 1)), 0, sizeY - 1),
			std::clamp(static_cast<int>((1.f - current_color.b) * (sizeY - 1)), 0, sizeY - 1) };
		const color dashCol = (ii % 4 < 2) ? color(0.f, 1.f) : color(1.f, 1.f);
		for (int jj = 0; jj < sizeY; jj++)
		{
			const int idx = sizeX * jj + ii;
			gradientPictures[0][idx] = (jj == curveValues[0]) ? dashCol : current_color;
			gradientPictures[1][idx] = (jj == curveValues[1]) ? dashCol : current_color;
			gradientPictures[2][idx] = (jj == curveValues[2]) ? dashCol : current_color;
		}
	}
	for (int jj = 0; jj < nodeCount; jj++)
	{
		const int dotYValues[3] = {
			std::clamp(static_cast<int>((1.f - nodeColors[jj].r) * (sizeY - 1)), 0, sizeY - 1),
			std::clamp(static_cast<int>((1.f - nodeColors[jj].g) * (sizeY - 1)), 0, sizeY - 1),
			std::clamp(static_cast<int>((1.f - nodeColors[jj].b) * (sizeY - 1)), 0, sizeY - 1) };
		const int dotXValue = static_cast<int>(static_cast<float>(nodeLocations[jj]) * scaleX);
		const int dotHalfSize = (nodeHighlight == jj) ? 4 : 3;
		for (int x = -dotHalfSize; x <= dotHalfSize; x++)
		{
			for (int y = -dotHalfSize; y <= dotHalfSize; y++)
			{
				const color frameColor = (nodeHighlight == jj)
					? (((x + y) % 2 == 0) ? color(1.f, 1.f) : color(0.f, 1.f))
					: color(0.f, 1.f);
				const color dotColor = (std::max(std::abs(x), std::abs(y)) >= 3) ? frameColor : color(0.5f, 1.f);
				for (int kk = 0; kk < 3; kk++)
				{
					if (pixelInImage(dotXValue + x, dotYValues[kk] + y, sizeX, sizeY))
					{
						const int pixelIndex = sizeX * (dotYValues[kk] + y) + dotXValue + x;
						gradientPictures[kk][pixelIndex] = dotColor;
					}
				}
			}
		}
	}
	return gradientPictures;
}

void Gradient::drawRline(const int sizeX, const int sizeY, std::vector<color> gradientImg) const
{
	if (sizeX <= 0 || sizeY <= 0)
		return;
	for (int ii = 0; ii < sizeX; ii++)
	{
		const color current_color = get_color(static_cast<float>(ii) / static_cast<float>(sizeX));
		const int curveValue = std::clamp(static_cast<int>((1.f - current_color.r) * (sizeY - 1)), 0, sizeY - 1);
		const color lineColor = (ii % 2 == 0) ? color(0.f, 1.f) : color(1.f, 1.f);
		gradientImg[curveValue * sizeX + ii] = lineColor;
		gradientImg[0] = color(1, 1, 1);
	}
}

color Gradient::get_color(float xidx) const
{
	if (fineColors.empty())
		return color(0.f, 0.f, 0.f);
	const int n = static_cast<int>(fineColors.size());
	if (n == 1)
		return fineColors[0];
	xidx -= shift;
	xidx -= std::floor(xidx);
	if (xidx >= 1.f || xidx < 0.f)
		xidx = 0.f;
	const float scaled = xidx * static_cast<float>(n);
	const float f = std::floor(scaled);
	const int i0 = std::clamp(static_cast<int>(f), 0, n - 1);
	const float frac = scaled - f;
	const color& c0 = fineColors[i0];
	const color& c1 = (static_cast<int>(fineColorsEnd.size()) == n)
		? fineColorsEnd[i0]
		: fineColors[(i0 + 1) % n];
	return color(
		c0.r + frac * (c1.r - c0.r),
		c0.g + frac * (c1.g - c0.g),
		c0.b + frac * (c1.b - c0.b),
		c0.a + frac * (c1.a - c0.a));
}

color Gradient::get_color(float xidx, const float density, const float offset, const bool repeat) const
{
	xidx = xidx * density + offset;
	if (!repeat)
		xidx = std::clamp(xidx, 0.f, 1.f);
	return get_color(xidx);
}

color Gradient::get_color_cubic_at(float x, bool fromLeft) const
{
	if (nodeCount <= 0 || nodeLocations.empty() || nodeColors.empty())
		return color(0.f, 0.f, 0.f);
	if (nodeCount == 1 || length <= 0)
		return clampColor(nodeColors[0]);

	const float lenF = static_cast<float>(length);
	if (fromLeft)
	{
		// Map x into (0, length] so approaching length- evaluates the left-hand limit at 0-.
		x = std::fmod(x, lenF);
		if (x <= 0.f)
			x += lenF;
		if (x > lenF)
			x = lenF;
	}
	else
	{
		x = std::fmod(x, lenF);
		if (x < 0.f)
			x += lenF;
		if (x >= lenF)
			x = 0.f;
	}

	// nodeLocations is kept sorted ascending in [0, length - 1].
	// For fromLeft == false: find the first node strictly greater than x so x1 <= x < x2
	//   (at a sharp cut L, x1 is the LAST node at L -> right-hand limit c(L+)).
	// For fromLeft == true:  find the first node >= x so x1 < x <= x2
	//   (at a sharp cut L, x2 is the FIRST node at L -> left-hand limit c(L-)).
	const auto it = fromLeft
		? std::lower_bound(nodeLocations.begin(), nodeLocations.end(), static_cast<int>(std::ceil(x)))
		: std::upper_bound(nodeLocations.begin(), nodeLocations.end(), static_cast<int>(std::floor(x)));
	const int nextIdx = static_cast<int>(it - nodeLocations.begin());

	float sx[4];
	color sc[4];
	for (int k = 0; k < 4; ++k)
	{
		const int j = nextIdx - 2 + k;
		const int wrap = floorDiv(j, nodeCount);
		const int idx = j - wrap * nodeCount;
		sx[k] = static_cast<float>(nodeLocations[idx]) + static_cast<float>(wrap * length);
		sc[k] = nodeColors[idx];
	}
	return splined_color(sx, sc, x);
}

color Gradient::get_color_cubic(float xidx) const
{
	if (nodeCount <= 0 || nodeLocations.empty() || nodeColors.empty())
		return color(0.f, 0.f, 0.f);
	if (nodeCount == 1 || length <= 0)
		return clampColor(nodeColors[0]);

	xidx -= shift;
	xidx -= std::floor(xidx);
	if (xidx >= 1.f || xidx < 0.f)
		xidx = 0.f;

	return get_color_cubic_at(static_cast<float>(length) * xidx, false);
}

std::vector<color> Gradient::getGradientImg(const int width, const int height)
{
	return draw(width, height);
}

gradientContainer Gradient::toExport() const
{
	gradientContainer gc;
	gc.name = name;
	gc.length = length;
	gc.shift = normalizeShift(shift);
	bool hasNonOpaqueAlpha = false;
	for (int ii = 0; ii < nodeCount; ii++)
	{
		gc.colors.push_back(nodeColors[ii].toUFint());
		gc.indices.push_back(nodeLocations[ii]);
		if (std::clamp(nodeColors[ii].a, 0.f, 1.f) < 1.f)
			hasNonOpaqueAlpha = true;
	}
	if (hasNonOpaqueAlpha)
	{
		gc.alphas.reserve(nodeCount);
		for (int ii = 0; ii < nodeCount; ii++)
			gc.alphas.push_back(std::clamp(nodeColors[ii].a, 0.f, 1.f));
	}
	if (!groups.empty())
	{
		gc.groups = groups;
		gc.nodeGroups.resize(nodeCount, 0);
		for (int ii = 0; ii < nodeCount && ii < static_cast<int>(nodeGroups.size()); ii++)
			gc.nodeGroups[ii] = nodeGroups[ii];
	}
	return gc;
}
