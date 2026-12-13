#include "stdafx.h"

#include "Verify.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "../CDFLibrary.h"
#include "FillArea.hpp"

// Defined in CDFLibrary.cpp (step 1 of the best effort pipeline).
void computePseudoLuminosity(uint8_t* _outC8, const uint8_t* _inRGBA8888, const int _width, const int _height);

unsigned segmentZones(std::vector<unsigned>& _zoneOf, const uint8_t* _rgba,
                      unsigned _width, unsigned _height)
{
	// TODO(phase 1): replace these two calls by the B1/B2 zone segmentation
	// (colour based zones, antialiasing pixels attached as coverage) when that
	// branch is merged. The pseudo-luminosity segmentation creates a micro zone
	// per antialiased pixel, so the contract is violated on most real images.
	std::vector<uint8_t> c8((size_t)_width * _height);
	computePseudoLuminosity(&c8[0], _rgba, (int)_width, (int)_height);
	_zoneOf.assign((size_t)_width * _height, 0);
	return tagCluster(&_zoneOf[0], &c8[0], (int)_width, (int)_height);
}

namespace
{
	const int64_t kFar = int64_t(1) << 40;
	// Tolerance of the discrete opening (see docs/guaranteed_mode.md, R1):
	// half the diagonal of a quarter pixel lattice cell, sqrt(2) / 8.
	const double kEpsilon = 0.17678;

	// Squared distance transform of one line: f holds 0 on the sources and
	// kFar elsewhere (lower envelope of parabolas, Felzenszwalb and
	// Huttenlocher 2004).
	void transformLine(const std::vector<int64_t>& _f, int _n, std::vector<int64_t>& _d,
	                   std::vector<int>& _v, std::vector<double>& _z)
	{
		if(_v.size() < (size_t)_n + 1)
		{
			_v.resize(_n + 1);
			_z.resize(_n + 2);
		}
		int k = 0;
		_v[0] = 0;
		_z[0] = -1e30;
		_z[1] = 1e30;
		for(int q = 1; q < _n; ++q)
		{
			double s = ((double)_f[q] + (double)q * q - (double)_f[_v[k]] - (double)_v[k] * _v[k]) / (2.0 * (q - _v[k]));
			while(s <= _z[k])
			{
				--k;
				s = ((double)_f[q] + (double)q * q - (double)_f[_v[k]] - (double)_v[k] * _v[k]) / (2.0 * (q - _v[k]));
			}
			++k;
			_v[k] = q;
			_z[k] = s;
			_z[k + 1] = 1e30;
		}
		k = 0;
		for(int q = 0; q < _n; ++q)
		{
			while(_z[k + 1] < q)
				++k;
			const int64_t dq = q - _v[k];
			_d[q] = dq * dq + _f[_v[k]];
		}
	}
}

void squaredDistanceTransform(const std::vector<uint8_t>& _mask, unsigned _width, unsigned _height,
                              std::vector<int64_t>& _squaredDistance)
{
	const size_t count = (size_t)_width * _height;
	_squaredDistance.assign(count, 0);
	std::vector<int64_t> f(std::max(_width, _height)), d(std::max(_width, _height));
	std::vector<int> v;
	std::vector<double> z;
	// Columns: distance to the nearest source of the column, then lines.
	for(unsigned x = 0; x < _width; ++x)
	{
		for(unsigned y = 0; y < _height; ++y)
			f[y] = _mask[(size_t)y * _width + x] ? 0 : kFar;
		transformLine(f, (int)_height, d, v, z);
		for(unsigned y = 0; y < _height; ++y)
			_squaredDistance[(size_t)y * _width + x] = d[y];
	}
	for(unsigned y = 0; y < _height; ++y)
	{
		for(unsigned x = 0; x < _width; ++x)
			f[x] = _squaredDistance[(size_t)y * _width + x];
		transformLine(f, (int)_width, d, v, z);
		for(unsigned x = 0; x < _width; ++x)
			_squaredDistance[(size_t)y * _width + x] = d[x];
	}
}

namespace
{
	// Exact squared distance from a point to the unit square of a pixel whose
	// centre is _dx, _dy away (in lattice units, 4 per pixel): the square spans
	// half a pixel around its centre.
	int64_t pointToSquareSquared(int64_t _dx, int64_t _dy)
	{
		const int64_t ex = std::max((int64_t)std::llabs(_dx) - 2, (int64_t)0);
		const int64_t ey = std::max((int64_t)std::llabs(_dy) - 2, (int64_t)0);
		return ex * ex + ey * ey;
	}

