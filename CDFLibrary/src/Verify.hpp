#ifndef VERIFY_HPP
#define VERIFY_HPP

#include <stdint.h>
#include <string>
#include <vector>

// Contract verifier of the guaranteed mode (ROADMAP G3, see
// docs/guaranteed_mode.md). Everything here is linear in the number of pixels,
// at constants that depend only on f and d.

// ---------------------------------------------------------------------------
// Zones

// Segments the image into zones: zoneOf[pixel] is the zone index (0 to the
// returned count - 1). A zone is a 4-connected set of pixels of one colour.
//
// TODO(phase 1): this uses the segmentation of the current best effort encoder
// (pseudo-luminosity quantified to 64 levels, tagCluster). It MUST be replaced
// by the B1 (colour based) / B2 (antialiasing coverage) zones when that branch
// is merged. Keep this signature: the verifier and the solver only need a
// zone index per pixel.
unsigned segmentZones(std::vector<unsigned>& _zoneOf, const uint8_t* _rgba,
                      unsigned _width, unsigned _height);

// ---------------------------------------------------------------------------
// Exact Euclidean distance transform (Felzenszwalb and Huttenlocher),
// separable. For every pixel, the squared distance (pixel centres) to the
// nearest pixel of the mask. Pixels of the mask get 0.
void squaredDistanceTransform(const std::vector<uint8_t>& _mask, unsigned _width, unsigned _height,
                              std::vector<int64_t>& _squaredDistance);

// ---------------------------------------------------------------------------
// Contract

struct VerifySettings
{
	unsigned factor;              // f, the LR image is HR / f
	unsigned layers;              // N
	double   minZoneWidth;        // d: rule R1, 0 to skip the rule
	unsigned maxZonesPerWindow;   // K: rule R2, 0 for no limit

	VerifySettings() : factor(4), layers(3), minZoneWidth(0), maxZonesPerWindow(0) {}
};

struct ZoneInfo
{
	unsigned pixelCount;
	unsigned violationPixels;   // pixels of the zone removed by the opening of R1 (too thin)
	unsigned denseWindows;      // texel windows of R2 holding this zone that are too dense
	int minX, minY, maxX, maxY;

	ZoneInfo() : pixelCount(0), violationPixels(0), denseWindows(0), minX(0), minY(0), maxX(0), maxY(0) {}
};

// What a smaller factor would require (settings that suffice).
struct FactorSufficiency
{
	unsigned factor;        // f'
	unsigned minZones;      // smallest K passing R2 with f'
	double   prudentD;      // f' * sqrt(2)
	bool     r1AtPrudentD;  // R1 passes for d = prudentD

	FactorSufficiency() : factor(0), minZones(0), prudentD(0), r1AtPrudentD(false) {}
};

struct VerifyReport
{
	unsigned width, height;
	VerifySettings settings;

	unsigned zoneCount;
	std::vector<ZoneInfo> zones;

	// R1
	unsigned thinPixelCount;         // pixels too thin, all zones together (violations)
	unsigned thinZoneCount;          // zones with at least one thin pixel (violation)
	unsigned vanishingZoneCount;     // zones entirely removed by the opening
	std::vector<uint8_t> thinMask;   // per HR pixel: 1 when too thin (violation)
	double   largestValidD;        // largest safe d: every d <= it passes R1, by steps of 0.25
	                                // (0 when even 0.25 fails); scanned up to 2 f sqrt 2 only
	bool     r1UpToScanLimit;      // R1 still passes at 2 f sqrt 2: largestValidD is a lower bound

	// R2
	unsigned denseWindowCount;     // texel windows with more than K zones
	unsigned maxZonesInWindow;     // smallest K passing R2
	std::vector<uint8_t> zonesInWindow;   // per LR texel: number of zones in its window

	// Settings that suffice: f' from 1 to f - 1 (when the size allows it).
	std::vector<FactorSufficiency> smallerFactors;

	VerifyReport() : width(0), height(0), zoneCount(0), thinPixelCount(0),
	                 thinZoneCount(0), vanishingZoneCount(0), largestValidD(0), r1UpToScanLimit(false), denseWindowCount(0),
	                 maxZonesInWindow(0) {}

	bool respected() const { return thinPixelCount == 0 && vanishingZoneCount == 0 && denseWindowCount == 0; }
};

// Rule R2 on a zone map (ids from 0): _count receives, per LR texel (i, j),
// the number of distinct zones in its window of 2f x 2f pixels starting at
// (f i - f/2, f j - f/2), clamped to the image (docs/guaranteed_mode.md, R2).
// Linear in the number of pixels. Shared with the correction (G6).
void countZonesPerWindow(std::vector<uint8_t>& _count, const std::vector<unsigned>& _zoneOf,
                         unsigned _width, unsigned _height, unsigned _factor, unsigned _zoneCount);

// Rule R1 on a zone map (ids from 0): _thin receives 1 on every pixel removed
// by the discrete opening of radius _radius (docs/guaranteed_mode.md, R1).
// Returns the number of thin pixels. Linear in the number of pixels.
unsigned markThinPixels(std::vector<uint8_t>& _thin, const std::vector<unsigned>& _zoneOf,
                        unsigned _width, unsigned _height, double _radius);

// Checks rules R1 and R2 on an RGBA8 image (row 0 on top). _zoneOf, when not
// empty, gives the zones (as returned by segmentZones); otherwise the zones
// are segmented here. Returns false when the settings or the size are invalid
// (size not a multiple of f, N out of range).
bool verifyContract(VerifyReport& _report, const uint8_t* _rgba, unsigned _width, unsigned _height,
                    const VerifySettings& _settings, const std::vector<unsigned>* _zoneOf = NULL);

// Violation map (RGBA8, same size as the image): the source dimmed, pixels too
// thin (R1) in red, the outline of every window too dense (R2) in cyan and the
// centre of such a window in yellow when it holds more zones than N.
void buildViolationMap(std::vector<uint8_t>& _map, const uint8_t* _rgba, const VerifyReport& _report);

// Human readable report, one line per fact (see tools/cdf_verify.cpp).
std::string formatReport(const VerifyReport& _report);

#endif //VERIFY_HPP
