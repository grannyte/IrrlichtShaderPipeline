// Writes the .dds files the parity check loads, so they can be regenerated (and read) rather than
// trusted as opaque binaries. Every file is a solid colour, the block encoders below only know how
// to write a block whose 16 texels are all the same, which is all a "did it sample the right
// colour" check needs.
//
//   makeDds.exe [outputDir]
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <string>
#include <vector>

typedef uint8_t u8;
typedef uint32_t u32;

namespace
{
	enum
	{
		DDSD_CAPS = 0x1, DDSD_HEIGHT = 0x2, DDSD_WIDTH = 0x4, DDSD_PITCH = 0x8, DDSD_PIXELFORMAT = 0x1000,
		DDSD_MIPMAPCOUNT = 0x20000, DDSD_LINEARSIZE = 0x80000, DDSD_DEPTH = 0x800000,
		DDPF_ALPHAPIXELS = 0x1, DDPF_FOURCC = 0x4, DDPF_RGB = 0x40, DDPF_LUMINANCE = 0x20000,
		DDSCAPS_COMPLEX = 0x8, DDSCAPS_TEXTURE = 0x1000, DDSCAPS_MIPMAP = 0x400000,
		DDSCAPS2_CUBEMAP = 0x200, DDSCAPS2_ALL_FACES = 0xFC00, DDSCAPS2_VOLUME = 0x200000,
		DXGI_BC1_UNORM_SRGB = 72, DXGI_BC5_UNORM = 83,
		DX10_TEXTURE2D = 3, DX10_TEXTURE3D = 4
	};

	u32 fourCC(const char* s) { return (u32)(u8)s[0] | ((u32)(u8)s[1] << 8) | ((u32)(u8)s[2] << 16) | ((u32)(u8)s[3] << 24); }

#pragma pack(push, 1)
	struct PixelFormat { u32 Size, Flags, FourCC, BitCount, R, G, B, A; };
	struct Header
	{
		u32 Magic, Size, Flags, Height, Width, PitchOrLinearSize, Depth, MipMapCount, Reserved1[11];
		PixelFormat PF;
		u32 Caps1, Caps2, Caps3, Caps4, Reserved2;
	};
	struct HeaderDx10 { u32 DxgiFormat, Dimension, MiscFlag, ArraySize, MiscFlags2; };
#pragma pack(pop)

	Header baseHeader(u32 width, u32 height, u32 mips)
	{
		Header h;
		memset(&h, 0, sizeof(h));
		h.Magic = fourCC("DDS ");
		h.Size = 124;
		h.Flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | (mips > 1 ? DDSD_MIPMAPCOUNT : 0);
		h.Width = width;
		h.Height = height;
		h.Depth = 1;
		h.MipMapCount = mips;
		h.PF.Size = 32;
		h.Caps1 = DDSCAPS_TEXTURE | (mips > 1 ? (DDSCAPS_COMPLEX | DDSCAPS_MIPMAP) : 0);
		return h;
	}

	void put(std::vector<u8>& out, const void* data, size_t bytes)
	{
		const u8* p = (const u8*)data;
		out.insert(out.end(), p, p + bytes);
	}

	// --- block encoders for a solid 4x4 block ---
	void bc1Block(std::vector<u8>& out, u8 r, u8 g, u8 b)
	{
		const uint16_t c565 = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
		put(out, &c565, 2);
		put(out, &c565, 2);
		const u32 indices = 0; // every texel = colour 0
		put(out, &indices, 4);
	}
	void bc4Block(std::vector<u8>& out, u8 v)
	{
		const u8 block[8] = { v, v, 0, 0, 0, 0, 0, 0 }; // alpha0 = alpha1 = v, indices 0
		put(out, block, 8);
	}
	void bc2Block(std::vector<u8>& out, u8 r, u8 g, u8 b, u8 alphaNibble)
	{
		const uint16_t row = (uint16_t)(alphaNibble * 0x1111);
		for (int i = 0; i < 4; ++i)
			put(out, &row, 2);
		bc1Block(out, r, g, b);
	}
	void bc5Block(std::vector<u8>& out, u8 r, u8 g)
	{
		bc4Block(out, r);
		bc4Block(out, g);
	}

