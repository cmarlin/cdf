// Unit tests of the corrections of ROADMAP 0.2 (one test per defect of
// ARCHITECTURE.md §6). Plain asserts: a failed test aborts with the line number.

#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#include "Image.hpp"
#include <zlib.h>

#include "CDFLibrary.h"
#include "ExtractCluster.hpp"
#include "CellGraph.hpp"
#include "ExtractLayer.hpp"
#include "FillArea.hpp"
#include "Coverage.hpp"
#include "DumpBuffer.hpp"
#include "Decoder.hpp"
#include "CellSolver.hpp"
#include "Correction.hpp"
#include "tga.h"
#include "Verify.hpp"

namespace
{
	int g_checks = 0;

	#define CHECK(_condition) \
		do { ++g_checks; if(!(_condition)) { std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #_condition); std::exit(1); } } while(0)

	// Cluster ids of a 16x8 image read with a 4x4 texel grid: the factors are
	// 4 in width and 2 in height.
	std::vector<ClusterId> nonSquareIds()
	{
		std::vector<ClusterId> ids(16 * 8, 0);
		for(unsigned y = 0; y < 2; ++y)
			for(unsigned x = 8; x < 12; ++x)
				ids[y * 16 + x] = 2;
		for(unsigned y = 2; y < 4; ++y)
			for(unsigned x = 12; x < 16; ++x)
				ids[y * 16 + x] = 3;
		return ids;
	}

	// §6.1: the block offsets must use the width factor horizontally and the
	// height factor vertically. Cluster 2 meets cluster 0 on its right and
	// cluster 3 on its lower right diagonal.
	void testExtractClusterNonSquareFactors()
	{
		ClusterGraph graph;
		extractCluster(graph, 4, 4, nonSquareIds(), 16, 8);
		CHECK(graph.hasLink(2, 0));
		CHECK(graph.hasLink(2, 3));
		CHECK(graph.hasLink(3, 2));
	}

	// B4: conflicts are counted on the cells of the decoder, in pixels that a
	// shared layer would get wrong, and zones of the same colour do not
	// conflict (their fields merge without error).
	void testCellConflicts()
	{
		// 16x16 checkerboard of 4 pixel squares: zone ids in scan order.
		Image image;
		image.init(16, 16);
		for(unsigned y = 0; y < 16; ++y)
			for(unsigned x = 0; x < 16; ++x)
			{
				const bool white = ((x / 4) + (y / 4)) & 1;
				image.set(x, y, white ? 240 : 0, white ? 240 : 0, white ? 240 : 0);
			}
		std::vector<ClusterId> ids(16 * 16);
		const unsigned zoneCount = tagCluster(&ids[0], &image.rgba[0], 16, 16, 0);
		CHECK(zoneCount == 16);
		const ClusterId black00 = ids[0], white10 = ids[4], black11 = ids[5 * 16 + 4];
		const ClusterId white03 = ids[12 * 16], white30 = ids[12];   // squares (0,3) and (3,0)
		ClusterGraph graph;
		extractCellConflicts(graph, 4, 4, ids, &image.rgba[0], 16, 16);
		CHECK(graph.size() == 16);
		CHECK(graph.hasLink(black00, white10));     // side by side: they share texels
		CHECK(graph.hasLink(white10, black00));
		CHECK(!graph.hasLink(black00, black11));    // same colour on a diagonal: no conflict
		CHECK(!graph.hasLink(white10, white03));    // same colour, no shared texel
		CHECK(!graph.hasLink(black00, white30));    // no shared texel: two texels apart
		// black00 needs the texels 0 and 1 in x, white10 the texels 0 to 2 (its
		// pixels 6 and 7 lie in the cell of texels 1 and 2): every cell of either
		// square holds a texel the other needs, so a shared layer would get all
		// 16 + 16 pixels wrong.
		unsigned weight = 0;
		for(size_t i = 0; i < graph.links(black00).size(); ++i)
			if(graph.links(black00)[i].m_to == white10)
				weight = graph.links(black00)[i].m_count;
		CHECK(weight == 32);
		// Two layers are enough for a checkerboard.
		std::vector<LayerId> layerOf;
		CHECK(extractLayers(layerOf, 2, graph) == 0);
		CHECK(layerOf[black00] != layerOf[white10]);
		CHECK(layerOf[black00] == layerOf[black11]);
	}

	// §6.7: clusters meeting only along the last row of tiles must be linked.
	void testExtractClusterLastRowAndColumn()
	{
		std::vector<ClusterId> ids(8 * 8, 0);
		for(unsigned y = 4; y < 8; ++y)
			for(unsigned x = 0; x < 8; ++x)
				ids[y * 8 + x] = x < 4 ? 1 : 2;
		ClusterGraph graph;
		extractCluster(graph, 2, 2, ids, 8, 8);
		CHECK(graph.hasLink(1, 2));
		CHECK(graph.hasLink(0, 1));
		CHECK(graph.hasLink(0, 2));

		// Last column only: clusters meeting along the right border.
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 8; ++x)
				ids[y * 8 + x] = y < 4 ? (x < 4 ? 4 : 5) : 4;
		extractCluster(graph, 2, 2, ids, 8, 8);
		CHECK(graph.hasLink(4, 5));
	}

	// §6.7: an output of one texel must be encoded, not skipped.
	void testEncodeOneTexelOutput()
	{
		Image image;
		image.init(4, 4);
		for(unsigned y = 0; y < 4; ++y)
			for(unsigned x = 0; x < 4; ++x)
				image.set(x, y, x < 2 ? 255 : 0, 0, 0);
		InputData input;
		input.m_width = 4;
		input.m_height = 4;
		input.m_bufferRGBA8 = &image.rgba[0];
		std::vector<std::vector<uint8_t> > buffers(2, std::vector<uint8_t>(4, 0));
		OutputData output;
		output.m_width = 1;
		output.m_height = 1;
		output.m_bufferRGBA8[0] = &buffers[0][0];
		output.m_bufferRGBA8[1] = &buffers[1][0];
		EncodeConfiguration config;
		config.m_layer = 2;
		EncodeResult result;
		EncodeCDF(result, config, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Success);
		CHECK(buffers[0][3] >= 128);

		// A uniform image has a single cluster and no link at all.
		image.fill(200, 30, 30);
		std::fill(buffers[0].begin(), buffers[0].end(), 0);
		EncodeCDF(result, config, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Success);
		CHECK(buffers[0][3] >= 128);
		CHECK(buffers[0][0] == 200);
	}

	// Encodes a two colour image (left half _a, right half _b) of 8x8 pixels
	// with _layers layers and returns the layer buffers (2x2 texels each).
	void encodeTwoColours(const uint8_t _a[3], const uint8_t _b[3], unsigned _layers,
	                      unsigned _tolerance, std::vector<std::vector<uint8_t> >& _buffers)
	{
		Image image;
		image.init(8, 8);
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 8; ++x)
				image.set(x, y, x < 4 ? _a[0] : _b[0], x < 4 ? _a[1] : _b[1], x < 4 ? _a[2] : _b[2]);
		InputData input;
		input.m_width = 8;
		input.m_height = 8;
		input.m_bufferRGBA8 = &image.rgba[0];
		_buffers.assign(_layers, std::vector<uint8_t>(2 * 2 * 4, 0));
		OutputData output;
		output.m_width = 2;
		output.m_height = 2;
		for(unsigned i = 0; i < _layers; ++i)
			output.m_bufferRGBA8[i] = &_buffers[i][0];
		EncodeConfiguration config;
		config.m_layer = _layers;
		config.m_colourTolerance = _tolerance;
		EncodeResult result;
		EncodeCDF(result, config, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Success);
	}

	// B1: the zones are split on the colour, not on the pseudo luminance.
	// (150,0,75) and (0,150,0) have the same (R+2G+B)/4: the two halves must
	// still get a boundary in the alpha, and pure colours.
	void testSplitsOnColourNotLuminance()
	{
		const uint8_t purple[3] = {150, 0, 75}, green[3] = {0, 150, 0};
		std::vector<std::vector<uint8_t> > buffers;
		encodeTwoColours(purple, green, 2, 0, buffers);
		unsigned layersWithLeftHalf = 0;
		for(size_t i = 0; i < buffers.size(); ++i)
		{
			const uint8_t* texel0 = &buffers[i][0];
			const uint8_t* texel1 = &buffers[i][4];
			if(texel0[3] > 128)
			{
				// Holds the left zone: pure colour on the left, transparent on the right.
				++layersWithLeftHalf;
				CHECK(texel0[0] == 150 && texel0[1] == 0 && texel0[2] == 75);
				CHECK(texel1[3] < 128);
				CHECK(texel1[0] == 150 && texel1[1] == 0 && texel1[2] == 75);
			}
			if(texel1[3] > 128)
			{
				CHECK(texel1[0] == 0 && texel1[1] == 150 && texel1[2] == 0);
				CHECK(texel0[3] < 128);
			}
		}
		CHECK(layersWithLeftHalf == 1);

		// A tolerance merges the colours that are close enough.
		const uint8_t grey[3] = {100, 100, 100}, nearGrey[3] = {105, 100, 98};
		// Two zones: each texel is covered by one layer only, and keeps its colour.
		encodeTwoColours(grey, nearGrey, 2, 0, buffers);
		CHECK((buffers[0][3] > 128) != (buffers[1][3] > 128));
		CHECK((buffers[0][7] > 128) != (buffers[1][7] > 128));
		// One zone with the tolerance: both texels inside the same layer, the other layer empty.
		encodeTwoColours(grey, nearGrey, 2, 7, buffers);
		CHECK((buffers[0][3] > 128 && buffers[0][7] > 128 && buffers[1][3] == 0)
		      || (buffers[1][3] > 128 && buffers[1][7] > 128 && buffers[0][3] == 0));
	}

