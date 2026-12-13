#include "Image.hpp"

#include <algorithm>
#include <cstdio>
#include <cmath>

// ---------------------------------------------------------------------------
// TGA

static unsigned le16(const uint8_t* _p)
{
	return (unsigned)_p[0] | ((unsigned)_p[1] << 8);
}

bool loadTGA(const std::string& _path, Image& _image, std::string& _error)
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

	if(data.size() < 18)
	{
		_error = "truncated header";
		return false;
	}
	const unsigned idLength = data[0];
	const unsigned colourMapType = data[1];
	const unsigned imageType = data[2] & 0x07;
	const bool rle = (data[2] & 0x08) != 0;
	const unsigned width = le16(&data[12]);
	const unsigned height = le16(&data[14]);
	const unsigned bits = data[16];
	const unsigned descriptor = data[17];
	const bool rightToLeft = (descriptor & 0x10) != 0;
	const bool topFirst = (descriptor & 0x20) != 0;

	if(colourMapType != 0 || width == 0 || height == 0)
	{
		_error = "colour mapped or empty images are not supported";
		return false;
	}
	if(imageType != 2 && imageType != 3)
	{
		_error = "only true colour and greyscale images are supported";
		return false;
	}
	const unsigned bytesPerPixel = bits / 8;
	if((bits != 8 && bits != 24 && bits != 32) || (imageType == 2 && bits == 8))
	{
		_error = "unsupported bit depth";
		return false;
	}

	// Decode the pixel stream in storage order (greyscale expanded to RGB).
	std::vector<uint8_t> pixels((size_t)width * height * 4);
	size_t offset = 18 + idLength;
	size_t written = 0;
	const size_t pixelCount = (size_t)width * height;
	while(written < pixelCount)
	{
		unsigned count = 1;
		bool repeat = false;
		if(rle)
		{
			if(offset >= data.size())
			{
				_error = "truncated pixel data";
				return false;
			}
			const uint8_t packet = data[offset++];
			count = (packet & 0x7f) + 1;
			repeat = (packet & 0x80) != 0;
		}
		const size_t toRead = repeat ? 1 : count;
		if(offset + toRead * bytesPerPixel > data.size() || written + count > pixelCount)
		{
			_error = "truncated or inconsistent pixel data";
			return false;
		}
		for(unsigned i = 0; i < count; ++i, ++written)
		{
			const uint8_t* src = &data[offset + (repeat ? 0 : i) * bytesPerPixel];
			uint8_t* dst = &pixels[written * 4];
			if(bytesPerPixel == 1)
			{
				dst[0] = dst[1] = dst[2] = src[0];
				dst[3] = 0xff;
			}
			else
			{
				dst[0] = src[2];
				dst[1] = src[1];
				dst[2] = src[0];
				dst[3] = bytesPerPixel == 4 ? src[3] : 0xff;
			}
		}
		offset += toRead * bytesPerPixel;
	}

	_image.init(width, height);
	for(unsigned row = 0; row < height; ++row)
	{
		const unsigned y = topFirst ? row : height - 1 - row;
		for(unsigned column = 0; column < width; ++column)
		{
			const unsigned x = rightToLeft ? width - 1 - column : column;
			const uint8_t* src = &pixels[((size_t)row * width + column) * 4];
			uint8_t* dst = &_image.rgba[((size_t)y * width + x) * 4];
			dst[0] = src[0];
			dst[1] = src[1];
			dst[2] = src[2];
			dst[3] = src[3];
		}
	}
	return true;
}

bool saveTGA(const std::string& _path, const Image& _image, std::string& _error)
{
	if(_image.width == 0 || _image.height == 0 || _image.rgba.size() != (size_t)_image.width * _image.height * 4)
	{
		_error = "invalid image";
		return false;
	}
	FILE* file = std::fopen(_path.c_str(), "wb");
	if(file == NULL)
	{
		_error = "cannot write " + _path;
		return false;
	}
	uint8_t header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0x28};
	header[12] = (uint8_t)(_image.width & 0xff);
	header[13] = (uint8_t)(_image.width >> 8);
	header[14] = (uint8_t)(_image.height & 0xff);
	header[15] = (uint8_t)(_image.height >> 8);
	bool ok = std::fwrite(header, 1, sizeof(header), file) == sizeof(header);
	std::vector<uint8_t> line((size_t)_image.width * 4);
	for(unsigned y = 0; ok && y < _image.height; ++y)
	{
		for(unsigned x = 0; x < _image.width; ++x)
		{
			const uint8_t* src = &_image.rgba[((size_t)y * _image.width + x) * 4];
			line[x*4 + 0] = src[2];
			line[x*4 + 1] = src[1];
			line[x*4 + 2] = src[0];
			line[x*4 + 3] = src[3];
		}
		ok = std::fwrite(&line[0], 1, line.size(), file) == line.size();
	}
	std::fclose(file);
	if(!ok)
	{
		_error = "write failed";
		return false;
	}
	return true;
}