	u32 blocks(u32 w, u32 h) { return ((w + 3) / 4) * ((h + 3) / 4); }
	u32 mipExtent(u32 base, u32 level) { const u32 e = base >> level; return e ? e : 1; }

	bool save(const std::string& path, const std::vector<u8>& bytes)
	{
		FILE* f = fopen(path.c_str(), "wb");
		if (!f)
		{
			printf("cannot write %s\n", path.c_str());
			return false;
		}
		fwrite(bytes.data(), 1, bytes.size(), f);
		fclose(f);
		printf("wrote %s (%u bytes)\n", path.c_str(), (unsigned)bytes.size());
		return true;
	}
}

int main(int argc, char** argv)
{
	std::string dir = (argc > 1) ? argv[1] : "./";
	if (!dir.empty() && dir[dir.size() - 1] != '/' && dir[dir.size() - 1] != '\\')
		dir += "/";
	bool ok = true;

	// BC4 through the legacy ATI1 FourCC: 8x8, one level, red channel 192.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_LINEARSIZE;
		h.PitchOrLinearSize = blocks(8, 8) * 8;
		h.PF.Flags = DDPF_FOURCC;
		h.PF.FourCC = fourCC("ATI1");
		put(out, &h, sizeof(h));
		for (u32 i = 0; i < blocks(8, 8); ++i)
			bc4Block(out, 192);
		ok &= save(dir + "bc4_ati1.dds", out);
	}

	// BC5 through a DX10 header: 8x8 with two mip levels, R = 64, G = 192.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 2);
		h.Flags |= DDSD_LINEARSIZE;
		h.PitchOrLinearSize = blocks(8, 8) * 16;
		h.PF.Flags = DDPF_FOURCC;
		h.PF.FourCC = fourCC("DX10");
		HeaderDx10 dx10 = { DXGI_BC5_UNORM, DX10_TEXTURE2D, 0, 1, 0 };
		put(out, &h, sizeof(h));
		put(out, &dx10, sizeof(dx10));
		for (u32 level = 0; level < 2; ++level)
			for (u32 i = 0; i < blocks(mipExtent(8, level), mipExtent(8, level)); ++i)
				bc5Block(out, 64, 192);
		ok &= save(dir + "bc5_dx10.dds", out);
	}

	// BC1 sRGB through a DX10 header: mid grey 128, which samples as linear ~0.216 (55/255).
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_LINEARSIZE;
		h.PitchOrLinearSize = blocks(8, 8) * 8;
		h.PF.Flags = DDPF_FOURCC;
		h.PF.FourCC = fourCC("DX10");
		HeaderDx10 dx10 = { DXGI_BC1_UNORM_SRGB, DX10_TEXTURE2D, 0, 1, 0 };
		put(out, &h, sizeof(h));
		put(out, &dx10, sizeof(dx10));
		for (u32 i = 0; i < blocks(8, 8); ++i)
			bc1Block(out, 128, 128, 128);
		ok &= save(dir + "bc1_srgb_dx10.dds", out);
	}

	// DXT2 (premultiplied alpha BC2): opaque blue. The format has to survive as ECF_DXT2.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_LINEARSIZE;
		h.PitchOrLinearSize = blocks(8, 8) * 16;
		h.PF.Flags = DDPF_FOURCC;
		h.PF.FourCC = fourCC("DXT2");
		put(out, &h, sizeof(h));
		for (u32 i = 0; i < blocks(8, 8); ++i)
			bc2Block(out, 0, 0, 255, 0xF);
		ok &= save(dir + "dxt2_premul.dds", out);
	}

	// Legacy uncompressed A8R8G8B8: green. Arrives as plain pixels, so it is lockable.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_PITCH;
		h.PitchOrLinearSize = 8 * 4;
		h.PF.Flags = DDPF_RGB | DDPF_ALPHAPIXELS;
		h.PF.BitCount = 32;
		h.PF.R = 0xff0000; h.PF.G = 0xff00; h.PF.B = 0xff; h.PF.A = 0xff000000;
		put(out, &h, sizeof(h));
		const u32 green = 0xFF00FF00;
		for (u32 i = 0; i < 64; ++i)
			put(out, &green, 4);
		ok &= save(dir + "argb_legacy.dds", out);
	}

	// Legacy uncompressed A8B8G8R8 (red in the low byte): orange (255, 128, 0). Has to be swizzled.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_PITCH;
		h.PitchOrLinearSize = 8 * 4;
		h.PF.Flags = DDPF_RGB | DDPF_ALPHAPIXELS;
		h.PF.BitCount = 32;
		h.PF.R = 0xff; h.PF.G = 0xff00; h.PF.B = 0xff0000; h.PF.A = 0xff000000;
		put(out, &h, sizeof(h));
		const u8 texel[4] = { 255, 128, 0, 255 }; // R, G, B, A in memory
		for (u32 i = 0; i < 64; ++i)
			put(out, texel, 4);
		ok &= save(dir + "abgr_legacy.dds", out);
	}

	// Legacy 8 bit luminance: grey 200, expanded to A8R8G8B8 by the loader.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_PITCH;
		h.PitchOrLinearSize = 8;
		h.PF.Flags = DDPF_LUMINANCE;
		h.PF.BitCount = 8;
		h.PF.R = 0xff;
		put(out, &h, sizeof(h));
		for (u32 i = 0; i < 64; ++i)
			out.push_back(200);
		ok &= save(dir + "l8_legacy.dds", out);
	}

	// Legacy uncompressed A8B8G8R8 cube map, 4x4, one level, a different colour per face. The
	// loader repacks it into a canonical A8R8G8B8 raw file for the drivers.
	{
		std::vector<u8> out;
		Header h = baseHeader(4, 4, 1);
		h.Flags |= DDSD_PITCH;
		h.PitchOrLinearSize = 4 * 4;
		h.PF.Flags = DDPF_RGB | DDPF_ALPHAPIXELS;
		h.PF.BitCount = 32;
		h.PF.R = 0xff; h.PF.G = 0xff00; h.PF.B = 0xff0000; h.PF.A = 0xff000000;
		h.Caps1 |= DDSCAPS_COMPLEX;
		h.Caps2 = DDSCAPS2_CUBEMAP | DDSCAPS2_ALL_FACES;
		put(out, &h, sizeof(h));
		const u8 faces[6][4] = { {255,0,0,255}, {0,255,0,255}, {0,0,255,255}, {255,255,0,255}, {0,255,255,255}, {255,0,255,255} };
		for (u32 f = 0; f < 6; ++f)
			for (u32 i = 0; i < 16; ++i)
				put(out, faces[f], 4);
		ok &= save(dir + "cube_abgr_legacy.dds", out);
	}

	// DXT1 volume, 4x4x4, one level: red in every slice.
	{
		std::vector<u8> out;
		Header h = baseHeader(4, 4, 1);
		h.Flags |= DDSD_LINEARSIZE | DDSD_DEPTH;
		h.PitchOrLinearSize = 8;
		h.Depth = 4;
		h.PF.Flags = DDPF_FOURCC;
		h.PF.FourCC = fourCC("DXT1");
		h.Caps1 |= DDSCAPS_COMPLEX;
		h.Caps2 = DDSCAPS2_VOLUME;
		put(out, &h, sizeof(h));
		for (u32 slice = 0; slice < 4; ++slice)
			bc1Block(out, 255, 0, 0);
		ok &= save(dir + "volume_dxt1.dds", out);
	}

	// A FourCC no driver has a format for (packed YUV). getTexture() has to return 0, not crash.
	{
		std::vector<u8> out;
		Header h = baseHeader(8, 8, 1);
		h.Flags |= DDSD_PITCH;
		h.PitchOrLinearSize = 8 * 2;
		h.PF.Flags = DDPF_FOURCC;
		h.PF.FourCC = fourCC("UYVY");
		put(out, &h, sizeof(h));
		out.insert(out.end(), 8 * 8 * 2, 0x80);
		ok &= save(dir + "bad_fourcc.dds", out);
	}

	return ok ? 0 : 1;
}
