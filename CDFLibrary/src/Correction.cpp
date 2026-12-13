#include "Correction.hpp"
#include "Verify.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace
{
	struct ZoneStats
	{
		std::vector<unsigned> pixels;   // pixels of the zone (positions y * width + x)
		ZoneStats() {}
		unsigned count() const { return (unsigned)pixels.size(); }
	};

	double luminance(const uint8_t* _rgba, size_t _p)
	{
		return (0.299 * _rgba[4 * _p] + 0.587 * _rgba[4 * _p + 1] + 0.114 * _rgba[4 * _p + 2]);
	}

	struct Work
	{
		const uint8_t* rgba;
		unsigned width, height;
		std::vector<int>& zoneOf;
		std::vector<ZoneStats> zones;
		std::vector<double> colour;      // per zone: luminance of the zone on the source image (fixed:
		                                // the pixels keep their colour, a merge does not blend them)
		std::vector<unsigned> listPos;   // per pixel: index in its zone's pixel list

		Work(const uint8_t* _rgba, unsigned _width, unsigned _height, unsigned _zoneCount, std::vector<int>& _zoneOf)
		    : rgba(_rgba), width(_width), height(_height), zoneOf(_zoneOf), zones(_zoneCount), colour(_zoneCount, 0),
		      listPos((size_t)_width * _height, 0) {}

		void rebuild()
		{
			std::vector<double> sumL(zones.size(), 0);
			for(size_t z = 0; z < zones.size(); ++z)
				zones[z].pixels.clear();
			for(size_t p = 0; p < zoneOf.size(); ++p)
			{
				const int z = zoneOf[p];
				if(z < 0)
					continue;
				listPos[p] = (unsigned)zones[z].pixels.size();
				zones[z].pixels.push_back((unsigned)p);
				sumL[z] += luminance(rgba, p);
			}
			for(size_t z = 0; z < zones.size(); ++z)
				colour[z] = zones[z].pixels.empty() ? 0 : sumL[z] / zones[z].pixels.size();
		}

		void addPixel(unsigned _zone, size_t _p)
		{
			zoneOf[_p] = (int)_zone;
			listPos[_p] = (unsigned)zones[_zone].pixels.size();
			zones[_zone].pixels.push_back((unsigned)_p);
		}

		void removePixel(size_t _p)
		{
			const int z = zoneOf[_p];
			if(z < 0)
				return;
			std::vector<unsigned>& list = zones[z].pixels;
			const unsigned i = listPos[_p];
			const unsigned last = list.back();
			list[i] = last;
			listPos[last] = i;
			list.pop_back();
		}

		// Merges _zone into _into: every pixel of _zone becomes _into.
		unsigned merge(unsigned _zone, unsigned _into)
		{
			std::vector<unsigned> moved = zones[_zone].pixels;
			for(size_t i = 0; i < moved.size(); ++i)
			{
				removePixel(moved[i]);
				addPixel(_into, moved[i]);
			}
			return (unsigned)moved.size();
		}

		// 4-neighbours of the pixels of _zone: counts per neighbouring zone
		// (only zones of _among are kept when _among is not empty).
		void neighbours(unsigned _zone, std::vector<unsigned>& _counts, const std::vector<unsigned char>* _among = NULL) const
		{
			_counts.assign(zones.size(), 0);
			const std::vector<unsigned>& list = zones[_zone].pixels;
			for(size_t i = 0; i < list.size(); ++i)
			{
				const unsigned p = list[i];
				const int x = (int)(p % width), y = (int)(p / width);
				for(unsigned d = 0; d < 4; ++d)
				{
					const int nx = x + (d == 0 ? 1 : d == 1 ? -1 : 0);
					const int ny = y + (d == 2 ? 1 : d == 3 ? -1 : 0);
					if(nx < 0 || ny < 0 || nx >= (int)width || ny >= (int)height)
						continue;
					const int z = zoneOf[(size_t)ny * width + nx];
					if(z < 0 || (unsigned)z == _zone)
						continue;
					if(_among && !(*_among)[z])
						continue;
					++_counts[z];
				}
			}
		}

		// Largest contrast (luminance) of _zone with a neighbouring zone.
		double contrast(unsigned _zone, const std::vector<unsigned char>* _among = NULL) const
		{
			std::vector<unsigned> counts;
			neighbours(_zone, counts, _among);
			double best = 0;
			for(size_t z = 0; z < counts.size(); ++z)
				if(counts[z] > 0)
					best = std::max(best, std::fabs(meanL(_zone) - meanL((unsigned)z)));
			return best;
		}

		double meanL(unsigned _zone) const { return colour[_zone]; }

		// Elongation: square of the largest side of the bounding box over the
		// area (1 for a square, L for a line of L pixels, straight or diagonal).
		double elongation(unsigned _zone) const
		{
			const std::vector<unsigned>& list = zones[_zone].pixels;
			if(list.empty())
				return 0;
			int x0 = (int)width, y0 = (int)height, x1 = -1, y1 = -1;
			for(size_t i = 0; i < list.size(); ++i)
			{
				const int x = (int)(list[i] % width), y = (int)(list[i] / width);
				x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
			}
			const double side = (double)std::max(x1 - x0 + 1, y1 - y0 + 1);
			return side * side / list.size();
		}

		// Nearest neighbour of _zone in colour among the zones marked in _among
		// (adjacent ones first); returns -1 when there is none.
		int nearestInColour(unsigned _zone, const std::vector<unsigned char>& _among) const
		{
			std::vector<unsigned> counts;
			neighbours(_zone, counts, &_among);
			int best = -1;
			double bestD = 0;
			for(size_t z = 0; z < counts.size(); ++z)
			{
				if(!_among[z] || (unsigned)z == _zone || zones[z].pixels.empty())
					continue;
				const double d = std::fabs(meanL(_zone) - meanL((unsigned)z));
				const bool adjacent = counts[z] > 0;
				// Adjacent zones win over non adjacent ones, then the colour.
				const double key = (adjacent ? 0 : 1e6) + d;
				if(best < 0 || key < bestD - 1e-9)
				{
					best = (int)z;
					bestD = key;
				}
			}
			return best;
		}

		// Least important zone among the zones marked in _among: area weighted
		// by its contrast with the other zones of the set. Returns -1 when the
		// set holds a single live zone.
		int leastImportant(const std::vector<unsigned char>& _among) const
		{
			int best = -1;
			double bestScore = 0;
			for(size_t z = 0; z < zones.size(); ++z)
			{
				if(!_among[z] || zones[z].pixels.empty())
					continue;
				const double score = zones[z].count() * (1 + contrast((unsigned)z, &_among) / 255);
				if(best < 0 || score < bestScore - 1e-9)
				{
					best = (int)z;
					bestScore = score;
				}
			}
			return best;
		}
	};

	// Bounding box (inclusive) of a list of pixel positions.
	void boundingBoxOfZone(int& _x0, int& _y0, int& _x1, int& _y1, const std::vector<unsigned>& _pixels, unsigned _width)
	{
		_x0 = (int)_width; _y0 = INT_MAX; _x1 = -1; _y1 = -1;
		for(size_t i = 0; i < _pixels.size(); ++i)
		{
			const int x = (int)(_pixels[i] % _width), y = (int)(_pixels[i] / _width);
			_x0 = std::min(_x0, x); _x1 = std::max(_x1, x);
			_y0 = std::min(_y0, y); _y1 = std::max(_y1, y);
		}
		if(_x1 < 0) { _x0 = _y0 = 0; }
	}

	void boundingBox(int& _x0, int& _y0, int& _x1, int& _y1, unsigned _width, unsigned _height,
	                 const std::vector<unsigned char>& _mask)
	{
		_x0 = (int)_width; _y0 = (int)_height; _x1 = -1; _y1 = -1;
		for(unsigned p = 0; p < _mask.size(); ++p)
		{
			if(!_mask[p])
				continue;
			const int x = (int)(p % _width), y = (int)(p / _width);
			_x0 = std::min(_x0, x); _y0 = std::min(_y0, y); _x1 = std::max(_x1, x); _y1 = std::max(_y1, y);
		}
	}
}

