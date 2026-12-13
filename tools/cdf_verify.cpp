// cdf_verify: contract verifier of the guaranteed mode (ROADMAP G3).
//
// Checks the rules R1 (minimum zone width d) and R2 (maximum number of zones
// K per texel window) on an image, writes a violation map and a text report.
// Independent of any encoding: it is meant to be run before encoding an
// image that must be rendered exactly. See docs/guaranteed_mode.md.
//
// With --correct, it also corrects the zones (ROADMAP G6: trimming of the
// zones partly too thin, thickening or deletion of the zones entirely too
// thin, merges in the windows too dense and in the conflict areas of the
// solver), writes the corrected image (the pixels keep their colour; a pixel
// that changed zone while its former zone still exists takes the colour of
// its new zone) and reports every modification.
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
#include "Image.hpp"
#include "DumpBuffer.hpp"

#include "CDFLibrary.h"
#include "Verify.hpp"
#include "Correction.hpp"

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
		std::string correct;            // corrected image to write (empty: no correction)
		CorrectionSettings::ThinPolicy thinPolicy;
		unsigned maxRounds;             // bound on the passes of the correction
		unsigned maxEvents;             // corrections listed in the report
		Options() : factor(4), layers(3), minZoneWidth(0), widthGiven(false), maxZonesPerWindow(0),
		            zonesGiven(false), listZones(false), strict(false), thinPolicy(CorrectionSettings::Auto),
		            maxRounds(32), maxEvents(40) {}
	};

	void printUsage()
	{
		std::printf(
			"usage: cdf_verify [options] image.tga|image.png\n"
			"  --factor f         reduction factor (default 4)\n"
			"  --layers N         number of layers (default 3)\n"
			"  --d WIDTH          rule R1: minimum zone width (default f * sqrt(2)); 0 skips the rule\n"
			"  --K ZONES          rule R2: maximum number of zones per texel window (default N - 1); 0 skips the rule\n"
			"  --map FILE.tga     write the violation map (red: too thin, cyan: window too dense)\n"
			"  --list-zones       list the zones concerned by a violation\n"
			"  --strict           exit code 1 when the contract is violated\n"
			"  --correct FILE.tga correct the zones (G6) and write the corrected image\n"
			"  --thin-policy P    thin zones: auto (default), thicken or delete\n"
			"  --max-rounds R     bound on the passes of the correction (default 32)\n"
			"  --max-events E     corrections listed in the report (default 40)\n");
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
			else if(arg == "--correct" && i + 1 < _argc) _options.correct = _argv[++i];
			else if(arg == "--thin-policy" && i + 1 < _argc)
			{
				const std::string policy = _argv[++i];
				if(policy == "auto") _options.thinPolicy = CorrectionSettings::Auto;
				else if(policy == "thicken") _options.thinPolicy = CorrectionSettings::Thicken;
				else if(policy == "delete") _options.thinPolicy = CorrectionSettings::Delete;
				else return false;
			}
			else if(arg == "--max-rounds" && i + 1 < _argc) _options.maxRounds = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--max-events" && i + 1 < _argc) _options.maxEvents = (unsigned)std::atoi(_argv[++i]);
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
	// PNG files are read with the reader of the measurement bench.
	bool loaded = loadTGA(options.image, rgba, width, height, error);
	if(!loaded && options.image.size() > 4 && options.image.compare(options.image.size() - 4, 4, ".png") == 0)
	{
		Image image;
		loaded = loadPNG(options.image, image, error);
		if(loaded)
		{
			width = image.width;
			height = image.height;
			rgba = image.rgba;
		}
	}
	if(!loaded)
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
	if(!options.correct.empty())
	{
		// The zones of the verifier (B1/B2 segmentation, see segmentZones).
		std::vector<unsigned> zoneMap;
		const unsigned zoneCount = segmentZones(zoneMap, &rgba[0], width, height, settings.factor * settings.factor);
		std::vector<int> zones(zoneMap.begin(), zoneMap.end());
		// Mean colour of the original pixels of every zone (for the recolouring
		// of the pixels added by a thickening).
		std::vector<double> sum(zoneCount * 3, 0);
		std::vector<unsigned> count(zoneCount, 0);
		for(size_t p = 0; p < zoneMap.size(); ++p)
		{
			for(unsigned c = 0; c < 3; ++c)
				sum[3 * zoneMap[p] + c] += rgba[4 * p + c];
			++count[zoneMap[p]];
		}
		CorrectionSettings correction;
		correction.factor = options.factor;
		correction.layers = options.layers;
		correction.minZoneWidth = settings.minZoneWidth;
		correction.maxZonesPerWindow = settings.maxZonesPerWindow;
		correction.thinPolicy = options.thinPolicy;
		correction.maxRounds = options.maxRounds;
		CorrectionReport corrected;
		if(!correctZones(corrected, zones, width, height, zoneCount, &rgba[0], correction))
		{
			std::fprintf(stderr, "invalid settings for the correction\n");
			return 2;
		}
		std::fputs(formatCorrectionReport(corrected, options.maxEvents).c_str(), stdout);
		std::vector<unsigned char> live(zoneCount, 0);
		for(size_t p = 0; p < zones.size(); ++p)
			if(zones[p] >= 0)
				live[zones[p]] = 1;
		std::vector<uint8_t> image = rgba;
		unsigned recoloured = 0;
		for(size_t p = 0; p < zones.size(); ++p)
		{
			// A pixel whose zone changed while its former zone still exists was
			// added by a thickening or trimmed: it takes the colour of its new
			// zone. A merged zone disappears: its pixels keep their colour.
			if(zones[p] < 0 || zones[p] == (int)zoneMap[p] || !live[zoneMap[p]] || !count[zones[p]])
				continue;
			for(unsigned c = 0; c < 3; ++c)
				image[4 * p + c] = (uint8_t)(sum[3 * zones[p] + c] / count[zones[p]] + 0.5);
			++recoloured;
		}
		dumpBuffer4UB(options.correct.c_str(), &image[0], (int)width, (int)height);
		std::printf("corrected image written to %s (%u pixels recoloured by the correction)\n", options.correct.c_str(), recoloured);
	}
	return options.strict && !report.respected() ? 1 : 0;
}
