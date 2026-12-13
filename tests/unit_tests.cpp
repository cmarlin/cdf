// Unit tests of the corrections of ROADMAP 0.2 (one test per defect of
// ARCHITECTURE.md §6). Plain asserts: a failed test aborts with the line number.

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "Image.hpp"
#include <zlib.h>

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
	testPNGReader();
	std::printf("cdf_tests: %d checks passed\n", g_checks);
	return 0;
}
