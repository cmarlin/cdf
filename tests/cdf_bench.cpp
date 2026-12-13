// Measurement bench of ROADMAP 0.1.
//
// Encodes images with CDFLibrary, decodes the layers with a software replica
// of the demo shader and compares the result with the source image. It also
// serves as non regression test: the encoded layers are hashed and compared
// with a baseline file (ctest runs it that way).

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "Decoder.hpp"
#include "Image.hpp"
#include "Metrics.hpp"

#include "CDFLibrary.h"

#if !defined(_WIN32)
#include <unistd.h>
#else
#include <io.h>
#define dup _dup
#define dup2 _dup2
#define close _close
#endif

#ifndef CDF_DOCS_DIR
#define CDF_DOCS_DIR "."
#endif

namespace
{
	const unsigned kMaxLayers = CDF_MAX_LAYERS;

	struct Options
	{
		unsigned factor;
		unsigned layers;
		bool corpus;
		std::string outdir;
		bool table;
		std::string baseline;
		std::string update;
		bool allowChange;
		unsigned colourTolerance;
		unsigned blendTolerance;
		std::string background;
		float alphaSlope;
		std::string filter;
		std::vector<std::string> images;
		Options() : factor(4), layers(3), corpus(false), table(false), allowChange(false), colourTolerance(0), blendTolerance(12), alphaSlope(3.0f) {}
	};

	struct TestCase
	{
		std::string name;
		Image image;
	};

	void printUsage()
	{
		std::printf(
			"usage: cdf_bench [options] [image.tga ...]\n"
			"  --factor f        reduction factor (default 4)\n"
			"  --layers N        number of layers (default 3)\n"
			"  --colour-tolerance T  max channel difference inside a zone (default 0: exact colour)\n"
			"  --blend-tolerance T  max channel difference of an antialiased pixel from the blend of its neighbours (default 12)\n"
			"  --background R,G,B  colour the input alpha is a coverage of (default 0,0,0)\n"			"  --alpha-slope S    alpha units per HR pixel of signed distance (default 3)\n"
			"  --corpus          add the synthetic corpus and the Patrick Star image (both orientations)\n"
				"  images may be TGA or PNG\n"
			"  --filter TEXT     only run the cases whose name contains TEXT\n"
			"  --outdir DIR      write the decoded image and the error map of every case as TGA\n"
			"  --table           print the errors split by reference colour\n"
			"  --baseline FILE   compare the encoded layers and the metrics with FILE, fail on a change\n"
			"  --allow-change    with --baseline: accept a changed encoding when no metric regresses\n"
			"  --update FILE     write the baseline FILE from this run\n");
	}

	// The library logs its progress with printf; keep the bench output readable.
	void silenceStdout(bool _silence)
	{
		static int saved = -1;
		if(_silence)
		{
			std::fflush(stdout);
#if defined(_WIN32)
			saved = _dup(1);
			FILE* null = std::freopen("NUL", "w", stdout);
#else
			saved = dup(1);
			FILE* null = std::freopen("/dev/null", "w", stdout);
#endif
			(void)null;
		}
		else if(saved >= 0)
		{
			std::fflush(stdout);
#if defined(_WIN32)
			_dup2(saved, 1);
#else
			dup2(saved, 1);
#endif
			close(saved);
			saved = -1;
		}
	}

	uint64_t fnv1a(const uint8_t* _data, size_t _size, uint64_t _hash)
	{
		for(size_t i = 0; i < _size; ++i)
		{
			_hash ^= _data[i];
			_hash *= 1099511628211ull;
		}
		return _hash;
	}

