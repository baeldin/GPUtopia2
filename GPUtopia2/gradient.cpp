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
			1.f);
	}

	inline int floorDiv(int a, int b)
	{
		return (a >= 0) ? (a / b) : -((-a + b - 1) / b);
	}

	void syncIdentityIndices(Gradient& g)
	{
		g.nodeCount = static_cast<int>(g.nodeLocations.size());
		g.nodeIndex.resize(g.nodeCount);
		g.fillOrder.resize(g.nodeCount);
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

	void sortNodesByLocation(Gradient& g)
	{
		const size_t n = std::min(g.nodeColors.size(), g.nodeLocations.size());
		g.nodeColors.resize(n);
		g.nodeLocations.resize(n);
		std::vector<size_t> perm(n);
		std::iota(perm.begin(), perm.end(), 0);
		std::stable_sort(perm.begin(), perm.end(), [&](size_t a, size_t b) {
			return g.nodeLocations[a] < g.nodeLocations[b];
		});
		std::vector<int> sortedLocs(n);
		std::vector<color> sortedCols(n);
		for (size_t i = 0; i < n; ++i)
		{
			sortedLocs[i] = clampLocation(g.nodeLocations[perm[i]], g.length);
			sortedCols[i] = clampColor(g.nodeColors[perm[i]]);
		}
		g.nodeLocations = std::move(sortedLocs);
		g.nodeColors = std::move(sortedCols);
		syncIdentityIndices(g);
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

Gradient::Gradient(const gradientContainer& gc)
{
	name = gc.name;
	length = std::max(1, gc.length);
	const size_t n = std::min(gc.colors.size(), gc.indices.size());
	nodeColors.reserve(n);
	nodeLocations.reserve(n);
	for (size_t ii = 0; ii < n; ii++)
	{
		nodeColors.push_back(color(static_cast<uint32_t>(gc.colors[ii])));
		nodeLocations.push_back(gc.indices[ii]);
	}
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
	const float invFine = (fineLength > 0) ? (1.f / static_cast<float>(fineLength)) : 0.f;
	for (int ii = 0; ii < fineLength; ii++)
	{
		fine_indices[ii] = ii;
		fineColors[ii] = get_color_cubic(static_cast<float>(ii) * invFine);
	}
}

int Gradient::addNode(int location, const color& col)
{
	location = clampLocation(location, length);
	const color c = clampColor(col);
	auto it = std::upper_bound(nodeLocations.begin(), nodeLocations.end(), location);
	const int insertIdx = static_cast<int>(it - nodeLocations.begin());
	nodeLocations.insert(it, location);
	nodeColors.insert(nodeColors.begin() + insertIdx, c);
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
	nodeLocations.erase(nodeLocations.begin() + index);
	nodeColors.erase(nodeColors.begin() + index);
	if (nodeHighlight == index)
		nodeHighlight = std::min(index, nodeCount - 2);
	else if (nodeHighlight > index)
		nodeHighlight--;
	syncIdentityIndices(*this);
	fill();
	return true;
}

int Gradient::moveNode(int index, int newLocation, const color& newColor)
{
	if (index < 0 || index >= nodeCount)
		return index;
	nodeLocations[index] = clampLocation(newLocation, length);
	nodeColors[index] = clampColor(newColor);

	int cur = index;
	while (cur > 0 && nodeLocations[cur] < nodeLocations[cur - 1])
	{
		std::swap(nodeLocations[cur], nodeLocations[cur - 1]);
		std::swap(nodeColors[cur], nodeColors[cur - 1]);
		if (nodeHighlight == cur)
			nodeHighlight = cur - 1;
		else if (nodeHighlight == cur - 1)
			nodeHighlight = cur;
		--cur;
	}
	while (cur + 1 < nodeCount && nodeLocations[cur] > nodeLocations[cur + 1])
	{
		std::swap(nodeLocations[cur], nodeLocations[cur + 1]);
		std::swap(nodeColors[cur], nodeColors[cur + 1]);
		if (nodeHighlight == cur)
			nodeHighlight = cur + 1;
		else if (nodeHighlight == cur + 1)
			nodeHighlight = cur;
		++cur;
	}
	nodeLocationsOld = nodeLocations;
	fill();
	return cur;
}

void Gradient::invert()
{
	for (int i = 0; i < nodeCount; ++i)
	{
		nodeColors[i] = color(
			1.f - std::clamp(nodeColors[i].r, 0.f, 1.f),
			1.f - std::clamp(nodeColors[i].g, 0.f, 1.f),
			1.f - std::clamp(nodeColors[i].b, 0.f, 1.f),
			1.f);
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
	if (nodeHighlight >= 0 && nodeHighlight < nodeCount)
		nodeHighlight = (nodeCount - 1) - nodeHighlight;
	syncIdentityIndices(*this);
	fill();
}

void Gradient::print() const
{
	std::cout << "Printing gradient indices and colors:\n";
	std::cout << "=====================================\n";
	std::cout << "Index, Location, (r, g, b)\n";
	for (int ii = 0; ii < nodeCount; ii++)
	{
		std::cout << ii << ", " << nodeLocations[ii] << ", ("
			<< nodeColors[ii].r << ", " << nodeColors[ii].g << ", " << nodeColors[ii].b << ")\n";
	}
	std::cout << "=====================================\n";
}

void Gradient::print_fine() const
{
	std::cout << "Printing gradient indices and colors:\n";
	std::cout << "=====================================\n";
	for (size_t ii = 0; ii < fine_indices.size(); ++ii)
	{
		std::cout << fine_indices[ii] << ": (" << fineColors[ii].r << ", " << fineColors[ii].g << ", " << fineColors[ii].b << ")\n";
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
	xidx -= std::floor(xidx);
	if (xidx >= 1.f || xidx < 0.f)
		xidx = 0.f;
	const float scaled = xidx * static_cast<float>(n);
	const int i0 = static_cast<int>(std::floor(scaled)) % n;
	const int i1 = (i0 + 1) % n;
	const float frac = scaled - std::floor(scaled);
	const color& c0 = fineColors[i0];
	const color& c1 = fineColors[i1];
	return color(
		c0.r + frac * (c1.r - c0.r),
		c0.g + frac * (c1.g - c0.g),
		c0.b + frac * (c1.b - c0.b));
}

color Gradient::get_color(float xidx, const float density, const float offset, const bool repeat) const
{
	xidx = xidx * density + offset;
	if (!repeat)
		xidx = std::clamp(xidx, 0.f, 1.f);
	return get_color(xidx);
}

color Gradient::get_color_cubic(float xidx) const
{
	if (nodeCount <= 0 || nodeLocations.empty() || nodeColors.empty())
		return color(0.f, 0.f, 0.f);
	if (nodeCount == 1 || length <= 0)
		return clampColor(nodeColors[0]);

	xidx -= std::floor(xidx);
	if (xidx >= 1.f || xidx < 0.f)
		xidx = 0.f;

	const float x = static_cast<float>(length) * xidx;
	// nodeLocations is kept sorted ascending in [0, length - 1].
	// Find the first node strictly to the right of x.
	auto it = std::upper_bound(nodeLocations.begin(), nodeLocations.end(), static_cast<int>(std::floor(x)));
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

std::vector<color> Gradient::getGradientImg(const int width, const int height)
{
	return draw(width, height);
}

gradientContainer Gradient::toExport() const
{
	gradientContainer gc;
	gc.name = name;
	gc.length = length;
	for (int ii = 0; ii < nodeCount; ii++)
	{
		gc.colors.push_back(nodeColors[ii].toUFint());
		gc.indices.push_back(nodeLocations[ii]);
	}
	return gc;
}
