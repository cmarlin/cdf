#ifndef SPLIT_COLOR_TO_LAYER_H
#define SPLIT_COLOR_TO_LAYER_H

#include <stdint.h>
#include <vector>
#include "VTCluster.hpp"


// Writes every layer. _zoneIdHR is the zone of each HR pixel, _coverageHR its
// coverage by that zone (255 for a pixel wholly in its zone), _alphaSlope the
// number of alpha units per HR pixel of signed distance (128 is the boundary).
bool splitBuffer(std::vector<uint8_t*>& _outColorsRGBA8,
				 const std::vector<LayerId>& _layerOf,
				 const unsigned _widthLR, const unsigned _heightLR,
				 const std::vector<unsigned>& _zoneIdHR, const std::vector<uint8_t>& _coverageHR,
				 const uint8_t* _inColorRGBA8HR, const unsigned _widthHR, const unsigned _heightHR,
				 const float _alphaSlope);


#endif // SPLIT_COLOR_TO_LAYER_H
