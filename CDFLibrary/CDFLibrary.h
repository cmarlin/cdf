#ifndef CDF_LIBRARY_H
#define CDF_LIBRARY_H

#include <stdint.h>


// version
#define CDF_LIBRARY_VERSION_MAJOR 0
#define CDF_LIBRARY_VERSION_MINOR 0

//
#define CDF_MAX_LAYERS 8

class EncodeEvent
{
public:
	enum EventEnum
	{
		EncodeEvent_Result = 0, // final output ? 
		EncodeEvent_C8,
		EncodeEvent_ClusterId,
	};

	EventEnum	m_event;
	uintptr_t	m_data;
	unsigned	m_width;
	unsigned	m_height;
};
typedef void (*CDF_Encode_CB)(EncodeEvent,uintptr_t);

class InputData
{
public:
	unsigned m_width;
	unsigned m_height;
	uint8_t* m_bufferRGBA8;

	InputData()
		:m_width(0)
		,m_height(0)
		,m_bufferRGBA8(NULL)
	{
	}

};

class OutputData
{
public:
	unsigned m_width;
	unsigned m_height;
	uint8_t* m_bufferRGBA8[CDF_MAX_LAYERS];

	OutputData()
		:m_width(0)
		,m_height(0)
	{
		for(int i=0; i<CDF_MAX_LAYERS; ++i)
		{
			m_bufferRGBA8[i] = NULL;
		}
	}
};

class EncodeConfiguration
{
public:
	unsigned	m_layer;	/// [1;CDF_MAX_LAYERS]
	// Zones are 4-connected areas of pixels whose colour differs from the seed
	// pixel by at most m_colourTolerance on every channel (0: exact colour).
	unsigned	m_colourTolerance;
	// A small or thin cluster whose colour is a blend of two neighbouring zone
	// colours, within m_blendTolerance per channel, is treated as an
	// antialiased contour: it is attached to its majority zone and its pixels
	// get a coverage instead of forming a zone of their own. Between two zone
	// colours that differ by at most m_blendTolerance there is no contour: a
	// small or thin cluster between them (a level of a gradient) is attached
	// as whole pixels to the closest neighbouring zone.
	unsigned	m_blendTolerance;
	// The input alpha is a coverage of this background colour: every pixel is
	// composited over it before the zones are built (a pixel of alpha 255 is
	// unchanged). A semi transparent pixel then has the colour of a blend and
	// is handled like an antialiased contour pixel. Default: black.
	uint8_t	m_backgroundColour[3];
	// Signed distance to the boundary of a layer, in alpha units per HR pixel
	// (alpha 128 is the boundary). It sets the width of the antialiasing band
	// of the shader: 3 units per pixel gives a band of one pixel with the
	// 3 unit band of the demo shader.
	float	m_alphaSlope;

	EncodeConfiguration()
		:m_layer(0)
		,m_colourTolerance(0)
		,m_blendTolerance(12)
		,m_alphaSlope(3.0f)
	{
		m_backgroundColour[0] = m_backgroundColour[1] = m_backgroundColour[2] = 0;
	}
};

class EncodeResult
{
public:
	enum EncodeStatus
	{
		EncodeStatus_Success=0,
		EncodeStatus_Failed,
	};

	EncodeStatus	m_status;
	const char*	m_msg;		// null if valid

	EncodeResult()
		:m_status(EncodeStatus_Success)
		,m_msg(NULL)
	{
	}
};

void EncodeCDF(EncodeResult& _result, const EncodeConfiguration& _config,
				 const OutputData& _outputData, const InputData& _inputData, 
				 const CDF_Encode_CB _callback=NULL, const uintptr_t _cbUserData=0);

#endif //CDF_LIBRARY_H