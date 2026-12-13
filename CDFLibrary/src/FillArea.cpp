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

	const uint8_t* inImgC8;
	uint8_t inSelectC8;

    int x0, y0;			/* xmin and ymin */
    int x1, y1;			/* xmax and ymax (inclusive) */

	int width;
	int height;

	uint8_t pixelRead(int x, int y) const {
		assert(x>=0 && x<width);
		assert(y>=0 && y<height);
		int offset = y*width+x;
		return inImgC8[offset];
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
 * Fills the 4-connected area of fillParam.inSelectC8 reached from the segments
 * already in _stack, which is empty on return.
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
			x>=fillParam.x0 && (fillParam.pixelRead(x,y)==fillParam.inSelectC8 && fillParam.tagRead(x,y)!=fillParam.outTag);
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
					x<=fillParam.x1 && (fillParam.pixelRead(x,y)==fillParam.inSelectC8 && fillParam.tagRead(x, y)!=fillParam.outTag);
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
				x<=s.xr && (fillParam.pixelRead(x, y)!=fillParam.inSelectC8 || fillParam.tagRead(x, y)==fillParam.outTag); 
				x++)
				;
			l = x;
			if(x>s.xr)
				break;
		}
	}
}

unsigned tagCluster(unsigned int* _cluster, const uint8_t* _inC8, const int _width, const int _height)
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
				param.inImgC8 = _inC8;
				param.inSelectC8 = _inC8[offset];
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

