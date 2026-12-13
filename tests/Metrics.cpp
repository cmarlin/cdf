#include "Metrics.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace
{
	const int kStrongThreshold = 48;
	const int kWeakThreshold = 16;
	const int kBandThreshold = 16;
	const double kMinimumSurface = 0.5;   // percent

	int channelDifference(const uint8_t* _a, const uint8_t* _b)
	{
		int difference = 0;
		for(int c = 0; c < 3; ++c)
			difference = std::max(difference, std::abs((int)_a[c] - (int)_b[c]));
		return difference;
	}

	int pixelDifference(const Image& _reference, const Decoded& _decoded, size_t _pixel)
	{
		return channelDifference(&_reference.rgba[_pixel * 4], &_decoded.rgb[_pixel * 3]);
	}
}

void computeMetrics(const Image& _reference, const Decoded& _decoded, Metrics& _metrics)
{
	_metrics = Metrics();
	const unsigned width = _reference.width, height = _reference.height;
	const size_t pixelCount = (size_t)width * height;
	if(pixelCount == 0)
		return;

	std::vector<uint8_t> band(pixelCount, 0);
	for(unsigned y = 0; y < height; ++y)
	{
		for(unsigned x = 0; x < width; ++x)
		{
			const uint8_t* centre = &_reference.rgba[((size_t)y * width + x) * 4];
			for(int dy = -1; dy <= 1; ++dy)
				for(int dx = -1; dx <= 1; ++dx)
				{
					const int nx = (int)x + dx, ny = (int)y + dy;
					if((dx != 0 || dy != 0) && _reference.inside(nx, ny)
					   && channelDifference(centre, &_reference.rgba[((size_t)ny * width + nx) * 4]) >= kBandThreshold)
						band[(size_t)y * width + x] = 1;
				}
		}
	}

	size_t strong = 0, strongNoBand = 0, weak = 0, holes = 0, noBand = 0;
	double squaredError = 0.0;
	for(size_t pixel = 0; pixel < pixelCount; ++pixel)
	{
		const int difference = pixelDifference(_reference, _decoded, pixel);
		for(int c = 0; c < 3; ++c)
		{
			const double e = (int)_reference.rgba[pixel * 4 + c] - (int)_decoded.rgb[pixel * 3 + c];
			squaredError += e * e;
		}
		if(difference >= kStrongThreshold)
		{
			++strong;
			if(!band[pixel])
				++strongNoBand;
		}
		else if(difference >= kWeakThreshold)
			++weak;
		holes += _decoded.hole[pixel];
		noBand += !band[pixel];
	}
	_metrics.strong = 100.0 * strong / pixelCount;
	_metrics.strongNoBand = noBand ? 100.0 * strongNoBand / noBand : 0.0;
	_metrics.weak = 100.0 * weak / pixelCount;
	_metrics.holes = 100.0 * holes / pixelCount;
	_metrics.psnr = squaredError > 0.0 ? 10.0 * std::log10(255.0 * 255.0 * pixelCount * 3 / squaredError) : 99.0;
}

void computeColourTable(const Image& _reference, const Decoded& _decoded, std::vector<ColourRow>& _rows)
{
	_rows.clear();
	const size_t pixelCount = (size_t)_reference.width * _reference.height;
	if(pixelCount == 0)
		return;

	std::map<uint32_t, size_t> counts;
	for(size_t pixel = 0; pixel < pixelCount; ++pixel)
	{
		const uint8_t* p = &_reference.rgba[pixel * 4];
		counts[(uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)]++;
	}

	std::map<uint32_t, size_t> rowIndex;
	for(std::map<uint32_t, size_t>::const_iterator it = counts.begin(); it != counts.end(); ++it)
	{
		if(100.0 * it->second / pixelCount < kMinimumSurface)
			continue;
		ColourRow row;
		row.other = false;
		row.colour[0] = (uint8_t)(it->first & 0xff);
		row.colour[1] = (uint8_t)((it->first >> 8) & 0xff);
		row.colour[2] = (uint8_t)((it->first >> 16) & 0xff);
		rowIndex[it->first] = _rows.size();
		_rows.push_back(row);
	}
	const size_t otherIndex = _rows.size();
	ColourRow other;
	other.other = true;
	_rows.push_back(other);

	std::vector<size_t> totals(_rows.size(), 0), strong(_rows.size(), 0), holes(_rows.size(), 0);
	for(size_t pixel = 0; pixel < pixelCount; ++pixel)
	{
		const uint8_t* p = &_reference.rgba[pixel * 4];
		const uint32_t key = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
		std::map<uint32_t, size_t>::const_iterator found = rowIndex.find(key);
		const size_t row = found == rowIndex.end() ? otherIndex : found->second;
		++totals[row];
		strong[row] += pixelDifference(_reference, _decoded, pixel) >= kStrongThreshold;
		holes[row] += _decoded.hole[pixel];
	}
	for(size_t row = 0; row < _rows.size(); ++row)
	{
		_rows[row].surface = 100.0 * totals[row] / pixelCount;
		_rows[row].strong = totals[row] ? 100.0 * strong[row] / totals[row] : 0.0;
		_rows[row].holes = totals[row] ? 100.0 * holes[row] / totals[row] : 0.0;
	}
}

std::string formatColourTable(const std::vector<ColourRow>& _rows)
{
	std::string text = "  colour        surface  strong   holes\n";
	char line[128];
	for(size_t row = 0; row < _rows.size(); ++row)
	{
		const ColourRow& r = _rows[row];
		if(r.other)
			std::snprintf(line, sizeof(line), "  %-12s %7.1f%% %6.1f%% %6.1f%%\n", "other", r.surface, r.strong, r.holes);
		else
			std::snprintf(line, sizeof(line), "  %3u,%3u,%3u   %7.1f%% %6.1f%% %6.1f%%\n",
			              (unsigned)r.colour[0], (unsigned)r.colour[1], (unsigned)r.colour[2], r.surface, r.strong, r.holes);
		text += line;
	}
	return text;
}

void buildErrorMap(const Image& _reference, const Decoded& _decoded, Image& _errorMap)
{
	_errorMap.init(_reference.width, _reference.height);
	const size_t pixelCount = (size_t)_reference.width * _reference.height;
	for(size_t pixel = 0; pixel < pixelCount; ++pixel)
	{
		const uint8_t* ref = &_reference.rgba[pixel * 4];
		const int difference = pixelDifference(_reference, _decoded, pixel);
		uint8_t* out = &_errorMap.rgba[pixel * 4];
		if(_decoded.hole[pixel])
		{
			out[0] = 255; out[1] = 0; out[2] = 255;
		}
		else if(difference >= kStrongThreshold)
		{
			out[0] = 255; out[1] = 0; out[2] = 0;
		}
		else if(difference >= kWeakThreshold)
		{
			out[0] = 255; out[1] = 200; out[2] = 0;
		}
		else
		{
			const uint8_t lum = (uint8_t)((ref[0] + ref[1] + ref[2]) / 6);
			out[0] = out[1] = out[2] = lum;
		}
		out[3] = 0xff;
	}
}
