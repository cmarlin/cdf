#ifndef EXTRACT_VTCLUSTER_HPP
#define EXTRACT_VTCLUSTER_HPP

#include <vector>
#include "VTCluster.hpp"

void extractCluster(ClusterGraph& _clusterGraph, 
		const int _outWidth, const int _outHeight,
		const std::vector<unsigned>& _clusterIds, const unsigned _inWidth, const unsigned _inHeight);

#endif //EXTRACT_VTCLUSTER_HPP