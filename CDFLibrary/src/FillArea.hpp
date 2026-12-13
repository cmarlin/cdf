#ifndef FILL_AREA_HPP
#define FILL_AREA_HPP

#include <stdint.h>


// Labels the 4-connected areas of pixels whose colour differs from the seed
// pixel of the area by at most _tolerance on every channel (0: exact colour).
// Returns the number of areas; _cluster receives one id per pixel.
unsigned tagCluster(unsigned int* _cluster, const uint8_t* _inRGBA8, const int _width, const int _height, const unsigned _tolerance);


#endif
