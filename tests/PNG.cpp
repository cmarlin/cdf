#include "Image.hpp"

#include <cstdio>
#include <cstring>
#include <vector>
#include <zlib.h>

// ---------------------------------------------------------------------------
// Minimal PNG reader for the test images: 8 bits per channel, no interlacing.
// Colour types 0 (grey), 2 (RGB), 3 (palette), 4 (grey + alpha) and 6 (RGBA)
// are read, all expanded to RGBA8. Decompression and CRCs come from zlib.

namespace
{
	unsigned be32(const uint8_t* _p)
	{
		return ((unsigned)_p[0] << 24) | ((unsigned)_p[1] << 16) | ((unsigned)_p[2] << 8) | (unsigned)_p[3];
	}

	struct Chunk
	{
		char type[5];
		const uint8_t* data;
		unsigned length;
	};

	// Next chunk at _offset; false when the chunk runs past the end of the file.
	bool nextChunk(const std::vector<uint8_t>& _data, size_t& _offset, Chunk& _chunk)
	{
		if(_offset + 12 > _data.size())
			return false;
		_chunk.length = be32(&_data[_offset]);
		std::memcpy(_chunk.type, &_data[_offset + 4], 4);
		_chunk.type[4] = 0;
		_chunk.data = _offset + 12 + _chunk.length <= _data.size() ? &_data[_offset + 8] : NULL;
		_offset += 12 + _chunk.length;
		return _chunk.data != NULL;
	}

	bool validCRC(const Chunk& _chunk, const std::vector<uint8_t>& _data, size_t _dataEnd)
	{
		const uint32_t expected = be32(&_data[_dataEnd]);
		const uint32_t actual = (uint32_t)crc32(0, (const Bytef*)_chunk.type, 4);
		return expected == (uint32_t)crc32(actual, _chunk.data, _chunk.length);
	}

	int paeth(int _a, int _b, int _c)
	{
		const int p = _a + _b - _c;
		const int pa = p - _a < 0 ? _a - p : p - _a;
		const int pb = p - _b < 0 ? _b - p : p - _b;
		const int pc = p - _c < 0 ? _c - p : p - _c;
		return pa <= pb && pa <= pc ? _a : (pb <= pc ? _b : _c);
	}

	// Reverses the PNG filters of one scanline, in place. _previous is the
	// reconstructed line above (all zero for the first line).
	void unfilter(uint8_t* _line, const uint8_t* _previous, unsigned _stride, unsigned _bpp, uint8_t _filter)
	{
		for(unsigned i = 0; i < _stride; ++i)
		{
			const int a = i >= _bpp ? _line[i - _bpp] : 0;
			const int b = _previous[i];
			const int c = i >= _bpp ? _previous[i - _bpp] : 0;
			switch(_filter)
			{
			case 1: _line[i] = (uint8_t)(_line[i] + a); break;
			case 2: _line[i] = (uint8_t)(_line[i] + b); break;
			case 3: _line[i] = (uint8_t)(_line[i] + (a + b) / 2); break;
			case 4: _line[i] = (uint8_t)(_line[i] + paeth(a, b, c)); break;
			default: break;	// 0: nothing to do; others are rejected by the caller
			}
		}
	}
}