	// B2: a pixel whose colour is a blend of two neighbouring zones is attached
	// to its majority zone and gets the coverage of that zone; a thin zone of
	// a colour that is not a blend stays.
	void testAntialiasedPixelsAsCoverage()
	{
		const uint8_t pink[3] = {252, 136, 111}, black[3] = {0, 0, 0}, grey[3] = {128, 128, 128}, dark[3] = {60, 60, 60};
		Image image;
		image.init(16, 8);
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 16; ++x)
			{
				if(x < 6) image.set(x, y, pink[0], pink[1], pink[2]);
				else if(x == 6) image.set(x, y, 252 * 7 / 10, 136 * 7 / 10, 111 * 7 / 10);   // 70 % pink
				else if(x == 7) image.set(x, y, 252 * 3 / 10, 136 * 3 / 10, 111 * 3 / 10);   // 70 % black
				else image.set(x, y, black[0], black[1], black[2]);
			}
		std::vector<ClusterId> zones(image.width * image.height);
		CHECK(tagCluster(&zones[0], &image.rgba[0], image.width, image.height, 0) == 4);
		std::vector<uint8_t> coverage;
		CHECK(extractCoverage(zones, coverage, &image.rgba[0], image.width, image.height, 16, 12) == 2);
		const size_t left = 3, blendLeft = 6, blendRight = 7, right = 12;
		CHECK(zones[left] != zones[right]);
		CHECK(zones[blendLeft] == zones[left]);
		CHECK(zones[blendRight] == zones[right]);
		CHECK(coverage[left] == 255 && coverage[right] == 255);
		CHECK(coverage[blendLeft] > 170 && coverage[blendLeft] < 190);   // 0.7 x 255
		CHECK(coverage[blendRight] > 170 && coverage[blendRight] < 190);

