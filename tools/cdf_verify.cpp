// cdf_verify: contract verifier of the guaranteed mode (ROADMAP G3).
//
// Checks the rules R1 (minimum zone width d) and R2 (maximum number of zones
// K per texel window) on an image, writes a violation map and a text report.
// Independent of any encoding: it is meant to be run before encoding an
// image that must be rendered exactly. See docs/guaranteed_mode.md.
//
// Exit codes: 0 the image was checked (the verdict is in the report, and 1
// with --strict when the contract is violated), 2 usage or unreadable input.

// stdafx.h first, as every file of the tester (DumpBuffer.hpp relies on it).
#include "stdafx.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "tga.h"
#include "DumpBuffer.hpp"

#include "CDFLibrary.h"
#include "Verify.hpp"

namespace
{
	struct Options
	{
		unsigned factor;
		unsigned layers;
		double minZoneWidth;        // 0: rule skipped
		bool   widthGiven;
		unsigned maxZonesPerWindow; // 0: rule skipped
		bool   zonesGiven;
		bool   listZones;
		bool   strict;
		std::string image;
		std::string map;
		Options() : factor(4), layers(3), minZoneWidth(0), widthGiven(false), maxZonesPerWindow(0),
		            zonesGiven(false), listZones(false), strict(false) {}
	};

	void printUsage()
	{
		std::printf(
			"usage: cdf_verify [options] image.tga\n"
			"  --factor f         reduction factor (default 4)\n"
			"  --layers N         number of layers (default 3)\n"
			"  --d WIDTH          rule R1: minimum zone width (default f * sqrt(2)); 0 skips the rule\n"
			"  --K ZONES          rule R2: maximum number of zones per texel window (default N - 1); 0 skips the rule\n"
			"  --map FILE.tga     write the violation map (red: too thin, cyan: window too dense)\n"
			"  --list-zones       list the zones concerned by a violation\n"
			"  --strict           exit code 1 when the contract is violated\n");
	}

	bool parseArgs(int _argc, char** _argv, Options& _options)
	{
		for(int i = 1; i < _argc; ++i)
		{
			const std::string arg = _argv[i];
			if(arg == "--factor" && i + 1 < _argc) _options.factor = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--layers" && i + 1 < _argc) _options.layers = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--d" && i + 1 < _argc) { _options.minZoneWidth = std::atof(_argv[++i]); _options.widthGiven = true; }
			else if(arg == "--K" && i + 1 < _argc) { _options.maxZonesPerWindow = (unsigned)std::atoi(_argv[++i]); _options.zonesGiven = true; }
			else if(arg == "--map" && i + 1 < _argc) _options.map = _argv[++i];
			else if(arg == "--list-zones") _options.listZones = true;
			else if(arg == "--strict") _options.strict = true;
			else if(arg == "--help" || arg == "-h") return false;
			else if(!arg.empty() && arg[0] == '-')
			{
				std::fprintf(stderr, "unknown option %s\n", arg.c_str());
				return false;
			}
			else if(_options.image.empty()) _options.image = arg;
			else return false;
		}
		return !_options.image.empty();
	}

	bool loadTGA(const std::string& _path, std::vector<uint8_t>& _rgba, unsigned& _width, unsigned& _height, std::string& _error)
	{
		FILE* file = std::fopen(_path.c_str(), "rb");
		if(file == NULL)
		{
			_error = "cannot open " + _path;
			return false;
		}
		TGA_HEADER header;
		TGA_ReadHeader(&header, file);
		_rgba.assign((size_t)header.width * header.height * 4, 0);
		const bool loaded = header.width > 0 && header.height > 0 && TGA_ReadDataRGBA8(&_rgba[0], &header, file);
		std::fclose(file);
		if(!loaded)
		{
			_error = "unsupported TGA file (true colour, 24 or 32 bits, uncompressed or RLE)";
			return false;
		}
		_width = header.width;
		_height = header.height;
		return true;
	}
}

int main(int _argc, char** _argv)
{
	Options options;
	if(!parseArgs(_argc, _argv, options) || options.factor == 0 || options.layers == 0 || options.layers > CDF_MAX_LAYERS)
	{
		printUsage();
		return 2;
	}
	VerifySettings settings;
	settings.factor = options.factor;
	settings.layers = options.layers;
	settings.minZoneWidth = options.widthGiven ? options.minZoneWidth : options.factor * std::sqrt(2.0);
	settings.maxZonesPerWindow = options.zonesGiven ? options.maxZonesPerWindow : options.layers - 1;

	std::vector<uint8_t> rgba;
	unsigned width, height;
	std::string error;
	if(!loadTGA(options.image, rgba, width, height, error))
	{
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}

	VerifyReport report;
	if(!verifyContract(report, &rgba[0], width, height, settings))
	{
		std::fprintf(stderr, "invalid settings: the size must be a multiple of f and N must be in [1, %d]\n", CDF_MAX_LAYERS);
		return 2;
	}

	std::fputs(formatReport(report).c_str(), stdout);
	if(options.listZones)
	{
		for(unsigned i = 0; i < report.zoneCount; ++i)
		{
			const ZoneInfo& z = report.zones[i];
			if(z.violationPixels == 0 && z.denseWindows == 0)
				continue;
			std::printf("  zone %u: %u pixels, box (%d, %d)-(%d, %d), %u thin pixels, %u dense windows\n",
			            i, z.pixelCount, z.minX, z.minY, z.maxX, z.maxY, z.violationPixels, z.denseWindows);
		}
	}
	if(!options.map.empty())
	{
		std::vector<uint8_t> map;
		buildViolationMap(map, &rgba[0], report);
		dumpBuffer4UB(options.map.c_str(), &map[0], (int)width, (int)height);
		std::printf("violation map written to %s\n", options.map.c_str());
	}
	return options.strict && !report.respected() ? 1 : 0;
}
