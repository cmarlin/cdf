#include "stdafx.h"

#include <cmath>

#include "DistanceField.hpp"

namespace
{
	const float kInfinity = 1e30f;

	// One dimensional transform of _n squared distances (kInfinity where there
	// is no feature): _d receives the transformed values, _arg the index of the
	// feature that gives each value. Felzenszwalb and Huttenlocher, 2004,
	// algorithm 1, with the index of the parabola kept along its abscissa.
	void transform1D(const float* _f, int _n, float* _d, unsigned* _arg)
	{
		std::vector<float> z(_n + 1);
		std::vector<int> v(_n);
		int k = 0;
		v[0] = 0;
		z[0] = -kInfinity;
		z[1] = kInfinity;
		for(int q = 1; q < _n; ++q)
		{
			float s = (_f[q] + (float)(q * q)) - (_f[v[k]] + (float)(v[k] * v[k]));
			s /= (float)(2 * q - 2 * v[k]);
			while(s <= z[k])
			{
				--k;
				s = (_f[q] + (float)(q * q)) - (_f[v[k]] + (float)(v[k] * v[k]));
				s /= (float)(2 * q - 2 * v[k]);
			}
			++k;
			v[k] = q;
			z[k] = s;
			z[k + 1] = kInfinity;
		}
		k = 0;
		for(int q = 0; q < _n; ++q)
		{
			while(z[k + 1] < (float)q)
				++k;
			const float distance = (float)(q - v[k]);
			_d[q] = distance * distance + _f[v[k]];
			_arg[q] = (unsigned)v[k];
		}
	}
}

void nearestFeature(const std::vector<uint8_t>& _isFeature, const std::vector<uint8_t>& _ignored,
                    unsigned _width, unsigned _height, std::vector<unsigned>& _nearest)
{
	const size_t pixelCount = (size_t)_width * _height;
	std::vector<float> rowDistance(pixelCount);
	std::vector<unsigned> rowFeature(pixelCount);
	std::vector<float> line(std::max(_width, _height));
	std::vector<unsigned> lineFeature(std::max(_width, _height));

	// Rows: distance to the nearest feature of the row.
	for(unsigned y = 0; y < _height; ++y)
	{
		for(unsigned x = 0; x < _width; ++x)
			line[x] = _isFeature[(size_t)y * _width + x] ? 0.0f : kInfinity;
		transform1D(&line[0], (int)_width, &line[0], &lineFeature[0]);
		for(unsigned x = 0; x < _width; ++x)
		{
			rowDistance[(size_t)y * _width + x] = line[x];
			rowFeature[(size_t)y * _width + x] = lineFeature[x];
		}
	}
	// Columns: distance to the nearest feature of the column of row results.
	_nearest.assign(pixelCount, kNoFeature);
	for(unsigned x = 0; x < _width; ++x)
	{
		for(unsigned y = 0; y < _height; ++y)
			line[y] = rowDistance[(size_t)y * _width + x];
		std::vector<unsigned> columnFeature(_height);
		transform1D(&line[0], (int)_height, &line[0], &columnFeature[0]);
		for(unsigned y = 0; y < _height; ++y)
		{
			if(line[y] >= kInfinity * 0.5f || _ignored[(size_t)y * _width + x])
				continue;
			const unsigned fy = columnFeature[y];
			_nearest[(size_t)y * _width + x] = fy * _width + rowFeature[(size_t)fy * _width + x];
		}
	}
}

float boundaryOffset(uint8_t _coverage)
{
	// The boundary passes inside an antialiased pixel, at (coverage - 128) / 254
	// pixels from its centre towards the other zone: -0.5 for a pixel of
	// coverage 1 (barely in its zone), 0 for a half covered pixel, +0.5 for a
	// pixel wholly in its zone.
	return ((float)_coverage - 128.0f) / 254.0f;
}