		// A one pixel line whose colour is not a blend of its neighbours stays a zone.
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 16; ++x)
				image.set(x, y, x == 8 ? dark[0] : grey[0], x == 8 ? dark[1] : grey[1], x == 8 ? dark[2] : grey[2]);
		CHECK(tagCluster(&zones[0], &image.rgba[0], image.width, image.height, 0) == 3);
		CHECK(extractCoverage(zones, coverage, &image.rgba[0], image.width, image.height, 16, 12) == 3);
		CHECK(zones[8] != zones[7] && zones[8] != zones[9]);
		CHECK(coverage[8] == 255);
	}

	// Gradient rule (Coverage.cpp): between two zone colours within the
	// tolerance there is no contour. A level between them, or a small cluster
	// within the tolerance of its only neighbouring zone, joins a zone as whole
	// pixels (coverage 255) instead of moving a boundary by half a pixel or
	// staying a zone narrower than a texel.
	void testGradientLevelsAreWholePixels()
	{
		Image image;
		image.init(16, 8);
		// Two levels of a gradient (8 apart) and a one pixel level between them.
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 16; ++x)
			{
				const uint8_t v = x < 7 ? 100 : (x == 7 ? 104 : 108);
				image.set(x, y, v, v, v);
			}
		std::vector<ClusterId> zones(image.width * image.height);
		CHECK(tagCluster(&zones[0], &image.rgba[0], image.width, image.height, 0) == 3);
		std::vector<uint8_t> coverage;
		CHECK(extractCoverage(zones, coverage, &image.rgba[0], image.width, image.height, 16, 12) == 2);
		CHECK(zones[7] == zones[3] || zones[7] == zones[12]);
		CHECK(coverage[7] == 255);   // a contour would give about 0.5 x 255

		// A 2x2 blob 6 above the zone around it: one neighbouring zone, so no
		// pair to blend; it joins that zone.
		image.fill(128, 128, 128);
		for(unsigned y = 3; y < 5; ++y)
			for(unsigned x = 7; x < 9; ++x)
				image.set(x, y, 134, 134, 134);
		CHECK(tagCluster(&zones[0], &image.rgba[0], image.width, image.height, 0) == 2);
		CHECK(extractCoverage(zones, coverage, &image.rgba[0], image.width, image.height, 16, 12) == 1);
		CHECK(coverage[3 * 16 + 7] == 255);

		// Above the tolerance it is a detail, not a level: it stays a zone.
		for(unsigned y = 3; y < 5; ++y)
			for(unsigned x = 7; x < 9; ++x)
				image.set(x, y, 60, 60, 60);
		CHECK(tagCluster(&zones[0], &image.rgba[0], image.width, image.height, 0) == 2);
		CHECK(extractCoverage(zones, coverage, &image.rgba[0], image.width, image.height, 16, 12) == 2);
	}

	// B2: the input alpha is a coverage of the background colour.
	void testInputAlphaIsCoverage()
	{
		Image image;
		image.init(8, 8);
		image.fill(200, 0, 0);
		for(size_t i = 3; i < image.rgba.size(); i += 4)
			image.rgba[i] = 0;   // fully transparent red
		InputData input;
		input.m_width = 8;
		input.m_height = 8;
		input.m_bufferRGBA8 = &image.rgba[0];
		std::vector<std::vector<uint8_t> > buffers(1, std::vector<uint8_t>(2 * 2 * 4, 0));
		OutputData output;
		output.m_width = 2;
		output.m_height = 2;
		output.m_bufferRGBA8[0] = &buffers[0][0];
		EncodeConfiguration config;
		config.m_layer = 1;
		EncodeResult result;
		EncodeCDF(result, config, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Success);
		CHECK(buffers[0][0] == 0 && buffers[0][1] == 0 && buffers[0][2] == 0);   // default background: black
		config.m_backgroundColour[0] = config.m_backgroundColour[1] = config.m_backgroundColour[2] = 255;
		EncodeCDF(result, config, output, input);
		CHECK(buffers[0][0] == 255 && buffers[0][1] == 255 && buffers[0][2] == 255);
		// An opaque image keeps its colours whatever the background.
		image.fill(200, 0, 0);
		EncodeCDF(result, config, output, input);
		CHECK(buffers[0][0] == 200 && buffers[0][1] == 0 && buffers[0][2] == 0);
	}

	// B3: the alpha is the exact distance to the boundary at the centre of
	// the texel, 128 on the boundary, m_alphaSlope units per HR pixel, and
	// the boundary of an antialiased pixel is placed by its coverage.
	void testExactDistancesAtTexelCentres()
	{
		Image image;
		image.init(16, 8);
		InputData input;
		input.m_width = 16;
		input.m_height = 8;
		input.m_bufferRGBA8 = &image.rgba[0];
		std::vector<std::vector<uint8_t> > buffers(2, std::vector<uint8_t>(4 * 2 * 4, 0));
		OutputData output;
		output.m_width = 4;
		output.m_height = 2;
		output.m_bufferRGBA8[0] = &buffers[0][0];
		output.m_bufferRGBA8[1] = &buffers[1][0];
		EncodeConfiguration config;
		config.m_layer = 2;
		EncodeResult result;

		// Pink columns 0..5, a half blend in column 6, black from 7. Texel
		// centres at x = 2, 6, 10, 14; the boundary runs at x = 6.5.
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 16; ++x)
			{
				if(x < 6) image.set(x, y, 252, 136, 111);
				else if(x == 6) image.set(x, y, 126, 68, 55);
				else image.set(x, y, 0, 0, 0);
			}
		EncodeCDF(result, config, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Success);
		const int pink = (buffers[0][0] == 252) ? 0 : 1;
		const int black = 1 - pink;
		const int expectedPink[4] = {142, 130, 118, 106};   // 128 + 3 * (4.5, 0.5, -3.5, -7.5)
		const int expectedBlack[4] = {115, 127, 139, 151};  // 128 - 3 * (4.5, 0.5, -3.5, -7.5), rounded
		for(unsigned i = 0; i < 4; ++i)
		{
			const int a = buffers[pink][i * 4 + 3], b = buffers[black][i * 4 + 3];
			CHECK(a >= expectedPink[i] - 1 && a <= expectedPink[i] + 1);
			CHECK(b >= expectedBlack[i] - 1 && b <= expectedBlack[i] + 1);
		}
		CHECK(buffers[pink][3] > 128 && buffers[pink][1 * 4 + 3] > 128);   // the blend column is on the pink side up to 6.5

		// The slope scales the alpha around the boundary.
		config.m_alphaSlope = 6.0f;
		EncodeCDF(result, config, output, input);
		const int expectedSlope6[4] = {155, 131, 107, 83};
		for(unsigned i = 0; i < 4; ++i)
		{
			const int a = buffers[pink][i * 4 + 3];
			CHECK(a >= expectedSlope6[i] - 1 && a <= expectedSlope6[i] + 1);
		}
		config.m_alphaSlope = 3.0f;

		// A plain vertical edge on pixel edges (x = 6): distance 4, 0, -4, -8.
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 6; x < 16; ++x)
				image.set(x, y, 0, 0, 0);
		EncodeCDF(result, config, output, input);
		const int expectedEdge[4] = {140, 128, 116, 104};
		for(unsigned i = 0; i < 4; ++i)
		{
			const int a = buffers[pink][i * 4 + 3], b = buffers[black][i * 4 + 3];
			CHECK(a >= expectedEdge[i] - 1 && a <= expectedEdge[i] + 1);
			CHECK(a + b >= 255 && a + b <= 257);   // the two layers share the texel consistently
		}
	}

	// §6.2 and §6.8: rejected configurations.
	void testEncodeRejectsInvalidParameters()
	{
		Image image;
		image.init(8, 8);
		image.fill(10, 20, 30);
		InputData input;
		input.m_width = 8;
		input.m_height = 8;
		input.m_bufferRGBA8 = &image.rgba[0];
		std::vector<uint8_t> buffer(4 * 4, 0);
		OutputData output;
		output.m_width = 2;
		output.m_height = 2;
		output.m_bufferRGBA8[0] = &buffer[0];
		EncodeConfiguration config;
		config.m_layer = 1;
		EncodeResult result;

		EncodeConfiguration noLayer = config;
		noLayer.m_layer = 0;
		EncodeCDF(result, noLayer, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Failed);
		CHECK(result.m_msg != NULL);

		OutputData zeroWidth = output;
		zeroWidth.m_width = 0;
		EncodeCDF(result, config, zeroWidth, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Failed);

		InputData nullBuffer = input;
		nullBuffer.m_bufferRGBA8 = NULL;
		EncodeCDF(result, config, output, nullBuffer);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Failed);

		EncodeCDF(result, config, output, input);
		CHECK(result.m_status == EncodeResult::EncodeStatus_Success);
		CHECK(result.m_msg == NULL);
	}

	// §6.3: the total of conflicts counts each pair once, so that the ratio
	// printed by the library is the real one.
	void testSumOfConflictsCountsEachPairOnce()
	{
		ClusterGraph graph;
		graph.reset(3);
		graph.addLink(0, 1, 5);
		graph.addLink(1, 0, 5);
		graph.addLink(1, 2, 2);
		graph.addLink(2, 1, 2);
		CHECK(sumOfConflicts(graph) == 7);
		std::vector<LayerId> layerOf;
		CHECK(extractLayers(layerOf, 1, graph) == 7);
		CHECK(extractLayers(layerOf, 3, graph) == 0);
		CHECK(layerOf.size() == 3);
		CHECK(layerOf[0] != layerOf[1]);
		CHECK(layerOf[1] != layerOf[2]);
		CHECK(layerOf[0] == 1 && layerOf[1] == 0 && layerOf[2] == 1);
	}

	// K4 without the link 1-3 (ROADMAP B5). The triangle 0,1,2 forces one
	// conflict; the lightest link (0-2, weight 8) is the best one to keep.
	void testLayerAssignmentMinimisesConflictWeight()
	{
		ClusterGraph graph;
		graph.reset(4);
		const unsigned weight[4][4] = {{0, 10, 8, 10}, {10, 0, 10, 0}, {8, 10, 0, 10}, {10, 0, 10, 0}};
		for(unsigned a = 0; a < 4; ++a)
			for(unsigned b = 0; b < 4; ++b)
				if(weight[a][b] != 0)
					graph.addLink(a, b, weight[a][b]);

		// Without the discount on the last layer the search reaches the optimum:
		// 0 and 2 share a layer (link 8), 1 and 3 the other one.
		std::vector<LayerId> layerOf;
		CHECK(extractLayers(layerOf, 2, graph, 1) == 8);
		CHECK(layerOf[0] == layerOf[2]);
		CHECK(layerOf[1] == layerOf[3]);
		CHECK(layerOf[0] != layerOf[1]);

		// With the default discount the conflicts gather on the last layer;
		// the returned weight is still the real one, not the discounted cost.
		const unsigned remaining = extractLayers(layerOf, 2, graph);
		unsigned real = 0;
		for(unsigned a = 0; a < 4; ++a)
		{
			CHECK(layerOf[a] < 2);
			for(unsigned b = a + 1; b < 4; ++b)
				if(weight[a][b] != 0 && layerOf[a] == layerOf[b])
					real += weight[a][b];
		}
		CHECK(remaining == real);
		CHECK(remaining > 8);
	}

	// ---- Decoder (replica of the demo shader, ROADMAP B6) ----

	// Three 4x4 layers: a black front layer whose alpha ramps by _step per texel
	// column around 128 (column 1), a transparent middle layer, a grey opaque
	// last layer. Decoded at 12x12 pixels: 3 pixels per texel, so that the
	// pixel x = 4 sits exactly on the texel centre of column 1 (alpha 128).
	static void decodeRamp(unsigned _step, unsigned _lastAlpha, Decoded& _decoded)
	{
		std::vector<uint8_t> front(4 * 4 * 4, 0), middle(4 * 4 * 4, 0), last(4 * 4 * 4, 0);
		for(unsigned row = 0; row < 4; ++row)
			for(unsigned column = 0; column < 4; ++column)
			{
				const size_t texel = ((size_t)row * 4 + column) * 4;
				const int alpha = 128 + (int)(_step) * ((int)column - 1);
				front[texel + 3] = (uint8_t)std::max(0, std::min(255, alpha));
				last[texel + 0] = last[texel + 1] = last[texel + 2] = 100;
				last[texel + 3] = (uint8_t)_lastAlpha;
			}
		std::vector<const uint8_t*> layers;
		layers.push_back(&front[0]);
		layers.push_back(&middle[0]);
		layers.push_back(&last[0]);
		decodeLayers(layers, 4, 4, 12, 12, _decoded);
	}

	// The pixel x = 4 is on the texel centre of column 1 (alpha 128): the
	// boundary. Its neighbours x = 3 and x = 5 are one pixel away.
	void testDecoderBandFollowsTheGradient()
	{
		Decoded decoded;
		const unsigned y = 6;
		for(unsigned step = 8; step <= 32; step *= 4)
		{
			decodeRamp(step, 200, decoded);
			// Half blend exactly on the boundary, whatever the slope.
			CHECK(decoded.rgb[(y * 12 + 4) * 3 + 0] == 50);
			CHECK(decoded.rgb[(y * 12 + 4) * 3 + 1] == 50);
			// One pixel inside: the front colour; one pixel outside: the last layer.
			CHECK(decoded.rgb[(y * 12 + 5) * 3 + 0] == 0);
			CHECK(decoded.rgb[(y * 12 + 3) * 3 + 0] == 100);
			CHECK(decoded.hole[y * 12 + 4] == 0);
		}

		// A flat front layer at the threshold (a feature thinner than a texel):
		// the band shrinks to one alpha step, the blend stays at one half.
		{
			std::vector<uint8_t> front(4 * 4 * 4, 0), middle(4 * 4 * 4, 0), last(4 * 4 * 4, 0);
			for(size_t texel = 0; texel < 16; ++texel)
			{
				front[texel * 4 + 3] = 128;
				last[texel * 4 + 0] = last[texel * 4 + 1] = last[texel * 4 + 2] = 100;
				last[texel * 4 + 3] = 255;
			}
			std::vector<const uint8_t*> layers;
			layers.push_back(&front[0]);
			layers.push_back(&middle[0]);
			layers.push_back(&last[0]);
			decodeLayers(layers, 4, 4, 12, 12, decoded);
			CHECK(decoded.rgb[(y * 12 + 4) * 3 + 0] == 50);
			CHECK(decoded.rgb[(y * 12 + 7) * 3 + 0] == 50);
		}

		// Hole: no layer reaches the threshold (the last layer is drawn anyway).
		decodeRamp(8, 100, decoded);
		CHECK(decoded.hole[y * 12 + 3] == 1);
		CHECK(decoded.rgb[(y * 12 + 3) * 3 + 0] == 100);
		CHECK(decoded.hole[y * 12 + 5] == 0);
	}

	// ---- TGA (§6.11 and §6.12) ----

