#ifndef CORRECTION_HPP
#define CORRECTION_HPP

#include "CellSolver.hpp"
#include <string>
#include <vector>

// Correction of the zones when the image does not respect the contract
// (ROADMAP G6, docs/guaranteed_mode.md section 12). Every correction is
// reported; nothing is modified silently. The corrected image is the same
// image with a new zone map: the pixels keep their colour.
//
// Steps, in this order, repeated until the contract and the solver are
// satisfied (or nothing more can be done):
//   1. R1: a zone of which only part is too thin for d is trimmed (its thin
//      pixels are given to the adjacent zones: the opening of the rule);
//      a zone removed by the opening (a line, a dot) is a detail, thickened
//      (its pixels are dilated by d / 2, the zone overflows on its
//      neighbours) or deleted (merged into its nearest neighbour in colour),
//      following the policy;
//   2. R2: in every window holding more than K zones, the least important
//      zone of the window (area and contrast) is merged into its nearest
//      neighbour in colour among the zones of the window;
//   3. solver: for every component the solver could not solve (unsolvable,
//      or given up), the least important zone of its conflict area is merged
//      the same way.

struct CorrectionSettings
{
	unsigned factor;            // f
	unsigned layers;            // N
	double   minZoneWidth;      // d, rule R1 (0: no correction of the size)
	unsigned maxZonesPerWindow; // K, rule R2 (0: no correction of the density)
	enum ThinPolicy { Auto, Thicken, Delete } thinPolicy;
	double   deleteAreaThreshold;   // Auto: a thin zone with fewer pixels is a detail, deleted
	                                // unless it is an elongated and contrasted detail
	double   elongationThreshold;   // Auto: a small thin zone whose elongation (square of its
	                                // largest bbox side over its area) reaches it ...
	double   contrastThreshold;     // ... and whose contrast with a neighbour (0..255) reaches
	                                // it is thickened like a line. A large zone is always thickened
	bool     correctSolverFailures; // step 3
	unsigned maxRounds;             // bound on the passes
	CellSolverSettings solver;      // used by step 3 (factor and layers are copied; the
	                                // shape rule (b) is off: the correction enforces R1, R2
	                                // and the rules (a), (c), (d) of the assignment)

	CorrectionSettings() : factor(4), layers(3), minZoneWidth(0), maxZonesPerWindow(0), thinPolicy(Auto),
	                       deleteAreaThreshold(64), elongationThreshold(3), contrastThreshold(48),
	                       correctSolverFailures(true), maxRounds(32) { solver.checkShape = false; }
};

struct CorrectionEvent
{
	enum Type { Merge, Thicken, Trim } type;
	enum Reason { RuleR1, RuleR2, Solver } reason;
	unsigned zone;        // merged or thickened zone
	unsigned into;        // Merge: the zone it is merged into; Trim: the zone that received
	                      // most of its thin pixels; Thicken: 0
	unsigned pixels;      // Merge: pixels of the zone; Thicken: pixels added to it
	int x0, y0, x1, y1;   // bounding box of the changed pixels (inclusive)
};

struct CorrectionReport
{
	std::vector<CorrectionEvent> events;   // in order
	unsigned rounds;
	unsigned merges, thickenings, trims;   // trims: thin pixels given to a neighbour (opening)
	// State of the corrected zone map.
	bool r1Respected, r2Respected, solverSolved;
	unsigned remainingThinPixels, remainingDenseWindows;
	unsigned conflictCells, unsolvableComponents, limitedComponents;
	unsigned liveZones;                     // zones with at least one pixel
};

// Corrects _zoneOf in place (ids 0.._zoneCount-1; -1 is accepted and left
// alone). _rgba is the source image (RGBA8, row 0 on top): it gives the colour
// of the zones. Returns false on invalid settings.
bool correctZones(CorrectionReport& _report, std::vector<int>& _zoneOf, unsigned _width, unsigned _height,
                  unsigned _zoneCount, const uint8_t* _rgba, const CorrectionSettings& _settings);

// Human readable report, one line per fact (summary first, then the events).
std::string formatCorrectionReport(const CorrectionReport& _report, unsigned _maxEvents = 40);

#endif // CORRECTION_HPP
