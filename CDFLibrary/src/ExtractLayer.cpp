#include "stdafx.h"
#include <assert.h>

#include "ExtractLayer.hpp"

namespace
{
	// Index of the layer with the smallest conflict count; the lowest index wins.
	unsigned leastConflictsLayer(const std::vector<unsigned>& _conflictsPerLayer)
	{
		unsigned best = 0;
		for(unsigned layer = 1; layer < _conflictsPerLayer.size(); ++layer)
			if(_conflictsPerLayer[layer] < _conflictsPerLayer[best])
				best = layer;
		return best;
	}

	// Sums, per layer, the weights of the links joining _cluster to clusters
	// already placed in that layer.
	void countConflictsPerLayer(std::vector<unsigned>& _conflictsPerLayer,
	                            ClusterId _cluster, const std::vector<LayerId>& _layerOf,
	                            const ClusterGraph& _clusterGraph)
	{
		_conflictsPerLayer.assign(_conflictsPerLayer.size(), 0);
		const std::vector<VTLink>& links = _clusterGraph.links(_cluster);
		for(size_t i = 0; i < links.size(); ++i)
		{
			const LayerId layer = _layerOf[links[i].m_to];
			if(layer != kNoLayer)
				_conflictsPerLayer[layer] += links[i].m_count;
		}
	}
}

unsigned extractLayers(std::vector<LayerId>& _layerOf, unsigned _layerCount, const ClusterGraph& _clusterGraph)
{
	assert(_layerCount > 0 && _layerCount <= 255);
	const size_t clusterCount = _clusterGraph.size();
	_layerOf.assign(clusterCount, kNoLayer);

	// Most constrained clusters first: decreasing total weight of their links.
	std::vector<ClusterId> order(clusterCount);
	std::vector<unsigned> weights(clusterCount);
	for(size_t c = 0; c < clusterCount; ++c)
	{
		order[c] = (ClusterId)c;
		weights[c] = _clusterGraph.sumOfWeights(c);
	}
	std::stable_sort(order.begin(), order.end(), [&](ClusterId _a, ClusterId _b) { return weights[_a] > weights[_b]; });

	// Place each cluster in the layer where it conflicts the least with the
	// clusters already placed.
	unsigned remainingConflicts = 0;
	std::vector<unsigned> conflictsPerLayer(_layerCount, 0);
	for(size_t i = 0; i < order.size(); ++i)
	{
		const ClusterId cluster = order[i];
		countConflictsPerLayer(conflictsPerLayer, cluster, _layerOf, _clusterGraph);
		const unsigned layer = leastConflictsLayer(conflictsPerLayer);
		remainingConflicts += conflictsPerLayer[layer];
		_layerOf[cluster] = (LayerId)layer;
	}
	return remainingConflicts;
}

unsigned sumOfConflicts(const ClusterGraph& _clusterGraph)
{
	// Links are stored in both directions: count the link from the smaller id only.
	unsigned conflictsSum = 0;
	for(size_t c = 0; c < _clusterGraph.size(); ++c)
	{
		const std::vector<VTLink>& links = _clusterGraph.links((ClusterId)c);
		for(size_t i = 0; i < links.size(); ++i)
			if(links[i].m_to > c)
				conflictsSum += links[i].m_count;
	}
	return conflictsSum;
}
