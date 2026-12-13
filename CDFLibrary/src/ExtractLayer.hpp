#ifndef EXTRACT_LAYER_HPP
#define EXTRACT_LAYER_HPP

#include <vector>

#include "VTCluster.hpp"

// Assignment of the clusters to _layerCount layers (ROADMAP B5). On return,
// _layerOf[cluster] is the layer of every cluster of the graph (every cluster
// gets a layer). Weighted DSATUR first: the most constrained unplaced cluster
// (touching the most layers already used by its neighbours, then the heaviest
// links to placed clusters) goes to the layer where it conflicts the least;
// then a local search moves or swaps clusters while the total cost lowers.
// Conflicts on the last layer, which is always opaque, cost
// _lastLayerDivisor times less (1: no discount). Returns the weight of the
// conflicts left, that is the links whose ends share a layer (undivided).
unsigned extractLayers(std::vector<LayerId>& _layerOf, unsigned _layerCount, const ClusterGraph& _clusterGraph,
                       unsigned _lastLayerDivisor = 4);

// Total weight of the links, each pair of clusters counted once.
unsigned sumOfConflicts(const ClusterGraph& _clusterGraph);

#endif //EXTRACT_LAYER_HPP