bool correctZones(CorrectionReport& _report, std::vector<int>& _zoneOf, unsigned _width, unsigned _height,
                  unsigned _zoneCount, const uint8_t* _rgba, const CorrectionSettings& _settings)
{
	_report = CorrectionReport();
	if(_zoneOf.size() != (size_t)_width * _height || _zoneCount == 0 || (_width % _settings.factor) || (_height % _settings.factor))
		return false;
	CellSolverSettings solverSettings = _settings.solver;
	solverSettings.factor = _settings.factor;
	solverSettings.layers = _settings.layers;

	Work work(_rgba, _width, _height, _zoneCount, _zoneOf);
	work.rebuild();
	const double radius = _settings.minZoneWidth / 2;
	std::vector<unsigned> unsignedMap((size_t)_width * _height);
	std::vector<unsigned char> among(_zoneCount, 0);
	std::vector<unsigned> thickenedRounds(_zoneCount, 0);   // consecutive rounds that thickened the zone
	std::vector<unsigned> trimmedRounds(_zoneCount, 0);   // consecutive rounds that trimmed the zone

	// Final state of a zone map: rules R1, R2 and the solver.
	struct State
	{
		unsigned thinPixels, denseWindows, conflictCells, unsolvable, limited;
		bool r1, r2, solved;
	};
	State state = { 0, 0, 0, 0, 0, true, true, true };
	CellProblem problem;
	CellSolverReport solverReport;
	std::vector<unsigned> layerOf(_zoneCount);
	for(unsigned z = 0; z < _zoneCount; ++z)
		layerOf[z] = z % _settings.layers;

	for(unsigned round = 0; ; ++round)
	{
		_report.rounds = round;
		const size_t eventsBefore = _report.events.size();

		// Step 1: R1, zones too thin.
		if(_settings.minZoneWidth > 0)
		{
			for(size_t p = 0; p < unsignedMap.size(); ++p)
				unsignedMap[p] = _zoneOf[p] < 0 ? 0 : (unsigned)_zoneOf[p];
			std::vector<uint8_t> thin;
			markThinPixels(thin, unsignedMap, _width, _height, radius);
			std::vector<unsigned> thinCount(_zoneCount, 0), area(_zoneCount, 0);
			for(size_t p = 0; p < thin.size(); ++p)
				if(_zoneOf[p] >= 0)
				{
					++area[_zoneOf[p]];
					thinCount[_zoneOf[p]] += thin[p] != 0;
				}

			// A zone that survives the opening (only part of it is too thin: a
			// sharp corner, a narrow waist) is corrected by the opening itself,
			// the reference operation of R1: its thin pixels are given to the
			// adjacent zone holding most of their 4-neighbours (so that no
			// spike is created on the recipient), the one of nearest luminance
			// on a tie. A dilation could not round a corner: it only makes it
			// bigger, and thickening such a zone cascades (measured).
			//
			// A zone removed by the opening (a line, a dot: every pixel is too
			// thin) is a detail: thickened or deleted, following the policy.
			// A zone trimmed twice and still thin (the discrete rule is
			// idempotent only up to its tolerance) is treated as a detail.
			std::vector<std::pair<size_t, unsigned> > moves;   // pixel, recipient zone
			std::vector<unsigned> around(_zoneCount, 0), touched;
			std::vector<unsigned char> among(_zoneCount, 0);
			std::vector<unsigned char> detail(_zoneCount, 0);
			static const int dx[4] = { 1, -1, 0, 0 }, dy[4] = { 0, 0, 1, -1 };
			for(unsigned z = 0; z < _zoneCount; ++z)
			{
				if(thinCount[z] == 0 || area[z] == 0)
				{
					trimmedRounds[z] = 0;
					thickenedRounds[z] = 0;
					continue;
				}
				if(thinCount[z] == area[z] || trimmedRounds[z] >= 2)
				{
					detail[z] = 1;
					continue;
				}
				CorrectionEvent event;
				event.type = CorrectionEvent::Trim;
				event.reason = CorrectionEvent::RuleR1;
				event.zone = z;
				event.pixels = 0;
				event.x0 = (int)_width; event.y0 = (int)_height; event.x1 = -1; event.y1 = -1;
				std::map<unsigned, unsigned> recipients;   // recipient -> pixels given
				for(size_t i = 0; i < work.zones[z].pixels.size(); ++i)
				{
					const size_t p = work.zones[z].pixels[i];
					if(!thin[p])
						continue;
					const int x = (int)(p % _width), y = (int)(p / _width);
					touched.clear();
					for(unsigned k = 0; k < 4; ++k)
					{
						const int nx = x + dx[k], ny = y + dy[k];
						if(nx < 0 || ny < 0 || nx >= (int)_width || ny >= (int)_height)
							continue;
						const size_t q = (size_t)ny * _width + nx;
						const int nz = _zoneOf[q];
						if(nz < 0 || nz == (int)z)
							continue;
						// A pixel made thin by a thinner neighbour (the pixels
						// beside the root of a line, for instance) waits for
						// that zone to be trimmed: the zone with more thin
						// pixels goes first.
						if(thin[q] && thinCount[nz] > thinCount[z])
						{
							for(size_t t = 0; t < touched.size(); ++t)
								around[touched[t]] = 0;
							touched.clear();
							break;
						}
						if(around[nz] == 0)
							touched.push_back((unsigned)nz);
						++around[nz];
					}
					if(touched.empty())
						continue;
					// Most 4-neighbours, nearest luminance on a tie.
					unsigned best = 0, bestCount = 0;
					double bestDistance = 0.0;
					for(size_t t = 0; t < touched.size(); ++t)
					{
						const unsigned nz = touched[t];
						const double distance = std::fabs(work.meanL(z) - work.meanL(nz));
						if(around[nz] > bestCount ||
						   (around[nz] == bestCount && distance < bestDistance))
						{
							best = nz;
							bestCount = around[nz];
							bestDistance = distance;
						}
						around[nz] = 0;
					}
					if(bestCount == 0)
					{
						// No neighbour of another zone (an image of one zone
						// cannot be thin: the pixel touches the border and
						// its neighbours are -1): the nearest zone in luminance.
						std::fill(among.begin(), among.end(), 1);
						among[z] = 0;
						const int into = work.nearestInColour(z, among);
						if(into < 0)
							break;
						best = (unsigned)into;
					}
					moves.push_back(std::make_pair(p, best));
					++recipients[best];
					++event.pixels;
					event.x0 = std::min(event.x0, x);
					event.y0 = std::min(event.y0, y);
					event.x1 = std::max(event.x1, x);
					event.y1 = std::max(event.y1, y);
				}
				if(event.pixels == 0)
					continue;
				unsigned into = 0, most = 0;
				for(std::map<unsigned, unsigned>::const_iterator it = recipients.begin(); it != recipients.end(); ++it)
					if(it->second > most) { most = it->second; into = it->first; }
				event.into = into;
				++trimmedRounds[z];
				++_report.trims;
				_report.events.push_back(event);
			}
			for(size_t i = 0; i < moves.size(); ++i)
			{
				work.removePixel(moves[i].first);
				work.addPixel(moves[i].second, moves[i].first);
			}

			// Details. The thickenings of the round are batched: one local
			// distance transform per zone (on the bounding box of its thin
			// pixels), then one marking of the thin pixels of the whole image
			// gives back the added pixels that are still thin.
			std::vector<unsigned char> thicken(_zoneCount, 0);
			for(unsigned z = 0; z < _zoneCount; ++z)
			{
				if(!detail[z])
					continue;
				bool doThicken = _settings.thinPolicy == CorrectionSettings::Thicken;
				if(_settings.thinPolicy == CorrectionSettings::Delete)
					doThicken = false;
				if(thickenedRounds[z] >= 2)
					doThicken = false;   // still thin after two thickenings: deleted, this makes progress
				if(_settings.thinPolicy == CorrectionSettings::Auto)
				{
					// A large zone is thickened: a thin part must not delete a whole
					// object. A small one is a detail, kept (thickened) only if it is
					// an elongated and contrasted detail, like a line.
					const bool large = area[z] >= _settings.deleteAreaThreshold;
					doThicken = large ||
					            (work.elongation(z) >= _settings.elongationThreshold &&
					             work.contrast(z) >= _settings.contrastThreshold);
				}
				thicken[z] = doThicken;
			}
			struct Added { size_t pixel; int from, to; };
			std::vector<Added> added;
			const double dilateRadius = radius + 1;   // one pixel of margin for the opening
			const int reach = (int)std::ceil(dilateRadius) + 1;
			for(unsigned z = 0; z < _zoneCount; ++z)
			{
				if(!thicken[z])
					continue;
				// Dilate the thin pixels of the zone by d / 2: the thin parts
				// get the width d, the zone overflows on its neighbours.
				int x0 = (int)_width, y0 = (int)_height, x1 = -1, y1 = -1;
				for(size_t i = 0; i < work.zones[z].pixels.size(); ++i)
				{
					const size_t p = work.zones[z].pixels[i];
					if(!thin[p])
						continue;
					x0 = std::min(x0, (int)(p % _width)); x1 = std::max(x1, (int)(p % _width));
					y0 = std::min(y0, (int)(p / _width)); y1 = std::max(y1, (int)(p / _width));
				}
				if(x1 < 0)
					continue;
				x0 = std::max(0, x0 - reach); y0 = std::max(0, y0 - reach);
				x1 = std::min((int)_width - 1, x1 + reach); y1 = std::min((int)_height - 1, y1 + reach);
				const unsigned bw = (unsigned)(x1 - x0 + 1), bh = (unsigned)(y1 - y0 + 1);
				std::vector<uint8_t> mask((size_t)bw * bh, 0);
				for(size_t i = 0; i < work.zones[z].pixels.size(); ++i)
				{
					const size_t p = work.zones[z].pixels[i];
					if(thin[p])
						mask[(size_t)(p / _width - y0) * bw + (p % _width - x0)] = 1;
				}
				std::vector<int64_t> dist2;
				squaredDistanceTransform(mask, bw, bh, dist2);
				for(unsigned by = 0; by < bh; ++by)
					for(unsigned bx = 0; bx < bw; ++bx)
					{
						const size_t q = (size_t)by * bw + bx;
						if(mask[q] || dist2[q] > (int64_t)(dilateRadius * dilateRadius + 1e-9))
							continue;
						const size_t p = (size_t)(by + y0) * _width + (bx + x0);
						if(_zoneOf[p] < 0)
							continue;
						Added a = { p, _zoneOf[p], (int)z };
						added.push_back(a);
						work.removePixel(p);
						work.addPixel(z, p);
					}
				++thickenedRounds[z];
			}
			if(!added.empty())
			{
				// The dilation leaves corners (at the ends of a line, for
				// instance) that the opening of R1 removes again: the widening
				// that respects R1 is the opening of the dilation, so the added
				// pixels still too thin are given back to their former zone.
				// One pass only: giving a pixel back reduces the distance field
				// of the pixels behind it, so iterating would eat the whole band.
				for(size_t q = 0; q < unsignedMap.size(); ++q)
					unsignedMap[q] = _zoneOf[q] < 0 ? 0 : (unsigned)_zoneOf[q];
				std::vector<uint8_t> stillThin;
				markThinPixels(stillThin, unsignedMap, _width, _height, radius);
				for(size_t i = added.size(); i-- > 0;)
				{
					const Added& a = added[i];
					if(!stillThin[a.pixel] || _zoneOf[a.pixel] != a.to)
						continue;
					work.removePixel(a.pixel);
					work.addPixel((unsigned)a.from, a.pixel);
				}
				std::vector<unsigned> kept(_zoneCount, 0);
				std::vector<unsigned char> keptMap(_width * _height, 0);
				for(size_t i = 0; i < added.size(); ++i)
					if(_zoneOf[added[i].pixel] == added[i].to)
					{
						++kept[added[i].to];
						keptMap[added[i].pixel] = 1;
					}
				for(unsigned z = 0; z < _zoneCount; ++z)
				{
					if(kept[z] == 0)
						continue;
					CorrectionEvent event;
					event.type = CorrectionEvent::Thicken;
					event.reason = CorrectionEvent::RuleR1;
					event.zone = z;
					event.into = 0;
					event.pixels = kept[z];
					boundingBox(event.x0, event.y0, event.x1, event.y1, _width, _height, keptMap);
					++_report.thickenings;
					_report.events.push_back(event);
				}
			}
			for(unsigned z = 0; z < _zoneCount; ++z)
			{
				if(!detail[z] || thicken[z])
					continue;
				std::fill(among.begin(), among.end(), 1);
				const int into = work.nearestInColour(z, among);
				if(into < 0)
					continue;   // the zone covers everything it touches
				CorrectionEvent event;
				event.type = CorrectionEvent::Merge;
				event.reason = CorrectionEvent::RuleR1;
				event.zone = z;
				event.into = (unsigned)into;
				event.pixels = work.zones[z].count();
				boundingBoxOfZone(event.x0, event.y0, event.x1, event.y1, work.zones[z].pixels, _width);
				work.merge(z, (unsigned)into);
				++_report.merges;
				_report.events.push_back(event);
			}
		}

		// Step 2: R2, windows too dense.
		if(_settings.maxZonesPerWindow > 0)
		{
			for(size_t p = 0; p < unsignedMap.size(); ++p)
				unsignedMap[p] = _zoneOf[p] < 0 ? 0 : (unsigned)_zoneOf[p];
			std::vector<uint8_t> count;
			countZonesPerWindow(count, unsignedMap, _width, _height, _settings.factor, _zoneCount);
			std::vector<unsigned char> mergedThisRound(_zoneCount, 0);
			const unsigned texW = _width / _settings.factor, texH = _height / _settings.factor;
			std::vector<unsigned> stamp(_zoneCount, 0);
			for(unsigned j = 0; j < texH; ++j)
				for(unsigned i = 0; i < texW; ++i)
				{
					if(count[(size_t)j * texW + i] <= _settings.maxZonesPerWindow)
						continue;
					const int x0 = std::max((int)(i * _settings.factor) - (int)(_settings.factor / 2), 0);
					const int y0 = std::max((int)(j * _settings.factor) - (int)(_settings.factor / 2), 0);
					const int x1 = std::min(x0 + 2 * (int)_settings.factor, (int)_width);
					const int y1 = std::min(y0 + 2 * (int)_settings.factor, (int)_height);
					std::fill(among.begin(), among.end(), 0);
					const unsigned tag = (unsigned)((size_t)j * texW + i) + 1;
					for(int y = y0; y < y1; ++y)
						for(int x = x0; x < x1; ++x)
						{
							const int z = _zoneOf[(size_t)y * _width + x];
							if(z >= 0 && stamp[z] != tag)
							{
								stamp[z] = tag;
								among[z] = 1;
							}
						}
					int least = work.leastImportant(among);
					if(least < 0 || mergedThisRound[least])
						continue;
					const int into = work.nearestInColour((unsigned)least, among);
					if(into < 0)
						continue;
					mergedThisRound[least] = 1;
					CorrectionEvent event;
					event.type = CorrectionEvent::Merge;
					event.reason = CorrectionEvent::RuleR2;
					event.zone = (unsigned)least;
					event.into = (unsigned)into;
					event.pixels = work.zones[least].count();
					boundingBoxOfZone(event.x0, event.y0, event.x1, event.y1, work.zones[least].pixels, _width);
					work.merge((unsigned)least, (unsigned)into);
					++_report.merges;
					_report.events.push_back(event);
				}
		}

		// The solver (step 3, and the final state).
		problem = CellProblem();
		if(!buildCellProblem(problem, _zoneOf, _width, _height, _zoneCount, solverSettings))
			return false;
		solverReport = CellSolverReport();
		std::vector<int> owners;
		if(!solveCells(solverReport, owners, problem, layerOf, solverSettings))
			return false;
		if(_settings.correctSolverFailures)
		{
			for(size_t k = 0; k < solverReport.kernels.size(); ++k)
			{
				const Kernel& kernel = solverReport.kernels[k];
				if(kernel.area.empty())
					continue;
				std::fill(among.begin(), among.end(), 0);
				for(size_t c = 0; c < kernel.area.size(); ++c)
				{
					const unsigned cell = kernel.area[c];
					for(int y = (int)problem.cellY0[cell]; y < (int)problem.cellY1[cell]; ++y)
						for(int x = (int)problem.cellX0[cell]; x < (int)problem.cellX1[cell]; ++x)
						{
							const int z = _zoneOf[(size_t)y * _width + x];
							if(z >= 0)
								among[z] = 1;
						}
				}
				const int least = work.leastImportant(among);
				if(least < 0)
					continue;
				const int into = work.nearestInColour((unsigned)least, among);
				if(into < 0)
					continue;
				CorrectionEvent event;
				event.type = CorrectionEvent::Merge;
				event.reason = CorrectionEvent::Solver;
				event.zone = (unsigned)least;
				event.into = (unsigned)into;
				event.pixels = work.zones[least].count();
				boundingBoxOfZone(event.x0, event.y0, event.x1, event.y1, work.zones[least].pixels, _width);
				work.merge((unsigned)least, (unsigned)into);
				++_report.merges;
				_report.events.push_back(event);
			}
		}

		if(_report.events.size() == eventsBefore || round + 1 >= _settings.maxRounds)
			break;
	}

	// Final state.
	{
		std::vector<uint8_t> thin;
		for(size_t p = 0; p < unsignedMap.size(); ++p)
			unsignedMap[p] = _zoneOf[p] < 0 ? 0 : (unsigned)_zoneOf[p];
		state.thinPixels = _settings.minZoneWidth > 0 ? markThinPixels(thin, unsignedMap, _width, _height, radius) : 0;
		state.r1 = state.thinPixels == 0;
		if(_settings.maxZonesPerWindow > 0)
		{
			std::vector<uint8_t> count;
			countZonesPerWindow(count, unsignedMap, _width, _height, _settings.factor, _zoneCount);
			for(size_t i = 0; i < count.size(); ++i)
				state.denseWindows += count[i] > _settings.maxZonesPerWindow;
		}
		state.r2 = state.denseWindows == 0;
		problem = CellProblem();
		if(!buildCellProblem(problem, _zoneOf, _width, _height, _zoneCount, solverSettings))
			return false;
		solverReport = CellSolverReport();
		std::vector<int> owners;
		if(!solveCells(solverReport, owners, problem, layerOf, solverSettings))
			return false;
		state.conflictCells = solverReport.initialConflictCells;
		state.unsolvable = solverReport.unsolvableComponents;
		state.limited = solverReport.limitedComponents;
		state.solved = solverReport.solved();
	}
	_report.r1Respected = state.r1;
	_report.r2Respected = state.r2;
	_report.solverSolved = state.solved;
	_report.remainingThinPixels = state.thinPixels;
	_report.remainingDenseWindows = state.denseWindows;
	_report.conflictCells = state.conflictCells;
	_report.unsolvableComponents = state.unsolvable;
	_report.limitedComponents = state.limited;
	_report.liveZones = 0;
	for(size_t z = 0; z < work.zones.size(); ++z)
		_report.liveZones += !work.zones[z].pixels.empty();
	return true;
}