	// Rule R2: number of distinct zones in the window of every texel
	// (exposed as countZonesPerWindow below the namespace).
	void countZonesPerWindowImpl(std::vector<uint8_t>& _count, const std::vector<unsigned>& _zoneOf,
	                                    unsigned _width, unsigned _height, unsigned _factor, unsigned _zoneCount)
	{
		const unsigned texW = _width / _factor, texH = _height / _factor;
		_count.assign((size_t)texW * texH, 0);
		std::vector<unsigned> stamp(_zoneCount, 0);
		unsigned tag = 0;
		for(unsigned j = 0; j < texH; ++j)
		{
			for(unsigned i = 0; i < texW; ++i)
			{
				++tag;
				const int x0 = (int)(i * _factor) - (int)(_factor / 2);
				const int y0 = (int)(j * _factor) - (int)(_factor / 2);
				const int x1 = x0 + 2 * (int)_factor, y1 = y0 + 2 * (int)_factor;
				unsigned n = 0;
				for(int y = std::max(y0, 0); y < std::min(y1, (int)_height); ++y)
				{
					for(int x = std::max(x0, 0); x < std::min(x1, (int)_width); ++x)
					{
						const unsigned zone = _zoneOf[(size_t)y * _width + x];
						if(stamp[zone] != tag)
						{
							stamp[zone] = tag;
							++n;
						}
					}
				}
				_count[(size_t)j * texW + i] = (uint8_t)std::min(n, 255u);
			}
		}
	}

	// Zone table and bounding boxes.
	void collectZones(std::vector<ZoneInfo>& _zones, const std::vector<unsigned>& _zoneOf,
	                  unsigned _width, unsigned _height, unsigned _zoneCount)
	{
		_zones.assign(_zoneCount, ZoneInfo());
		for(unsigned i = 0; i < _zoneCount; ++i)
		{
			_zones[i].minX = (int)_width;
			_zones[i].minY = (int)_height;
			_zones[i].maxX = -1;
			_zones[i].maxY = -1;
		}
		for(unsigned y = 0; y < _height; ++y)
		{
			for(unsigned x = 0; x < _width; ++x)
			{
				ZoneInfo& zone = _zones[_zoneOf[(size_t)y * _width + x]];
				++zone.pixelCount;
				zone.minX = std::min(zone.minX, (int)x);
				zone.minY = std::min(zone.minY, (int)y);
				zone.maxX = std::max(zone.maxX, (int)x);
				zone.maxY = std::max(zone.maxY, (int)y);
			}
		}
	}
}

// Rule R1 on a zone map. The border of the image is not a boundary: the zones
// continue outside (a ring of ceil(radius) + 1 virtual pixels).
void countZonesPerWindow(std::vector<uint8_t>& _count, const std::vector<unsigned>& _zoneOf,
                         unsigned _width, unsigned _height, unsigned _factor, unsigned _zoneCount)
{
	countZonesPerWindowImpl(_count, _zoneOf, _width, _height, _factor, _zoneCount);
}

