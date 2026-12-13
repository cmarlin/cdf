#include "stdafx.h"

#include "../CDFLibrary.h"

#include "VTCluster.hpp"
#include "ExtractCluster.hpp"
#include "FillArea.hpp"
#include "SplitColorToLayer.hpp"
#include "ExtractLayer.hpp"


void EncodeCDF(EncodeResult& _result, const EncodeConfiguration& _config,
				 const OutputData& _outputData, const InputData& _inputData, 
				 const CDF_Encode_CB _callback, const uintptr_t _cbUserData)
{
	////
	/// check input parameters
	//
	if(_inputData.m_width==0 || _inputData.m_height==0 || _outputData.m_width==0 || _outputData.m_height==0)
	{
		_result.m_status = EncodeResult::EncodeStatus_Failed;
		_result.m_msg = "input and output resolutions must not be zero";
		return;
	}
	if(_inputData.m_bufferRGBA8 == NULL)
	{
		_result.m_status = EncodeResult::EncodeStatus_Failed;
		_result.m_msg = "invalid (null) input buffer";
		return;
	}
	if(_config.m_layer==0)
	{
		_result.m_status = EncodeResult::EncodeStatus_Failed;
		_result.m_msg = "at least one layer is required";
		return;
	}
	if(_outputData.m_width>_inputData.m_width || _outputData.m_height>_inputData.m_height)
	{
		_result.m_status = EncodeResult::EncodeStatus_Failed;
		_result.m_msg = "output resolution must be smaller than input resolution; good value: x4 (in 1024x1024 => out 256x256)";
		return;
	}
	unsigned widthFactor = _inputData.m_width/_outputData.m_width;
	unsigned heightFactor = _inputData.m_height/_outputData.m_height;
	if(_outputData.m_width * widthFactor != _inputData.m_width
		|| _outputData.m_height * heightFactor != _inputData.m_height)
	{
		_result.m_status = EncodeResult::EncodeStatus_Failed;
		_result.m_msg = "output resolution must be integer factor of input resolution; good value: x4 (in 1024x1024 => out 256x256)";
		return;
	}

	if(_config.m_layer>CDF_MAX_LAYERS)
	{
		_result.m_status = EncodeResult::EncodeStatus_Failed;
		_result.m_msg = "only \"CDF_MAX_LAYERS\" layers max supported";
		return;
	}
	for(unsigned i=0; i<_config.m_layer; ++i)
	{
		if(_outputData.m_bufferRGBA8[i] == NULL)
		{
			_result.m_status = EncodeResult::EncodeStatus_Failed;
			_result.m_msg = "invalid (null) outputbuffer";
			return;
		}
	}

	unsigned widthHR = _inputData.m_width;
	unsigned heightHR = _inputData.m_height;
	uint8_t* inDataHR = _inputData.m_bufferRGBA8;

	// The zones are split on the colour (exact, or within the tolerance), so
	// that two colours of equal luminance keep a boundary of their own.
	printf("compute ids...\n");
	std::vector<ClusterId> clusterIdHR(widthHR * heightHR);
	unsigned clusterCount = tagCluster(clusterIdHR.data(), inDataHR, widthHR, heightHR, _config.m_colourTolerance);
	printf("compute ids done\n");
	printf("found %d distinct ids\n", clusterCount);
	if(_callback!=NULL)
	{
		// Kept for API compatibility: the event used to signal the pseudo
		// luminance map (C8), which the colour split no longer computes.
		printf("save lum (c8)...\n");
		EncodeEvent event;
		event.m_event = EncodeEvent::EncodeEvent_C8;
		_callback(event, _cbUserData);
		printf("save lum (c8) done\n");
	}
	if(_callback!=NULL)
	{
		printf("save ids...\n");
		EncodeEvent event;
		event.m_event = EncodeEvent::EncodeEvent_ClusterId;
		_callback(event, _cbUserData);
		//dumpBufferUI("out-ids.tga", clusterIdHR.data(), widthHR, heightHR);
		printf("save ids done\n");
	}
	
	unsigned widthLR = _outputData.m_width;
	unsigned heightLR = _outputData.m_height;

	//std::vector<unsigned> clusterIdLR(widthLR * heightLR);
	//if(!shrink2DBufferUI(clusterIdLR.data(), widthLR, heightLR, clusterIdHR.data(), widthHR, heightHR))
	//{
	//	fprintf(stderr, "failed to shrink input image, not a multiple of compression factor? %d => %d", widthHR, shrinkFactor);
	//	return 0;
	//}

	/*{
		printf("save out-ref ...\n");
		std::vector<uint8_t> inDataLR(widthLR * heightLR * 4);
		if(!shrink2DBuffer4UB(inDataLR.data(), widthLR, heightLR, inDataHR, widthHR, heightHR))
		{
			fprintf(stderr, "failed to shrink input image, not a multiple of compression factor? %d => %d", widthHR, shrinkFactor);
			return 0;
		}
		dumpBuffer4UB("out-ref.tga", inDataLR.data(), widthLR, heightLR);
		printf("save out-ref done\n");
	}*/

	printf("extract clusters...\n");
	ClusterGraph clusterGraph;
	extractCluster(clusterGraph, widthLR, heightLR, clusterIdHR, widthHR, heightHR);
	// A cluster without any neighbour (isolated tile, single texel output, uniform
	// image) has no link: the graph still holds a node for it, so that it gets a layer.
	printf("extract clusters done\n");

	printf("extract layers...\n");
	const unsigned layerCount = _config.m_layer;
	std::vector<LayerId> layerOf;
	unsigned remainErrors = extractLayers(layerOf, layerCount, clusterGraph);
	unsigned allErrors = sumOfConflicts(clusterGraph);
	printf("remains %d errors out of %d (%.02f%%)\n", remainErrors, allErrors, allErrors ? (float)remainErrors*100/allErrors : 0.0f);
	printf("extract layers done\n");

	printf("split colors to buffers...\n");
	std::vector<uint8_t*> buffers;
	buffers.resize(layerCount);
	for(unsigned i=0; i<layerCount; ++i)
	{
		buffers[i] = _outputData.m_bufferRGBA8[i];
	}

	splitBuffer(buffers, layerOf, 
		widthLR, heightLR,
		clusterIdHR, inDataHR, widthHR, heightHR);
	printf("split colors to buffers done\n");
	
	_result.m_status = EncodeResult::EncodeStatus_Success;
	_result.m_msg = NULL;
}
