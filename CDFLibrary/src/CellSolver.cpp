#include "stdafx.h"

#include "CellSolver.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "ExtractCluster.hpp"
#include "ExtractLayer.hpp"
#include "FillArea.hpp"

// Defined in CDFLibrary.cpp (step 1 of the best effort pipeline).
void computePseudoLuminosity(uint8_t* _outC8, const uint8_t* _inRGBA8888, const int _width, const int _height);

namespace
{
	const int kNoOwner = -1;
	const int kUnassigned = -2;   // state of a layer of a cell not yet decided by the search
	const int kMixed = -1;        // state of a layer of a cell: not uniform

	// Squared distance from a point (pixel centre coordinates: the centre of
	// pixel (x, y) is (x, y)) to the square of pixel (_x, _y).
	double pointToPixelSquared(double _px, double _py, int _x, int _y)
	{
		const double dx = std::max(std::fabs(_px - _x) - 0.5, 0.0);
		const double dy = std::max(std::fabs(_py - _y) - 0.5, 0.0);
		return dx * dx + dy * dy;
	}

	int clampi(int _v, int _lo, int _hi) { return std::min(std::max(_v, _lo), _hi); }
}

// ---------------------------------------------------------------------------
// Geometry

bool buildCellProblem(CellProblem& _problem, const std::vector<int>& _zoneOf, unsigned _width, unsigned _height,
                      unsigned _zoneCount, const CellSolverSettings& _settings)
{
	const unsigned f = _settings.factor;
	if(f == 0 || _settings.layers == 0 || _width % f || _height % f || _zoneOf.size() != (size_t)_width * _height)
		return false;
	_problem.width = _width;
	_problem.height = _height;
	_problem.factor = f;
	_problem.layers = _settings.layers;
	_problem.texW = _width / f;
	_problem.texH = _height / f;
	_problem.cellW = _problem.texW + 1;
	_problem.cellH = _problem.texH + 1;
	_problem.zoneCount = _zoneCount;
	_problem.zoneOf = _zoneOf;
	const unsigned tw = _problem.texW, th = _problem.texH, cw = _problem.cellW, ch = _problem.cellH;
	const int half = f / 2;

	// Cells: corners (clamped texel indices) and pixel range.
	_problem.corner.assign((size_t)cw * ch * 4, 0);
	_problem.cellX0.assign((size_t)cw * ch, 0);
	_problem.cellX1.assign((size_t)cw * ch, 0);
	_problem.cellY0.assign((size_t)cw * ch, 0);
	_problem.cellY1.assign((size_t)cw * ch, 0);
	for(unsigned cj = 0; cj < ch; ++cj)
	{
		for(unsigned ci = 0; ci < cw; ++ci)
		{
			const unsigned c = _problem.cellIndex(ci, cj);
			_problem.corner[4 * c + 0] = _problem.texelIndex(std::max((int)ci - 1, 0), std::max((int)cj - 1, 0));
			_problem.corner[4 * c + 1] = _problem.texelIndex(std::min((int)ci, (int)tw - 1), std::max((int)cj - 1, 0));
			_problem.corner[4 * c + 2] = _problem.texelIndex(std::max((int)ci - 1, 0), std::min((int)cj, (int)th - 1));
			_problem.corner[4 * c + 3] = _problem.texelIndex(std::min((int)ci, (int)tw - 1), std::min((int)cj, (int)th - 1));
			_problem.cellX0[c] = std::max((int)(f * ci) - half, 0);
			_problem.cellX1[c] = std::min((int)(f * ci) - half + (int)f, (int)_width);
			_problem.cellY0[c] = std::max((int)(f * cj) - half, 0);
			_problem.cellY1[c] = std::min((int)(f * cj) - half + (int)f, (int)_height);
		}
	}

	// Zones present in every cell (S(C)) and domain of every texel (zones with
	// a pixel in the 3f x 3f box around its centre), by stamping.
	std::vector<int> stamp(_zoneCount, -1);
	_problem.cellZones.assign((size_t)cw * ch, std::vector<int>());
	_problem.texelZones.assign((size_t)tw * th, std::vector<int>());
	for(unsigned cj = 0; cj < ch; ++cj)
	{
		for(unsigned ci = 0; ci < cw; ++ci)
		{
			const unsigned c = _problem.cellIndex(ci, cj);
			std::vector<int>& zones = _problem.cellZones[c];
			for(unsigned y = _problem.cellY0[c]; y < _problem.cellY1[c]; ++y)
			{
				for(unsigned x = _problem.cellX0[c]; x < _problem.cellX1[c]; ++x)
				{
					const int z = _zoneOf[(size_t)y * _width + x];
					if(z < 0 || stamp[z] == (int)c)
						continue;
					stamp[z] = (int)c;
					zones.push_back(z);
				}
			}
		}
	}
	for(unsigned j = 0; j < th; ++j)
	{
		for(unsigned i = 0; i < tw; ++i)
		{
			const unsigned t = _problem.texelIndex(i, j);
			std::vector<int>& zones = _problem.texelZones[t];
			const int x0 = std::max((int)(f * i) - (int)f - half, 0), x1 = std::min((int)(f * i) + (int)f + half + (int)f, (int)_width);
			const int y0 = std::max((int)(f * j) - (int)f - half, 0), y1 = std::min((int)(f * j) + (int)f + half + (int)f, (int)_height);
			for(int y = y0; y < y1; ++y)
			{
				for(int x = x0; x < x1; ++x)
				{
					const int z = _zoneOf[(size_t)y * _width + x];
					if(z < 0 || stamp[z] == (int)t)
						continue;
					stamp[z] = (int)t;
					zones.push_back(z);
				}
			}
		}
	}
	_problem.cellZoneOffset.assign((size_t)cw * ch + 1, 0);
	for(size_t c = 0; c < (size_t)cw * ch; ++c)
		_problem.cellZoneOffset[c + 1] = _problem.cellZoneOffset[c] + _problem.cellZones[c].size();
	_problem.shapeOk.assign(_problem.cellZoneOffset[(size_t)cw * ch], 0);

	// Activity of every texel for the zones of its domain: active when the
	// centre is within beta of the square of a pixel of the zone.
	_problem.active.assign((size_t)tw * th * _zoneCount, 0);
	_problem.activeCount.assign((size_t)tw * th, 0);
	const double beta = _settings.activityRadius;
	const int reach = (int)std::floor(beta + 1.0);
	for(unsigned j = 0; j < th; ++j)
	{
		for(unsigned i = 0; i < tw; ++i)
		{
			const unsigned t = _problem.texelIndex(i, j);
			const std::vector<int>& zones = _problem.texelZones[t];
			if(zones.empty())
				continue;
			// Texel centre in pixel centre coordinates (pixel x spans
			// [x - 1/2, x + 1/2]): the centre of texel i is at f * i + f / 2 - 1/2.
			const double cx = (double)(f * i) + f / 2.0 - 0.5, cy = (double)(f * j) + f / 2.0 - 0.5;
			const int px = (int)std::floor(cx), py = (int)std::floor(cy);
			for(int y = py - reach; y <= py + reach; ++y)
			{
				for(int x = px - reach; x <= px + reach; ++x)
				{
					const int z = _zoneOf[(size_t)clampi(y, 0, (int)_height - 1) * _width + clampi(x, 0, (int)_width - 1)];
					if(z < 0)
						continue;
					for(size_t k = 0; k < zones.size(); ++k)
					{
						if(zones[k] != z || _problem.active[(size_t)t * _zoneCount + z])
							continue;
						if(pointToPixelSquared(cx, cy, x, y) <= beta * beta + 1e-9)
						{
							_problem.active[(size_t)t * _zoneCount + z] = 1;
							++_problem.activeCount[t];
						}
					}
				}
			}
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// Rule (b): the field of a zone against its bilinear interpolation in a cell

namespace
{
	// Signed distance of a point to the zone _z (pixel centre coordinates):
	// positive inside the square of a pixel of the zone (distance to the
	// nearest other pixel), negative outside (distance to the nearest pixel of
	// the zone). Only the pixels within _reach are examined: the magnitude is
	// capped at _reach, which is far beyond the tolerance.
	double signedDistance(const CellProblem& _problem, double _px, double _py, int _z, int _reach)
	{
		const int w = (int)_problem.width, h = (int)_problem.height;
		const int roundX = (int)std::floor(_px + 0.5), roundY = (int)std::floor(_py + 0.5);
		const bool inside = roundX >= 0 && roundY >= 0 && roundX < w && roundY < h
		                    && _problem.zoneOf[(size_t)roundY * w + roundX] == _z;
		const int cx = (int)std::floor(_px), cy = (int)std::floor(_py);
		const int x0 = std::max(cx - _reach, 0), x1 = std::min(cx + _reach + 1, w);
		const int y0 = std::max(cy - _reach, 0), y1 = std::min(cy + _reach + 1, h);
		// Inside: distance to the nearest pixel of another zone; outside:
		// distance to the nearest pixel of the zone.
		const bool wantSame = !inside;
		double best = 1e30;
		for(int y = y0; y < y1; ++y)
		{
			for(int x = x0; x < x1; ++x)
			{
				if((_problem.zoneOf[(size_t)y * w + x] == _z) != wantSame)
					continue;
				const double d = pointToPixelSquared(_px, _py, x, y);
				if(d < best)
					best = d;
			}
		}
		if(inside)
			return best > 1e29 ? (double)_reach : std::min(std::sqrt(best), (double)_reach);
		return best > 1e29 ? -(double)_reach : -std::sqrt(best);
	}
}

bool shapeOk(const CellProblem& _problem, unsigned _cell, unsigned _zone, const CellSolverSettings& _settings)
{
	const std::vector<int>& zones = _problem.cellZones[_cell];
	size_t pos = zones.size();
	for(size_t i = 0; i < zones.size(); ++i)
		if(zones[i] == (int)_zone)
			pos = i;
	// Present zones are cached; a zone absent from the cell (imposed by the
	// closure of a neighbour) is checked without cache.
	const bool cached = pos != zones.size();
	const size_t cacheIndex = _problem.cellZoneOffset[_cell] + pos;
	if(cached && _problem.shapeOk[cacheIndex] != 0)
		return _problem.shapeOk[cacheIndex] == 1;

	const unsigned f = _problem.factor, tw = _problem.texW;
	const unsigned* corner = &_problem.corner[4 * _cell];
	const int reach = 3 * (int)f + 1;
	bool activeCorner = false;
	double value[4], cx[4], cy[4];
	for(unsigned k = 0; k < 4; ++k)
	{
		const unsigned t = corner[k];
		cx[k] = (double)(f * (t % tw)) + f / 2.0 - 0.5;   // pixel centre coordinates
		cy[k] = (double)(f * (t / tw)) + f / 2.0 - 0.5;
		if(_problem.isActive(t, _zone))
			activeCorner = true;
		value[k] = signedDistance(_problem, cx[k], cy[k], (int)_zone, reach);
	}
	bool ok = true;
	if(activeCorner)
	{
		// Bilinear interpolation between the corner centres, as the decoder
		// does (a border stripe interpolates between a clamped corner and itself).
		for(unsigned y = _problem.cellY0[_cell]; y < _problem.cellY1[_cell] && ok; ++y)
		{
			for(unsigned x = _problem.cellX0[_cell]; x < _problem.cellX1[_cell]; ++x)
			{
				const double u = cx[1] > cx[0] ? ((double)x - cx[0]) / (cx[1] - cx[0]) : 0.0;
				const double v = cy[2] > cy[0] ? ((double)y - cy[0]) / (cy[2] - cy[0]) : 0.0;
				const double top = value[0] + (value[1] - value[0]) * u;
				const double bottom = value[2] + (value[3] - value[2]) * u;
				const double interpolated = top + (bottom - top) * v;
				const double exact = signedDistance(_problem, x, y, (int)_zone, reach);
				// The value only matters near the boundary: farther than the
				// antialiasing band on both sides, the layer is saturated
				// (opaque or transparent) whatever the field says.
				const double band = _settings.activityRadius + 0.5;
				if((std::fabs(exact) <= band || std::fabs(interpolated) <= band)
				   && std::fabs(interpolated - exact) > _settings.shapeTolerance + 1e-9)
					ok = false;
			}
		}
	}
	if(cached)
		_problem.shapeOk[cacheIndex] = ok ? 1 : 2;
	return ok;
}

// ---------------------------------------------------------------------------
// Rules of a cell on an owner table

// Zone of which the layer _layer of _cell is uniform on an owner table, or
// -1 when the layer is empty (no owned corner: transparent) and -2 when it
// is mixed. A texel is owned only when it is active for its owner (inactive
// texels belong to nobody: they are transparent whatever their value), so
// the layer is uniform of Z when its owned corners all belong to Z, no
// other zone is owned, and every corner active for Z is owned by Z.
int uniformZone(const CellProblem& _problem, const std::vector<int>& _owners, unsigned _cell, unsigned _layer)
{
	const unsigned tw = _problem.texW, th = _problem.texH;
	const unsigned* corner = &_problem.corner[4 * _cell];
	int zone = -1;
	for(unsigned q = 0; q < 4; ++q)
	{
		const int o = _owners[(size_t)_layer * tw * th + corner[q]];
		if(o < 0)
			continue;
		if(zone >= 0 && o != zone)
			return -2;
		zone = o;
	}
	if(zone < 0)
		return -1;
	for(unsigned q = 0; q < 4; ++q)
		if(_owners[(size_t)_layer * tw * th + corner[q]] < 0 && _problem.isActive(corner[q], (unsigned)zone))
			return -2;   // an active corner of the zone left to nobody
	return zone;
}

unsigned checkCellRules(const CellProblem& _problem, const std::vector<int>& _owners, unsigned _cell,
                        const CellSolverSettings& _settings, unsigned* _ruleA, unsigned* _ruleB, unsigned* _ruleC,
                        unsigned* _ruleD)
{
	const unsigned N = _problem.layers, th = _problem.texH, tw = _problem.texW;
	const unsigned* corner = &_problem.corner[4 * _cell];
	const std::vector<int>& zones = _problem.cellZones[_cell];
	std::vector<char> served(zones.size(), 0), servedFront(zones.size(), 0);
	bool ruleB = false, ruleD = false;
	for(unsigned k = 0; k < N; ++k)
	{
		const int u = uniformZone(_problem, _owners, _cell, k);
		if(u >= 0)
		{
			for(size_t i = 0; i < zones.size(); ++i)
			{
				if(zones[i] != u)
					continue;
				served[i] = 1;
				if(k + 1 < N)
					servedFront[i] = 1;
				if(_settings.checkShape && !shapeOk(_problem, _cell, (unsigned)u, _settings))
					ruleB = true;
			}
		}
		else if(k + 1 < N && u == -2)
			ruleD = true;   // (d): a mixed front layer owns an active corner
	}
	// (c): the last layer is uniform of a zone present, or every zone present
	// is served by a front layer.
	const int last = uniformZone(_problem, _owners, _cell, N - 1);
	bool lastPresent = false;
	if(last >= 0)
		for(size_t i = 0; i < zones.size(); ++i)
			if(zones[i] == last)
				lastPresent = true;
	bool ruleA = false, allFront = true;
	for(size_t i = 0; i < zones.size(); ++i)
	{
		if(!served[i])
			ruleA = true;
		if(!servedFront[i])
			allFront = false;
	}
	const bool ruleC = !lastPresent && !allFront;
	unsigned violated = 0;
	if(ruleA) { ++violated; if(_ruleA) ++*_ruleA; }
	if(ruleB) { ++violated; if(_ruleB) ++*_ruleB; }
	if(ruleC) { ++violated; if(_ruleC) ++*_ruleC; }
	if(ruleD) { ++violated; if(_ruleD) ++*_ruleD; }
	return violated;
}

// ---------------------------------------------------------------------------
// Initial projection: the greedy layers of the best effort pipeline

bool greedyLayerOf(std::vector<unsigned>& _layerOf, const uint8_t* _rgba, unsigned _width, unsigned _height,
                   unsigned _factor, unsigned _layers)
{
	if(_factor == 0 || _width % _factor || _height % _factor || _layers == 0 || _layers >= 0xff)
		return false;
	std::vector<uint8_t> luminosity((size_t)_width * _height);
	computePseudoLuminosity(&luminosity[0], _rgba, (int)_width, (int)_height);
	std::vector<ClusterId> clusterId((size_t)_width * _height);
	const unsigned clusterCount = tagCluster(&clusterId[0], &luminosity[0], (int)_width, (int)_height);
	ClusterGraph graph;
	extractCluster(graph, _width / _factor, _height / _factor, clusterId, _width, _height);
	std::vector<LayerId> layerOf;
	extractLayers(layerOf, _layers, graph);
	_layerOf.assign(clusterCount, 0xff);
	for(unsigned z = 0; z < clusterCount && z < layerOf.size(); ++z)
		_layerOf[z] = layerOf[z];
	return true;
}

// ---------------------------------------------------------------------------
// The search

namespace
{
	struct Search
	{
		const CellProblem& problem;
		const CellSolverSettings& settings;
		std::vector<int> owners;              // current owner table
		std::vector<int> state;               // cellW * cellH * N: kUnassigned, kMixed or a zone
		std::vector<int> initialState;        // same, from the initial table (kept by the cells outside the component)
		std::vector<unsigned> cells;          // component cells in raster order
		std::vector<int> position;            // per cell: index in cells, -1 outside the component
		std::vector<std::pair<size_t, int> > ownerLog, stateLog;
		std::vector<unsigned> grown;           // cells added to the component by the closure (to undo)
		std::vector<unsigned char> wasConflict; // per cell: violating on the reference table (another component's business)
		unsigned steps;
		bool limited;
		size_t deepest;                  // largest index reached by the search
		std::vector<unsigned> area;     // cells touched at that point (conflict area)

		Search(const CellProblem& _problem, const CellSolverSettings& _settings, const std::vector<int>& _initialOwners)
		    : problem(_problem), settings(_settings), owners(_initialOwners), limited(false), steps(0), deepest(0) {}

		size_t cellCount() const { return (size_t)problem.cellW * problem.cellH; }
		size_t stateIndex(unsigned _cell, unsigned _layer) const { return (size_t)_layer * problem.cellW * problem.cellH + _cell; }
		// Adds the 8 neighbours of a cell (and itself) valid in the grid, once.
		void queueNeighbours(unsigned _ci, unsigned _cj, std::vector<unsigned char>& _seen, std::vector<unsigned>& _queue)
		{
			const unsigned cw = problem.cellW, ch = problem.cellH;
			for(int dj = -1; dj <= 1; ++dj)
				for(int di = -1; di <= 1; ++di)
				{
					const int ni = (int)_ci + di, nj = (int)_cj + dj;
					if(ni < 0 || nj < 0 || ni >= (int)cw || nj >= (int)ch)
						continue;
					const unsigned n = problem.cellIndex((unsigned)ni, (unsigned)nj);
					if(_seen[n])
						continue;
					_seen[n] = 1;
					_queue.push_back(n);
				}
		}
		size_t ownerIndex(unsigned _layer, unsigned _texel) const { return (size_t)_layer * problem.texW * problem.texH + _texel; }
		bool fullyAssigned(unsigned _cell) const;
		// Makes a cell outside the component a variable (grown by the
		// closure or released): its layers become unassigned and the owners
		// its initial uniform layers had claimed are released, unless
		// another uniform cell around the texel still imposes them.
		void growCell(unsigned _cell);

		// Sets the layer of a cell to the uniform zone, with the 3 x 3 closure
		// of (d): an active corner forces the same state on the three other
		// cells around it (a cell already decided must have it).
		bool forceUniform(unsigned _cell, unsigned _layer, int _zone);
		bool setMixed(unsigned _cell, unsigned _layer);
		bool apply(unsigned _cell, const std::vector<int>& _choice, const std::vector<unsigned>& _layersToAssign);
		void undo(size_t _ownerMark, size_t _stateMark, size_t _grownMark);
		bool dfs(size_t _index);
		bool run(const std::vector<unsigned>& _cells);
	};

	bool Search::fullyAssigned(unsigned _cell) const
	{
		for(unsigned k = 0; k < settings.layers; ++k)
			if(state[stateIndex(_cell, k)] == kUnassigned)
				return false;
		return true;
	}

	bool Search::forceUniform(unsigned _cell, unsigned _layer, int _zone)
	{
		const int current = state[stateIndex(_cell, _layer)];
		if(current == _zone)
			return true;
		if(current != kUnassigned)
		{
			return false;   // a layer serves one zone around each of its texels
		}
		stateLog.push_back(std::make_pair(stateIndex(_cell, _layer), current));
		state[stateIndex(_cell, _layer)] = _zone;
		const unsigned tw = problem.texW, th = problem.texH, cw = problem.cellW, ch = problem.cellH;
		for(unsigned q = 0; q < 4; ++q)
		{
			const unsigned t = problem.corner[4 * _cell + q];
			const size_t oi = ownerIndex(_layer, t);
			if(!problem.isActive(t, (unsigned)_zone))
			{
				// Inactive for the zone: transparent, so the corner must not
				// carry another zone in this layer (visible there). The cells
				// around that are uniform, in this layer, of the owner need
				// the corner when it is active for them: they cannot keep
				// their state. A cell already decided (component or closure
				// of this choice) makes the choice impossible; any other cell
				// becomes a variable and is assigned again, in another layer.
				const int other = owners[oi];
				if(other < 0)
					continue;
				const int i0 = (int)(t % tw), j0 = (int)(t / tw);
				for(int cj = j0; cj <= j0 + 1; ++cj)
					for(int ci = i0; ci <= i0 + 1; ++ci)
					{
						if(ci < 0 || cj < 0 || ci >= (int)cw || cj >= (int)ch)
							continue;
						const unsigned d = problem.cellIndex((unsigned)ci, (unsigned)cj);
						if(d == _cell || state[stateIndex(d, _layer)] != other)
							continue;
						if(position[d] >= 0)
							return false;
						growCell(d);
					}
				// No cell imposes the owner any more (an owner without a
				// uniform cell around it is a leftover): the corner belongs
				// to nobody.
				if(owners[oi] >= 0)
				{
					ownerLog.push_back(std::make_pair(oi, owners[oi]));
					owners[oi] = kNoOwner;
				}
				continue;
			}
			if(owners[oi] != _zone)
			{
				ownerLog.push_back(std::make_pair(oi, owners[oi]));
				owners[oi] = _zone;
			}
			// Active and owned: the (up to four) cells around the texel.
			if(limited)
				return false;
			const int i = (int)(t % tw), j = (int)(t / tw);
			for(int cj = j; cj <= j + 1; ++cj)
			{
				for(int ci = i; ci <= i + 1; ++ci)
				{
					if(ci < 0 || cj < 0 || ci >= (int)cw || cj >= (int)ch)
						continue;
					const unsigned d = problem.cellIndex((unsigned)ci, (unsigned)cj);
					if(d == _cell)
						continue;
					if(position[d] < 0)
					{
						if(state[stateIndex(d, _layer)] == _zone)
							continue;
						// The component grows along the closure: the cell
						// becomes a variable and is forced like the others.
						growCell(d);
						}
					if(!forceUniform(d, _layer, _zone))
						return false;
				}
			}
		}
		return true;
	}

	bool Search::apply(unsigned _cell, const std::vector<int>& _choice, const std::vector<unsigned>& _layers)
	{
		const size_t ownerMark = ownerLog.size(), stateMark = stateLog.size(), grownMark = grown.size();
		for(size_t i = 0; i < _layers.size(); ++i)
		{
			const unsigned k = _layers[i];
			if(_choice[i] >= 0)
			{
				if(!forceUniform(_cell, k, _choice[i]) || limited)
				{
					undo(ownerMark, stateMark, grownMark);
					return false;
				}
			}
			else if(!setMixed(_cell, k))
			{
				undo(ownerMark, stateMark, grownMark);
				return false;
			}
		}
		// Every fully assigned cell whose rules may have changed must satisfy
		// them: the cells around the texels whose owner changed, the cells
		// whose state changed, and their 8 neighbours (a decided cell can
		// become uniform, or stop being so, when a shared texel is claimed).
		const unsigned cw = problem.cellW, ch = problem.cellH;
		const unsigned tw = problem.texW, th = problem.texH;
		std::vector<unsigned char> seen(cellCount(), 0);
		std::vector<unsigned> recheck;
		for(size_t i = ownerMark; i < ownerLog.size(); ++i)
		{
			const unsigned t = (unsigned)(ownerLog[i].first % ((size_t)tw * th));
			const int i0 = (int)(t % tw), j0 = (int)(t / tw);
			for(int cj = j0; cj <= j0 + 1; ++cj)
				for(int ci = i0; ci <= i0 + 1; ++ci)
					queueNeighbours((unsigned)ci, (unsigned)cj, seen, recheck);
		}
		for(size_t i = stateMark; i < stateLog.size(); ++i)
		{
			const unsigned c = (unsigned)(stateLog[i].first % ((size_t)cw * ch));
			queueNeighbours(c % cw, c / cw, seen, recheck);
		}
		for(size_t i = 0; i < recheck.size(); ++i)
		{
			const unsigned n = recheck[i];
			if(!fullyAssigned(n))
				continue;   // not yet decided: checked when it is
			// A cell outside the component that was already violating on
			// the reference table belongs to another component: it is
			// solved after this one, from the table this one produces.
			if(position[n] < 0 && wasConflict[n])
				continue;
			if(checkCellRules(problem, owners, n, settings) != 0)
			{
				undo(ownerMark, stateMark, grownMark);
				return false;
			}
		}
		return true;
	}

	// Layer _layer of _cell is not uniform: its corners belong to nobody,
	// unless a cell around them is uniform of a zone in this layer (the
	// agreement rule); the closure of (d) then already forced this cell.
	void Search::growCell(unsigned _cell)
{
	if(cells.size() >= settings.maxGrownCells)
		limited = true;   // the callers stop at the next check
	grown.push_back(_cell);
	position[_cell] = (int)cells.size();
	cells.push_back(_cell);
	for(unsigned k = 0; k < settings.layers; ++k)
	{
		stateLog.push_back(std::make_pair(stateIndex(_cell, k), state[stateIndex(_cell, k)]));
		state[stateIndex(_cell, k)] = kUnassigned;
	}
	// Release the owners claimed by its former uniform layers.
	const unsigned tw = problem.texW, th = problem.texH, cw = problem.cellW, ch = problem.cellH;
	for(unsigned k = 0; k < settings.layers; ++k)
		for(unsigned q = 0; q < 4; ++q)
		{
			const unsigned t = problem.corner[4 * _cell + q];
			int imposed = kNoOwner;
			const int i = (int)(t % tw), j = (int)(t / tw);
			for(int cj = j; cj <= j + 1 && imposed < 0; ++cj)
				for(int ci = i; ci <= i + 1; ++ci)
				{
					if(ci < 0 || cj < 0 || ci >= (int)cw || cj >= (int)ch)
						continue;
					const int st = state[stateIndex(problem.cellIndex((unsigned)ci, (unsigned)cj), k)];
					if(st >= 0 && problem.isActive(t, (unsigned)st))
					{
						imposed = st;
						break;
					}
				}
			const size_t oi = ownerIndex(k, t);
			if(owners[oi] != imposed)
			{
				ownerLog.push_back(std::make_pair(oi, owners[oi]));
				owners[oi] = imposed;
			}
		}
}

bool Search::setMixed(unsigned _cell, unsigned _layer)
{
		stateLog.push_back(std::make_pair(stateIndex(_cell, _layer), state[stateIndex(_cell, _layer)]));
		state[stateIndex(_cell, _layer)] = kMixed;
		const unsigned tw = problem.texW, th = problem.texH, cw = problem.cellW, ch = problem.cellH;
		for(unsigned q = 0; q < 4; ++q)
		{
			const unsigned t = problem.corner[4 * _cell + q];
			const int i = (int)(t % tw), j = (int)(t / tw);
			for(int cj = j; cj <= j + 1; ++cj)
				for(int ci = i; ci <= i + 1; ++ci)
				{
					if(ci < 0 || cj < 0 || ci >= (int)cw || cj >= (int)ch)
						continue;
					const unsigned d = problem.cellIndex((unsigned)ci, (unsigned)cj);
					if(d == _cell)
						continue;
					const int st = state[stateIndex(d, _layer)];
					if(st < 0 || !problem.isActive(t, (unsigned)st))
						continue;
					// d is uniform, in this layer, of a zone active at t: it
					// needs t, the mixed layer forbids it. A cell already
					// decided (component or closure of this choice) makes the
					// choice impossible; any other cell becomes a variable and
					// will be assigned again, possibly in another layer.
					if(position[d] >= 0)
						return false;
					growCell(d);
				}
			// Nobody imposes an owner any more: the corner belongs to nobody.
			const size_t oi = ownerIndex(_layer, t);
			if(owners[oi] >= 0)
			{
				ownerLog.push_back(std::make_pair(oi, owners[oi]));
				owners[oi] = kNoOwner;
			}
		}
		return true;
	}

void Search::undo(size_t _ownerMark, size_t _stateMark, size_t _grownMark)
	{
		while(ownerLog.size() > _ownerMark)
		{
			owners[ownerLog.back().first] = ownerLog.back().second;
			ownerLog.pop_back();
		}
		while(stateLog.size() > _stateMark)
		{
			state[stateLog.back().first] = stateLog.back().second;
			stateLog.pop_back();
		}
		while(grown.size() > _grownMark)
		{
			position[grown.back()] = -1;
			cells.pop_back();
			grown.pop_back();
		}
	}

	bool Search::dfs(size_t _index)
	{
		if(limited)
			return false;
		if(++steps > settings.maxSearchSteps)
		{
			limited = true;
			return false;
		}
		if(_index >= cells.size())
			return true;
		if(_index >= deepest)
		{
			deepest = _index + 1;
			area = cells;
		}
		const unsigned cell = cells[_index];
		if(fullyAssigned(cell))   // forced by the closure of an earlier cell
		{
			if(checkCellRules(problem, owners, cell, settings) != 0)
			{
				return false;
			}
			return dfs(_index + 1);
		}
		const unsigned N = settings.layers;
		// (a) needs one layer per zone present: more zones than layers
		// makes the cell unsolvable by itself, whatever the neighbours do.
		if(problem.cellZones[cell].size() > N)
			return false;
		// Likewise, the zones active at a corner of the cell are all
		// present in the cells around it and need one layer each (d).
		for(unsigned q = 0; q < 4; ++q)
			if(problem.activeCount[problem.corner[4 * cell + q]] > N)
				return false;
		std::vector<unsigned> layers;
		for(unsigned k = 0; k < N; ++k)
			if(state[stateIndex(cell, k)] == kUnassigned)
				layers.push_back(k);
		// Candidates per layer: the zones of the cell allowed by (b), largest
		// first, then "not uniform".
		// A cell may have to be uniform of a zone absent from it (transparent
		// there) when a neighbour's closure imposes it: the zones active at
		// one of its corners are offered too, after the present zones.
		std::vector<int> offered = problem.cellZones[cell];
		for(unsigned q = 0; q < 4; ++q)
		{
			const unsigned t = problem.corner[4 * cell + q];
			const std::vector<int>& domain = problem.texelZones[t];
			for(size_t d = 0; d < domain.size(); ++d)
			{
				if(!problem.isActive(t, (unsigned)domain[d]))
					continue;
				if(std::find(offered.begin(), offered.end(), domain[d]) == offered.end())
					offered.push_back(domain[d]);
			}
		}
		std::vector<std::vector<int> > options(layers.size());
		for(size_t i = 0; i < layers.size(); ++i)
		{
			for(size_t z = 0; z < offered.size(); ++z)
				if(!settings.checkShape || shapeOk(problem, cell, (unsigned)offered[z], settings))
					options[i].push_back(offered[z]);
			options[i].push_back(kMixed);
		}
		// Enumerate the product, the initial state of the cell first.
		std::vector<int> choice(layers.size(), 0);
		std::vector<int> initial(layers.size(), kMixed);
		for(size_t i = 0; i < layers.size(); ++i)
		{
			const int s = initialState[stateIndex(cell, layers[i])];
			initial[i] = s >= 0 ? s : kMixed;
		}
		std::vector<std::vector<int> > combos;
		std::vector<int> current(layers.size(), 0);
		for(;;)
		{
			std::vector<int> combo(layers.size());
			for(size_t i = 0; i < layers.size(); ++i)
				combo[i] = options[i][current[i]];
			combos.push_back(combo);
			size_t i = 0;
			for(; i < layers.size(); ++i)
			{
				if(++current[i] < options[i].size())
					break;
				current[i] = 0;
			}
			if(i == layers.size())
				break;
		}
		for(size_t i = 0; i < combos.size(); ++i)
			if(combos[i] == initial)
			{
				combos.erase(combos.begin() + i);
				combos.insert(combos.begin(), initial);
				break;
			}
		for(size_t i = 0; i < combos.size(); ++i)
		{
			const size_t ownerMark = ownerLog.size(), stateMark = stateLog.size(), grownMark = grown.size();
			const bool ok = apply(cell, combos[i], layers);
			if(ok && dfs(_index + 1))
				return true;
			// A failed choice, or a subtree that failed below an accepted
			// one, is undone before the next combination (no-op when apply
			// already undid its own changes).
			undo(ownerMark, stateMark, grownMark);
			if(limited)
				return false;
		}
		return false;
	}

	bool Search::run(const std::vector<unsigned>& _cells)
	{
		grown.clear();
		deepest = 0;
		area.clear();
		const size_t cellCount = (size_t)problem.cellW * problem.cellH;
		wasConflict.assign(cellCount, 0);
		for(size_t c = 0; c < cellCount; ++c)
			wasConflict[c] = checkCellRules(problem, owners, (unsigned)c, settings) != 0;
		state.assign(cellCount * settings.layers, kUnassigned);
		initialState.assign(cellCount * settings.layers, kMixed);
		for(size_t c = 0; c < cellCount; ++c)
			for(unsigned k = 0; k < settings.layers; ++k)
			{
				const int u = uniformZone(problem, owners, (unsigned)c, k);
				initialState[stateIndex((unsigned)c, k)] = u >= 0 ? u : kMixed;
			}
		state = initialState;
		position.assign(cellCount, -1);
		cells = _cells;
		for(size_t i = 0; i < cells.size(); ++i)
		{
			position[cells[i]] = (int)i;
			for(unsigned k = 0; k < settings.layers; ++k)
				state[stateIndex(cells[i], k)] = kUnassigned;
		}
		return dfs(0);
	}
}

// ---------------------------------------------------------------------------

bool solveCells(CellSolverReport& _report, std::vector<int>& _owners, const CellProblem& _problem,
                const std::vector<unsigned>& _layerOf, const CellSolverSettings& _settings)
{
	const unsigned tw = _problem.texW, th = _problem.texH, cw = _problem.cellW, ch = _problem.cellH;
	const unsigned N = _settings.layers;
	if(_problem.factor != _settings.factor || _problem.layers != N || N == 0 || _layerOf.size() < _problem.zoneCount)
		return false;   // the problem must have been built for these settings
	const size_t texelCount = (size_t)tw * th, cellCount = (size_t)cw * ch;

	// Initial projection: owner(k, t) is the zone of layer k with the most
	// pixels in the window of t (ties: the smallest id), or nobody.
	std::vector<int> initial((size_t)N * texelCount, kNoOwner);
	{
		std::vector<unsigned> count(_problem.zoneCount, 0), seen(_problem.zoneCount, 0);
		for(unsigned j = 0; j < th; ++j)
		{
			for(unsigned i = 0; i < tw; ++i)
			{
				const unsigned t = _problem.texelIndex(i, j);
				const unsigned tag = t + 1;
				const int half = _problem.factor / 2;
				const int x0 = std::max((int)(_problem.factor * i) - half, 0), x1 = std::min((int)(_problem.factor * i) - half + 2 * (int)_problem.factor, (int)_problem.width);
				const int y0 = std::max((int)(_problem.factor * j) - half, 0), y1 = std::min((int)(_problem.factor * j) - half + 2 * (int)_problem.factor, (int)_problem.height);
				for(int y = y0; y < y1; ++y)
					for(int x = x0; x < x1; ++x)
					{
						const int z = _problem.zoneOf[(size_t)y * _problem.width + x];
						if(z < 0)
							continue;
						if(seen[z] != tag)
						{
							seen[z] = tag;
							count[z] = 0;
						}
						++count[z];
					}
				for(unsigned k = 0; k < N; ++k)
				{
					int best = kNoOwner;
					unsigned bestCount = 0;
					for(size_t d = 0; d < _problem.texelZones[t].size(); ++d)
					{
						const int z = _problem.texelZones[t][d];
						if(_layerOf[z] != k || seen[z] != tag)
							continue;
						if(best < 0 || count[z] > bestCount)
						{
							best = z;
							bestCount = count[z];
						}
					}
					// Only active texels are owned: an inactive texel is
							// transparent for every zone and belongs to nobody.
							initial[(size_t)k * texelCount + t] = (best >= 0 && _problem.isActive(t, (unsigned)best)) ? best : kNoOwner;
				}
			}
		}
	}

	// Conflicting cells on the initial table, grouped in 8-connected components.
	_report = CellSolverReport();
	_report.cellStatus.assign(cellCount, 0);
	_report.searchSteps = 0;
	_report.shapeFailures = 0;
	std::vector<unsigned> conflict;
	for(size_t c = 0; c < cellCount; ++c)
	{
		unsigned a = 0, b = 0, cc = 0, d = 0;
		if(checkCellRules(_problem, initial, (unsigned)c, _settings, &a, &b, &cc, &d) == 0)
			continue;
		conflict.push_back((unsigned)c);
		_report.ruleA += a != 0;
		_report.ruleB += b != 0;
		_report.ruleC += cc != 0;
		_report.ruleD += d != 0;
		_report.cellStatus[c] = 3;
	}
	_report.cellCount = (unsigned)cellCount;
	_report.initialConflictCells = _report.conflictCellCount = (unsigned)conflict.size();
	std::vector<int> componentOf(cellCount, -1);
	std::vector<unsigned> stack;
	for(size_t i = 0; i < conflict.size(); ++i)
	{
		if(componentOf[conflict[i]] >= 0)
			continue;
		const int id = (int)_report.kernels.size();
		std::vector<unsigned> cells;
		stack.push_back(conflict[i]);
		componentOf[conflict[i]] = id;
		while(!stack.empty())
		{
			const unsigned c = stack.back();
			stack.pop_back();
			cells.push_back(c);
			const int ci = (int)(c % cw), cj = (int)(c / cw);
			for(int dj = -1; dj <= 1; ++dj)
				for(int di = -1; di <= 1; ++di)
				{
					const int ni = ci + di, nj = cj + dj;
					if(ni < 0 || nj < 0 || ni >= (int)cw || nj >= (int)ch)
						continue;
					const unsigned n = _problem.cellIndex((unsigned)ni, (unsigned)nj);
					if(_report.cellStatus[n] != 3 || componentOf[n] >= 0)
						continue;
					componentOf[n] = id;
					stack.push_back(n);
				}
		}
		std::sort(cells.begin(), cells.end());
		++_report.componentCount;

		Search search(_problem, _settings, initial);
		const bool solved = search.run(cells);
		_report.searchSteps += search.steps;
		Kernel kernel;
		kernel.searchLimited = search.limited;
		if(solved && !search.limited)
		{
			for(size_t k = 0; k < cells.size(); ++k)
				_report.cellStatus[cells[k]] = 1;
			++_report.solvedComponents;
			initial = search.owners;   // the solution becomes the reference for the next components
			continue;
		}
		kernel.cells = cells;
		kernel.area = search.area;
		kernel.irreducible = false;
		if(!search.limited && cells.size() <= _settings.maxKernelCells && cells.size() > 1)
		{
			// Reduction: the kernel must be a contradiction by itself. A
			// cell leaves the kernel when the remaining cells are still
			// unsolvable with every other cell free (the cells of the
			// component outside the subset are not variables, but the
			// closure may grow them as for any solution). Fixing the other
			// cells at their initial, violating, state would prove nothing.
			// The reduction is a search per candidate; a trial that gives up
			// (limit) stops it and the component is reported whole.
			bool reduced = true;
			for(;;)
			{
				bool changed = false;
				for(size_t i = 0; i < kernel.cells.size() && !changed; ++i)
				{
					std::vector<unsigned> subset;
					for(size_t j = 0; j < kernel.cells.size(); ++j)
						if(j != i)
							subset.push_back(kernel.cells[j]);
					Search trial(_problem, _settings, initial);
					const bool ok = trial.run(subset);
					_report.searchSteps += trial.steps;
					if(trial.limited)
					{
						reduced = false;
						break;
					}
					if(!ok)
					{
						kernel.cells = subset;
						changed = true;
					}
				}
				if(!changed || !reduced)
					break;
			}
			kernel.irreducible = reduced;
		}
		else if(!search.limited)
			kernel.irreducible = true;   // a single cell
		if(kernel.irreducible)
			++_report.unsolvableComponents;
		else
			++_report.limitedComponents;
		for(size_t k = 0; k < kernel.cells.size(); ++k)
			_report.cellStatus[kernel.cells[k]] = 2;
		_report.kernels.push_back(kernel);
	}
	for(size_t i = 0; i < _problem.shapeOk.size(); ++i)
		_report.shapeFailures += _problem.shapeOk[i] == 2;
	_owners = initial;
	return true;
}