unsigned markThinPixels(std::vector<uint8_t>& _thin, const std::vector<unsigned>& _zoneOf,
                        unsigned _width, unsigned _height, double _radius)
{
	const size_t count = (size_t)_width * _height;
	_thin.assign(count, 0);
	if(_radius <= 0.0)
		return 0;

	// Lattice of quarter pixels, in lattice units (4 per pixel), the centre of
	// pixel (x, y) being at (4x, 4y). The zone is the union of the pixel
	// squares; outside the image the pixels carry the zone of the nearest
	// border pixel, so the zones continue outside.
	const int ring = 4 * ((int)std::ceil(_radius) + 1);
	const int gw = 4 * (int)_width - 3 + 2 * ring, gh = 4 * (int)_height - 3 + 2 * ring;
	const double erosionR = _radius - kEpsilon;                     // erosion threshold
	const double dilationR2 = 16.0 * _radius * _radius + 1e-9;      // squared reach in lattice units

	// Pixels whose centre is far enough from every boundary pixel are eroded
	// at every lattice point of their square: a point of the square is within
	// 1.42 of its centre and the nearest pixel of another zone is a boundary
	// pixel (or has one as neighbour).
	std::vector<uint8_t> boundary(count, 0);
	for(unsigned y = 0; y < _height; ++y)
	{
		for(unsigned x = 0; x < _width; ++x)
		{
			const unsigned zone = _zoneOf[(size_t)y * _width + x];
			if(x + 1 < _width && _zoneOf[(size_t)y * _width + x + 1] != zone)
			{
				boundary[(size_t)y * _width + x] = 1;
				boundary[(size_t)y * _width + x + 1] = 1;
			}
			if(y + 1 < _height && _zoneOf[(size_t)(y + 1) * _width + x] != zone)
			{
				boundary[(size_t)y * _width + x] = 1;
				boundary[(size_t)(y + 1) * _width + x] = 1;
			}
		}
	}
	std::vector<int64_t> boundaryDistance;
	squaredDistanceTransform(boundary, _width, _height, boundaryDistance);
	const double farEnough = _radius + 1.5;

	// Zone of a pixel, clamped to the image outside of it.
	struct ZoneAt
	{
		const std::vector<unsigned>& zones;
		unsigned width, height;
		unsigned operator()(int _x, int _y) const
		{
			_x = std::min(std::max(_x, 0), (int)width - 1);
			_y = std::min(std::max(_y, 0), (int)height - 1);
			return zones[(size_t)_y * width + _x];
		}
	};
	ZoneAt zoneAt = { _zoneOf, _width, _height };
	// Pixel containing the lattice point _i (closed squares, ties to the left).
	const auto floorDiv4 = [](int _i) { return _i >= 0 ? _i / 4 : -((-_i + 3) / 4); };

	std::vector<uint8_t> eroded((size_t)gw * gh, 0);
	const int reach = (int)std::ceil(_radius) + 1;
	// rho >= erosionR, with rho^2 an integer in lattice units.
	const int64_t erosionThreshold = (int64_t)std::ceil(16.0 * erosionR * erosionR - 1e-6);
	for(int j = -ring; j < 4 * (int)_height - 3 + ring; ++j)
	{
		for(int i = -ring; i < 4 * (int)_width - 3 + ring; ++i)
		{
			const int px = floorDiv4(i + 2), py = floorDiv4(j + 2);
			const unsigned zone = zoneAt(px, py);
			const size_t index = (size_t)(j + ring) * gw + (i + ring);
			const bool inside = px >= 0 && py >= 0 && px < (int)_width && py < (int)_height;
			if(inside && std::sqrt((double)boundaryDistance[(size_t)py * _width + px]) > farEnough)
			{
				eroded[index] = 1;
				continue;
			}
			// Distance to the nearest pixel of another zone, exact to the squares.
			int64_t best = kFar;
			for(int qy = py - reach; qy <= py + reach && best >= erosionThreshold; ++qy)
			{
				for(int qx = px - reach; qx <= px + reach; ++qx)
				{
					if(zoneAt(qx, qy) == zone)
						continue;
					const int64_t d2 = pointToSquareSquared(i - 4 * qx, j - 4 * qy);
					if(d2 < best)
						best = d2;
				}
			}
			if(best >= erosionThreshold)
				eroded[index] = 1;
		}
	}

	// Dilation: a pixel is kept when its centre is within the radius of an
	// eroded lattice point.
	std::vector<int64_t> dilated;
	squaredDistanceTransform(eroded, (unsigned)gw, (unsigned)gh, dilated);
	for(unsigned y = 0; y < _height; ++y)
	{
		for(unsigned x = 0; x < _width; ++x)
		{
			const int64_t d2 = dilated[(size_t)(4 * (int)y + ring) * gw + 4 * (int)x + ring];
			if((double)d2 > dilationR2)
				_thin[(size_t)y * _width + x] = 1;
		}
	}
	unsigned thin = 0;
	for(size_t i = 0; i < count; ++i)
		thin += _thin[i];
	return thin;
}

