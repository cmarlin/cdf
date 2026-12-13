#include "stdafx.h"

#include <assert.h>
#include <cmath>

#include "SplitColorToLayer.hpp"
#include "DistanceField.hpp"
#include "VTCluster.hpp"

namespace
{
	// Centre of pixel _index, in units of pixels (pixel p covers [p, p+1)).
	void pixelCentre(unsigned _index, unsigned _width, float& _x, float& _y)
	{
		_x = (float)(_index % _width) + 0.5f;
		_y = (float)(_index / _width) + 0.5f;
	}
}

static void splitBuffer(uint8_t* _outColorsRGBA8, const unsigned _widthLR, const unsigned _heightLR,
						const std::vector<LayerId>& _layerOf, const LayerId _layerId,
						const std::vector<unsigned>& _zoneIdHR, const std::vector<uint8_t>& _coverageHR,
						const uint8_t* _inColorRGBA8HR, const unsigned _widthHR, const unsigned _heightHR,
						const float _alphaSlope)
{
	const unsigned widthFactor = _widthHR / _widthLR;
	const unsigned heightFactor = _heightHR / _heightLR;
	const size_t pixelCount = (size_t)_widthHR * _heightHR;

	// Inside mask of the layer, and the two exact transforms: the nearest
	// pixel outside the layer (for the inside) and the nearest pixel inside
	// (for the outside).
	std::vector<uint8_t> inside(pixelCount), outside(pixelCount), nothing(pixelCount, 0);
	size_t insideCount = 0;
	for(size_t p = 0; p < pixelCount; ++p)
	{
		inside[p] = _layerOf[_zoneIdHR[p]] == _layerId ? 1 : 0;
		outside[p] = inside[p] ? 0 : 1;
		insideCount += inside[p];
	}
	if(insideCount == 0)
		return;   // the caller initialised the buffer

	std::vector<unsigned> nearestOutside, nearestInside;
	nearestFeature(outside, nothing, _widthHR, _heightHR, nearestOutside);
	nearestFeature(inside, nothing, _widthHR, _heightHR, nearestInside);

	// Per pixel: the piece of boundary that lies between the layer and the
	// rest, in the direction of that pixel. It is the unit segment between
	// an inside pixel a and the outside pixel b nearest to it, displaced by
	// the coverage of either (the boundary runs through an antialiased
	// pixel, at its coverage offset from its centre). Plain pixels put it
	// half way: along their shared edge, or through their shared corner.
	// A pixel far from the boundary points to the piece of its nearest
	// pixel of the other side, so the piece is next to that pixel.
	struct Piece { float x, y, nx, ny; };
	std::vector<Piece> piece(pixelCount);
	std::vector<uint8_t> hasPiece(pixelCount, 0);
	for(size_t p = 0; p < pixelCount; ++p)
	{
		unsigned a, b;
		if(inside[p]) { b = nearestOutside[p]; if(b == kNoFeature) continue; a = nearestInside[b]; }
		else { a = nearestInside[p]; if(a == kNoFeature) continue; b = nearestOutside[a]; }
		if(a == kNoFeature || b == kNoFeature)
			continue;
		float ax, ay, bx, by;
		pixelCentre(a, _widthHR, ax, ay);
		pixelCentre(b, _widthHR, bx, by);
		const float dx = bx - ax, dy = by - ay;
		const float length = std::sqrt(dx * dx + dy * dy);
		const float nx = dx / length, ny = dy / length;
		float boundary = 0.5f * length;
		if(_coverageHR[a] != 255 && _coverageHR[b] != 255)
			boundary = 0.5f * (boundaryOffset(_coverageHR[a]) + length - boundaryOffset(_coverageHR[b]));
		else if(_coverageHR[a] != 255)
			boundary = boundaryOffset(_coverageHR[a]);
		else if(_coverageHR[b] != 255)
			boundary = length - boundaryOffset(_coverageHR[b]);
		Piece& out = piece[p];
		out.x = ax + nx * boundary;
		out.y = ay + ny * boundary;
		out.nx = nx;
		out.ny = ny;
		hasPiece[p] = 1;
	}

	for(unsigned j = 0; j < _heightLR; ++j)
	{
		for(unsigned i = 0; i < _widthLR; ++i)
		{
			// Centre of the texel, in the same units as the pixel centres.
			const float x = (i + 0.5f) * widthFactor, y = (j + 0.5f) * heightFactor;
			// The pixels whose centres frame the texel centre.
			int xl = (int)std::floor(x - 0.5f), yl = (int)std::floor(y - 0.5f);
			xl = std::min(std::max(xl, 0), (int)_widthHR - 1);
			yl = std::min(std::max(yl, 0), (int)_heightHR - 1);
			const int xr = std::min(xl + 1, (int)_widthHR - 1), yr = std::min(yl + 1, (int)_heightHR - 1);
			const unsigned frame[4] = {
				(unsigned)(yl * _widthHR + xl), (unsigned)(yl * _widthHR + xr),
				(unsigned)(yr * _widthHR + xl), (unsigned)(yr * _widthHR + xr)};

			// Distance to the boundary at the texel centre: the nearest
			// piece among those reported by the framed pixels inside the
			// layer, and the nearest among those reported by the framed
			// pixels outside. A pixel reports the piece that lies between
			// the layer and the rest in its direction, so a piece next to
			// the centre is reported from both sides. The nearer report
			// tells the side of the centre; when both are equally near,
			// the centre lies by the piece itself and its normal tells:
			// the centre is on the side the normal points to (outside), or
			// on the other side; on the piece, the distance is zero.
			float bestInside = 1e30f, bestOutside = 1e30f;
			float sideInside = 0.0f, sideOutside = 0.0f;
			for(unsigned f = 0; f < 4; ++f)
			{
				const unsigned p = frame[f];
				if(!hasPiece[p])
					continue;
				const Piece& boundary = piece[p];
				const float vx = x - boundary.x, vy = y - boundary.y;
				const float along = std::min(std::max(vx * -boundary.ny + vy * boundary.nx, -0.5f), 0.5f);
				const float ex = vx + boundary.ny * along, ey = vy - boundary.nx * along;
				const float distance = std::sqrt(ex * ex + ey * ey);
				if(inside[p])
				{
					if(distance < bestInside) { bestInside = distance; sideInside = vx * boundary.nx + vy * boundary.ny; }
				}
				else
				{
					if(distance < bestOutside) { bestOutside = distance; sideOutside = vx * boundary.nx + vy * boundary.ny; }
				}
			}
			// Distance to the boundary, positive inside the layer.
			float signedDistance = 0.0f;
			if(bestInside >= 1e30f && bestOutside >= 1e30f)
				signedDistance = inside[frame[0]] ? 1e30f : -1e30f;   // no boundary in the image
			else
			{
				bool isInside;
				if(std::fabs(bestInside - bestOutside) < 1e-3f)
				{
					// Both sides report the same piece: the normal decides.
					const float side = bestInside < bestOutside ? sideInside : sideOutside;
					if(side < 0.0f) isInside = true;
					else if(side > 0.0f) isInside = false;
					else isInside = inside[frame[0]];   // on the piece: no distance to sign
				}
				else
					isInside = bestInside < bestOutside;
				signedDistance = isInside ? std::min(bestInside, bestOutside) : -std::min(bestInside, bestOutside);
			}
			// Alpha: 128 on the boundary, _alphaSlope units per pixel.
			float alpha = 128.0f + _alphaSlope * signedDistance;
			alpha = std::min(std::max(alpha, 0.0f), 255.0f);

			// Colour: mean of the layer pixels nearest to the framed pixels.
			unsigned red = 0, green = 0, blue = 0;
			for(unsigned f = 0; f < 4; ++f)
			{
				const uint8_t* colour = &_inColorRGBA8HR[(size_t)nearestInside[frame[f]] * 4];
				red += colour[0];
				green += colour[1];
				blue += colour[2];
			}
			uint8_t* texel = &_outColorsRGBA8[((size_t)j * _widthLR + i) * 4];
			texel[0] = (uint8_t)((red + 2) / 4);
			texel[1] = (uint8_t)((green + 2) / 4);
			texel[2] = (uint8_t)((blue + 2) / 4);
			texel[3] = (uint8_t)(alpha + 0.5f);
		}
	}
}

bool splitBuffer(std::vector<uint8_t*>& _outColorsRGBA8,
				 const std::vector<LayerId>& _layerOf,
				 const unsigned _widthLR, const unsigned _heightLR,
				 const std::vector<unsigned>& _zoneIdHR, const std::vector<uint8_t>& _coverageHR,
				 const uint8_t* _inColorRGBA8HR, const unsigned _widthHR, const unsigned _heightHR,
				 const float _alphaSlope)
{
	if(_outColorsRGBA8.size() > 0xff)
		return false;	// more layers than a LayerId can index

	for(LayerId layerId = 0; layerId<_outColorsRGBA8.size(); layerId++)
	{
		splitBuffer(_outColorsRGBA8[layerId], _widthLR, _heightLR,
					_layerOf, layerId,
					_zoneIdHR, _coverageHR, _inColorRGBA8HR, _widthHR, _heightHR, _alphaSlope);
	}
	return true;
}
