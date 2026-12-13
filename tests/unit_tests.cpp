// Unit tests of the corrections of ROADMAP 0.2 (one test per defect of
// ARCHITECTURE.md §6). Plain asserts: a failed test aborts with the line number.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "Image.hpp"

#include "CDFLibrary.h"
#include "ExtractCluster.hpp"
#include "ExtractLayer.hpp"
#include "DumpBuffer.hpp"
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

int main()
{
	testExtractClusterNonSquareFactors();
	testExtractClusterLastRowAndColumn();
	testEncodeOneTexelOutput();
	testEncodeRejectsInvalidParameters();
	testSumOfConflictsCountsEachPairOnce();
	testTGAReaderHonoursOrigin();
	testTGAReaderRLE();
	testDumpBufferDescriptor();
	testVerifyRuleR1Bands();
	testVerifyRuleR1Corners();
	testVerifyRuleR2Bands();
	testVerifyRuleR2CrossOnTexelCentre();
	testVerifyViolationMap();
	std::printf("cdf_tests: %d checks passed\n", g_checks);
	return 0;
}
