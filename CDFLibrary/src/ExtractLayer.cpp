#include "stdafx.h"

#include <assert.h>
#include <queue>

#include "ExtractLayer.hpp"

namespace
{
	// Cost of a conflict of weight _weight on layer _layer. The last layer is
	// always opaque: two zones sharing it get a blurred boundary between their
	// colours, not a wrong pixel, so its conflicts cost _lastLayerDivisor times
	// less (ROADMAP B5).
	unsigned conflictCost(unsigned _weight, unsigned _layer, unsigned _layerCount, unsigned _lastLayerDivisor)
	{
		if(_layer + 1 == _layerCount && _lastLayerDivisor > 1)
			return (_weight + _lastLayerDivisor - 1) / _lastLayerDivisor;
		return _weight;
	}

	// Cost of _cluster on _layer: the conflicts with the clusters already there.
	unsigned costOnLayer(ClusterId _cluster, unsigned _layer, const std::vector<LayerId>& _layerOf,
	                     const ClusterGraph& _graph, unsigned _layerCount, unsigned _lastLayerDivisor)
	{
		unsigned cost = 0;
		const std::vector<VTLink>& links = _graph.links(_cluster);
		for(size_t i = 0; i < links.size(); ++i)
			if(_layerOf[links[i].m_to] == _layer)
				cost += conflictCost(links[i].m_count, _layer, _layerCount, _lastLayerDivisor);
		return cost;
	}

	// The most constrained unassigned cluster first (weighted DSATUR): the one
	// touching the most layers already used by its neighbours, then the one
	// whose links to placed clusters weigh the most, then the heaviest one.
	struct Candidate
	{
		unsigned m_saturation;
		unsigned m_placedWeight;
		unsigned m_totalWeight;
		ClusterId m_cluster;
		unsigned m_stamp;

		bool operator<(const Candidate& _other) const
		{
			if(m_saturation != _other.m_saturation) return m_saturation < _other.m_saturation;
			if(m_placedWeight != _other.m_placedWeight) return m_placedWeight < _other.m_placedWeight;
			if(m_totalWeight != _other.m_totalWeight) return m_totalWeight < _other.m_totalWeight;
			return m_cluster > _other.m_cluster;
		}
	};
}

unsigned extractLayers(std::vector<LayerId>& _layerOf, unsigned _layerCount, const ClusterGraph& _clusterGraph,
                       unsigned _lastLayerDivisor)
{
	assert(_layerCount > 0 && _layerCount <= 255);
	const size_t clusterCount = _clusterGraph.size();
	_layerOf.assign(clusterCount, kNoLayer);

	// Per cluster: the number of placed neighbours on every layer (saturation),
	// the weight of its links to placed clusters, the total weight of its links.
	std::vector<std::vector<unsigned> > placedPerLayer(clusterCount, std::vector<unsigned>(_layerCount, 0));
	std::vector<unsigned> saturation(clusterCount, 0), placedWeight(clusterCount, 0), totalWeight(clusterCount, 0);
	std::vector<unsigned> stamp(clusterCount, 0);
	std::priority_queue<Candidate> queue;
	for(ClusterId cluster = 0; cluster < clusterCount; ++cluster)
	{
		const std::vector<VTLink>& links = _clusterGraph.links(cluster);
		for(size_t i = 0; i < links.size(); ++i)
			totalWeight[cluster] += links[i].m_count;
		Candidate candidate = {0, 0, totalWeight[cluster], cluster, 0};
		queue.push(candidate);
	}

	// Place each cluster on the layer where it conflicts the least.
	while(!queue.empty())
	{
		const Candidate candidate = queue.top();
		queue.pop();
		const ClusterId cluster = candidate.m_cluster;
		if(stamp[cluster] != candidate.m_stamp || _layerOf[cluster] != kNoLayer)
			continue;   // an older entry
		unsigned bestLayer = 0, bestCost = costOnLayer(cluster, 0, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor);
		for(unsigned layer = 1; layer < _layerCount; ++layer)
		{
			const unsigned cost = costOnLayer(cluster, layer, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor);
			if(cost < bestCost)
			{
				bestCost = cost;
				bestLayer = layer;
			}
		}
		_layerOf[cluster] = (LayerId)bestLayer;
		const std::vector<VTLink>& links = _clusterGraph.links(cluster);
		for(size_t i = 0; i < links.size(); ++i)
		{
			const ClusterId other = links[i].m_to;
			if(_layerOf[other] != kNoLayer)
				continue;
			if(placedPerLayer[other][bestLayer]++ == 0)
				++saturation[other];
			placedWeight[other] += links[i].m_count;
			Candidate next = {saturation[other], placedWeight[other], totalWeight[other], other, ++stamp[other]};
			queue.push(next);
		}
	}

	// Local search: move a cluster, or swap it with a cluster of another layer,
	// as long as the total cost of the conflicts lowers.
	for(unsigned pass = 0; pass < 32; ++pass)
	{
		bool improved = false;
		for(ClusterId cluster = 0; cluster < clusterCount; ++cluster)
		{
			const unsigned current = _layerOf[cluster];
			const unsigned currentCost = costOnLayer(cluster, current, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor);
			unsigned bestLayer = current, bestCost = currentCost;
			for(unsigned layer = 0; layer < _layerCount; ++layer)
			{
				if(layer == current)
					continue;
				const unsigned cost = costOnLayer(cluster, layer, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor);
				if(cost < bestCost)
				{
					bestCost = cost;
					bestLayer = layer;
				}
			}
			if(bestLayer != current)
			{
				_layerOf[cluster] = (LayerId)bestLayer;
				improved = true;
				continue;
			}
			// Swaps with the placed clusters that block the other layers.
			const std::vector<VTLink>& links = _clusterGraph.links(cluster);
			for(size_t i = 0; i < links.size(); ++i)
			{
				const ClusterId other = links[i].m_to;
				const unsigned otherLayer = _layerOf[other];
				if(otherLayer == current || other < cluster)
					continue;   // each pair once
				const unsigned otherCost = costOnLayer(other, otherLayer, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor);
				_layerOf[cluster] = (LayerId)otherLayer;
				_layerOf[other] = (LayerId)current;
				const int delta = (int)(costOnLayer(cluster, otherLayer, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor)
				                       + costOnLayer(other, current, _layerOf, _clusterGraph, _layerCount, _lastLayerDivisor))
				                  - (int)(currentCost + otherCost);
				if(delta < 0)
				{
					improved = true;
					break;
				}
				_layerOf[cluster] = (LayerId)current;
				_layerOf[other] = (LayerId)otherLayer;
			}
		}
		if(!improved)
			break;
	}

	// Weight of the conflicts left, in links (each pair once).
	unsigned remainingConflicts = 0;
	for(size_t c = 0; c < clusterCount; ++c)
	{
		const std::vector<VTLink>& links = _clusterGraph.links((ClusterId)c);
		for(size_t i = 0; i < links.size(); ++i)
			if(links[i].m_to > c && _layerOf[links[i].m_to] == _layerOf[c])
				remainingConflicts += links[i].m_count;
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
