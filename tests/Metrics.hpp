#ifndef CDF_TESTS_METRICS_H
#define CDF_TESTS_METRICS_H

#include <string>
#include <vector>

#include "Decoder.hpp"
#include "Image.hpp"

// Error of a decoded image against its reference (ROADMAP 0.1). Rates are
// percentages of the pixels they are computed on.
struct Metrics
{
	double strong;        // max channel difference >= 48, whole image
	double strongNoBand;  // same, outside the antialiasing band of the reference
	double weak;          // max channel difference in [16, 48), whole image
	double holes;         // no layer above the threshold, whole image
	double psnr;          // dB over RGB

	Metrics() : strong(0), strongNoBand(0), weak(0), holes(0), psnr(0) {}
};

// An antialiasing band pixel is a pixel of the reference whose colour differs
// from one of its 8 neighbours by 16 or more on a channel.
void computeMetrics(const Image& _reference, const Decoded& _decoded, Metrics& _metrics);

struct ColourRow
{
	uint8_t colour[3];    // reference colour
	bool other;          // gathers every colour below the surface threshold
	double surface;       // percentage of the image
	double strong;        // percentage of this colour
	double holes;
};

// Errors split by reference colour. Colours covering at least 0.5 % of the
// image get a row; everything else is gathered in the last row (other).
void computeColourTable(const Image& _reference, const Decoded& _decoded, std::vector<ColourRow>& _rows);

// Human readable table, one line per row.
std::string formatColourTable(const std::vector<ColourRow>& _rows);

// Diagnostic image: dimmed reference, red = strong error, yellow = weak
// error, magenta = hole. RGB only (alpha 255).
void buildErrorMap(const Image& _reference, const Decoded& _decoded, Image& _errorMap);

#endif
