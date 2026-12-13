#ifndef EXTRACT_LAYER_HPP
#define EXTRACT_LAYER_HPP

#include <vector>

#include "VTCluster.hpp"

// Greedy assignment of the clusters to _layerCount layers. On return,
// _layerOf[cluster] is the layer of every cluster of the graph (kNoLayer when
// there are more clusters than layers can take, which cannot happen: every
// cluster gets a layer). Returns the weight of the conflicts left, that is
// the links whose ends share a layer.
unsigned extractLayers(std::vector<LayerId>& _layerOf, unsigned _layerCount, const ClusterGraph& _clusterGraph);

// Total weight of the links, each pair of clusters counted once.
unsigned sumOfConflicts(const ClusterGraph& _clusterGraph);

#endif //EXTRACT_LAYER_HPP