static bool samePixel(const uint8_t* _a, const uint8_t* _b)
{
	return _a[0] == _b[0] && _a[1] == _b[1] && _a[2] == _b[2];
}

	// Uncompressed 32 bit TGA, origin bottom left (the usual TGA layout).
	bool writeBottomLeftTGA(const std::string& _path, const Image& _image)
	{
		FILE* file = std::fopen(_path.c_str(), "wb");
		if(file == NULL)
			return false;
		uint8_t header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0x08};
		header[12] = (uint8_t)_image.width;
		header[14] = (uint8_t)_image.height;
		std::fwrite(header, 1, 18, file);
		for(unsigned y = 0; y < _image.height; ++y)
		{
			const uint8_t* row = &_image.rgba[(_image.height - 1 - y) * _image.width * 4];
			for(unsigned x = 0; x < _image.width; ++x)
			{
				uint8_t bgra[4] = {row[x*4+2], row[x*4+1], row[x*4+0], row[x*4+3]};
				std::fwrite(bgra, 1, 4, file);
			}
		}
		std::fclose(file);
		return true;
	}

	// RLE compressed 24 bit TGA, origin top left: one raw packet per line
	// start, then repeat packets.
	bool writeRLETGA(const std::string& _path, const Image& _image)
	{
		FILE* file = std::fopen(_path.c_str(), "wb");
		if(file == NULL)
			return false;
		uint8_t header[18] = {0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 24, 0x20};
		header[12] = (uint8_t)_image.width;
		header[14] = (uint8_t)_image.height;
		std::fwrite(header, 1, 18, file);
		for(unsigned y = 0; y < _image.height; ++y)
		{
			const uint8_t* row = &_image.rgba[y * _image.width * 4];
			unsigned x = 0;
			while(x < _image.width)
			{
				unsigned run = 1;
				while(x + run < _image.width && run < 128 && samePixel(&row[(x + run) * 4], &row[x * 4]))
					++run;
				if(run > 1)
				{
					std::fputc((int)(0x80 | (run - 1)), file);
					std::fputc(row[x*4+2], file);
					std::fputc(row[x*4+1], file);
					std::fputc(row[x*4+0], file);
					x += run;
				}
				else
				{
					unsigned raw = 1;
					while(x + raw < _image.width && raw < 128 && !samePixel(&row[(x + raw) * 4], &row[(x + raw - 1) * 4]))
						++raw;
					std::fputc((int)(raw - 1), file);
					for(unsigned i = 0; i < raw; ++i, ++x)
					{
						std::fputc(row[x*4+2], file);
						std::fputc(row[x*4+1], file);
						std::fputc(row[x*4+0], file);
					}
				}
			}
		}
		std::fclose(file);
		return true;
	}

	Image sampleImage()
	{
		Image image;
		image.init(37, 23);   // odd sizes on purpose
		for(unsigned y = 0; y < image.height; ++y)
			for(unsigned x = 0; x < image.width; ++x)
				image.set(x, y, (uint8_t)(x * 7), (uint8_t)(y * 11), (uint8_t)(x * y));
		return image;
	}

	// Reads _path with the tester's reader and compares it with _image.
	// 24 bit files have no alpha: alpha is ignored in that case.
	void checkTesterReader(const std::string& _path, const Image& _image, bool _compareAlpha)
	{
		FILE* file = std::fopen(_path.c_str(), "rb");
		CHECK(file != NULL);
		TGA_HEADER header;
		TGA_ReadHeader(&header, file);
		std::vector<uint8_t> pixels((size_t)header.width * header.height * 4, 0);
		CHECK(TGA_ReadDataRGBA8(&pixels[0], &header, file));
		std::fclose(file);
		CHECK(header.width == _image.width && header.height == _image.height);
		for(size_t i = 0; i < pixels.size() / 4; ++i)
		{
			CHECK(pixels[i*4+0] == _image.rgba[i*4+0]);
			CHECK(pixels[i*4+1] == _image.rgba[i*4+1]);
			CHECK(pixels[i*4+2] == _image.rgba[i*4+2]);
			if(_compareAlpha)
				CHECK(pixels[i*4+3] == 0xff);
		}
	}

	// §6.11: the reader honours the origin of the file.
	void testTGAReaderHonoursOrigin()
	{
		const Image image = sampleImage();
		CHECK(writeBottomLeftTGA("cdf_tests_bottom_left.tga", image));
		checkTesterReader("cdf_tests_bottom_left.tga", image, true);
		std::remove("cdf_tests_bottom_left.tga");

		std::string error;
		CHECK(saveTGA("cdf_tests_top_left.tga", image, error));
		checkTesterReader("cdf_tests_top_left.tga", image, true);
		std::remove("cdf_tests_top_left.tga");
	}

	// §6.12: RLE packets, repeat and raw, 24 bits.
	void testTGAReaderRLE()
	{
		Image image;
		image.init(40, 6);
		for(unsigned y = 0; y < 6; ++y)
			for(unsigned x = 0; x < 40; ++x)
				image.set(x, y, (uint8_t)((x / 5) * 40), (uint8_t)(y * 30), (uint8_t)((x % 7) * 30));
		CHECK(writeRLETGA("cdf_tests_rle.tga", image));
		checkTesterReader("cdf_tests_rle.tga", image, false);
		std::remove("cdf_tests_rle.tga");
	}

	// §6.11: the files written by DumpBuffer describe their origin and alpha
	// correctly: an independent reader finds the buffer back.
	void testDumpBufferDescriptor()
	{
		Image image;
		image.init(9, 5);
		for(unsigned y = 0; y < 5; ++y)
			for(unsigned x = 0; x < 9; ++x)
			{
				image.set(x, y, (uint8_t)(x * 20), (uint8_t)(y * 40), (uint8_t)(x + y));
				image.rgba[(y * 9 + x) * 4 + 3] = (uint8_t)(x * 25);   // alpha must be preserved
			}
		dumpBuffer4UB("cdf_tests_dump.tga", &image.rgba[0], 9, 5);
		FILE* file = std::fopen("cdf_tests_dump.tga", "rb");
		CHECK(file != NULL);
		uint8_t header[18];
		CHECK(std::fread(header, 1, 18, file) == 18);
		std::fclose(file);
		CHECK(header[16] == 32);
		CHECK((header[17] & 0x0f) == 8);               // 8 bits of alpha
		CHECK((header[17] & 0x30) == 0x20);            // top to bottom, left to right
		std::string error;
		Image reloaded;
		CHECK(loadTGA("cdf_tests_dump.tga", reloaded, error));
		CHECK(reloaded.rgba == image.rgba);
		std::remove("cdf_tests_dump.tga");
	}
}

	// ---- PNG reader of the bench ----

	// Writes _image as a PNG whose scanlines use the five filters in turn.
	bool writeTestPNG(const std::string& _path, const Image& _image)
	{
		std::vector<uint8_t> raw;
		for(unsigned y = 0; y < _image.height; ++y)
		{
			raw.push_back((uint8_t)(y % 5));
			for(unsigned x = 0; x < _image.width * 4; ++x)
			{
				const int v = _image.rgba[y * _image.width * 4 + x];
				const int a = x >= 4 ? _image.rgba[y * _image.width * 4 + x - 4] : 0;
				const int b = y > 0 ? _image.rgba[(y - 1) * _image.width * 4 + x] : 0;
				const int c = x >= 4 && y > 0 ? _image.rgba[(y - 1) * _image.width * 4 + x - 4] : 0;
				int filtered = v;
				switch(y % 5)
				{
				case 1: filtered = v - a; break;
				case 2: filtered = v - b; break;
				case 3: filtered = v - (a + b) / 2; break;
				case 4:
					{
						const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
						filtered = v - (pa <= pb && pa <= pc ? a : (pb <= pc ? b : c));
					}
					break;
				default: break;
				}
				raw.push_back((uint8_t)filtered);
			}
		}
		std::vector<uint8_t> zipped(raw.size() * 2 + 64);
		uLongf zippedSize = (uLongf)zipped.size();
		if(compress(&zipped[0], &zippedSize, &raw[0], (uLong)raw.size()) != Z_OK)
			return false;
		zipped.resize(zippedSize);

		FILE* file = std::fopen(_path.c_str(), "wb");
		if(file == NULL)
			return false;
		bool ok = true;
		const uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
		ok = ok && std::fwrite(signature, 1, 8, file) == 8;
		const uint8_t header[13] = {0, 0, 0, 3, 0, 0, 0, 2, 8, 6, 0, 0, 0};	// 3x2 RGBA
		const uint8_t nameIHDR[4] = {'I', 'H', 'D', 'R'};
		const uint8_t nameIDAT[4] = {'I', 'D', 'A', 'T'};
		const uint8_t nameIEND[4] = {'I', 'E', 'N', 'D'};
		const struct { const uint8_t* name; const uint8_t* data; unsigned length; } chunks[3] = {
			{nameIHDR, header, sizeof(header)}, {nameIDAT, &zipped[0], (unsigned)zipped.size()}, {nameIEND, header, 0}};
		for(unsigned i = 0; ok && i < 3; ++i)
		{
			const unsigned length = chunks[i].length;
			const uint8_t* reversed = (const uint8_t*)&length;
			uint8_t size[4] = {reversed[3], reversed[2], reversed[1], reversed[0]};
			ok = ok && std::fwrite(size, 1, 4, file) == 4 && std::fwrite(chunks[i].name, 1, 4, file) == 4;
			ok = ok && (length == 0 || std::fwrite(chunks[i].data, 1, length, file) == length);
			uint32_t crc = (uint32_t)crc32(0, chunks[i].name, 4);
			crc = (uint32_t)crc32(crc, chunks[i].data, length);
			const uint8_t* crcBytes = (const uint8_t*)&crc;
			uint8_t crcBE[4] = {crcBytes[3], crcBytes[2], crcBytes[1], crcBytes[0]};
			ok = ok && std::fwrite(crcBE, 1, 4, file) == 4;
		}
		std::fclose(file);
		return ok;
	}

	// Keeps the first 40 bytes: header and part of the first chunk.
	void truncateFile(const std::string& _path)
	{
		FILE* file = std::fopen(_path.c_str(), "rb");
		CHECK(file != NULL);
		uint8_t head[40];
		CHECK(std::fread(head, 1, sizeof(head), file) == sizeof(head));
		std::fclose(file);
		file = std::fopen(_path.c_str(), "wb");
		CHECK(file != NULL);
		CHECK(std::fwrite(head, 1, sizeof(head), file) == sizeof(head));
		std::fclose(file);
	}

	void testPNGReader()
	{
		Image image;
		image.init(3, 2);
		const uint8_t pixels[6][4] = {{255, 0, 0, 255}, {0, 255, 0, 128}, {0, 0, 255, 0},
		                             {10, 20, 30, 40}, {200, 150, 100, 50}, {1, 2, 3, 4}};
		for(unsigned y = 0; y < 2; ++y)
			for(unsigned x = 0; x < 3; ++x)
				for(unsigned c = 0; c < 4; ++c)
					image.rgba[(y * 3 + x) * 4 + c] = pixels[y * 3 + x][c];
		CHECK(writeTestPNG("cdf_tests_png.png", image));
		std::string error;
		Image loaded;
		CHECK(loadImage("cdf_tests_png.png", loaded, error));
		CHECK(loaded.width == 3 && loaded.height == 2);
		CHECK(loaded.rgba == image.rgba);
		std::remove("cdf_tests_png.png");

		// A truncated file is rejected, not decoded partially.
		CHECK(writeTestPNG("cdf_tests_png.png", image));
		truncateFile("cdf_tests_png.png");
		CHECK(!loadPNG("cdf_tests_png.png", loaded, error));
		CHECK(!error.empty());
		std::remove("cdf_tests_png.png");
	}

	// ---- Guaranteed mode: contract verifier (ROADMAP G3) ----

	// 24x24 grey image with a black horizontal band of _w rows starting at row 8
	// (rows 0..7 and 8+_w..23 are grey, 8 and 16-_w rows at least, and they
	// continue outside the image).
	Image bandImage(unsigned _w)
	{
		Image image;
		image.init(24, 24);
		image.fill(128, 128, 128);
		for(unsigned y = 8; y < 8 + _w; ++y)
			for(unsigned x = 0; x < 24; ++x)
				image.set(x, y, 0, 0, 0);
		return image;
	}

	// R1 on bands. The discrete opening (docs/guaranteed_mode.md, 5.1) keeps a
	// band of w pixels up to the diameter d = w + 0.25 on the quarter pixel
	// grid: the eroded lattice point at the middle of the band is at w / 2 of
	// both edges, and the tolerance is sqrt(2) / 8 = 0.18.
	void testVerifyRuleR1Bands()
	{
		VerifySettings settings;
		settings.factor = 4;
		settings.layers = 3;
		settings.minZoneWidth = 4;
		settings.maxZonesPerWindow = 0;

		// d = 4: a band of 3 pixels (1.5 < 4 / 2 - 0.18) is too thin, a band
		// of 4 pixels (2 >= 1.82) passes.
		VerifyReport report;
		Image image = bandImage(3);
		CHECK(verifyContract(report, &image.rgba[0], 24, 24, settings));
		CHECK(report.zoneCount == 3);
		CHECK(report.thinPixelCount == 72);
		CHECK(report.thinZoneCount == 1);
		CHECK(report.vanishingZoneCount == 1);
		CHECK(report.zones[1].pixelCount == 72);   // the band is the second zone, in raster order
		CHECK(report.zones[1].violationPixels == 72);
		CHECK(report.zones[1].minY == 8 && report.zones[1].maxY == 10);
		CHECK(report.thinMask[8 * 24 + 12] == 1);
		CHECK(report.thinMask[7 * 24 + 12] == 0);
		CHECK(!report.respected());
		image = bandImage(4);
		CHECK(verifyContract(report, &image.rgba[0], 24, 24, settings));
		CHECK(report.thinPixelCount == 0);
		CHECK(report.respected());
		CHECK(report.largestValidD == 4.25);

		// d = f * sqrt(2) = 5.66: a band of 5 pixels is too thin, a band of 6
		// passes; its largest safe d is 6.25.
		settings.minZoneWidth = 5.66;
		image = bandImage(5);
		CHECK(verifyContract(report, &image.rgba[0], 24, 24, settings));
		CHECK(report.thinPixelCount == 120);
		image = bandImage(6);
		CHECK(verifyContract(report, &image.rgba[0], 24, 24, settings));
		CHECK(report.thinPixelCount == 0);
		CHECK(report.largestValidD == 6.25);

		// A one pixel wide column: too thin from d = 1.5 on (0.5 < 0.75 - 0.18),
		// so its largest safe d is 1.25.
		image.init(16, 16);
		image.fill(128, 128, 128);
		for(unsigned y = 0; y < 16; ++y)
			image.set(8, y, 0, 0, 0);
		settings.minZoneWidth = 2;
		CHECK(verifyContract(report, &image.rgba[0], 16, 16, settings));
		CHECK(report.zoneCount == 3);
		CHECK(report.thinPixelCount == 16);
		CHECK(report.vanishingZoneCount == 1);
		CHECK(report.largestValidD == 1.25);
	}

	// R1 on corners and diagonal edges. A sharp right angle loses its tip
	// pixel for d >= 4: the tip centre is at sqrt(2) * (d / 2 - 1 / 2) = 2.12
	// of the nearest eroded lattice point (1.5, 1.5), beyond the radius 2,
	// while the next pixel (1, 0) is 1.58 away and kept. A 45 degree edge is
	// a staircase of such corners, but the zone continues behind each step:
	// the lattice point one quarter pixel inside the diagonal is at 1.41 of
	// the pixel centre and 1.77 from the other zone, so the edge passes.
	void testVerifyRuleR1Corners()
	{
		VerifySettings settings;
		settings.factor = 4;
		settings.layers = 3;
		settings.minZoneWidth = 4;
		settings.maxZonesPerWindow = 0;
		VerifyReport report;

		Image square;
		square.init(16, 16);
		square.fill(0, 0, 0);
		for(unsigned y = 5; y < 16; ++y)
			for(unsigned x = 5; x < 16; ++x)
				square.set(x, y, 200, 200, 200);
		CHECK(verifyContract(report, &square.rgba[0], 16, 16, settings));
		CHECK(report.zoneCount == 2);
		CHECK(report.thinPixelCount == 1);
		CHECK(report.thinZoneCount == 1);
		CHECK(report.vanishingZoneCount == 0);
		CHECK(report.thinMask[5 * 16 + 5] == 1);   // the tip
		CHECK(report.thinMask[5 * 16 + 6] == 0);
		CHECK(report.thinMask[6 * 16 + 5] == 0);
		CHECK(report.thinMask[6 * 16 + 6] == 0);
		// The tip is kept again for d <= 3.25 (lattice point (1, 1.25): 1.5
		// from the other zone, 1.6 from the tip centre).
		CHECK(report.largestValidD == 3.25);

		// A diamond |x - 8| + |y - 8| <= 7: the four edges pass, the four tips
		// (a lone pixel on a row of three) lose 3 pixels each.
		Image diamond;
		diamond.init(16, 16);
		diamond.fill(0, 0, 0);
		for(unsigned y = 0; y < 16; ++y)
			for(unsigned x = 0; x < 16; ++x)
				if(std::abs((int)x - 8) + std::abs((int)y - 8) <= 7)
					diamond.set(x, y, 200, 200, 200);
		CHECK(verifyContract(report, &diamond.rgba[0], 16, 16, settings));
		CHECK(report.zoneCount >= 2);   // the pseudo-luminosity segmentation may split the background
		CHECK(report.thinPixelCount == 12);
		CHECK(report.thinMask[1 * 16 + 8] == 1);   // top tip
		CHECK(report.thinMask[2 * 16 + 7] == 1);
		CHECK(report.thinMask[2 * 16 + 9] == 1);
		CHECK(report.thinMask[2 * 16 + 8] == 0);
		CHECK(report.thinMask[3 * 16 + 6] == 0);   // first staircase pixel: kept
		CHECK(report.thinMask[8 * 16 + 8] == 0);   // centre
		CHECK(!report.respected());

		// A black half plane limited by x + y = 11: the 45 degree edge is
		// kept entirely (the two pixels of the edge that end on the border of
		// the image are sharp tips and are not checked here).
		Image halfPlane;
		halfPlane.init(16, 16);
		halfPlane.fill(128, 128, 128);
		for(unsigned y = 0; y < 16; ++y)
			for(unsigned x = 0; x < 16; ++x)
				if(x + y <= 11)
					halfPlane.set(x, y, 0, 0, 0);
		CHECK(verifyContract(report, &halfPlane.rgba[0], 16, 16, settings));
		CHECK(report.zoneCount == 2);
		CHECK(report.thinPixelCount == 0);
		CHECK(report.respected());
	}

	// R2: four vertical bands of 4 pixels (one cell each) on 16x16 with f = 4.
	// The windows of texels 1 and 2 span three bands, the others two.
	void testVerifyRuleR2Bands()
	{
		VerifySettings settings;
		settings.factor = 4;
		settings.layers = 3;
		settings.minZoneWidth = 0;
		settings.maxZonesPerWindow = 2;
		Image image;
		image.init(16, 16);
		for(unsigned y = 0; y < 16; ++y)
			for(unsigned x = 0; x < 16; ++x)
			{
				const uint8_t v = (uint8_t)(40 * (x / 4) + 20);
				image.set(x, y, v, v, v);
			}
		VerifyReport report;
		CHECK(verifyContract(report, &image.rgba[0], 16, 16, settings));
		CHECK(report.zoneCount == 4);
		CHECK(report.maxZonesInWindow == 3);
		CHECK(report.denseWindowCount == 8);          // texels 1 and 2 of the 4 rows
		CHECK(report.zonesInWindow[0 * 4 + 0] == 2);  // clipped window: bands 0 and 1
		CHECK(report.zonesInWindow[0 * 4 + 1] == 3);
		CHECK(report.zonesInWindow[1 * 4 + 2] == 3);
		CHECK(report.zonesInWindow[3 * 4 + 3] == 2);
		CHECK(!report.respected());
		settings.maxZonesPerWindow = 3;
		CHECK(verifyContract(report, &image.rgba[0], 16, 16, settings));
		CHECK(report.denseWindowCount == 0);
		CHECK(report.respected());
		CHECK(report.zones[0].denseWindows == 0);
	}

	// R2: four zones meeting on a texel centre (ROADMAP G2): every cell holds
	// one zone, but the window of that texel holds the four.
	void testVerifyRuleR2CrossOnTexelCentre()
	{
		VerifySettings settings;
		settings.factor = 4;
		settings.layers = 3;
		settings.minZoneWidth = 0;
		settings.maxZonesPerWindow = 3;
		Image image;
		image.init(16, 16);
		for(unsigned y = 0; y < 16; ++y)
			for(unsigned x = 0; x < 16; ++x)
				image.set(x, y, x < 6 ? 30 : 200, y < 6 ? 30 : 200, 0);
		VerifyReport report;
		CHECK(verifyContract(report, &image.rgba[0], 16, 16, settings));
		CHECK(report.zoneCount == 4);
		CHECK(report.maxZonesInWindow == 4);
		CHECK(report.denseWindowCount == 1);
		CHECK(report.zonesInWindow[1 * 4 + 1] == 4);
		CHECK(report.zonesInWindow[0] == 1);
		for(unsigned i = 0; i < 4; ++i)
			CHECK(report.zones[i].denseWindows == 1);
	}

	// The violation map paints thin pixels in red and dense windows in cyan.
	void testVerifyViolationMap()
	{
		Image image = bandImage(2);
		VerifySettings settings;
		settings.factor = 4;
		settings.layers = 3;
		settings.minZoneWidth = 4;
		settings.maxZonesPerWindow = 1;
		VerifyReport report;
		CHECK(verifyContract(report, &image.rgba[0], 24, 24, settings));
		CHECK(report.thinPixelCount == 48);
		std::vector<uint8_t> map;
		buildViolationMap(map, &image.rgba[0], report);
		CHECK(map.size() == 24 * 24 * 4);
		const uint8_t* red = &map[(8 * 24 + 12) * 4];
		CHECK(red[0] == 255 && red[1] == 0 && red[2] == 0);
		// A grey pixel away from the window outlines (rows 2, 5, 6, ...) is
		// dimmed to 35 %.
		const uint8_t* dimmed = &map[(3 * 24 + 12) * 4];
		CHECK(dimmed[0] == 44 && dimmed[1] == 44 && dimmed[2] == 44);
		CHECK(std::string(formatReport(report)).find("contract violated") != std::string::npos);
	}

	// ---- Guaranteed mode: cell solver (ROADMAP G4) ----

	// Zone maps of the trap cases, on a 24 x 24 image (f = 4: 6 x 6 texels,
	// 7 x 7 cells, texel (i, j) centred on the pixel corner (4i + 2, 4j + 2)).
	// _case 0: three vertical bands separated at x = 10 and x = 18, the
	// centres of the texel columns 2 and 4, which are active for both zones
	// they separate. _case 1: cross whose junction is the centre of texel
	// (2, 2), pixel corner (10, 10). _case 2: cross on the cell boundary
	// x = 8, y = 8. _case 3: Y junction: zones 0 (left) and 1 (right) above
	// row 12, a stem of 4 pixels (zone 2) below, from x = 10 to 13.
	std::vector<int> trapZoneMap(unsigned _case)
	{
		std::vector<int> zones(24 * 24, 0);
		for(unsigned y = 0; y < 24; ++y)
			for(unsigned x = 0; x < 24; ++x)
			{
				int z = 0;
				if(_case == 0)
					z = x < 10 ? 0 : (x < 18 ? 1 : 2);
				else if(_case == 1)
					z = (x < 10 ? 0 : 1) + (y < 10 ? 0 : 2);
				else if(_case == 2)
					z = (x < 8 ? 0 : 1) + (y < 8 ? 0 : 2);
				else if(y <= 12)
					z = x < 12 ? 0 : 1;
				else
					z = (x >= 10 && x < 14) ? 2 : (x < 10 ? 0 : 1);
				zones[y * 24 + x] = z;
			}
		return zones;
	}

	// Runs the solver on a zone map with the given initial projection (zone
	// -> layer) and the shape rule off unless stated otherwise.
	void solveTrap(CellProblem& _problem, CellSolverReport& _report, std::vector<int>& _owners,
	               const std::vector<int>& _zones, unsigned _zoneCount, const unsigned* _layerOf,
	               unsigned _layers, bool _checkShape = false)
	{
		CellSolverSettings settings;
		settings.factor = 4;
		settings.layers = _layers;
		settings.checkShape = _checkShape;
		CHECK(buildCellProblem(_problem, _zones, 24, 24, _zoneCount, settings));
		std::vector<unsigned> layerOf(_zoneCount);
		for(unsigned z = 0; z < _zoneCount; ++z)
			layerOf[z] = _layerOf[z];
		CHECK(solveCells(_report, _owners, _problem, layerOf, settings));
		CHECK(_owners.size() == (size_t)_layers * _problem.texW * _problem.texH);
		CHECK(_report.cellCount == 49);
	}

	unsigned violatingCells(const CellProblem& _problem, const std::vector<int>& _owners, const CellSolverSettings& _settings)
	{
		unsigned count = 0;
		for(unsigned c = 0; c < _problem.cellW * _problem.cellH; ++c)
			count += checkCellRules(_problem, _owners, c, _settings) != 0;
		return count;
	}

	// Three bands, two layers (zones 0 and 2 in layer 0, zone 1 in layer 1):
	// no conflict, every cell satisfies the rules. The texels of the columns
	// 2 and 4 sit on the boundaries and are active for both zones they
	// separate: each is owned by one of them per layer. A texel inactive for
	// every zone of a layer belongs to nobody.
	void testCellSolverBands()
	{
		CellProblem problem;
		CellSolverReport report;
		std::vector<int> owners;
		const unsigned layerOf[3] = { 0, 1, 0 };
		CellSolverSettings settings;
		settings.factor = 4;
		settings.layers = 2;
		solveTrap(problem, report, owners, trapZoneMap(0), 3, layerOf, 2, true);
		CHECK(report.initialConflictCells == 0);
		CHECK(report.componentCount == 0);
		CHECK(report.solved());
		CHECK(violatingCells(problem, owners, settings) == 0);
		const size_t layer1 = problem.texW * problem.texH;
		const unsigned left = problem.texelIndex(2, 2), right = problem.texelIndex(4, 2);
		CHECK(problem.isActive(left, 0) && problem.isActive(left, 1) && !problem.isActive(left, 2));
		CHECK(problem.isActive(right, 1) && problem.isActive(right, 2) && !problem.isActive(right, 0));
		CHECK(owners[left] == 0 && owners[layer1 + left] == 1);
		CHECK(owners[right] == 2 && owners[layer1 + right] == 1);
		CHECK(owners[problem.texelIndex(1, 2)] == 0);        // inside zone 0
		CHECK(owners[layer1 + problem.texelIndex(1, 2)] == -1);  // inactive for zone 1: nobody
		CHECK(owners[problem.texelIndex(3, 2)] == -1);        // inside zone 1 only
		CHECK(owners[layer1 + problem.texelIndex(3, 2)] == 1);
	}

	// Cross on a texel centre, without the shape rule: the junction texel is
	// active for the four zones, so each layer must be uniform of a distinct
	// zone around it. Started with zones 0 and 1 in the same layer (a
	// conflicting projection), N = 4 solves the component and the junction
	// texel is owned by the four zones in four distinct layers; N = 3 is
	// unsolvable and the kernel is irreducible and made of cells of the
	// component.
	void testCellSolverCross()
	{
		CellProblem problem;
		CellSolverReport report;
		std::vector<int> owners;
		const unsigned layerOf4[4] = { 0, 0, 2, 3 };
		solveTrap(problem, report, owners, trapZoneMap(1), 4, layerOf4, 4);
		CHECK(report.initialConflictCells > 0);
		CHECK(report.componentCount == 1);
		CHECK(report.solvedComponents == 1);
		CHECK(report.solved());
		CHECK(report.kernels.empty());
		CellSolverSettings settings;
		settings.factor = 4;
		settings.layers = 4;
		settings.checkShape = false;
		CHECK(violatingCells(problem, owners, settings) == 0);
		const unsigned junction = problem.texelIndex(2, 2);
		for(unsigned z = 0; z < 4; ++z)
			CHECK(problem.isActive(junction, z));
		bool seen[4] = { false, false, false, false };
		for(unsigned k = 0; k < 4; ++k)
		{
			const int z = owners[k * problem.texW * problem.texH + junction];
			CHECK(z >= 0 && z < 4 && !seen[z]);
			seen[z] = true;
		}

		const unsigned layerOf3[4] = { 0, 1, 2, 0 };
		solveTrap(problem, report, owners, trapZoneMap(1), 4, layerOf3, 3);
		CHECK(report.componentCount == 1);
		CHECK(report.unsolvableComponents == 1);
		CHECK(!report.solved());
		CHECK(report.kernels.size() == 1);
		CHECK(report.kernels[0].irreducible);
		CHECK(!report.kernels[0].cells.empty());
		for(size_t i = 0; i < report.kernels[0].cells.size(); ++i)
			CHECK(report.cellStatus[report.kernels[0].cells[i]] == 2);

		// With the shape rule, the four cells around the junction hold the
		// right angle of their zone, which the bilinear interpolation of the
		// field cannot reproduce: with one zone per layer (each cell uniform
		// of its zone), the four junction cells fail (b) and the component
		// is unsolvable; the report blames the rule (b).
		const unsigned layerOf4b[4] = { 0, 1, 2, 3 };
		solveTrap(problem, report, owners, trapZoneMap(1), 4, layerOf4b, 4, true);
		CHECK(report.ruleB == 4);
		CHECK(report.shapeFailures > 0);
		CHECK(!report.solved());
		CHECK(report.unsolvableComponents == 1);
	}

	// Cross on a cell boundary: the texel (2, 2) touches the four zones and
	// its four surrounding cells share it, so the four zones need four
	// distinct layers: N = 4 is conflict free, N = 3 is unsolvable.
	void testCellSolverCrossOnCellBoundary()
	{
		CellProblem problem;
		CellSolverReport report;
		std::vector<int> owners;
		const unsigned layerOf4[4] = { 0, 1, 2, 3 };
		solveTrap(problem, report, owners, trapZoneMap(2), 4, layerOf4, 4);
		CHECK(report.initialConflictCells == 0);
		CHECK(report.solved());
		const unsigned layerOf3[4] = { 0, 1, 2, 0 };
		solveTrap(problem, report, owners, trapZoneMap(2), 4, layerOf3, 3);
		CHECK(report.unsolvableComponents == 1);
		CHECK(report.kernels.size() == 1);
		CHECK(!report.solved());
	}

	// Y junction: the stem cells are sandwiched between a texel active for
	// zones 0 and 2 and one active for zones 1 and 2, which forces three
	// distinct layers. Started with zones 0 and 1 in the same layer, N = 3
	// solves the component; N = 2 is unsolvable.
	void testCellSolverYJunction()
	{
		CellProblem problem;
		CellSolverReport report;
		std::vector<int> owners;
		const unsigned layerOf3[3] = { 0, 0, 2 };
		solveTrap(problem, report, owners, trapZoneMap(3), 3, layerOf3, 3);
		CHECK(report.initialConflictCells > 0);
		CHECK(report.solvedComponents == 1);
		CHECK(report.solved());
		CellSolverSettings settings;
		settings.factor = 4;
		settings.layers = 3;
		settings.checkShape = false;
		CHECK(violatingCells(problem, owners, settings) == 0);
		const unsigned layerOf2[3] = { 0, 1, 0 };
		solveTrap(problem, report, owners, trapZoneMap(3), 3, layerOf2, 2);
		CHECK(report.unsolvableComponents == 1);
		CHECK(!report.solved());
		CHECK(report.kernels.size() == 1 && !report.kernels[0].cells.empty());
	}

	// Initial projection from the best effort pipeline: on three bands of
	// distinct greys, the greedy puts the middle band (in conflict with both
	// others) on another layer than its neighbours, which are not in
	// conflict and share a layer.
	void testCellSolverGreedyLayerOf()
	{
		Image image;
		image.init(24, 24);
		for(unsigned y = 0; y < 24; ++y)
			for(unsigned x = 0; x < 24; ++x)
			{
				const unsigned char g = (unsigned char)(x < 8 ? 32 : (x < 16 ? 160 : 224));
				image.set(x, y, g, g, g);
			}
		std::vector<unsigned> layerOf;
		CHECK(greedyLayerOf(layerOf, &image.rgba[0], 24, 24, 4, 2));
		CHECK(layerOf.size() == 3);
		CHECK(layerOf[0] == layerOf[2]);            // the outer bands are not in conflict
		CHECK(layerOf[1] != layerOf[0]);            // the middle band conflicts with both
		CHECK(!greedyLayerOf(layerOf, &image.rgba[0], 24, 24, 5, 2));
	}

	// Wheel: a hub (zone 0, r < 6) surrounded by S sectors (zones 1..S,
	// 6 <= r < 20) and a background (zone S + 1), 64 x 64. Every window
	// sees at most three zones (hub, two sectors, or two sectors and the
	// background). The sectors around the hub form a cycle of pairwise
	// adjacent zones: the cells where the hub meets two sectors hold three
	// zones and force three distinct layers, so the sectors need two
	// layers when the cycle is even (N = 3 suffices: sectors alternate,
	// the hub and the background take the third one) and three when it is
	// odd, which leaves none for the hub: N = 4 is then needed (ROADMAP
	// G5 counter-example on K = N - 1). Started with the identity
	// projection (zone q in layer q % N), the even wheel is solved with
	// every cell verified, the odd one is unsolvable at N = 3 (exhaustive
	// search, irreducible kernel, conflict area around the hub) and
	// solved at N = 4.
	std::vector<int> wheelZoneMap(unsigned _sectors)
	{
		std::vector<int> zones(64 * 64, 0);
		for(unsigned y = 0; y < 64; ++y)
			for(unsigned x = 0; x < 64; ++x)
			{
				const double dx = x + 0.5 - 32, dy = y + 0.5 - 32;
				const double r = std::sqrt(dx * dx + dy * dy);
				int z = (int)_sectors + 1;
				if(r < 6)
					z = 0;
				else if(r < 20)
				{
					double a = std::atan2(dy, dx);
					if(a < 0)
						a += 2 * 3.14159265358979323846;
					z = 1 + (int)(a / (2 * 3.14159265358979323846) * _sectors) % (int)_sectors;
				}
				zones[y * 64 + x] = z;
			}
		return zones;
	}

	void testCellSolverWheel()
	{
		CellSolverSettings settings;
		settings.factor = 4;
		settings.checkShape = false;
		// The contradiction spans the ring of sectors around the hub (an
		// area of about 300 cells): the default growth limit (256) would
		// stop the search and report the component as limited, not unsolvable.
		settings.maxGrownCells = 4096;
		for(unsigned sectors = 3; sectors <= 5; ++sectors)
		{
			CellProblem problem;
			CellSolverReport report;
			std::vector<int> owners;
			const unsigned zoneCount = sectors + 2;
			settings.layers = 3;
			CHECK(buildCellProblem(problem, wheelZoneMap(sectors), 64, 64, zoneCount, settings));
			std::vector<unsigned> layerOf(zoneCount);
			for(unsigned z = 0; z < zoneCount; ++z)
				layerOf[z] = z % 3;
			CHECK(solveCells(report, owners, problem, layerOf, settings));
			CHECK(report.initialConflictCells > 0);
			if(sectors % 2 == 0)
			{
				CHECK(report.solved());
				CHECK(report.kernels.empty());
				CHECK(violatingCells(problem, owners, settings) == 0);
				continue;
			}
			CHECK(!report.solved());
			CHECK(report.unsolvableComponents >= 1);
			CHECK(report.limitedComponents == 0);
			CHECK(report.kernels.size() == report.unsolvableComponents);
			for(size_t k = 0; k < report.kernels.size(); ++k)
			{
				CHECK(report.kernels[k].irreducible);
				CHECK(!report.kernels[k].cells.empty());
				CHECK(report.kernels[k].area.size() >= report.kernels[k].cells.size());
			}
			// Two layers are not enough either (three zones in a cell).
			settings.layers = 2;
			CHECK(buildCellProblem(problem, wheelZoneMap(sectors), 64, 64, zoneCount, settings));
			for(unsigned z = 0; z < zoneCount; ++z)
				layerOf[z] = z % 2;
			CHECK(solveCells(report, owners, problem, layerOf, settings));
			CHECK(!report.solved());
			// Four layers solve the odd wheel, every cell verified.
			settings.layers = 4;
			CHECK(buildCellProblem(problem, wheelZoneMap(sectors), 64, 64, zoneCount, settings));
			for(unsigned z = 0; z < zoneCount; ++z)
				layerOf[z] = z % 4;
			CHECK(solveCells(report, owners, problem, layerOf, settings));
			CHECK(report.solved());
			CHECK(violatingCells(problem, owners, settings) == 0);
			settings.layers = 3;
		}
	}

	// ------------------------------------------------------------------
	// Guaranteed mode: correction (G6)

	// Colours a zone map: zone z gets the grey level _first + z * _step.
	void colourZones(Image& _image, const std::vector<int>& _zones, unsigned _first = 40, unsigned _step = 50)
	{
		_image.init(24, 24);
		for(unsigned p = 0; p < _zones.size(); ++p)
		{
			const unsigned char g = (unsigned char)(_first + _zones[p] * _step);
			_image.set(p % 24, p / 24, g, g, g);
		}
	}

	unsigned liveZones(const std::vector<int>& _zones, unsigned _zoneCount)
	{
		unsigned live = 0;
		for(unsigned z = 0; z < _zoneCount; ++z)
			for(size_t p = 0; p < _zones.size(); ++p)
				if(_zones[p] == (int)z)
				{
					++live;
					break;
				}
		return live;
	}

	// A one pixel line (zone 1, 18 pixels) across a background (zone 0): too
	// thin for d = 4. Thickened, the line gets the width d and respects R1;
	// deleted, it is merged into the background (its only neighbour) and
	// the background covers everything. Both corrections are reported.
	void testCorrectionThinLine()
	{
		std::vector<int> zones(24 * 24, 0);
		for(unsigned x = 3; x < 21; ++x)
			zones[11 * 24 + x] = 1;
		Image image;
		colourZones(image, zones);
		CorrectionSettings settings;
		settings.minZoneWidth = 4;
		settings.maxZonesPerWindow = 0;
		settings.thinPolicy = CorrectionSettings::Thicken;
		CorrectionReport report;
		std::vector<int> corrected = zones;
		CHECK(correctZones(report, corrected, 24, 24, 2, &image.rgba[0], settings));
		CHECK(report.r1Respected);
		CHECK(report.solverSolved);
		CHECK(report.thickenings >= 1);
		CHECK(report.merges == 0);
		CHECK(report.events.size() >= 1);
		CHECK(report.events[0].type == CorrectionEvent::Thicken);
		CHECK(report.events[0].reason == CorrectionEvent::RuleR1);
		CHECK(report.events[0].zone == 1);
		unsigned linePixels = 0;
		for(size_t p = 0; p < corrected.size(); ++p)
			linePixels += corrected[p] == 1;
		CHECK(linePixels > 18);                         // widened
		CHECK(liveZones(corrected, 2) == 2);            // still there
		{
			std::vector<unsigned> map(24 * 24);
			for(size_t p = 0; p < corrected.size(); ++p)
				map[p] = (unsigned)corrected[p];
			std::vector<uint8_t> thin;
			CHECK(markThinPixels(thin, map, 24, 24, 2) == 0);
		}

		settings.thinPolicy = CorrectionSettings::Delete;
		corrected = zones;
		CHECK(correctZones(report, corrected, 24, 24, 2, &image.rgba[0], settings));
		CHECK(report.r1Respected);
		CHECK(report.merges == 1);
		CHECK(report.thickenings == 0);
		CHECK(report.events.size() == 1);
		CHECK(report.events[0].type == CorrectionEvent::Merge);
		CHECK(report.events[0].zone == 1 && report.events[0].into == 0);
		CHECK(report.events[0].pixels == 18);
		CHECK(liveZones(corrected, 2) == 1);
		for(size_t p = 0; p < corrected.size(); ++p)
			CHECK(corrected[p] == 0);

		// Automatic policy: a contrasted line is thickened (elongation 18,
		// contrast 50 >= 48, 18 pixels >= 10), a small square of the same
		// colour (9 pixels < 10, elongation 1) is deleted.
		settings.thinPolicy = CorrectionSettings::Auto;
		settings.deleteAreaThreshold = 10;
		corrected = zones;
		CHECK(correctZones(report, corrected, 24, 24, 2, &image.rgba[0], settings));
		CHECK(report.thickenings >= 1 && report.merges == 0);
		CHECK(report.r1Respected);
		std::vector<int> square(24 * 24, 0);
		for(unsigned y = 10; y < 13; ++y)
			for(unsigned x = 10; x < 13; ++x)
				square[y * 24 + x] = 1;
		colourZones(image, square);
		corrected = square;
		CHECK(correctZones(report, corrected, 24, 24, 2, &image.rgba[0], settings));
		CHECK(report.merges == 1 && report.thickenings == 0);
		CHECK(report.r1Respected);

		// A large zone with a thin arm and sharp corners: it survives the
		// opening, so it is trimmed (the arm and the corner pixels are given to
		// the background), neither thickened nor deleted. 10 x 10 square with
		// a 1-pixel arm of 6 pixels.
		std::vector<int> arm(24 * 24, 0);
		for(unsigned y = 8; y < 18; ++y)
			for(unsigned x = 8; x < 18; ++x)
				arm[y * 24 + x] = 1;
		for(unsigned x = 18; x < 24; ++x)
			arm[12 * 24 + x] = 1;
		colourZones(image, arm);
		corrected = arm;
		CHECK(correctZones(report, corrected, 24, 24, 2, &image.rgba[0], settings));
		CHECK(report.trims >= 1 && report.thickenings == 0 && report.merges == 0);
		CHECK(report.r1Respected);
		CHECK(liveZones(corrected, 2) == 2);
		// The body of the square is kept (its 8 x 8 interior at least), the arm
		// is gone.
		unsigned armPixels = 0;
		for(size_t p = 0; p < corrected.size(); ++p)
			armPixels += corrected[p] == 1;
		CHECK(armPixels >= 64 && armPixels < 100 + 6);
		unsigned body = 0;
		for(unsigned y = 10; y < 16; ++y)
			for(unsigned x = 10; x < 16; ++x)
				body += corrected[y * 24 + x] == 1;
		CHECK(body == 36);
		CHECK(corrected[12 * 24 + 20] == 0);
	}

	// The odd wheel (three sectors around a hub, ROADMAP G5 counter-example)
	// has no solution with N = 3 although R1 and R2 are not asked: the
	// correction merges the least important zone of the conflict area and
	// the solver then succeeds. The cross on a texel centre holds four
	// zones in a window: with K = 2 the least important ones are merged
	// until every window respects R2.
	void testCorrectionSolverAndDensity()
	{
		Image image;
		CorrectionSettings settings;
		std::vector<int> zones = wheelZoneMap(3);
		std::vector<int> corrected = zones;
		image.init(64, 64);
		for(unsigned p = 0; p < zones.size(); ++p)
		{
			const unsigned char g = (unsigned char)(40 + zones[p] * 40);
			image.set(p % 64, p / 64, g, g, g);
		}
		// The ring of sectors spans about 300 cells: the growth limit of
		// the solver must let the search prove the component unsolvable.
		settings.solver.maxGrownCells = 4096;
		CorrectionReport report;
		CHECK(correctZones(report, corrected, 64, 64, 5, &image.rgba[0], settings));
		CHECK(!report.events.empty());
		CHECK(report.events[0].reason == CorrectionEvent::Solver);
		CHECK(report.events[0].type == CorrectionEvent::Merge);
		CHECK(report.solverSolved);
		CHECK(report.r1Respected && report.r2Respected);   // rules not asked
		CHECK(report.merges >= 1 && report.merges <= 2);
		CHECK(report.unsolvableComponents == 0 && report.limitedComponents == 0);
		// With the default growth limit the component is reported limited,
		// not unsolvable: its conflict area must still be reported.
		{
			CellSolverSettings limited = settings.solver;
			limited.maxGrownCells = 256;
			CellProblem problem;
			CHECK(buildCellProblem(problem, zones, 64, 64, 5, limited));
			std::vector<unsigned> layerOf(5);
			for(unsigned z = 0; z < 5; ++z)
				layerOf[z] = z % 3;
			CellSolverReport solverReport;
			std::vector<int> owners;
			CHECK(solveCells(solverReport, owners, problem, layerOf, limited));
			CHECK(solverReport.limitedComponents >= 1);
			for(size_t k = 0; k < solverReport.kernels.size(); ++k)
				CHECK(!solverReport.kernels[k].area.empty());
		}
		{
			// The corrected map is solved by the solver started from the
			// identity projection, every cell verified.
			CellSolverSettings solverSettings;
			solverSettings.checkShape = false;
			solverSettings.maxGrownCells = 4096;
			CellProblem problem;
			CHECK(buildCellProblem(problem, corrected, 64, 64, 5, solverSettings));
			std::vector<unsigned> layerOf(5);
			for(unsigned z = 0; z < 5; ++z)
				layerOf[z] = z % 3;
			CellSolverReport solverReport;
			std::vector<int> owners;
			CHECK(solveCells(solverReport, owners, problem, layerOf, solverSettings));
			CHECK(solverReport.solved());
			CHECK(violatingCells(problem, owners, solverSettings) == 0);
		}

		// Density: the cross on a texel centre, K = 2 (N = 3).
		std::vector<int> cross = trapZoneMap(1);
		colourZones(image, cross);
		std::vector<int> correctedCross = cross;
		settings.maxZonesPerWindow = 2;
		settings.solver.maxGrownCells = 4096;
		CHECK(correctZones(report, correctedCross, 24, 24, 4, &image.rgba[0], settings));
		CHECK(report.r2Respected);
		CHECK(report.merges >= 2);
		bool fromR2 = false;
		for(size_t i = 0; i < report.events.size(); ++i)
			fromR2 = fromR2 || report.events[i].reason == CorrectionEvent::RuleR2;
		CHECK(fromR2);
		CHECK(liveZones(correctedCross, 4) <= 2);
	}

