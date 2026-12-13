// Unit tests of the corrections of ROADMAP 0.2 (one test per defect of
// ARCHITECTURE.md §6). Plain asserts: a failed test aborts with the line number.

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Image.hpp"

#include "CDFLibrary.h"
#include "ExtractCluster.hpp"
#include "ExtractLayer.hpp"
#include "DumpBuffer.hpp"
#include "tga.h"

namespace
{
	int g_checks = 0;

	#define CHECK(_condition) \
		do { ++g_checks; if(!(_condition)) { std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #_condition); std::exit(1); } } while(0)

	bool hasLink(const std::map<ClusterId, VTCluster>& _graph, ClusterId _a, ClusterId _b)
	{
		std::map<ClusterId, VTCluster>::const_iterator it = _graph.find(_a);
		return it != _graph.end() && it->second.m_links.count(_b) != 0;
	}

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
		std::map<ClusterId, VTCluster> graph;
		extractCluster(graph, 4, 4, nonSquareIds(), 16, 8);
		CHECK(hasLink(graph, 2, 0));
		CHECK(hasLink(graph, 2, 3));
		CHECK(hasLink(graph, 3, 2));
	}

	// §6.7: clusters meeting only along the last row of tiles must be linked.
	void testExtractClusterLastRowAndColumn()
	{
		std::vector<ClusterId> ids(8 * 8, 0);
		for(unsigned y = 4; y < 8; ++y)
			for(unsigned x = 0; x < 8; ++x)
				ids[y * 8 + x] = x < 4 ? 1 : 2;
		std::map<ClusterId, VTCluster> graph;
		extractCluster(graph, 2, 2, ids, 8, 8);
		CHECK(hasLink(graph, 1, 2));
		CHECK(hasLink(graph, 0, 1));
		CHECK(hasLink(graph, 0, 2));

		// Last column only: clusters meeting along the right border.
		for(unsigned y = 0; y < 8; ++y)
			for(unsigned x = 0; x < 8; ++x)
				ids[y * 8 + x] = y < 4 ? (x < 4 ? 4 : 5) : 4;
		graph.clear();
		extractCluster(graph, 2, 2, ids, 8, 8);
		CHECK(hasLink(graph, 4, 5));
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
		std::map<ClusterId, VTCluster> graph;
		std::map<ClusterId, VTCluster>::iterator a = addOrGetCluster(graph, 0);
		std::map<ClusterId, VTCluster>::iterator b = addOrGetCluster(graph, 1);
		std::map<ClusterId, VTCluster>::iterator c = addOrGetCluster(graph, 2);
		addClusterLink(a, 1, 5);
		addClusterLink(b, 0, 5);
		addClusterLink(b, 2, 2);
		addClusterLink(c, 1, 2);
		CHECK(sumOfConflicts(graph) == 7);
		std::vector<std::set<ClusterId> > layers;
		CHECK(extractLayers(layers, 1, graph) == 7);
		CHECK(extractLayers(layers, 3, graph) == 0);
		CHECK(layers.size() == 3);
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
	std::printf("cdf_tests: %d checks passed\n", g_checks);
	return 0;
}