bool loadImage(const std::string& _path, Image& _image, std::string& _error)
{
	const std::string::size_type dot = _path.find_last_of('.');
	const std::string extension = dot == std::string::npos ? std::string() : _path.substr(dot + 1);
	return extension == "png" ? loadPNG(_path, _image, _error) : loadTGA(_path, _image, _error);
}

void flipVertical(Image& _image)
{
	for(unsigned y = 0; y < _image.height / 2; ++y)
	{
		uint8_t* top = &_image.rgba[(size_t)y * _image.width * 4];
		uint8_t* bottom = &_image.rgba[(size_t)(_image.height - 1 - y) * _image.width * 4];
		for(unsigned i = 0; i < _image.width * 4; ++i)
			std::swap(top[i], bottom[i]);
	}
}

// ---------------------------------------------------------------------------
// Synthetic corpus

static const unsigned kSize = 256;

static void generateDisk(Image& _image)
{
	_image.init(kSize, kSize);
	_image.fill(20, 20, 20);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			const float dx = x + 0.5f - 128.0f, dy = y + 0.5f - 128.0f;
			if(dx * dx + dy * dy < 96.0f * 96.0f)
				_image.set(x, y, 240, 240, 240);
		}
}

static void generateFlag(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			if(x < kSize / 3) _image.set(x, y, 40, 160, 60);
			else if(x < 2 * kSize / 3) _image.set(x, y, 245, 245, 245);
			else _image.set(x, y, 200, 40, 40);
		}
}

// Cells of 8 pixels: two texels with f=4.
static void generateChecker(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
			_image.set(x, y, ((x / 8 + y / 8) & 1) ? 240 : 0, ((x / 8 + y / 8) & 1) ? 240 : 0, ((x / 8 + y / 8) & 1) ? 240 : 0);
}

// Horizontal lines of 1, 2, 3 and 4 pixels on a grey background.
static void generateLinesHorizontal(Image& _image)
{
	_image.init(kSize, kSize);
	_image.fill(128, 128, 128);
	for(unsigned x = 0; x < kSize; ++x)
	{
		const unsigned lineWidth = 1 + x / 64;
		for(unsigned k = 0; k < 4; ++k)
			for(unsigned w = 0; w < lineWidth; ++w)
				_image.set(x, k * 64 + 20 + w, 0, 0, 0);
	}
}

// Diagonal (45 degrees) lines of 1 to 4 pixels.
static void generateLinesDiagonal(Image& _image)
{
	_image.init(kSize, kSize);
	_image.fill(128, 128, 128);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			const unsigned lineWidth = 1 + x / 64;
			if(((x - y) & 15) < lineWidth)
				_image.set(x, y, 0, 0, 0);
		}
}

// Four regions meeting on a texel centre (f=4: between pixels 129 and 130).
static void generateCrossOnTexelCentre(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			if(x < 130 && y < 130) _image.set(x, y, 220, 40, 40);
			else if(x >= 130 && y < 130) _image.set(x, y, 40, 180, 40);
			else if(x < 130 && y >= 130) _image.set(x, y, 50, 80, 220);
			else _image.set(x, y, 230, 210, 40);
		}
}

// Same cross, meeting on a texel boundary (pixel 132).
static void generateCrossOnTexelBoundary(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			if(x < 132 && y < 132) _image.set(x, y, 220, 40, 40);
			else if(x >= 132 && y < 132) _image.set(x, y, 40, 180, 40);
			else if(x < 132 && y >= 132) _image.set(x, y, 50, 80, 220);
			else _image.set(x, y, 230, 210, 40);
		}
}

