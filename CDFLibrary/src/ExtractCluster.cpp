#include "stdafx.h"

#include "ExtractCluster.hpp"

namespace
{
	// Distinct cluster ids of a block of pixels, in order of appearance.
	// _stamp remembers the last block that saw each id: O(1) per pixel.
	void collectBlock(const ClusterId* _block, unsigned _width, unsigned _height, unsigned _stride,
	                  std::vector<unsigned>& _stamp, unsigned _blockTag, std::vector<ClusterId>& _ids)
	{
		_ids.clear();
		for(unsigned j = 0; j < _height; ++j)
		{
			const ClusterId* row = _block + j * _stride;
			for(unsigned i = 0; i < _width; ++i)
			{
				const ClusterId id = row[i];
				if(_stamp[id] != _blockTag)
				{
					_stamp[id] = _blockTag;
					_ids.push_back(id);
				}
			}
		}
	}

	// Links every pair of distinct ids present in the two blocks, in both directions.
	void addBlockLinks(ClusterGraph& _graph,
	                   const ClusterId* _from, const ClusterId* _to,
	                   unsigned _width, unsigned _height, unsigned _stride,
	                   std::vector<unsigned>& _stamp, unsigned& _nextTag,
	                   std::vector<ClusterId>& _fromIds, std::vector<ClusterId>& _toIds)
	{
		collectBlock(_from, _width, _height, _stride, _stamp, ++_nextTag, _fromIds);
		collectBlock(_to, _width, _height, _stride, _stamp, ++_nextTag, _toIds);
		for(size_t a = 0; a < _fromIds.size(); ++a)
		{
			for(size_t b = 0; b < _toIds.size(); ++b)
			{
				if(_fromIds[a] != _toIds[b])
				{
					_graph.addLink(_fromIds[a], _toIds[b]);
					_graph.addLink(_toIds[b], _fromIds[a]);
				}
			}
		}
	}
}

void extractCluster(ClusterGraph& _clusterGraph,
		const int _outWidth, const int _outHeight,
		const std::vector<ClusterId>& _clusterIds, const unsigned _inWidth, const unsigned _inHeight)
{
	const unsigned widthRatio = _inWidth / _outWidth;
	const unsigned heightRatio = _inHeight / _outHeight;

	ClusterId clusterCount = 0;
	for(size_t i = 0; i < _clusterIds.size(); ++i)
		clusterCount = std::max(clusterCount, _clusterIds[i] + 1);
	_clusterGraph.reset(clusterCount);

	std::vector<unsigned> stamp(clusterCount, 0);
	std::vector<ClusterId> fromIds, toIds;
	unsigned nextTag = 0;

	// Block of pixels starting at the top-left corner of tile (i, j).
	const ClusterId* block = &_clusterIds[0];

	// Every tile is compared with its right and bottom neighbours, including on
	// the last row and column, and the two diagonals of every interior cell.
	for(int j = 0; j < _outHeight; ++j)
	{
		for(int i = 0; i < _outWidth; ++i)
		{
			const ClusterId* upperLeft = block + (j * heightRatio) * _inWidth + i * widthRatio;
			const ClusterId* upperRight = upperLeft + widthRatio;
			const ClusterId* lowerLeft = upperLeft + heightRatio * _inWidth;
			const ClusterId* lowerRight = lowerLeft + widthRatio;
			if(i + 1 < _outWidth)
				addBlockLinks(_clusterGraph, upperLeft, upperRight, widthRatio, heightRatio, _inWidth, stamp, nextTag, fromIds, toIds);
			if(j + 1 < _outHeight)
				addBlockLinks(_clusterGraph, upperLeft, lowerLeft, widthRatio, heightRatio, _inWidth, stamp, nextTag, fromIds, toIds);
			if(i + 1 < _outWidth && j + 1 < _outHeight)
			{
				addBlockLinks(_clusterGraph, upperLeft, lowerRight, widthRatio, heightRatio, _inWidth, stamp, nextTag, fromIds, toIds);
				addBlockLinks(_clusterGraph, lowerLeft, upperRight, widthRatio, heightRatio, _inWidth, stamp, nextTag, fromIds, toIds);
			}
		}
	}
}