std::string formatCorrectionReport(const CorrectionReport& _report, unsigned _maxEvents)
{
	char line[512];
	std::string out;
	snprintf(line, sizeof(line), "correction: %u rounds, %u merges, %u thickenings, %u trims, %u zones left\n",
	         _report.rounds, _report.merges, _report.thickenings, _report.trims, _report.liveZones);
	out += line;
	snprintf(line, sizeof(line), "R1: %s (%u thin pixels left), R2: %s (%u dense windows left), solver: %s (%u conflicting cells, %u unsolvable, %u limited components)\n",
	         _report.r1Respected ? "respected" : "violated", _report.remainingThinPixels,
	         _report.r2Respected ? "respected" : "violated", _report.remainingDenseWindows,
	         _report.solverSolved ? "solved" : "not solved", _report.conflictCells, _report.unsolvableComponents,
	         _report.limitedComponents);
	out += line;
	const size_t shown = std::min(_report.events.size(), (size_t)_maxEvents);
	for(size_t i = 0; i < shown; ++i)
	{
		const CorrectionEvent& e = _report.events[i];
		const char* reason = e.reason == CorrectionEvent::RuleR1 ? "R1 thin zone" : e.reason == CorrectionEvent::RuleR2 ? "R2 dense window" : "solver";
		if(e.type == CorrectionEvent::Merge)
			snprintf(line, sizeof(line), "  merge zone %u (%u pixels, box %d,%d..%d,%d) into zone %u: %s\n",
			         e.zone, e.pixels, e.x0, e.y0, e.x1, e.y1, e.into, reason);
		else if(e.type == CorrectionEvent::Trim)
			snprintf(line, sizeof(line), "  trim zone %u (%u thin pixels given to the neighbours, mostly zone %u, box %d,%d..%d,%d): %s\n",
			         e.zone, e.pixels, e.into, e.x0, e.y0, e.x1, e.y1, reason);
		else
			snprintf(line, sizeof(line), "  thicken zone %u (%u pixels added, box %d,%d..%d,%d): %s\n",
			         e.zone, e.pixels, e.x0, e.y0, e.x1, e.y1, reason);
		out += line;
	}
	if(shown < _report.events.size())
	{
		snprintf(line, sizeof(line), "  ... %u more\n", (unsigned)(_report.events.size() - shown));
		out += line;
	}
	return out;
}