	bool parseArgs(int _argc, char** _argv, Options& _options)
	{
		for(int i = 1; i < _argc; ++i)
		{
			const std::string arg = _argv[i];
			if(arg == "--factor" && i + 1 < _argc) _options.factor = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--layers" && i + 1 < _argc) _options.layers = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--corpus") _options.corpus = true;
			else if(arg == "--colour-tolerance" && i + 1 < _argc) _options.colourTolerance = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--blend-tolerance" && i + 1 < _argc) _options.blendTolerance = (unsigned)std::atoi(_argv[++i]);
			else if(arg == "--background" && i + 1 < _argc) _options.background = _argv[++i];
			else if(arg == "--alpha-slope" && i + 1 < _argc) _options.alphaSlope = (float)std::atof(_argv[++i]);
			else if(arg == "--outdir" && i + 1 < _argc) _options.outdir = _argv[++i];
			else if(arg == "--table") _options.table = true;
			else if(arg == "--baseline" && i + 1 < _argc) _options.baseline = _argv[++i];
			else if(arg == "--update" && i + 1 < _argc) _options.update = _argv[++i];
			else if(arg == "--allow-change") _options.allowChange = true;
			else if(arg == "--filter" && i + 1 < _argc) _options.filter = _argv[++i];
			else if(arg == "--help" || arg == "-h") return false;
			else if(!arg.empty() && arg[0] == '-')
			{
				std::fprintf(stderr, "unknown option %s\n", arg.c_str());
				return false;
			}
			else _options.images.push_back(arg);
		}
		return true;
	}

	bool buildCorpus(std::vector<TestCase>& _cases, std::string& _error)
	{
		const std::vector<CorpusItem> items = syntheticCorpus();
		for(size_t i = 0; i < items.size(); ++i)
		{
			TestCase item;
			item.name = items[i].name;
			items[i].generate(item.image);
			_cases.push_back(item);
		}
		// The reference image is the vector drawing of the documentation,
		// rasterised once (docs/patrick_star.svg, 512x512).
		TestCase patrick;
		if(!loadPNG(std::string(CDF_DOCS_DIR) + "/patrick_star_512.png", patrick.image, _error))
			return false;
		patrick.name = "patrick";
		_cases.push_back(patrick);
		TestCase flipped = patrick;
		flipped.name = "patrick_flipped";
		flipVertical(flipped.image);
		_cases.push_back(flipped);
		return true;
	}

	struct BaselineEntry
	{
		unsigned factor, layers;
		uint64_t hash;
		double encodeMs;
		Metrics metrics;
		BaselineEntry() : factor(0), layers(0), hash(0), encodeMs(0.0) {}
	};

	bool readBaseline(const std::string& _path, std::map<std::string, BaselineEntry>& _entries)
	{
		FILE* file = std::fopen(_path.c_str(), "r");
		if(file == NULL)
		{
			std::fprintf(stderr, "cannot read baseline %s\n", _path.c_str());
			return false;
		}
		char line[256];
		std::string current;
		while(std::fgets(line, sizeof(line), file) != NULL)
		{
			char name[200], key[32];
			unsigned factor, layers;
			double value;
			unsigned long long hash;
			if(line[0] == '[')
			{
				if(std::sscanf(line, "[%199[^]]] f=%u N=%u", name, &factor, &layers) == 3)
				{
					current = name;
					_entries[current].factor = factor;
					_entries[current].layers = layers;
				}
				else
					current.clear();
			}
			else if(!current.empty() && std::sscanf(line, "hash %llx", &hash) == 1)
				_entries[current].hash = hash;
			else if(!current.empty() && std::sscanf(line, "%31s %lf", key, &value) == 2)
			{
				BaselineEntry& entry = _entries[current];
				if(std::strcmp(key, "strong") == 0) entry.metrics.strong = value;
				else if(std::strcmp(key, "strongNoBand") == 0) entry.metrics.strongNoBand = value;
				else if(std::strcmp(key, "weak") == 0) entry.metrics.weak = value;
				else if(std::strcmp(key, "holes") == 0) entry.metrics.holes = value;
				else if(std::strcmp(key, "psnr") == 0) entry.metrics.psnr = value;
			}
		}
		std::fclose(file);
		return true;
	}

	void writeBaseline(const std::string& _path, const std::vector<TestCase>& _cases,
	                   const std::map<std::string, BaselineEntry>& _entries)
	{
		FILE* file = std::fopen(_path.c_str(), "w");
		if(file == NULL)
		{
			std::fprintf(stderr, "cannot write baseline %s\n", _path.c_str());
			return;
		}
		std::fprintf(file, "# cdf_bench baseline: hash of the encoded layers, then the metrics\n");
		for(size_t i = 0; i < _cases.size(); ++i)
		{
			std::map<std::string, BaselineEntry>::const_iterator it = _entries.find(_cases[i].name);
			if(it == _entries.end())
				continue;
			const BaselineEntry& e = it->second;
			std::fprintf(file, "[%s] f=%u N=%u\n", _cases[i].name.c_str(), e.factor, e.layers);
			std::fprintf(file, "hash %016llx\n", (unsigned long long)e.hash);
			std::fprintf(file, "strong %.4f\nstrongNoBand %.4f\nweak %.4f\nholes %.4f\npsnr %.4f\n",
			             e.metrics.strong, e.metrics.strongNoBand, e.metrics.weak, e.metrics.holes, e.metrics.psnr);
		}
		std::fclose(file);
	}

	bool runCase(const TestCase& _case, const Options& _options, BaselineEntry& _entry,
	             Decoded& _decoded, std::string& _failure)
	{
		const unsigned width = _case.image.width, height = _case.image.height;
		if(width % _options.factor || height % _options.factor)
		{
			_failure = "size is not a multiple of the factor";
			return false;
		}
		InputData input;
		input.m_width = width;
		input.m_height = height;
		// EncodeCDF only reads the input; its signature predates const correctness
		input.m_bufferRGBA8 = &const_cast<Image&>(_case.image).rgba[0];

		const unsigned texWidth = width / _options.factor, texHeight = height / _options.factor;
		std::vector<std::vector<uint8_t> > buffers(_options.layers);
		std::vector<const uint8_t*> layers(_options.layers);
		OutputData output;
		output.m_width = texWidth;
		output.m_height = texHeight;
		for(unsigned i = 0; i < _options.layers; ++i)
		{
			buffers[i].assign((size_t)texWidth * texHeight * 4, 0);
			output.m_bufferRGBA8[i] = &buffers[i][0];
			layers[i] = &buffers[i][0];
		}

		EncodeConfiguration config;
		config.m_layer = _options.layers;
		config.m_colourTolerance = _options.colourTolerance;
		config.m_blendTolerance = _options.blendTolerance;
		config.m_alphaSlope = _options.alphaSlope;
		if(!_options.background.empty())
			std::sscanf(_options.background.c_str(), "%hhu,%hhu,%hhu", &config.m_backgroundColour[0], &config.m_backgroundColour[1], &config.m_backgroundColour[2]);
		EncodeResult result;
		const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
		silenceStdout(true);
		EncodeCDF(result, config, output, input);
		silenceStdout(false);
		_entry.encodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		if(result.m_status != EncodeResult::EncodeStatus_Success)
		{
			_failure = result.m_msg ? result.m_msg : "encoding failed";
			return false;
		}

		_entry.factor = _options.factor;
		_entry.layers = _options.layers;
		_entry.hash = 1469598103934665603ull;
		for(unsigned i = 0; i < _options.layers; ++i)
			_entry.hash = fnv1a(layers[i], buffers[i].size(), _entry.hash);
		decodeLayers(layers, texWidth, texHeight, width, height, _decoded);
		computeMetrics(_case.image, _decoded, _entry.metrics);
		return true;
	}
}

