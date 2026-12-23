// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// What the drivers have in common for IVideoDriver::addSharedTexture().
//
// The memory other devices see is a second texture beside the ordinary render target the application draws with.
// Sending and receiving copy between the two, so nothing else in the drivers has to know of sharing.

#ifndef __C_SHARED_TEXTURE_HELPERS_H_INCLUDED__
#define __C_SHARED_TEXTURE_HELPERS_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_WINDOWS_API_

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "IVideoDriver.h"
#include "os.h"

namespace irr
{
namespace video
{
	//! The NT handles given out by addSharedTexture(), null in a texture that was opened.
	struct SSharedHandles
	{
		HANDLE Memory = 0;
		HANDLE Fence = 0;

		SSharedHandles() {}
		SSharedHandles(const SSharedHandles&) = delete;
		SSharedHandles& operator=(const SSharedHandles&) = delete;
		~SSharedHandles()
		{
			if (Memory)
				CloseHandle(Memory);
			if (Fence)
				CloseHandle(Fence);
		}
	};

	inline bool isSharableFormat(ECOLOR_FORMAT format, const c8* caller)
	{
		// Direct3D 11 shares no 16 bit colors.
		if (!IImage::isDepthFormat(format) && !IImage::isCompressedFormat(format) && format != ECF_R5G6B5 && format != ECF_A1R5G5B5)
			return true;
		os::Printer::log(caller, "this format can't be shared", ELL_ERROR);
		return false;
	}

	inline void describeSharedTexture(E_DRIVER_TYPE driver, ITexture* texture, const SSharedHandles& handles,
		IVideoDriver::SSharedTexture& out)
	{
		out.Memory = handles.Memory;
		out.Fence = handles.Fence;
		out.Driver = driver;
		out.Size = texture->getSize();
		out.Format = texture->getColorFormat();
	}

	//! The value the fence of the texture gets once the next copy is done.
	inline u64 nextSharedTicket(u64& last, u64 after)
	{
		return last = core::max_(last, after) + 1;
	}

} // end namespace video
} // end namespace irr

#endif
#endif