bool verifyContract(VerifyReport& _report, const uint8_t* _rgba, unsigned _width, unsigned _height,
                    const VerifySettings& _settings, const std::vector<unsigned>* _zoneOf)
{
	if(_width == 0 || _height == 0 || _settings.factor == 0
	   || _width % _settings.factor || _height % _settings.factor || _settings.layers == 0
	   || _settings.layers > CDF_MAX_LAYERS)
		return false;

	_report = VerifyReport();
	_report.width = _width;
	_report.height = _height;
	_report.settings = _settings;

	std::vector<unsigned> owned;
	if(_zoneOf != NULL && !_zoneOf->empty() && _zoneOf->size() == (size_t)_width * _height)
	{
		owned = *_zoneOf;
		_report.zoneCount = 0;
		for(size_t i = 0; i < owned.size(); ++i)
			_report.zoneCount = std::max(_report.zoneCount, owned[i] + 1);
	}
	else
		_report.zoneCount = segmentZones(owned, _rgba, _width, _height);

	collectZones(_report.zones, owned, _width, _height, _report.zoneCount);

	// R1
	if(_settings.minZoneWidth > 0)
	{
		const double radius = _settings.minZoneWidth / 2;
		std::vector<uint8_t> scratch;
		// True when R1 passes for the diameter _d: no thin pixel and no zone
		// entirely removed by the opening.
		struct Opening
		{
			const std::vector<unsigned>& zones;
			const std::vector<ZoneInfo>& zoneInfo;
			unsigned width, height;
			bool operator()(double _d, std::vector<uint8_t>& _thin) const
			{
				if(markThinPixels(_thin, zones, width, height, _d / 2) != 0)
					return false;
				std::vector<unsigned> removed(zoneInfo.size(), 0);
				for(size_t i = 0; i < _thin.size(); ++i)
					if(_thin[i])
						++removed[zones[i]];
				for(size_t z = 0; z < zoneInfo.size(); ++z)
					if(removed[z] == zoneInfo[z].pixelCount)
						return false;
				return true;
			}
		};
		Opening opening = { owned, _report.zones, _width, _height };
		opening(_settings.minZoneWidth, _report.thinMask);
		for(size_t i = 0; i < _report.thinMask.size(); ++i)
		{
			if(_report.thinMask[i])
			{
				++_report.thinPixelCount;
				++_report.zones[owned[i]].violationPixels;
			}
		}
		for(unsigned i = 0; i < _report.zoneCount; ++i)
		{
			if(_report.zones[i].violationPixels > 0)
				++_report.thinZoneCount;
			if(_report.zones[i].violationPixels == _report.zones[i].pixelCount)
				++_report.vanishingZoneCount;
		}

		// Largest d that is safe: the steps of a quarter pixel are scanned
		// from 0.25 upwards and d_min is the last one before the first failure
		// (so every d <= d_min passes, even if the predicate is not monotone).
		// The scan stops at 2 f sqrt 2 (twice the prudent value): a larger d is
		// of no use and the report says so with r1UpToScanLimit.
		const double high = std::min((double)std::min(_width, _height) / 2, 2.0 * std::sqrt(2.0) * _settings.factor);
		double d = 0.25;
		while(d <= high && opening(d, scratch))
			d += 0.25;
		_report.largestValidD = d > high ? high : d - 0.25;
		_report.r1UpToScanLimit = d > high;
	}

	// R2
	countZonesPerWindowImpl(_report.zonesInWindow, owned, _width, _height, _settings.factor, _report.zoneCount);
	unsigned maxZones = 0;
	for(size_t i = 0; i < _report.zonesInWindow.size(); ++i)
		maxZones = std::max(maxZones, (unsigned)_report.zonesInWindow[i]);
	_report.maxZonesInWindow = maxZones;
	if(_report.settings.maxZonesPerWindow > 0)
	{
		const unsigned texW = _width / _settings.factor, texH = _height / _settings.factor;
		std::vector<unsigned> stamp(_report.zoneCount, 0);
		unsigned tag = 0;
		for(unsigned j = 0; j < texH; ++j)
		{
			for(unsigned i = 0; i < texW; ++i)
			{
				if(_report.zonesInWindow[(size_t)j * texW + i] <= _report.settings.maxZonesPerWindow)
					continue;
				++_report.denseWindowCount;
				++tag;
				const int x0 = (int)(i * _settings.factor) - (int)(_settings.factor / 2);
				const int y0 = (int)(j * _settings.factor) - (int)(_settings.factor / 2);
				const int x1 = x0 + 2 * (int)_settings.factor, y1 = y0 + 2 * (int)_settings.factor;
				for(int y = std::max(y0, 0); y < std::min(y1, (int)_height); ++y)
				{
					for(int x = std::max(x0, 0); x < std::min(x1, (int)_width); ++x)
					{
						const unsigned zone = owned[(size_t)y * _width + x];
						if(stamp[zone] != tag)
						{
							stamp[zone] = tag;
							++_report.zones[zone].denseWindows;
						}
					}
				}
			}
		}
	}

	// Smaller factors: the density they would need.
	for(unsigned f = 1; f < _settings.factor; ++f)
	{
		if(_width % f || _height % f)
			continue;
		std::vector<uint8_t> count;
		countZonesPerWindowImpl(count, owned, _width, _height, f, _report.zoneCount);
		FactorSufficiency item;
		item.factor = f;
		for(size_t i = 0; i < count.size(); ++i)
			item.minZones = std::max(item.minZones, (unsigned)count[i]);
		item.prudentD = f * std::sqrt(2.0);
		item.r1AtPrudentD = _settings.minZoneWidth > 0 ? (_report.largestValidD >= item.prudentD - 1e-9) : true;
		_report.smallerFactors.push_back(item);
	}
	return true;
}

