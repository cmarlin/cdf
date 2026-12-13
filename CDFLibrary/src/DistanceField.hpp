#ifndef DISTANCE_FIELD_HPP
#define DISTANCE_FIELD_HPP

#include <stdint.h>
#include <vector>

// Exact Euclidean distance transform (ROADMAP B3).
//
// For every pixel, the index of the nearest pixel of a feature set, in linear
// time (Felzenszwalb and Huttenlocher, distance transforms of sampled
// functions). Two transforms give the signed distance field of a layer: the
// nearest pixel outside the layer (for the pixels inside) and the nearest pixel
// inside (for the pixels outside). Pixels of the mask _ignored are neither
// features nor obstacles: they are skipped (pixels hidden by the front layers).
const unsigned kNoFeature = ~0u;

void nearestFeature(const std::vector<uint8_t>& _isFeature, const std::vector<uint8_t>& _ignored,
                    unsigned _width, unsigned _height, std::vector<unsigned>& _nearest);

// Offset of the boundary from the centre of a pixel towards the other side:
// half a pixel for a pixel wholly in its zone, less for an antialiased pixel
// of coverage _coverage (255: 0.5, 128: about 0).
float boundaryOffset(uint8_t _coverage);

#endif //DISTANCE_FIELD_HPP
