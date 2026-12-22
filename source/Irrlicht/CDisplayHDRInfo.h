// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DISPLAY_HDR_INFO_H_INCLUDED__
#define __C_DISPLAY_HDR_INFO_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_WINDOWS_API_

#include "SDisplayColorInfo.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace irr
{
	//! Reads the HDR state of the monitor showing most of the window. Independent of the video driver.
	/** Asks the system anew on every call, since the user can switch HDR or move the window at any
	time; too slow for every frame.
	\return false when the monitor could not be queried, info is then left at its defaults. */
	bool queryDisplayColorInfo(HWND window, video::SDisplayColorInfo& info);

} // end namespace irr

#endif // _IRR_WINDOWS_API_
#endif