// Odd number of spokes: a zone encircled by five zones.
static void generateWheelFiveSpokes(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			const float dx = x + 0.5f - 128.0f, dy = y + 0.5f - 128.0f;
			const float r = std::sqrt(dx * dx + dy * dy);
			bool spoke = r < 20.0f;
			if(!spoke && r >= 20.0f && r <= 112.0f)
			{
				float angle = std::atan2(dy, dx);
				for(unsigned k = 0; k < 5 && !spoke; ++k)
				{
					const float delta = angle - k * 1.2566371f;
					const float distance = std::fabs(std::sin(delta)) * r;   // distance to the spoke axis, in pixels
					if(std::fabs(std::cos(delta)) > 0.0f && distance < 4.0f)
						spoke = true;
				}
			}
			_image.set(x, y, spoke ? 60 : 235, spoke ? 60 : 235, spoke ? 170 : 235);
		}
}

// Concentric rings, 12 pixels wide, two colours.
static void generateRings(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			const float dx = x + 0.5f - 128.0f, dy = y + 0.5f - 128.0f;
			const float r = std::sqrt(dx * dx + dy * dy);
			const bool outer = ((int)(r / 12.0f) & 1) != 0;
			_image.set(x, y, outer ? 230 : 40, outer ? 120 : 40, outer ? 30 : 160);
		}
}

// Three vertical bands of different colours with the same pseudo luminance
// (R + 2G + B) / 4 = 75: only a split on colour tells them apart.
static void generateSameLuminanceBands(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			if(x < kSize / 3) _image.set(x, y, 150, 0, 75);
			else if(x < 2 * kSize / 3) _image.set(x, y, 75, 75, 75);
			else _image.set(x, y, 0, 150, 0);
		}
}

// ---- Vector style renders (thick strokes, few colours, antialiased) ----

// Paints the pixels covered by _shape with _colour, with 4x4 supersampling:
// a pixel on the edge gets the mix of what it covers, like a vector render.
static void paint(Image& _image, bool (*_shape)(float, float), uint8_t _r, uint8_t _g, uint8_t _b)
{
	for(unsigned y = 0; y < _image.height; ++y)
		for(unsigned x = 0; x < _image.width; ++x)
		{
			unsigned hits = 0;
			for(unsigned sy = 0; sy < 4; ++sy)
				for(unsigned sx = 0; sx < 4; ++sx)
					if(_shape(x + (sx + 0.5f) / 4.0f, y + (sy + 0.5f) / 4.0f))
						++hits;
			if(hits == 0)
				continue;
			uint8_t* p = &_image.rgba[((size_t)y * _image.width + x) * 4];
			for(unsigned c = 0; c < 3; ++c)
			{
				const uint32_t ink = c == 0 ? _r : (c == 1 ? _g : _b);
				p[c] = (uint8_t)((p[c] * (16 - hits) + ink * hits) / 16);
			}
		}
}

static float squareDistanceToSegment(float _x, float _y, float _ax, float _ay, float _bx, float _by)
{
	const float dx = _bx - _ax, dy = _by - _ay;
	const float t = std::max(0.0f, std::min(1.0f, ((_x - _ax) * dx + (_y - _ay) * dy) / (dx * dx + dy * dy)));
	const float ex = _x - (_ax + t * dx), ey = _y - (_ay + t * dy);
	return ex * ex + ey * ey;
}

// A 24 pixel wide diagonal band, black on white: two colours, one edge of
// more than two texels.
static bool bandShape(float _x, float _y)
{
	return squareDistanceToSegment(_x, _y, -40.0f, -10.0f, 300.0f, 266.0f) < 12.0f * 12.0f;
}

static void generateTwoColours(Image& _image)
{
	_image.init(kSize, kSize);
	_image.fill(255, 255, 255);
	paint(_image, bandShape, 0, 0, 0);
}