int main()
{
	testExtractClusterNonSquareFactors();
	testExtractClusterLastRowAndColumn();
	testCellConflicts();
	testEncodeOneTexelOutput();
	testEncodeRejectsInvalidParameters();
	testSumOfConflictsCountsEachPairOnce();
	testLayerAssignmentMinimisesConflictWeight();
	testSplitsOnColourNotLuminance();
	testAntialiasedPixelsAsCoverage();
	testInputAlphaIsCoverage();
	testGradientLevelsAreWholePixels();
	testExactDistancesAtTexelCentres();
	testTGAReaderHonoursOrigin();
	testTGAReaderRLE();
	testDumpBufferDescriptor();
	testPNGReader();
	testDecoderBandFollowsTheGradient();
	testVerifyRuleR1Bands();
	testVerifyRuleR1Corners();
	testVerifyRuleR2Bands();
	testVerifyRuleR2CrossOnTexelCentre();
	testVerifyViolationMap();
	testCellSolverBands();
	testCellSolverCross();
	testCellSolverCrossOnCellBoundary();
	testCellSolverYJunction();
	testCellSolverGreedyLayerOf();
	testCellSolverWheel();
	testCorrectionThinLine();
	testCorrectionSolverAndDensity();
	std::printf("cdf_tests: %d checks passed\n", g_checks);
	return 0;
}
