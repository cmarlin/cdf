#ifndef CDF_TESTS_IMAGE_H
#define CDF_TESTS_IMAGE_H

#include <stdint.h>
#include <string>
#include <vector>

// RGBA8 image, row 0 is the top row. Shared by the measurement bench.
struct Image
{
	unsigned width;
	unsigned height;
	std::vector<uint8_t> rgba;

	Image() : width(0), height(0) {}

	void init(unsigned _width, unsigned _height)
	{
		width = _width;
		height = _height;
		rgba.assign((size_t)_width * _height * 4, 0);
	}

	void fill(uint8_t _r, uint8_t _g, uint8_t _b)
	{
		for(size_t i = 0; i < rgba.size(); i += 4)
		{
			rgba[i] = _r;
			rgba[i+1] = _g;
			rgba[i+2] = _b;
			rgba[i+3] = 0xff;
		}
	}

	void set(unsigned _x, unsigned _y, uint8_t _r, uint8_t _g, uint8_t _b)
	{
		uint8_t* p = &rgba[((size_t)_y * width + _x) * 4];
		p[0] = _r;
		p[1] = _g;
		p[2] = _b;
		p[3] = 0xff;
	}

	void get(unsigned _x, unsigned _y, uint8_t& _r, uint8_t& _g, uint8_t& _b) const
	{
		const uint8_t* p = &rgba[((size_t)_y * width + _x) * 4];
		_r = p[0];
		_g = p[1];
		_b = p[2];
	}

	bool inside(int _x, int _y) const
	{
		return _x >= 0 && _y >= 0 && _x < (int)width && _y < (int)height;
	}
};

// True colour TGA (24 or 32 bits, uncompressed or RLE), any origin. The alpha
// of 24 bit and greyscale files is 255. Returns false and fills _error when the file is unsupported.
bool loadTGA(const std::string& _path, Image& _image, std::string& _error);

// PNG (8 bits per channel, no interlacing; see PNG.cpp).
bool loadPNG(const std::string& _path, Image& _image, std::string& _error);

// Dispatches on the extension: .png, anything else is read as a TGA.
bool loadImage(const std::string& _path, Image& _image, std::string& _error);

// Uncompressed 32 bit TGA, origin top-left, 8 bits of alpha declared.
bool saveTGA(const std::string& _path, const Image& _image, std::string& _error);

void flipVertical(Image& _image);

struct CorpusItem
{
	const char* name;
	const char* description;
	void (*generate)(Image& _image);
};

// Synthetic corpus of ROADMAP 0.1: simple shapes and trap cases.
std::vector<CorpusItem> syntheticCorpus();

#endif
