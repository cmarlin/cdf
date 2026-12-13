#include "stdafx.h"

#include <algorithm>
#include <cmath>

#include "Coverage.hpp"

namespace
{
	struct ClusterStat
	{
		unsigned count;
		double sum[3];     // colour sum of the pixels of the cluster (never of the attached clusters)
		bool interior;     // has a pixel whose 4 neighbours are in the cluster
		bool blend;        // attached to another cluster
		bool merged;       // attached as whole pixels (level of a gradient)
		unsigned zone;     // cluster it is attached to (itself when not attached)
		uint8_t coverage;  // coverage of its pixels by the zone they are attached to

		ClusterStat() : count(0), interior(false), blend(false), merged(false), zone(0), coverage(255) { sum[0] = sum[1] = sum[2] = 0.0; }
	};

	const uint64_t kPairShift = 32;

	uint64_t pairKey(unsigned _a, unsigned _b)
	{
		return _a < _b ? ((uint64_t)_a << kPairShift) | _b : ((uint64_t)_b << kPairShift) | _a;
	}

	unsigned zoneRoot(std::vector<ClusterStat>& _stats, unsigned _cluster)
	{
		unsigned root = _cluster;
		while(_stats[root].zone != root)
			root = _stats[root].zone;
		// Path compression.
		while(_stats[_cluster].zone != root)
		{
			const unsigned next = _stats[_cluster].zone;
			_stats[_cluster].zone = root;
			_cluster = next;
		}
		return root;
	}

	// Colour of a zone: mean colour of the pixels of its root cluster.
	void zoneColour(const std::vector<ClusterStat>& _stats, unsigned _zone, double _colour[3])
	{
		const double count = std::max(1u, _stats[_zone].count);
		for(int c = 0; c < 3; ++c)
			_colour[c] = _stats[_zone].sum[c] / count;
	}

	// Largest difference on a channel between two colours.
	double colourGap(const double _a[3], const double _b[3])
	{
		double gap = 0.0;
		for(int c = 0; c < 3; ++c)
			gap = std::max(gap, std::fabs(_a[c] - _b[c]));
		return gap;
	}

	// Coverage of a cluster attached to the zone it is mostly made of (A when
	// _toA, B otherwise), at position _t on AB. A boundary between two zone
	// colours that differ by at most _tolerance carries no visible
	// antialiasing: a cluster between them is a whole pixel of its zone (a
	// level of a gradient, a dithered pixel), not a half covered contour pixel
	// that would move the boundary of both zones by half a pixel.
	uint8_t attachedCoverage(bool _toA, double _t, double _gap, unsigned _tolerance)
	{
		if(_gap <= _tolerance)
			return 255;
		return (uint8_t)std::min(255.0, _toA ? 255.0 * (1.0 - _t) + 0.5 : 255.0 * _t + 0.5);
	}

	// Largest difference on a channel between _p and the point of segment AB
	// closest to it; _t receives the position of that point on AB.
	double blendResidual(const double _p[3], const double _a[3], const double _b[3], double& _t)
	{
		double ab2 = 0.0, ap = 0.0;
		for(int c = 0; c < 3; ++c)
		{
			ab2 += (_b[c] - _a[c]) * (_b[c] - _a[c]);
			ap += (_p[c] - _a[c]) * (_b[c] - _a[c]);
		}
		_t = ab2 > 0.0 ? ap / ab2 : 0.0;
		_t = std::min(std::max(_t, 0.0), 1.0);
		double residual = 0.0;
		for(int c = 0; c < 3; ++c)
			residual = std::max(residual, std::fabs(_p[c] - (_a[c] + _t * (_b[c] - _a[c]))));
		return residual;
	}
}