bool loadPNG(const std::string& _path, Image& _image, std::string& _error)
{
	FILE* file = std::fopen(_path.c_str(), "rb");
	if(file == NULL)
	{
		_error = "cannot open " + _path;
		return false;
	}
	std::vector<uint8_t> data;
	uint8_t buffer[4096];
	size_t read;
	while((read = std::fread(buffer, 1, sizeof(buffer), file)) > 0)
		data.insert(data.end(), buffer, buffer + read);
	std::fclose(file);

	static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
	if(data.size() < 8 || std::memcmp(&data[0], signature, 8) != 0)
	{
		_error = _path + ": not a PNG file";
		return false;
	}

	unsigned width = 0, height = 0, colourType = 0, bitDepth = 0;
	std::vector<uint8_t> idat, palette, paletteAlpha;
	size_t offset = 8;
	bool headerSeen = false;
	while(offset < data.size())
	{
		Chunk chunk;
		if(!nextChunk(data, offset, chunk))
		{
			_error = _path + ": truncated chunk";
			return false;
		}
		if(!validCRC(chunk, data, offset - 4))
		{
			_error = _path + ": corrupt chunk " + std::string(chunk.type);
			return false;
		}
		if(std::strcmp(chunk.type, "IHDR") == 0)
		{
			if(chunk.length != 13)
			{
				_error = _path + ": invalid header";
				return false;
			}
			width = be32(chunk.data);
			height = be32(chunk.data + 4);
			bitDepth = chunk.data[8];
			colourType = chunk.data[9];
			const unsigned interlace = chunk.data[12];
			if(width == 0 || height == 0 || bitDepth != 8 || interlace != 0
			   || (colourType != 0 && colourType != 2 && colourType != 3 && colourType != 4 && colourType != 6))
			{
				_error = _path + ": unsupported PNG format (needs 8 bits per channel, no interlacing)";
				return false;
			}
			headerSeen = true;
		}
		else if(std::strcmp(chunk.type, "PLTE") == 0)
		{
			if(chunk.length % 3 != 0 || chunk.length > 768)
			{
				_error = _path + ": invalid palette";
				return false;
			}
			palette.assign(chunk.data, chunk.data + chunk.length);
		}
		else if(std::strcmp(chunk.type, "tRNS") == 0)
		{
			// Only the palette form is used here: grey and RGB transparency
			// are colour keys, which would need a comparison per pixel.
			if(colourType == 3)
				paletteAlpha.assign(chunk.data, chunk.data + std::min<unsigned>(chunk.length, 256));
		}
		else if(std::strcmp(chunk.type, "IDAT") == 0)
			idat.insert(idat.end(), chunk.data, chunk.data + chunk.length);
		else if(std::strcmp(chunk.type, "IEND") == 0)
			break;
	}
	if(!headerSeen || idat.empty())
	{
		_error = _path + ": no image data";
		return false;
	}
	if(colourType == 3 && palette.size() == 0)
	{
		_error = _path + ": palette image without palette";
		return false;
	}

	const unsigned channels = colourType == 3 ? 1 : (colourType == 0 ? 1 : (colourType == 2 ? 3 : (colourType == 4 ? 2 : 4)));
	const unsigned stride = width * channels;
	std::vector<uint8_t> raw((size_t)(stride + 1) * height);
	uLongf rawSize = (uLongf)raw.size();
	if(uncompress(&raw[0], &rawSize, &idat[0], (uLong)idat.size()) != Z_OK || rawSize != raw.size())
	{
		_error = _path + ": corrupt image data";
		return false;
	}

	_image.init(width, height);
	std::vector<uint8_t> previous(stride, 0);
	for(unsigned y = 0; y < height; ++y)
	{
		const uint8_t* line = &raw[(size_t)(stride + 1) * y];
		const uint8_t filter = line[0];
		if(filter > 4)
		{
			_error = _path + ": unknown scanline filter";
			_image = Image();
			return false;
		}
		std::vector<uint8_t> current(line + 1, line + 1 + stride);
		unfilter(&current[0], &previous[0], stride, channels, filter);
		for(unsigned x = 0; x < width; ++x)
		{
			uint8_t* px = &_image.rgba[((size_t)y * width + x) * 4];
			switch(colourType)
			{
			case 0: px[0] = px[1] = px[2] = current[x]; px[3] = 0xff; break;
			case 2: px[0] = current[x*3]; px[1] = current[x*3+1]; px[2] = current[x*3+2]; px[3] = 0xff; break;
			case 3:
				{
					const unsigned index = current[x];
					if(index * 3 + 2 >= palette.size())
					{
						_error = _path + ": palette index out of range";
						_image = Image();
						return false;
					}
					px[0] = palette[index*3]; px[1] = palette[index*3+1]; px[2] = palette[index*3+2];
					px[3] = index < paletteAlpha.size() ? paletteAlpha[index] : 0xff;
				}
				break;
			case 4: px[0] = px[1] = px[2] = current[x*2]; px[3] = current[x*2+1]; break;
			default: px[0] = current[x*4]; px[1] = current[x*4+1]; px[2] = current[x*4+2]; px[3] = current[x*4+3]; break;
			}
		}
		previous = current;
	}
	return true;
}
