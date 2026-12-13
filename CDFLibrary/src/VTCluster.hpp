#ifndef VTCLUSTER_HPP
#define VTCLUSTER_HPP

#include <algorithm>
#include <stdint.h>
#include <vector>

typedef unsigned ClusterId;
typedef uint8_t LayerId;
const LayerId kNoLayer = 0xff;

struct VTLink
{
	ClusterId m_to;
	unsigned m_count;

	VTLink() : m_to(0), m_count(0) {}
	VTLink(ClusterId _to, unsigned _count) : m_to(_to), m_count(_count) {}
};

// Conflict graph between the clusters. Cluster ids are 0 to N-1, so every
// per cluster datum is an array entry; the links of a cluster are kept sorted
// by neighbour id.
struct ClusterGraph
{
	std::vector<std::vector<VTLink> > m_links;

	void reset(size_t _clusterCount)
	{
		m_links.clear();
		m_links.resize(_clusterCount);
	}

	size_t size() const
	{
		return m_links.size();
	}

	const std::vector<VTLink>& links(ClusterId _cluster) const
	{
		return m_links[_cluster];
	}

	// Adds _count to the link from _from to _to, creating it if needed.
	void addLink(ClusterId _from, ClusterId _to, unsigned _count = 1)
	{
		std::vector<VTLink>& list = m_links[_from];
		size_t low = 0, high = list.size();
		while(low < high)
		{
			const size_t mid = (low + high) / 2;
			if(list[mid].m_to < _to)
				low = mid + 1;
			else
				high = mid;
		}
		if(low < list.size() && list[low].m_to == _to)
			list[low].m_count += _count;
		else
			list.insert(list.begin() + low, VTLink(_to, _count));
	}

	bool hasLink(ClusterId _from, ClusterId _to) const
	{
		const std::vector<VTLink>& list = m_links[_from];
		size_t low = 0, high = list.size();
		while(low < high)
		{
			const size_t mid = (low + high) / 2;
			if(list[mid].m_to < _to)
				low = mid + 1;
			else
				high = mid;
		}
		return low < list.size() && list[low].m_to == _to;
	}

	// Total weight of the links of a cluster.
	unsigned sumOfWeights(ClusterId _cluster) const
	{
		unsigned sum = 0;
		const std::vector<VTLink>& list = m_links[_cluster];
		for(size_t i = 0; i < list.size(); ++i)
			sum += list[i].m_count;
		return sum;
	}
};

#endif //VTCLUSTER_HPP
