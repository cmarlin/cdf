#include "stdafx.h"

#include "ExtractCluster.hpp"

/*
void extractCluster(std::map<unsigned int, VTCluster>& _clusterGraph, const std::vector<unsigned>& _cluster, const int _width, const int _height)
{
	for(int j=0; j<(_height-1); ++j)
	{
		for(int i=0; i<(_width-1); ++i)
		{
			int offsetUL = j*_width+i;
			int offsetUR = j*_width+i+1;
			int offsetDL = (j+1)*_width+i;
			int offsetDR = (j+1)*_width+i+1;
			//assert(offsetDR<_cluster.size());

			if(_cluster[offsetUL]!=_cluster[offsetUR]){
				addClusterLink(_clusterGraph, _cluster[offsetUL], _cluster[offsetUR]);
				addClusterLink(_clusterGraph, _cluster[offsetUR], _cluster[offsetUL]);
			}
			if(_cluster[offsetUL]!=_cluster[offsetDL]){
				addClusterLink(_clusterGraph, _cluster[offsetUL], _cluster[offsetDL]);
				addClusterLink(_clusterGraph, _cluster[offsetDL], _cluster[offsetUL]);
			}
			if(_cluster[offsetUL]!=_cluster[offsetDR]){
				addClusterLink(_clusterGraph, _cluster[offsetUL], _cluster[offsetDR]);
				addClusterLink(_clusterGraph, _cluster[offsetDR], _cluster[offsetUL]);
			}
			if(_cluster[offsetDL]!=_cluster[offsetUR]){
				addClusterLink(_clusterGraph, _cluster[offsetDL], _cluster[offsetUR]);
				addClusterLink(_clusterGraph, _cluster[offsetUR], _cluster[offsetDL]);
			}
		}
	}
}
*/
void extractCluster(std::map<ClusterId, VTCluster>& _clusterGraph, 
		const int _outWidth, const int _outHeight,
		const std::vector<ClusterId>& _clusterIds, const unsigned _inWidth, const unsigned _inHeight)
{
	const unsigned widthRatio = _inWidth / _outWidth;
	const unsigned heightRatio = _inHeight / _outHeight;

	// Block of pixels starting at the top-left corner of tile (i, j).
	const ClusterId* block = &_clusterIds[0];

	// Every tile is compared with its right and bottom neighbours, including on
	// the last row and column, and the two diagonals of every interior cell.
	for(int j = 0; j < _outHeight; ++j)
	{
		for(int i = 0; i < _outWidth; ++i)
		{
			const ClusterId* upperLeft = block + (j * heightRatio) * _inWidth + i * widthRatio;
			const ClusterId* upperRight = upperLeft + widthRatio;
			const ClusterId* lowerLeft = upperLeft + heightRatio * _inWidth;
			const ClusterId* lowerRight = lowerLeft + widthRatio;
			if(i + 1 < _outWidth)
				addClusterLink(_clusterGraph, widthRatio, heightRatio, _inWidth, upperLeft, upperRight);
			if(j + 1 < _outHeight)
				addClusterLink(_clusterGraph, widthRatio, heightRatio, _inWidth, upperLeft, lowerLeft);
			if(i + 1 < _outWidth && j + 1 < _outHeight)
			{
				addClusterLink(_clusterGraph, widthRatio, heightRatio, _inWidth, upperLeft, lowerRight);
				addClusterLink(_clusterGraph, widthRatio, heightRatio, _inWidth, lowerLeft, upperRight);
			}
		}
	}
}
