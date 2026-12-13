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
	if(argc < 2)
	{
		printf("usage: CDFTester <image.tga>   (24 or 32 bit TGA, writes out-<layer>.tga)\n");
		return 1;
	}

	printf("read input file...\n");
	FILE* fin = fopen(argv[1], "rb");
	if(fin == NULL)
	{
		printf("cannot open %s\n", argv[1]);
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
