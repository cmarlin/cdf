#include "stdafx.h"

#include "FillArea.hpp"
#include <assert.h>


/**
 * Filled horizontal segment of scanline y for xl<=x<=xr.
 * Parent segment was on line y-dy.  dy=1 or -1
 */
struct Segment
{
	int y, xl, xr, dy;
};

struct FillArea
{
	unsigned int* outCluster;
	unsigned int outTag;

	const uint8_t* inRGBA8;
	uint8_t inColour[3];   // colour of the seed pixel
	unsigned tolerance;    // max difference per channel with the seed colour

    int x0, y0;			/* xmin and ymin */
    int x1, y1;			/* xmax and ymax (inclusive) */

	int width;
	int height;

	// Largest difference on a channel between the pixel and the seed colour.
	int colourDistance(int x, int y) const {
		assert(x>=0 && x<width);
		assert(y>=0 && y<height);
		const uint8_t* p = inRGBA8 + (y*width+x)*4;
		int distance = 0;
		for(int c = 0; c < 3; ++c)
		{
			const int d = (int)p[c] - (int)inColour[c];
			distance = std::max(distance, d < 0 ? -d : d);
		}
		return distance;
	}
	bool pixelMatches(int x, int y) const {
		return colourDistance(x, y) <= (int)tolerance;
	}
	unsigned tagRead(int x, int y) const {
		assert(x>=0 && x<width);
		assert(y>=0 && y<height);
		int offset = y*width + x;
		return outCluster[offset];
	}
	void tagWrite(int x, int y, unsigned color) {
		assert(x>=0 && x<width);
		assert(y>=0 && y<height);
		int offset = y*width+x;
		outCluster[offset] = color;
	}
};


static void pushSegment(std::vector<Segment>& _stack, int _y, int _xl, int _xr, int _dy)
{
	Segment sgmt;
	sgmt.y = _y;
	sgmt.xl = _xl;
	sgmt.xr = _xr;
	sgmt.dy = _dy;
	_stack.push_back(sgmt);
}

/**
 * Seed fill of Paul Heckbert (Graphics Gems, 1990), with an explicit stack of
 * segments instead of recursion: the recursion depth grew with the length of
 * the area (a 512x512 image of 1 pixel wide columns overflowed the call stack).
 * Fills the 4-connected area of pixels matching fillParam (colour of the seed)
 * reached from the segments already in _stack, which is empty on return.
 */
static void tagArea(std::vector<Segment>& _stack, FillArea& fillParam)
{
	while(!_stack.empty())
	{
		const Segment s = _stack.back();
		_stack.pop_back();

		assert(s.xl>=0 && s.xr<=fillParam.width);
		int y = s.y + s.dy;
		if(y<fillParam.y0 || y>fillParam.y1)
			continue;

		int x, l = 0;
		for (x=s.xl; 
			x>=fillParam.x0 && (fillParam.pixelMatches(x,y) && fillParam.tagRead(x,y)!=fillParam.outTag);
			x--)
		{
			fillParam.tagWrite(x, y, fillParam.outTag);
		}

		// seed pixel not fillable: look for the next fillable run inside [xl, xr]
		bool skip = (x>=s.xl);
		if(!skip)
		{
			l = x+1;
			if (l<s.xl)
				pushSegment(_stack, y, l, s.xl-1, -s.dy);	/* leak on left? */
			x = s.xl+1;
		}
		for(;;)
		{
			if(!skip)
			{
				for (;
					x<=fillParam.x1 && (fillParam.pixelMatches(x,y) && fillParam.tagRead(x, y)!=fillParam.outTag);
					x++)
				{
					fillParam.tagWrite(x, y, fillParam.outTag);
				}
				pushSegment(_stack, y, l, x-1, s.dy);
				if (x>s.xr+1)
					pushSegment(_stack, y, s.xr+1, x-1, -s.dy);	/* leak on right? */
			}
			skip = false;
			for (x++; 
				x<=s.xr && (!fillParam.pixelMatches(x,y) || fillParam.tagRead(x, y)==fillParam.outTag); 
				x++)
				;
			l = x;
			if(x>s.xr)
				break;
		}
	}
}

unsigned tagCluster(unsigned int* _cluster, const uint8_t* _inRGBA8, const int _width, const int _height, const unsigned _tolerance)
{
	unsigned int clusterName = 0;
	std::vector<Segment> stack;
	memset(_cluster, ~0, _width*_height*sizeof(*_cluster));
	for(int j=0; j<_height; ++j)
	{
		for(int i=0; i<_width; ++i)
		{
			int offset = (j*_width+i);
			if(_cluster[offset]==UINT_MAX)
			{
				// new cluster!
				FillArea param;
				param.width = _width;
				param.height = _height;
				param.x0 = param.y0 = 0;
				param.x1 = _width-1;
				param.y1 = _height-1;
				param.inRGBA8 = _inRGBA8;
				param.inColour[0] = _inRGBA8[offset*4+0];
				param.inColour[1] = _inRGBA8[offset*4+1];
				param.inColour[2] = _inRGBA8[offset*4+2];
				param.tolerance = _tolerance;
				param.outTag = clusterName;
				param.outCluster = _cluster;
				pushSegment(stack, j+1, i, i, -1);
				pushSegment(stack, j, i, i, 1);
				tagArea(stack, param);
				clusterName++;
				//return clusterName;
			}
		}
	}
	return clusterName;
}
