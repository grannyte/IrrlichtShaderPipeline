// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DXGI_VIDEO_MEMORY_H_INCLUDED__
#define __C_DXGI_VIDEO_MEMORY_H_INCLUDED__

#include "IVideoDriver.h"
#include <dxgi1_4.h>

namespace irr
{
namespace video
{
	//! IVideoDriver::getVideoMemoryInfo() of the D3D drivers.
	inline bool getDXGIVideoMemoryInfo(IDXGIAdapter* adapter, IVideoDriver::SVideoMemoryInfo& out)
	{
		IDXGIAdapter3* adapter3 = NULL;
		if (!adapter || FAILED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&adapter3))))
			return false;
		DXGI_QUERY_VIDEO_MEMORY_INFO info = {};
		const HRESULT hr = adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
		adapter3->Release();
		if (FAILED(hr))
			return false;
		out.Budget = info.Budget;
		out.Usage = info.CurrentUsage;
		return true;
	}
} // end namespace video
} // end namespace irr

#endif
