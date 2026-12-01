// Copyright (C) 2026 David Delisle
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_D3D_ALLOC_TRACE_H_INCLUDED__
#define __C_D3D_ALLOC_TRACE_H_INCLUDED__

#include <windows.h>
#include <d3d11.h>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace irr
{
namespace video
{

//! Profiling only: file named by IRR_D3D_ALLOC_TRACE, empty when the trace is off.
inline const char* d3dAllocTracePath()
{
	static char path[MAX_PATH] = {};
	static std::once_flag once;
	std::call_once(once, [] { size_t length = 0; getenv_s(&length, path, sizeof(path), "IRR_D3D_ALLOC_TRACE"); });
	return path;
}

//! Bytes per 4x4 block for BC formats, else 0.
inline unsigned d3dBlockBytes(DXGI_FORMAT f)
{
	if ((f >= 70 && f <= 72) || (f >= 79 && f <= 81)) return 8;
	if ((f >= 73 && f <= 78) || (f >= 82 && f <= 84) || (f >= 94 && f <= 99)) return 16;
	return 0;
}

//! Bytes per texel for uncompressed formats.
inline unsigned d3dTexelBytes(DXGI_FORMAT f)
{
	if (f >= 1 && f <= 4) return 16;
	if (f >= 5 && f <= 8) return 12;
	if (f >= 9 && f <= 22) return 8;
	if ((f >= 23 && f <= 47) || (f >= 67 && f <= 69) || (f >= 87 && f <= 93)) return 4;
	if ((f >= 48 && f <= 59) || f == 85 || f == 86 || f == 115) return 2;
	return 1;
}

//! Bytes of a texture over all mips and slices.
inline unsigned long long d3dTextureBytes(DXGI_FORMAT format, UINT width, UINT height, UINT depth, UINT slices, UINT mips, UINT samples)
{
	const unsigned block = d3dBlockBytes(format);
	unsigned long long bytes = 0;
	for (UINT m = 0; m < (mips ? mips : 1); ++m)
	{
		const UINT w = (width >> m) ? (width >> m) : 1, h = (height >> m) ? (height >> m) : 1, d = (depth >> m) ? (depth >> m) : 1;
		bytes += block ? 1ull * ((w + 3) / 4) * ((h + 3) / 4) * block * d : 1ull * w * h * d * d3dTexelBytes(format);
	}
	return bytes * slices * (samples ? samples : 1);
}

//! Profiling only: logs creations >= 4 MB, and every further 64 MB of smaller ones; a no-op when off.
inline void d3dAllocTrace(const char* site, const char* name, unsigned long long bytes, const char* shape, int format, int usage, unsigned bind, unsigned cpu)
{
	const char* path = d3dAllocTracePath();
	if (!path[0])
		return;
	static std::mutex lock;
	static unsigned long long total = 0, minor = 0, minorLogged = 0, count = 0;
	std::lock_guard<std::mutex> guard(lock);
	total += bytes;
	++count;
	const bool large = bytes >= (4ull << 20);
	if (!large)
		minor += bytes;
	if (!large && minor < minorLogged + (64ull << 20))
		return;
	FILE* file = 0;
	if (fopen_s(&file, path, "a") != 0 || !file)
		return;
	FILETIME creation, exitTime, kernel, user, now;
	GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user);
	GetSystemTimeAsFileTime(&now);
	const double ms = ((((unsigned long long)now.dwHighDateTime << 32) | now.dwLowDateTime) - (((unsigned long long)creation.dwHighDateTime << 32) | creation.dwLowDateTime)) / 10000.0;
	if (large)
		fprintf(file, "%10.1f D3D11 %s %.2f MB %s fmt=%d usage=%d bind=0x%x cpu=0x%x name=%s | all creations %llu, %.1f MB, small %.1f MB\n",
			ms, site, bytes / 1048576.0, shape, format, usage, bind, cpu, name ? name : "", count, total / 1048576.0, minor / 1048576.0);
	else
	{
		minorLogged = minor;
		fprintf(file, "%10.1f D3D11 small creations reached %.1f MB | all creations %llu, %.1f MB\n", ms, minor / 1048576.0, count, total / 1048576.0);
	}
	fclose(file);
}

//! 2D texture overload.
inline void d3dAllocTrace(const char* site, const char* name, const D3D11_TEXTURE2D_DESC& d)
{
	if (!d3dAllocTracePath()[0])
		return;
	char shape[96];
	sprintf_s(shape, "2D %ux%u x%u mips=%u ms=%u", d.Width, d.Height, d.ArraySize, d.MipLevels, d.SampleDesc.Count);
	d3dAllocTrace(site, name, d3dTextureBytes(d.Format, d.Width, d.Height, 1, d.ArraySize, d.MipLevels, d.SampleDesc.Count), shape, d.Format, d.Usage, d.BindFlags, d.CPUAccessFlags);
}

//! 3D texture overload.
inline void d3dAllocTrace(const char* site, const char* name, const D3D11_TEXTURE3D_DESC& d)
{
	if (!d3dAllocTracePath()[0])
		return;
	char shape[96];
	sprintf_s(shape, "3D %ux%ux%u mips=%u", d.Width, d.Height, d.Depth, d.MipLevels);
	d3dAllocTrace(site, name, d3dTextureBytes(d.Format, d.Width, d.Height, d.Depth, 1, d.MipLevels, 1), shape, d.Format, d.Usage, d.BindFlags, d.CPUAccessFlags);
}

//! Buffer overload.
inline void d3dAllocTrace(const char* site, const char* name, const D3D11_BUFFER_DESC& d)
{
	if (!d3dAllocTracePath()[0])
		return;
	d3dAllocTrace(site, name, d.ByteWidth, "buffer", 0, d.Usage, d.BindFlags, d.CPUAccessFlags);
}

} // end namespace video
} // end namespace irr

#endif
