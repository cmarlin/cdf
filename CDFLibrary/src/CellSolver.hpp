#ifndef CELL_SOLVER_HPP
#define CELL_SOLVER_HPP

#include <stddef.h>
#include <stdint.h>
#include <vector>

// Exact solver of the guaranteed mode (ROADMAP G4), on the model of
// docs/guaranteed_mode.md: a table owner(k, t) (a zone or nobody) such that
// every cell satisfies (a) every zone present is served by a uniform layer,
// (c) the last layer is covered, (d) the corners owned in a non uniform
// front layer are inactive, and (b) a uniform layer with an active corner
// reproduces the distance field of its zone (checked geometrically).

struct CellSolverSettings
{
	unsigned factor;          // f
	unsigned layers;          // N
	double   activityRadius;  // beta: a texel is active for Z when its centre is within beta of a pixel of Z
	bool     checkShape;      // rule (b)
	double   shapeTolerance;  // max error of the bilinear interpolation of the field, in pixels
	unsigned maxSearchSteps;  // backtracking steps per component before giving up
	unsigned maxGrownCells;   // a component that grows (closure, releases) above this number of
	                           // cells is given up too (the search is exponential in the cells)
	unsigned maxKernelCells;  // components above this size are reported whole, not reduced

	CellSolverSettings() : factor(4), layers(3), activityRadius(1.0), checkShape(true), shapeTolerance(0.5),
	                       maxSearchSteps(200000), maxGrownCells(256), maxKernelCells(32) {}
};

// Geometry of an image: texels, cells, zones present, texel domains and
// activity. Shared by the checks, the initial projection and the search.
struct CellProblem
{
	unsigned width, height, factor, layers, texW, texH, cellW, cellH, zoneCount;
	std::vector<int> zoneOf;              // per pixel: zone id (>= 0) or -1

	// Cells are indexed by (ci, cj), 0 <= ci <= texW, 0 <= cj <= texH: the
	// cell (0, j) is the left border stripe, (texW, j) the right one. Cell
	// (ci, cj) has corners (texels) TL, TR, BL, BR (clamped indices).
	std::vector<unsigned> corner;         // cellW * cellH * 4 texel indices
	std::vector<int> cellX0, cellY0, cellX1, cellY1;   // pixel range of every cell, [x0, x1) x [y0, y1)
	std::vector<std::vector<int> > cellZones;            // S(C)
	std::vector<std::vector<int> > texelZones;           // domain of every texel (zones in its 3f x 3f box)

	// Activity: active[texel * zoneCount + zone] is 1 when the texel is active
	// for the zone (zone in the texel domain).
	std::vector<uint8_t> active;
	std::vector<unsigned> activeCount;    // per texel: number of zones it is active for
	std::vector<unsigned> cellZoneOffset;  // prefix sums of cellZones sizes (cache of rule (b) below)
	mutable std::vector<int8_t> shapeOk;    // per (cell, position in S(C)): 0 unknown, 1 passes (b), 2 fails

	unsigned cellIndex(unsigned _ci, unsigned _cj) const { return _cj * cellW + _ci; }
	unsigned texelIndex(unsigned _i, unsigned _j) const { return _j * texW + _i; }
	bool isActive(unsigned _texel, unsigned _zone) const { return active[(size_t)_texel * zoneCount + _zone] != 0; }
};

struct Kernel
{
	std::vector<unsigned> cells;   // irreducible kernel: cell indices, in raster order
	std::vector<unsigned> area;    // conflict area: every cell the exhaustive search had
	                               // touched (component and grown cells) at its deepest
	                               // dead end; where the contradiction actually lives
	bool irreducible;              // false when the reduction was not run or not finished
	bool searchLimited;            // the search gave up on the component
};

struct CellSolverReport
{
	unsigned cellCount, conflictCellCount, componentCount;
	unsigned solvedComponents, unsolvableComponents, limitedComponents;
	std::vector<uint8_t> cellStatus;    // per cell: 0 satisfied by the initial table, 1 solved by the search,
	                                    // 2 in an unsolvable kernel, 3 in a component left unsolved
	std::vector<Kernel> kernels;        // one per unsolvable or limited component
	unsigned searchSteps;
	unsigned shapeFailures;             // (cell, zone) pairs where (b) fails while a corner is active
	unsigned initialConflictCells;      // cells failing a rule on the initial table
	unsigned ruleA, ruleB, ruleC, ruleD; // ... by rule (a cell may fail several)

	bool solved() const { return unsolvableComponents == 0 && limitedComponents == 0; }
};

// Builds the geometry from a zone map (ids 0.._zoneCount-1, -1 for no zone).
bool buildCellProblem(CellProblem& _problem, const std::vector<int>& _zoneOf, unsigned _width, unsigned _height,
                      unsigned _zoneCount, const CellSolverSettings& _settings);

// Layer of every zone from the greedy extractLayers of the best effort
// pipeline, on the same zones (placeholder until B5: zones are the clusters of
// the pseudo-luminosity segmentation, so this runs the current pipeline).
// _layerOf receives kNoLayer (0xff) for a zone the greedy could not place.
bool greedyLayerOf(std::vector<unsigned>& _layerOf, const uint8_t* _rgba, unsigned _width, unsigned _height,
                   unsigned _factor, unsigned _layers);

// Solves the problem. _layerOf (zone -> layer, 0xff for none) gives the
// initial projection. _owners receives owner(k, t) = zone or -1, indexed by
// k * texW * texH + t. Cells outside the conflicting components keep the
// initial projection. Returns false on invalid input.
bool solveCells(CellSolverReport& _report, std::vector<int>& _owners, const CellProblem& _problem,
                const std::vector<unsigned>& _layerOf, const CellSolverSettings& _settings);

// Checks the rules (a), (b), (c), (d) of one cell on an owner table: returns
// the number of violated rules and adds 1 to each matching counter (NULL
// accepted). A layer is uniform of Z when its four corners have owner Z; a
// uniform layer of Z with an active corner whose bilinear interpolation of
// the field of Z misses the tolerance violates (b).
unsigned checkCellRules(const CellProblem& _problem, const std::vector<int>& _owners, unsigned _cell,
                        const CellSolverSettings& _settings, unsigned* _ruleA = NULL, unsigned* _ruleB = NULL,
                        unsigned* _ruleC = NULL, unsigned* _ruleD = NULL);

// Rule (b) for a zone present in _cell: false when a corner is active for the
// zone and, in a pixel of the cell inside or near the antialiasing band, the
// bilinear interpolation of its field misses the tolerance.
bool shapeOk(const CellProblem& _problem, unsigned _cell, unsigned _zone, const CellSolverSettings& _settings);

#endif
