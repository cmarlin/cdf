#include "stdafx.h"

#include <assert.h>
#include <algorithm>

#include "CellGraph.hpp"

namespace
{
	unsigned clampIndex(int _index, unsigned _count)
	{
		return (unsigned)std::min(std::max(_index, 0), (int)_count - 1);
	}
}

void extractCellConflicts(ClusterGraph& _graph, unsigned _outWidth, unsigned _outHeight,
                          const std::vector<ClusterId>& _zoneIds, const uint8_t* _inRGBA8,
                          unsigned _inWidth, unsigned _inHeight)
{
	assert(_inWidth % _outWidth == 0 && _inHeight % _outHeight == 0);
	assert(_zoneIds.size() == (size_t)_inWidth * _inHeight);
	const unsigned widthFactor = _inWidth / _outWidth, heightFactor = _inHeight / _outHeight;
	// Half the factor, rounded down: the first pixel of the cell of index 0.
	const unsigned firstX = widthFactor / 2, firstY = heightFactor / 2;

	ClusterId zoneCount = 0;
	for(size_t i = 0; i < _zoneIds.size(); ++i)
		zoneCount = std::max(zoneCount, _zoneIds[i] + 1);
	_graph.reset(zoneCount);

	// Texels needed by every zone, filled cell by cell (with repeats).
	std::vector<std::vector<unsigned> > needed(zoneCount);
	// Zones of every cell with their pixel counts, kept for the second pass.
	const unsigned cellCount = (_outWidth + 1) * (_outHeight + 1);
	std::vector<std::vector<ClusterId> > cellZones(cellCount);
	std::vector<std::vector<unsigned> > cellCounts(cellCount);
	std::vector<unsigned> zoneStamp(zoneCount, 0), zoneCountInCell(zoneCount, 0);

	for(unsigned cy = 0; cy <= _outHeight; ++cy)
	{
		// Loop index cy is the cell of index cy - 1: its rows are
		// [(cy - 1) * f + firstY, cy * f + firstY), clipped to the image.
		const int yStart = (int)(cy * heightFactor + firstY) - (int)heightFactor;
		const int yEnd = (int)(cy * heightFactor + firstY);
		for(unsigned cx = 0; cx <= _outWidth; ++cx)
		{
			const int xStart = (int)(cx * widthFactor + firstX) - (int)widthFactor;
			const int xEnd = (int)(cx * widthFactor + firstX);
			const unsigned cell = cy * (_outWidth + 1) + cx;
			const unsigned tag = cell + 1;
			std::vector<ClusterId>& zones = cellZones[cell];
			std::vector<unsigned>& counts = cellCounts[cell];
			for(int y = std::max(yStart, 0); y < std::min(yEnd, (int)_inHeight); ++y)
			{
				for(int x = std::max(xStart, 0); x < std::min(xEnd, (int)_inWidth); ++x)
				{
					const ClusterId zone = _zoneIds[(size_t)y * _inWidth + x];
					if(zoneStamp[zone] != tag)
					{
						zoneStamp[zone] = tag;
						zoneCountInCell[zone] = 0;
						zones.push_back(zone);
					}
					++zoneCountInCell[zone];
				}
			}
			for(size_t i = 0; i < zones.size(); ++i)
				counts.push_back(zoneCountInCell[zones[i]]);

			// The texels of the cell: the clamped indices around it.
			const unsigned texels[4] = {
				clampIndex((int)cy, _outHeight) * _outWidth + clampIndex((int)cx, _outWidth),
				clampIndex((int)cy, _outHeight) * _outWidth + clampIndex((int)cx + 1, _outWidth),
				clampIndex((int)cy + 1, _outHeight) * _outWidth + clampIndex((int)cx, _outWidth),
				clampIndex((int)cy + 1, _outHeight) * _outWidth + clampIndex((int)cx + 1, _outWidth)};
			for(size_t i = 0; i < zones.size(); ++i)
				for(size_t t = 0; t < 4; ++t)
					needed[zones[i]].push_back(texels[t]);
		}
	}

	// Colour of every zone: the colour of its first pixel.
	std::vector<const uint8_t*> zoneColour(zoneCount, NULL);
	for(size_t i = 0; i < _zoneIds.size(); ++i)
		if(zoneColour[_zoneIds[i]] == NULL)
			zoneColour[_zoneIds[i]] = _inRGBA8 + i * 4;
	static const uint8_t none[4] = {0, 0, 0, 0};
	for(ClusterId zone = 0; zone < zoneCount; ++zone)
		if(zoneColour[zone] == NULL)
			zoneColour[zone] = none;   // an id without pixel

	// Per zone, the sorted set of its texels; then per texel, the zones needing it.
	std::vector<std::vector<ClusterId> > texelZones((size_t)_outWidth * _outHeight);
	for(ClusterId zone = 0; zone < zoneCount; ++zone)
	{
		std::vector<unsigned>& texels = needed[zone];
		std::sort(texels.begin(), texels.end());
		texels.erase(std::unique(texels.begin(), texels.end()), texels.end());
		for(size_t i = 0; i < texels.size(); ++i)
			texelZones[texels[i]].push_back(zone);
	}

	// Weight of the links: for every cell, the pixels of each of its zones are
	// got wrong by a layer shared with any zone needing one of its texels.
	std::vector<unsigned> otherStamp(zoneCount, 0);
	std::vector<ClusterId> others;
	for(unsigned cy = 0; cy <= _outHeight; ++cy)
	{
		for(unsigned cx = 0; cx <= _outWidth; ++cx)
		{
			const unsigned cell = cy * (_outWidth + 1) + cx;
			const std::vector<ClusterId>& zones = cellZones[cell];
			if(zones.empty())
				continue;
			const unsigned tag = cell + 1;
			const unsigned texels[4] = {
				clampIndex((int)cy, _outHeight) * _outWidth + clampIndex((int)cx, _outWidth),
				clampIndex((int)cy, _outHeight) * _outWidth + clampIndex((int)cx + 1, _outWidth),
				clampIndex((int)cy + 1, _outHeight) * _outWidth + clampIndex((int)cx, _outWidth),
				clampIndex((int)cy + 1, _outHeight) * _outWidth + clampIndex((int)cx + 1, _outWidth)};
			others.clear();
			for(size_t t = 0; t < 4; ++t)
			{
				const std::vector<ClusterId>& users = texelZones[texels[t]];
				for(size_t i = 0; i < users.size(); ++i)
				{
					if(otherStamp[users[i]] != tag)
					{
						otherStamp[users[i]] = tag;
						others.push_back(users[i]);
					}
				}
			}
			for(size_t i = 0; i < zones.size(); ++i)
			{
				const ClusterId zone = zones[i];
				const unsigned count = cellCounts[cell][i];
				const uint8_t* colour = zoneColour[zone];
				for(size_t j = 0; j < others.size(); ++j)
				{
					if(others[j] == zone)
						continue;
					const uint8_t* other = zoneColour[others[j]];
					if(colour[0] == other[0] && colour[1] == other[1] && colour[2] == other[2])
						continue;   // same colour: a shared layer merges them harmlessly
					_graph.addLink(zone, others[j], count);
					_graph.addLink(others[j], zone, count);
				}
			}
		}
	}
}