int main(int _argc, char** _argv)
{
	Options options;
	if(!parseArgs(_argc, _argv, options) || options.factor == 0 || options.layers == 0 || options.layers > kMaxLayers)
	{
		printUsage();
		return 2;
	}

	std::vector<TestCase> cases;
	std::string error;
	if(options.corpus && !buildCorpus(cases, error))
	{
		std::fprintf(stderr, "%s\n", error.c_str());
		return 2;
	}
	if(options.corpus && cases.size() <= syntheticCorpus().size())
		std::fprintf(stderr, "warning: %s (synthetic corpus only)\n", error.c_str());
	for(size_t i = 0; i < options.images.size(); ++i)
	{
		TestCase item;
		std::string::size_type slash = options.images[i].find_last_of("/\\");
		item.name = slash == std::string::npos ? options.images[i] : options.images[i].substr(slash + 1);
		if(!loadImage(options.images[i], item.image, error))
		{
			std::fprintf(stderr, "%s: %s\n", options.images[i].c_str(), error.c_str());
			return 2;
		}
		cases.push_back(item);
	}
	if(!options.filter.empty())
	{
		std::vector<TestCase> kept;
		for(size_t i = 0; i < cases.size(); ++i)
			if(cases[i].name.find(options.filter) != std::string::npos)
				kept.push_back(cases[i]);
		cases.swap(kept);
	}
	if(cases.empty())
	{
		std::fprintf(stderr, "nothing to run (use --corpus or give TGA images)\n");
		return 2;
	}

	std::map<std::string, BaselineEntry> results;
	std::map<std::string, BaselineEntry> baseline;
	const bool checking = !options.baseline.empty();
	if(checking && !readBaseline(options.baseline, baseline))
		return 2;

	std::printf("%-18s %5s %7s %9s %9s %7s %7s %7s\n", "case", "ms", "strong", "no band", "weak", "holes", "psnr", "hash");
	int failures = 0;
	for(size_t i = 0; i < cases.size(); ++i)
	{
		BaselineEntry entry;
		Decoded decoded;
		std::string failure;
		if(!runCase(cases[i], options, entry, decoded, failure))
		{
			std::printf("%-18s FAILED: %s\n", cases[i].name.c_str(), failure.c_str());
			++failures;
			continue;
		}
		results[cases[i].name] = entry;
		std::printf("%-18s %5.0f %8.2f%% %8.2f%% %6.2f%% %6.2f%% %6.2f %08llx\n", cases[i].name.c_str(), entry.encodeMs,
		            entry.metrics.strong, entry.metrics.strongNoBand, entry.metrics.weak, entry.metrics.holes,
		            entry.metrics.psnr, (unsigned long long)(entry.hash & 0xffffffffull));
		if(options.table)
		{
			std::vector<ColourRow> rows;
			computeColourTable(cases[i].image, decoded, rows);
			std::fputs(formatColourTable(rows).c_str(), stdout);
		}
		if(!options.outdir.empty())
		{
			Image decodedImage;
			decodedImage.init(cases[i].image.width, cases[i].image.height);
			for(size_t p = 0; p < decoded.rgb.size() / 3; ++p)
			{
				decodedImage.rgba[p * 4 + 0] = decoded.rgb[p * 3 + 0];
				decodedImage.rgba[p * 4 + 1] = decoded.rgb[p * 3 + 1];
				decodedImage.rgba[p * 4 + 2] = decoded.rgb[p * 3 + 2];
				decodedImage.rgba[p * 4 + 3] = 0xff;
			}
			Image errorMap;
			buildErrorMap(cases[i].image, decoded, errorMap);
			std::string ignored;
			saveTGA(options.outdir + "/" + cases[i].name + "_decoded.tga", decodedImage, ignored);
			saveTGA(options.outdir + "/" + cases[i].name + "_error.tga", errorMap, ignored);
		}
		if(checking)
		{
			std::map<std::string, BaselineEntry>::const_iterator expected = baseline.find(cases[i].name);
			if(expected == baseline.end())
			{
				std::printf("  baseline: no entry for this case\n");
				++failures;
			}
			else if(expected->second.hash != entry.hash)
			{
				const Metrics& a = expected->second.metrics;
				const Metrics& b = entry.metrics;
				const bool regress = b.strong > a.strong + 0.1 || b.strongNoBand > a.strongNoBand + 0.1
				                     || b.holes > a.holes + 0.1 || b.psnr < a.psnr - 0.1;
				std::printf("  baseline: encoding changed (strong %+.2f, no band %+.2f, holes %+.2f, psnr %+.2f)%s\n",
				            b.strong - a.strong, b.strongNoBand - a.strongNoBand, b.holes - a.holes, b.psnr - a.psnr,
				            regress ? ", metrics regressed" : ", metrics not worse");
				if(regress || !options.allowChange)
					++failures;
			}
		}
	}

	if(!options.update.empty())
		writeBaseline(options.update, cases, results);
	if(checking)
		std::printf(failures ? "FAILED (%d)\n" : "PASSED\n", failures);
	return failures ? 1 : 0;
}