// Comic face: yellow disk with a black outline of 12 pixels, two eyes and a
// red smile of 10 pixels. Strokes of three texels, five colours.
static bool faceShape(float _x, float _y)
{
	const float r = std::sqrt((_x - 128.0f) * (_x - 128.0f) + (_y - 128.0f) * (_y - 128.0f));
	return r < 104.0f;
}
static bool outlineShape(float _x, float _y)
{
	const float r = std::sqrt((_x - 128.0f) * (_x - 128.0f) + (_y - 128.0f) * (_y - 128.0f));
	return r >= 92.0f && r < 104.0f;
}
static bool eyeLeftShape(float _x, float _y)
{
	return (_x - 92.0f) * (_x - 92.0f) + (_y - 108.0f) * (_y - 108.0f) < 10.0f * 10.0f;
}
static bool eyeRightShape(float _x, float _y)
{
	return (_x - 164.0f) * (_x - 164.0f) + (_y - 108.0f) * (_y - 108.0f) < 10.0f * 10.0f;
}
static bool smileShape(float _x, float _y)
{
	const float r = std::sqrt((_x - 128.0f) * (_x - 128.0f) + (_y - 128.0f) * (_y - 128.0f));
	return r > 40.0f && r < 50.0f && _y > 128.0f;
}

static void generateThickStrokes(Image& _image)
{
	_image.init(kSize, kSize);
	_image.fill(240, 240, 230);
	paint(_image, faceShape, 250, 205, 50);
	paint(_image, outlineShape, 20, 20, 20);
	paint(_image, smileShape, 200, 30, 30);
	paint(_image, eyeLeftShape, 20, 20, 20);
	paint(_image, eyeRightShape, 20, 20, 20);
}

// ---- Out of contract: gradients (no zone has a constant colour) ----

// Horizontal grey gradient: a new colour on every column.
static void generateGradientLinear(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			const uint8_t v = (uint8_t)(x * 255 / (kSize - 1));
			_image.set(x, y, v, v, v);
		}
}

// Radial gradient, black centre to white corners, through a hue.
static void generateGradientRadial(Image& _image)
{
	_image.init(kSize, kSize);
	for(unsigned y = 0; y < kSize; ++y)
		for(unsigned x = 0; x < kSize; ++x)
		{
			const float dx = (x + 0.5f - 128.0f) / 128.0f, dy = (y + 0.5f - 128.0f) / 128.0f;
			const float t = std::min(1.0f, std::sqrt(dx * dx + dy * dy));
			_image.set(x, y, (uint8_t)(255 * t), (uint8_t)(60 * t), (uint8_t)(255 * (1.0f - t) * t * 2.0f));
		}
}

// Per pixel noise (deterministic): every pixel is its own zone.
static void generateNoise(Image& _image)
{
	_image.init(128, 128);
	uint32_t state = 0x12345678u;
	for(unsigned y = 0; y < 128; ++y)
		for(unsigned x = 0; x < 128; ++x)
		{
			state = state * 1664525u + 1013904223u;
			const uint8_t v = (uint8_t)(state >> 24);
			_image.set(x, y, v, v, v);
		}
}

std::vector<CorpusItem> syntheticCorpus()
{
	CorpusItem items[] = {
		{"disk", "white disk, radius 96, on a dark background", generateDisk},
		{"flag", "three vertical bands (green, white, red)", generateFlag},
		{"same_luma", "three bands of distinct colours, same pseudo luminance", generateSameLuminanceBands},
		{"checker8", "8 pixel checkerboard (two texel cells)", generateChecker},
		{"lines_h", "horizontal lines of 1 to 4 pixels", generateLinesHorizontal},
		{"lines_diag", "45 degree lines of 1 to 4 pixels", generateLinesDiagonal},
		{"cross_texel", "four regions meeting on a texel centre", generateCrossOnTexelCentre},
		{"cross_cell", "four regions meeting on a texel boundary", generateCrossOnTexelBoundary},
		{"wheel5", "hub with five spokes", generateWheelFiveSpokes},
		{"rings", "concentric rings, 12 pixels wide", generateRings},
		{"two_colours", "24 pixel black diagonal band on white (antialiased)", generateTwoColours},
		{"thick_strokes", "comic face: 12 pixel outline, 10 pixel smile, 5 colours (antialiased)", generateThickStrokes},
		{"gradient_linear", "horizontal grey gradient (out of contract)", generateGradientLinear},
		{"gradient_radial", "radial colour gradient (out of contract)", generateGradientRadial},
		{"noise", "per pixel grey noise (128x128)", generateNoise},
	};
	return std::vector<CorpusItem>(items, items + sizeof(items) / sizeof(items[0]));
}
