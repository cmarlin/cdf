#ifndef TGA_HEADER_H
#define TGA_HEADER_H

#include <stdio.h>
#include <string.h>
#include <vector>


#define IMAGE_TYPE_BGR (0x02)
#define IMAGE_TYPE_RLE (0x08)
#define DESCRIPTOR_RIGHT_TO_LEFT (0x10)   // pixels stored right to left
#define DESCRIPTOR_TOP_TO_BOTTOM (0x20)   // lines stored top to bottom
#define DESCRIPTOR_ALPHA8 (0x08)          // 8 bits of alpha

#pragma pack(1)   // n=1

struct TGA_HEADER
{
    unsigned char  identsize;          // size of ID field that follows 18 byte header (0 usually)
    unsigned char  colourmaptype;      // type of colour map 0=none, 1=has palette
    unsigned char  imagetype;          // type of image 0=none,1=indexed,2=rgb,3=grey,+8=rle packed

    unsigned short colourmapstart;     // first colour map entry in palette
    unsigned short colourmaplength;    // number of colours in palette
    unsigned char  colourmapbits;      // number of bits per palette entry 15,16,24,32

    unsigned short xstart;             // image x origin
    unsigned short ystart;             // image y origin
    unsigned short width;              // image width in pixels
    unsigned short height;             // image height in pixels
    unsigned char  bits;               // image bits per pixel 8,16,24,32
    unsigned char  descriptor;         // image descriptor bits (vh flip bits)
    
    // pixel data follows header
    
};

// datas in 24 bits are formated a 'BGR'



inline void TGA_ReadHeader(TGA_HEADER* _header, FILE *_fin)
{
	fread(&(_header->identsize), sizeof(_header->identsize), 1, _fin);
    fread(&_header->colourmaptype, sizeof(_header->colourmaptype), 1, _fin);
    fread(&_header->imagetype, sizeof(_header->imagetype), 1, _fin);

    fread(&_header->colourmapstart, sizeof(_header->colourmapstart), 1, _fin);
    fread(&_header->colourmaplength, sizeof(_header->colourmaplength), 1, _fin);
    fread(&_header->colourmapbits, sizeof(_header->colourmapbits), 1, _fin);

    fread(&_header->xstart, sizeof(_header->xstart), 1, _fin);
    fread(&_header->ystart, sizeof(_header->ystart), 1, _fin);
    fread(&_header->width, sizeof(_header->width), 1, _fin);
    fread(&_header->height, sizeof(_header->height), 1, _fin);
    fread(&_header->bits, sizeof(_header->bits), 1, _fin);
    fread(&_header->descriptor, sizeof(_header->descriptor), 1, _fin);

	unsigned char dummy[255];
	fread(dummy, 1, _header->identsize, _fin);
}

// Reads the pixels of an uncompressed or RLE true colour image (24 or 32 bits
// per pixel) into an RGBA8 buffer, whatever the origin declared in the header:
// on return, the first pixel of the buffer is the top left pixel of the image.
// Returns false on an unsupported or truncated file (the buffer is then zeroed).
inline bool TGA_ReadDataRGBA8(void* _data, const TGA_HEADER* _header, FILE *_fin)
{
	unsigned char* data = (unsigned char*)_data;
	const unsigned int width = _header->width;
	const unsigned int height = _header->height;
	const unsigned int pixelCount = width * height;
	memset(data, 0, pixelCount * 4);
	if(pixelCount == 0 || (_header->imagetype & 0x07) != IMAGE_TYPE_BGR
	   || (_header->bits != 24 && _header->bits != 32))
		return false;
	const unsigned int bytesPerPixel = _header->bits / 8;
	const bool rle = (_header->imagetype & IMAGE_TYPE_RLE) != 0;

	// Pixels in storage order, BGRA.
	std::vector<unsigned char> stored(pixelCount * 4, 0);
	unsigned int written = 0;
	while(written < pixelCount)
	{
		unsigned int count = 1;
		bool repeat = false;
		if(rle)
		{
			int packet = fgetc(_fin);
			if(packet == EOF)
				return false;
			count = (packet & 0x7f) + 1;
			repeat = (packet & 0x80) != 0;
		}
		if(written + count > pixelCount)
			return false;
		const unsigned int toRead = repeat ? 1 : count;
		unsigned char packet[4];
		for(unsigned int n = 0; n < toRead; ++n)
		{
			if(fread(packet, 1, bytesPerPixel, _fin) != bytesPerPixel)
				return false;
			unsigned char* dst = &stored[(written + (repeat ? 0 : n)) * 4];
			dst[0] = packet[0];   // B
			dst[1] = packet[1];   // G
			dst[2] = packet[2];   // R
			dst[3] = bytesPerPixel == 4 ? packet[3] : 0xff;
		}
		written += count;
	}

	// Storage order to image order (top left first).
	const bool topToBottom = (_header->descriptor & DESCRIPTOR_TOP_TO_BOTTOM) != 0;
	const bool rightToLeft = (_header->descriptor & DESCRIPTOR_RIGHT_TO_LEFT) != 0;
	for(unsigned int line = 0; line < height; ++line)
	{
		const unsigned int y = topToBottom ? line : height - 1 - line;
		for(unsigned int column = 0; column < width; ++column)
		{
			const unsigned int x = rightToLeft ? width - 1 - column : column;
			const unsigned char* src = &stored[(line * width + column) * 4];
			unsigned char* dst = &data[(y * width + x) * 4];
			dst[0] = src[2];
			dst[1] = src[1];
			dst[2] = src[0];
			dst[3] = src[3];
		}
	}
	return true;
}

inline void writeTGA(const TGA_HEADER* _header, FILE *fin)
{
	fwrite(&_header->identsize, sizeof(_header->identsize), 1, fin);
    fwrite(&_header->colourmaptype, sizeof(_header->colourmaptype), 1, fin);
    fwrite(&_header->imagetype, sizeof(_header->imagetype), 1, fin);

    fwrite(&_header->colourmapstart, sizeof(_header->colourmapstart), 1, fin);
    fwrite(&_header->colourmaplength, sizeof(_header->colourmaplength), 1, fin);
    fwrite(&_header->colourmapbits, sizeof(_header->colourmapbits), 1, fin);

    fwrite(&_header->xstart, sizeof(_header->xstart), 1, fin);
    fwrite(&_header->ystart, sizeof(_header->ystart), 1, fin);
    fwrite(&_header->width, sizeof(_header->width), 1, fin);
    fwrite(&_header->height, sizeof(_header->height), 1, fin);
    fwrite(&_header->bits, sizeof(_header->bits), 1, fin);
    fwrite(&_header->descriptor, sizeof(_header->descriptor), 1, fin);
}

#pragma pack()   // default

#endif //TGA_HEADER
