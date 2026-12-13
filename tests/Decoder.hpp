#ifndef CDF_TESTS_DECODER_H
#define CDF_TESTS_DECODER_H

#include <stdint.h>
#include <vector>

// Image decoded from the CDF layers, RGB, row 0 is the top row.
struct Decoded
{
	unsigned width;
	unsigned height;
	std::vector<uint8_t> rgb;   // 3 bytes per pixel
	std::vector<uint8_t> hole;  // 1 where no layer reaches the alpha threshold

	Decoded() : width(0), height(0) {}
};

// Software replica of the WebGL demo shader (docs/WebGL_Quad.html):
// bilinear filtering with clamp to edge, back to front composition,
// antialiasing band one pixel wide centred on the alpha threshold 128
// (width = max(|dFdx|, |dFdy|) of the alpha, forward differences), last layer
// always opaque. hole = 1 where no layer reaches the threshold.
// The layers are RGBA8 buffers of texWidth x texHeight texels, row 0 being the
// top row of the image, as produced by EncodeCDF.
void decodeLayers(const std::vector<const uint8_t*>& _layers,
                  unsigned _texWidth, unsigned _texHeight,
                  unsigned _width, unsigned _height,
                  Decoded& _decoded);

#endif
