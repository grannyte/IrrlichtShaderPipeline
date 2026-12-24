// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DISPLAY_HDR_INFO_H_INCLUDED__
#define __C_DISPLAY_HDR_INFO_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_WINDOWS_API_

#include "SDisplayColorInfo.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mutex>

struct IDXGIFactory1;

namespace irr
{
	//! The HDR state of the monitor showing most of a window. Independent of the video driver.
	/** Keeps the last answer and asks the system again only when it may have changed, so that it can
	be read every frame, from any thread. */
	class CDisplayHDRInfo
	{
	public:
		CDisplayHDRInfo() {}
		~CDisplayHDRInfo();
		CDisplayHDRInfo(const CDisplayHDRInfo&) = delete;
		CDisplayHDRInfo& operator=(const CDisplayHDRInfo&) = delete;

		//! \return false when the monitor could not be queried, info is then left at its defaults.
		bool get(HWND window, video::SDisplayColorInfo& info);

	private:
		//! False when the outputs last read may be out of date.
		bool isFactoryCurrent() const;
		//! Replaces Factory, as a factory keeps the output state it was created with.
		void recreateFactory();
		void refresh(HMONITOR monitor);

		std::mutex Mutex;
		HMODULE Library = NULL;
		IDXGIFactory1* Factory = NULL;
		HMONITOR Monitor = NULL;
		//! GetTickCount64() of the last refresh().
		ULONGLONG RefreshTime = 0;
		//! State of the display configuration when Output was read.
		bool AdvancedColor = false;
		//! What the DXGI output reported, the slow part of a refresh.
		video::SDisplayColorInfo Output;
		bool OutputKnown = false;
		video::SDisplayColorInfo Info;
		bool Known = false;
	};

} // end namespace irr

#endif // _IRR_WINDOWS_API_
#endif
