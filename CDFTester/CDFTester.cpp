// CDFTester.cpp : Defines the entry point for the console application.
//

#include "stdafx.h"

#include <stdlib.h>
#include <assert.h>

//#include "freeimage.h"
#include "CDFLibrary.h"
#include "tga.h"
#include "DumpBuffer.hpp"

unsigned SHRINK_FACTOR = 4;
unsigned LAYER_COUNT = 3;
unsigned BACKGROUND[3] = { 0, 0, 0 };   // colour the input alpha is a coverage of

class CDFTester	
{
public:
	static void encodeEventCB(EncodeEvent _event, uintptr_t _user)
	{
		CDFTester* _this = reinterpret_cast<CDFTester*>(_user);
		switch(_event.m_event)
		{
		case EncodeEvent::EncodeEvent_C8:
			_this->handleEvent_C8(_event);
			break;
		case EncodeEvent::EncodeEvent_ClusterId:
			_this->handleEvent_ClusterId(_event);
			break;
		}
	}

protected:
	void handleEvent_ClusterId(const EncodeEvent& _event)
	{
		assert(this);
		//sprintf(outfileName, "out-%d.tga", i);
		//dumpBuffer4UB(outfileName, outputData.m_bufferRGBA8[i], widthLR, heightLR);
	}

	void handleEvent_C8(const EncodeEvent& _event)
	{
		assert(this);
	}
};

int main(int argc, char* argv[])
{
	// Exit codes: 0 success, 1 usage, 2 unreadable or unsupported input, 3 encoding failed.
	// Options: --factor f (shrink factor, default 4), --layers N (default 3),
	// --background R,G,B (colour the input alpha is a coverage of, default 0,0,0).
	const char* image = NULL;
	bool badOption = false;
	for(int i = 1; i < argc; ++i)
	{
		if(strcmp(argv[i], "--factor") == 0 && i + 1 < argc)
			SHRINK_FACTOR = (unsigned)atoi(argv[++i]);
		else if(strcmp(argv[i], "--layers") == 0 && i + 1 < argc)
			LAYER_COUNT = (unsigned)atoi(argv[++i]);
		else if(strcmp(argv[i], "--background") == 0 && i + 1 < argc)
		{
			if(sscanf(argv[++i], "%u,%u,%u", &BACKGROUND[0], &BACKGROUND[1], &BACKGROUND[2]) != 3
				|| BACKGROUND[0] > 255 || BACKGROUND[1] > 255 || BACKGROUND[2] > 255)
				badOption = true;
		}
		else if(image == NULL)
			image = argv[i];
		else
			image = NULL;
	}
	if(image == NULL || badOption || SHRINK_FACTOR == 0 || LAYER_COUNT == 0 || LAYER_COUNT > CDF_MAX_LAYERS)
	{
		printf("usage: CDFTester <image.tga> [--factor f] [--layers N] [--background R,G,B]\n"
		       "  24 or 32 bit TGA in, writes out-<layer>.tga (f: shrink factor, 1 to %u layers,\n"
		       "  the input alpha is a coverage of the background colour, default 0,0,0)\n", CDF_MAX_LAYERS);
		return 1;
	}

	printf("read input file...\n");
	FILE* fin = fopen(image, "rb");
	if(fin == NULL)
	{
		printf("cannot open %s\n", image);
		return 2;
	}
	TGA_HEADER inHeader;
	TGA_ReadHeader(&inHeader, fin);
	std::vector<uint8_t> inDataHR((size_t)inHeader.width * inHeader.height * 4);
	const bool loaded = TGA_ReadDataRGBA8(&inDataHR[0], &inHeader, fin);
	fclose(fin);
	if(!loaded)
	{
		printf("unsupported TGA file (true colour, 24 or 32 bits, uncompressed or RLE only)\n");
		return 2;
	}
	const unsigned widthHR = inHeader.width;
	const unsigned heightHR = inHeader.height;
	if(widthHR % SHRINK_FACTOR || heightHR % SHRINK_FACTOR)
	{
		printf("image size must be a multiple of the shrink factor (%u)\n", SHRINK_FACTOR);
		return 2;
	}
	printf("read input file done\n");

	/////
	/// prepare output
	//
	const unsigned widthLR = widthHR / SHRINK_FACTOR;
	const unsigned heightLR = heightHR / SHRINK_FACTOR;

	OutputData outputData;
	outputData.m_width = widthLR;
	outputData.m_height = heightLR;
	std::vector<std::vector<uint8_t> > outputBuffers(LAYER_COUNT);
	for(unsigned i=0; i<LAYER_COUNT; ++i)
	{
		outputBuffers[i].assign((size_t)widthLR * heightLR * 4, 0);
		outputData.m_bufferRGBA8[i] = &outputBuffers[i][0];
	}

	/////
	/// encode
	//
	InputData inputData;
	inputData.m_width = widthHR;
	inputData.m_height = heightHR;
	inputData.m_bufferRGBA8 = &inDataHR[0];

	EncodeResult result;
	EncodeConfiguration config;
	config.m_layer = LAYER_COUNT;
	for(unsigned c = 0; c < 3; ++c)
		config.m_backgroundColour[c] = (uint8_t)BACKGROUND[c];

	CDFTester tester;
	EncodeCDF(result, config, outputData, inputData,
		CDFTester::encodeEventCB, (uintptr_t)&tester);

	if(result.m_status!=EncodeResult::EncodeStatus_Success)
	{
		printf("Encoding fails:%s\n", result.m_msg!=NULL ? result.m_msg : "no message");
		return 3;
	}

	/////
	/// save result
	//
	printf("save %d outputs ...\n", LAYER_COUNT);
	for(unsigned i=0; i<LAYER_COUNT; ++i)
	{
		char outfileName[64];
		sprintf(outfileName, "out-%d.tga", i);
		dumpBuffer4UB(outfileName, outputData.m_bufferRGBA8[i], widthLR, heightLR);
	}
	printf("save outputs done\n");
	return 0;
}