unsigned extractCoverage(std::vector<ClusterId>& _zoneIdHR, std::vector<uint8_t>& _coverageHR,
                         const uint8_t* _rgba, unsigned _width, unsigned _height,
                         unsigned _texelArea, unsigned _tolerance)
{
	const size_t pixelCount = (size_t)_width * _height;
	unsigned clusterCount = 0;
	for(size_t i = 0; i < pixelCount; ++i)
		clusterCount = std::max(clusterCount, (unsigned)_zoneIdHR[i] + 1);

	std::vector<ClusterStat> stats(clusterCount);
	std::vector<uint64_t> pairs;
	for(unsigned y = 0; y < _height; ++y)
	{
		for(unsigned x = 0; x < _width; ++x)
		{
			const size_t offset = (size_t)y * _width + x;
			const unsigned cluster = _zoneIdHR[offset];
			ClusterStat& stat = stats[cluster];
			stat.zone = cluster;
			++stat.count;
			for(int c = 0; c < 3; ++c)
				stat.sum[c] += _rgba[offset * 4 + c];
			// Interior: the 4 axial neighbours are in the cluster (borders are not interior).
			if(x > 0 && y > 0 && x + 1 < _width && y + 1 < _height
			   && _zoneIdHR[offset - 1] == cluster && _zoneIdHR[offset + 1] == cluster
			   && _zoneIdHR[offset - _width] == cluster && _zoneIdHR[offset + _width] == cluster)
				stat.interior = true;
			// Contacts with the 8 neighbours (half of them, every pair once).
			static const int deltas[4][2] = {{1, 0}, {0, 1}, {1, 1}, {1, -1}};
			for(int d = 0; d < 4; ++d)
			{
				const int nx = (int)x + deltas[d][0], ny = (int)y + deltas[d][1];
				if(nx < 0 || ny < 0 || nx >= (int)_width || ny >= (int)_height)
					continue;
				const unsigned other = _zoneIdHR[(size_t)ny * _width + nx];
				if(other != cluster)
					pairs.push_back(pairKey(cluster, other));
			}
		}
	}

	// Adjacency lists: every pair once.
	std::vector<std::vector<ClusterId> > neighbours(clusterCount);
	if(!pairs.empty())
	{
		std::sort(pairs.begin(), pairs.end());
		size_t unique = 0;
		for(size_t i = 0; i < pairs.size(); ++i)
		{
			if(i > 0 && pairs[i] == pairs[i - 1])
				continue;
			pairs[unique++] = pairs[i];
			const unsigned a = (unsigned)(pairs[i] >> kPairShift), b = (unsigned)pairs[i];
			neighbours[a].push_back(b);
			neighbours[b].push_back(a);
		}
	}

	// A cluster is a possible contour pixel when it is thin: small, or without
	// any interior pixel (a contour line of one constant intermediate colour
	// can be long).
	std::vector<ClusterId> candidates;
	for(unsigned c = 0; c < clusterCount; ++c)
		if(stats[c].count <= _texelArea || !stats[c].interior)
			candidates.push_back(c);
	std::stable_sort(candidates.begin(), candidates.end(),
	                 [&](ClusterId _a, ClusterId _b) { return stats[_a].count < stats[_b].count; });
	// An end that is still a candidate (its root is a candidate that has not
	// been attached yet) is unresolved.
	std::vector<bool> isCandidate(clusterCount, false);
	for(size_t i = 0; i < candidates.size(); ++i)
		isCandidate[candidates[i]] = true;

	// Smallest clusters first. A contour pixel whose ends are not resolved yet
	// is examined again as soon as a neighbouring cluster is attached (worklist).
	std::vector<bool> pending(clusterCount, false);
	std::vector<ClusterId> worklist, nextWorklist;
	for(size_t i = 0; i < candidates.size(); ++i)
	{
		worklist.push_back(candidates[i]);
		pending[candidates[i]] = true;
	}
	unsigned attachedClusters = 0, attachedPixels = 0;
	while(!worklist.empty())
	{
		nextWorklist.clear();
		for(size_t i = 0; i < worklist.size(); ++i)
		{
			const ClusterId cluster = worklist[i];
			pending[cluster] = false;
			if(stats[cluster].blend)
				continue;
			// Ends of the blend: the neighbouring clusters, each taken as the
			// root cluster of what it is attached to (a blurry contour is a
			// chain of intermediate pixels: a pixel may join a neighbour that
			// is not attached yet, and follows it when it moves).
			const std::vector<ClusterId>& links = neighbours[cluster];
			std::vector<unsigned> ends;
			for(size_t n = 0; n < links.size(); ++n)
			{
				const unsigned root = zoneRoot(stats, links[n]);
				if(root == cluster || std::find(ends.begin(), ends.end(), root) != ends.end())
					continue;
				ends.push_back(root);
			}
			double p[3];
			zoneColour(stats, cluster, p);
			double bestResidual = (double)_tolerance + 0.5;   // strictly above the tolerance
			double bestT = 0.0;
			unsigned bestA = 0, bestB = 0;
			bool found = false;
			for(size_t a = 0; a < ends.size(); ++a)
			{
				double colourA[3];
				zoneColour(stats, ends[a], colourA);
				for(size_t b = a + 1; b < ends.size(); ++b)
				{
					double colourB[3];
					zoneColour(stats, ends[b], colourB);
					double t;
					const double residual = blendResidual(p, colourA, colourB, t);
					// t may be 0 or 1: a pixel one unit off a zone colour is a
					// contour pixel of that zone, with a coverage of 1.
					if(residual <= bestResidual)
					{
						found = true;
						bestResidual = residual;
						bestT = t;
						bestA = ends[a];
						bestB = ends[b];
					}
				}
			}
			// Whole pixel attachment (gradient rule). A contour pixel lies
			// between two zone colours that differ by more than the tolerance.
			// The cluster is instead a level of a gradient (or a dithered pixel
			// of one), with no contour to antialias, when:
			// - the best pair of ends differ by at most the tolerance: a
			//   coverage would move the boundary of both zones by half a pixel;
			// - or it is the blend of no pair of ends, but within the tolerance
			//   of a neighbouring zone: left alone, it became a zone of its own,
			//   and a chain of levels ended in zones narrower than a texel
			//   (holes).
			// It joins the neighbouring zone of closest colour, coverage 255.
			// Measured (cdf_bench, f = 4, N = 3): the first case alone changes
			// little and adds holes; with the second, gradient_linear loses all
			// its holes (33.6 % -> 0 %) and Patrick gains 0.9 dB.
			double bestGap = 0.0;   // colour gap between the ends of the best pair
			if(found)
			{
				double colourA[3], colourB[3];
				zoneColour(stats, bestA, colourA);
				zoneColour(stats, bestB, colourB);
				bestGap = colourGap(colourA, colourB);
			}
			const bool merged = found && bestGap <= _tolerance;
			if(merged || !found)
			{
				double closestGap = (double)_tolerance + 0.5;   // strictly above the tolerance
				unsigned bestRoot = cluster;
				for(size_t n = 0; n < links.size(); ++n)
				{
					const unsigned root = zoneRoot(stats, links[n]);
					if(root == cluster)
						continue;
					double colour[3];
					zoneColour(stats, root, colour);
					const double gap = colourGap(p, colour);
					if(gap < closestGap)
					{
						closestGap = gap;
						bestRoot = root;
					}
				}
				// A level between two close zones that is not itself within
				// the tolerance of either: the zone it is mostly made of.
				if(bestRoot == cluster && merged)
					bestRoot = bestT <= 0.5 ? bestA : bestB;
				if(bestRoot != cluster)
				{
					stats[cluster].zone = bestRoot;
					stats[cluster].coverage = 255;
					stats[cluster].merged = true;
					stats[cluster].blend = true;
					++attachedClusters;
					attachedPixels += stats[cluster].count;
					for(size_t n = 0; n < links.size(); ++n)
					{
						const ClusterId other = links[n];
						if(isCandidate[other] && !stats[other].blend && !pending[other])
						{
							pending[other] = true;
							nextWorklist.push_back(other);
						}
					}
					continue;
				}
			}
			if(!found)
				continue;
			// Majority zone and coverage by it (a contour: the pair differs by
			// more than the tolerance, or no neighbour was close enough).
			const bool toA = bestT <= 0.5;
			stats[cluster].zone = toA ? bestA : bestB;
			stats[cluster].coverage = attachedCoverage(toA, bestT, bestGap, _tolerance);
			stats[cluster].blend = true;
			++attachedClusters;
			attachedPixels += stats[cluster].count;
			// Its neighbours may resolve now.
			for(size_t n = 0; n < links.size(); ++n)
			{
				const ClusterId other = links[n];
				if(isCandidate[other] && !stats[other].blend && !pending[other])
				{
					pending[other] = true;
					nextWorklist.push_back(other);
				}
			}
		}
		worklist.swap(nextWorklist);
	}

	// The coverage of a contour pixel is its position between the two zones it
	// separates. Along a chain, a pixel may have been attached with a
	// neighbour that was not attached yet as one of its ends: the position is
	// computed again with the final zones.
	for(size_t i = 0; i < candidates.size(); ++i)
	{
		const ClusterId cluster = candidates[i];
		if(!stats[cluster].blend || stats[cluster].merged)
			continue;
		std::vector<unsigned> ends;
		for(size_t n = 0; n < neighbours[cluster].size(); ++n)
		{
			const unsigned root = zoneRoot(stats, neighbours[cluster][n]);
			if(root != cluster && std::find(ends.begin(), ends.end(), root) == ends.end())
				ends.push_back(root);
		}
		double p[3];
		zoneColour(stats, cluster, p);
		double bestResidual = 1e300, bestT = 0.0;
		unsigned bestA = 0, bestB = 0;
		bool found = false;
		for(size_t a = 0; a < ends.size(); ++a)
		{
			double colourA[3];
			zoneColour(stats, ends[a], colourA);
			for(size_t b = a + 1; b < ends.size(); ++b)
			{
				double colourB[3], t;
				zoneColour(stats, ends[b], colourB);
				const double residual = blendResidual(p, colourA, colourB, t);
				if(residual < bestResidual)
				{
					found = true;
					bestResidual = residual;
					bestT = t;
					bestA = ends[a];
					bestB = ends[b];
				}
			}
		}
		if(!found)
		{
			stats[cluster].coverage = 255;
			continue;
		}
		// It belongs to the zone it is mostly made of.
		const bool toA = bestT <= 0.5;
		double colourA[3], colourB[3];
		zoneColour(stats, bestA, colourA);
		zoneColour(stats, bestB, colourB);
		stats[cluster].coverage = attachedCoverage(toA, bestT, colourGap(colourA, colourB), _tolerance);
		stats[cluster].zone = toA ? bestA : bestB;
	}

	// Number the zones in the order of discovery of their root cluster.
	std::vector<unsigned> zoneIndex(clusterCount, ~0u);
	unsigned zoneCount = 0;
	for(unsigned c = 0; c < clusterCount; ++c)
	{
		const unsigned root = zoneRoot(stats, c);
		if(root == c)
			zoneIndex[c] = zoneCount++;
	}
	_coverageHR.assign(pixelCount, 255);
	for(size_t i = 0; i < pixelCount; ++i)
	{
		const unsigned cluster = _zoneIdHR[i];
		_coverageHR[i] = stats[cluster].coverage;
		_zoneIdHR[i] = zoneIndex[zoneRoot(stats, cluster)];
	}
	return zoneCount;
}
