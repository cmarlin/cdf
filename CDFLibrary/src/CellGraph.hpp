#ifndef CELL_GRAPH_HPP
#define CELL_GRAPH_HPP

#include <stdint.h>
#include <vector>

#include "VTCluster.hpp"

// Conflict graph of the zones built on the cells of the decoder (ROADMAP B4).
//
// A cell is the square of HR pixels whose centres lie between four neighbouring
// texel centres; the decoder draws a pixel from the four texels of its cell only
// (bilinear filtering). The cells of the border are clipped to the image and
// read the edge texels twice (the sampler clamps). A zone present in a cell
// needs the four texels of that cell, in its layer. Two zones conflict when they
// need a same texel: sharing a layer, that texel would mix their distance
// fields. The weight of the link between two zones is the number of HR pixels
// of either zone that lie in a cell where a texel is needed by both, each pixel
// counted once: the pixels a shared layer would get wrong.
//
// _zoneIds holds the zone of every HR pixel (a pixel of contour counts for its
// zone) and _inRGBA8 the colour of every HR pixel. Two zones of the same colour
// are not linked: a shared layer merges their fields without error. The graph
// gets one entry per zone id.
void extractCellConflicts(ClusterGraph& _graph, unsigned _outWidth, unsigned _outHeight,
                          const std::vector<ClusterId>& _zoneIds, const uint8_t* _inRGBA8,
                          unsigned _inWidth, unsigned _inHeight);

#endif //CELL_GRAPH_HPP