void buildViolationMap(std::vector<uint8_t>& _map, const uint8_t* _rgba, const VerifyReport& _report)
{
	const unsigned width = _report.width, height = _report.height;
	_map.assign((size_t)width * height * 4, 0);
	for(size_t i = 0; i < (size_t)width * height; ++i)
	{
		for(unsigned c = 0; c < 3; ++c)
			_map[i * 4 + c] = (uint8_t)(_rgba[i * 4 + c] * 35 / 100);
		_map[i * 4 + 3] = 0xff;
	}
	for(size_t i = 0; i < _report.thinMask.size(); ++i)
	{
		if(_report.thinMask[i])
		{
			_map[i * 4 + 0] = 255;
			_map[i * 4 + 1] = 0;
			_map[i * 4 + 2] = 0;
		}
	}
	if(_report.settings.maxZonesPerWindow == 0)
		return;
	const unsigned f = _report.settings.factor;
	const unsigned texW = width / f, texH = height / f;
	const unsigned K = _report.settings.maxZonesPerWindow;
	const bool thin = _report.thinMask.size() == (size_t)width * height;
	for(unsigned j = 0; j < texH; ++j)
	{
		for(unsigned i = 0; i < texW; ++i)
		{
			const unsigned n = _report.zonesInWindow[(size_t)j * texW + i];
			if(n <= K)
				continue;
			const int x0 = std::max((int)(i * f) - (int)(f / 2), 0);
			const int y0 = std::max((int)(j * f) - (int)(f / 2), 0);
			const int x1 = std::min((int)(i * f) - (int)(f / 2) + 2 * (int)f, (int)width) - 1;
			const int y1 = std::min((int)(j * f) - (int)(f / 2) + 2 * (int)f, (int)height) - 1;
			// Outline in cyan, drawn only where no thin pixel (red) was marked.
			for(int x = x0; x <= x1; ++x)
			{
				for(int y = y0; y <= y1; ++y)
				{
					if(x != x0 && x != x1 && y != y0 && y != y1)
						continue;
					const size_t p = (size_t)y * width + x;
					if(thin && _report.thinMask[p])
						continue;
					_map[p * 4 + 0] = 0;
					_map[p * 4 + 1] = 255;
					_map[p * 4 + 2] = 255;
				}
			}
			if(n > _report.settings.layers)
			{
				const size_t p = (size_t)(j * f) * width + i * f;
				_map[p * 4 + 0] = 255;
				_map[p * 4 + 1] = 255;
				_map[p * 4 + 2] = 0;
			}
		}
	}
}

std::string formatReport(const VerifyReport& _report)
{
	std::ostringstream out;
	const VerifySettings& s = _report.settings;
	out << "image " << _report.width << "x" << _report.height << ", f=" << s.factor << ", N=" << s.layers
	    << ", zones: " << _report.zoneCount << "\n";
	out << "R1 (d=" << s.minZoneWidth << "): ";
	if(s.minZoneWidth <= 0)
		out << "not checked\n";
	else
		out << _report.thinPixelCount << " pixels too thin (" << (100.0 * _report.thinPixelCount / (_report.width * _report.height))
		    << "%), " << _report.thinZoneCount << " zones concerned, " << _report.vanishingZoneCount << " zones vanish; "
		    << _report.largestValidD << " = largest safe d (every d below it passes R1"
		    << (_report.r1UpToScanLimit ? ", scan limit reached" : "") << ")\n";
	out << "R2 (K=" << s.maxZonesPerWindow << "): ";
	if(s.maxZonesPerWindow == 0)
		out << "not checked\n";
	else
		out << _report.denseWindowCount << " windows too dense (" << (100.0 * _report.denseWindowCount / _report.zonesInWindow.size())
		    << "%), " << _report.maxZonesInWindow << " = largest number of zones in a window\n";
	out << "settings that suffice: ";
	if(s.minZoneWidth > 0)
	{
		out << "d<=" << _report.largestValidD << " ";
		if(_report.r1UpToScanLimit)
			out << "(R1 passes up to the scan limit 2 f sqrt 2, so any prudent d) ";
	}
	out << "K>=" << _report.maxZonesInWindow << " N>=" << _report.maxZonesInWindow;
	for(size_t i = 0; i < _report.smallerFactors.size(); ++i)
	{
		const FactorSufficiency& f = _report.smallerFactors[i];
		out << "; with f=" << f.factor << ": K>=" << f.minZones << " N>=" << f.minZones
		    << ", d=" << f.prudentD << (f.r1AtPrudentD ? " ok" : " too large");
	}
	out << "\n";
	out << (_report.respected() ? "contract respected" : "contract violated") << "\n";
	return out.str();
}
