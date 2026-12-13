#include "Decoder.hpp"

#include <algorithm>
#include <cmath>

namespace
{
	// Bilinear sample of channel _c at texel coordinate _u, _v (texel i centre is at i).
	float sampleChannel(const uint8_t* _texels, unsigned _texWidth, unsigned _texHeight, float _u, float _v, unsigned _c)
	{
		_u = std::min(std::max(_u, 0.0f), (float)_texWidth - 1.0f);
		_v = std::min(std::max(_v, 0.0f), (float)_texHeight - 1.0f);
		const int x0 = (int)_u, y0 = (int)_v;
		const int x1 = std::min(x0 + 1, (int)_texWidth - 1), y1 = std::min(y0 + 1, (int)_texHeight - 1);
		const float fu = _u - x0, fv = _v - y0;
		const unsigned stride = _texWidth * 4;
		const uint8_t* row0 = _texels + (size_t)y0 * stride;
		const uint8_t* row1 = _texels + (size_t)y1 * stride;
		const float top = row0[x0 * 4 + _c] * (1.0f - fu) + row0[x1 * 4 + _c] * fu;
		const float bottom = row1[x0 * 4 + _c] * (1.0f - fu) + row1[x1 * 4 + _c] * fu;
		return top * (1.0f - fv) + bottom * fv;
	}
}

void decodeLayers(const std::vector<const uint8_t*>& _layers,
                  unsigned _texWidth, unsigned _texHeight,
                  unsigned _width, unsigned _height,
                  Decoded& _decoded)
{
	_decoded.width = _width;
	_decoded.height = _height;
	_decoded.rgb.assign((size_t)_width * _height * 3, 0);
	_decoded.hole.assign((size_t)_width * _height, 0);
	const size_t layerCount = _layers.size();
	if(layerCount == 0)
		return;

	for(unsigned y = 0; y < _height; ++y)
	{
		const float v = (y + 0.5f) * _texHeight / _height - 0.5f;
		const float dv = (float)_texHeight / _height;
		for(unsigned x = 0; x < _width; ++x)
		{
			const float u = (x + 0.5f) * _texWidth / _width - 0.5f;
			const float du = (float)_texWidth / _width;
			const uint8_t* last = _layers[layerCount - 1];
			float r = sampleChannel(last, _texWidth, _texHeight, u, v, 0);
			float g = sampleChannel(last, _texWidth, _texHeight, u, v, 1);
			float b = sampleChannel(last, _texWidth, _texHeight, u, v, 2);
			bool covered = sampleChannel(last, _texWidth, _texHeight, u, v, 3) >= 128.0f;
			for(size_t i = layerCount - 1; i-- > 0;)
			{
				const uint8_t* layer = _layers[i];
				const float alpha = sampleChannel(layer, _texWidth, _texHeight, u, v, 3);
				// Replica of layerWeight() in the shader (ROADMAP B6): the
				// antialiasing band is one pixel wide, centred on the boundary
				// (alpha 128). Its width is the screen gradient of the alpha,
				// max(|dFdx|, |dFdy|) estimated with forward differences on the
				// neighbouring pixels; in a flat area the width is one alpha step.
				const float dx = std::fabs(sampleChannel(layer, _texWidth, _texHeight, u + du, v, 3) - alpha);
				const float dy = std::fabs(sampleChannel(layer, _texWidth, _texHeight, u, v + dv, 3) - alpha);
				const float width = std::max(std::max(dx, dy), 1.0f);
				const float weight = std::min(std::max((alpha - (128.0f - 0.5f * width)) / width, 0.0f), 1.0f);
				r = r * (1.0f - weight) + sampleChannel(layer, _texWidth, _texHeight, u, v, 0) * weight;
				g = g * (1.0f - weight) + sampleChannel(layer, _texWidth, _texHeight, u, v, 1) * weight;
				b = b * (1.0f - weight) + sampleChannel(layer, _texWidth, _texHeight, u, v, 2) * weight;
				covered = covered || alpha >= 128.0f;
			}
			const size_t pixel = (size_t)y * _width + x;
			_decoded.rgb[pixel * 3 + 0] = (uint8_t)r;
			_decoded.rgb[pixel * 3 + 1] = (uint8_t)g;
			_decoded.rgb[pixel * 3 + 2] = (uint8_t)b;
			_decoded.hole[pixel] = covered ? 0 : 1;
		}
	}
}
