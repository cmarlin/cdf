#ifndef COVERAGE_HPP
#define COVERAGE_HPP

#include <stdint.h>
#include <vector>

#include "VTCluster.hpp"

// Antialiased pixels as coverage (ROADMAP B2).
//
// A cluster whose colour is a blend (1-t).A + t.B of two neighbouring zones A
// and B, at _tolerance per channel, is an antialiased contour pixel: it is
// attached to its majority zone (A when t < 0.5, B otherwise) and its pixels
// get the coverage of that zone, 255.(1-t) or 255.t, instead of 255.
// Gradient rule: when A and B differ by at most _tolerance per channel there
// is no contour to antialias, and a candidate that is the blend of no pair of
// zones is a level of a gradient (or a dithered pixel of one), not a contour
// pixel: the cluster is attached as whole pixels (coverage 255) to the closest
// neighbouring zone. Left half covered, a level moved the boundary of the
// zones around it by half a pixel and chains of levels ended in zones
// narrower than a texel (holes).
// On return _zoneIdHR holds the zone of every pixel (zones numbered from 0, in
// order of discovery of their root cluster) and _coverageHR its coverage.
// _texelArea is the number of HR pixels of a texel: a cluster that fits in a
// texel is always a possible contour pixel. Returns the number of zones.
unsigned extractCoverage(std::vector<ClusterId>& _zoneIdHR, std::vector<uint8_t>& _coverageHR,
                         const uint8_t* _rgba, unsigned _width, unsigned _height,
                         unsigned _texelArea, unsigned _tolerance);

#endif //COVERAGE_HPP
