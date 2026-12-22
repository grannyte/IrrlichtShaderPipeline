// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_DISPLAY_COLOR_INFO_H_INCLUDED__
#define __S_DISPLAY_COLOR_INFO_H_INCLUDED__

#include "irrTypes.h"

namespace irr
{
namespace video
{
	//! Colour capabilities of a monitor, see IVideoDriver::getDisplayColorInfo().
	/** Luminances are in nits (cd/m2), as reported by the display: they can be 0 when unknown. */
	struct SDisplayColorInfo
	{
		//! HDR is switched on in the operating system: a HDR swapchain shows its full range.
		/** When false, ESCS_SCRGB_LINEAR and ESCS_HDR10_ST2084 may still be accepted, but everything
		above SDR white is clipped by the desktop compositor. */
		bool HdrActive = false;

		//! Darkest luminance the display reaches.
		f32 MinLuminance = 0.f;

		//! Peak luminance, reached on a small part of the screen only.
		f32 MaxLuminance = 0.f;

		//! Peak luminance with the whole screen lit.
		f32 MaxFullFrameLuminance = 0.f;

		//! Luminance the operating system gives SDR white; use it for user interfaces and as paper white.
		/** 80 when the display is in SDR mode, which is 1.0 in ESCS_SCRGB_LINEAR. */
		f32 SdrWhiteLuminance = 80.f;

		//! The display and its connection can do HDR, whether or not it is switched on.
		bool HdrSupported = false;
	};

} // end namespace video
} // end namespace irr

#endif
