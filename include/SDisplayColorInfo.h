// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_DISPLAY_COLOR_INFO_H_INCLUDED__
#define __S_DISPLAY_COLOR_INFO_H_INCLUDED__

#include "vector2d.h"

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

	//! What a display is told about HDR content, see IVideoDriver::setHDRMetadata().
	/** The display uses it to fit brighter content into its own range. Luminances are in nits. */
	struct SHDRMetadata
	{
		//! CIE xy of the colours the content was mastered with; Rec.2020 and D65 unless set.
		core::vector2df RedPrimary = core::vector2df(0.708f, 0.292f);
		core::vector2df GreenPrimary = core::vector2df(0.170f, 0.797f);
		core::vector2df BluePrimary = core::vector2df(0.131f, 0.046f);
		core::vector2df WhitePoint = core::vector2df(0.3127f, 0.3290f);

		//! Range of the display the content was mastered on.
		f32 MinLuminance = 0.001f;
		f32 MaxLuminance = 1000.f;

		//! The brightest pixel of all frames (MaxCLL), 0 when unknown.
		f32 MaxContentLight = 0.f;

		//! The highest average of a frame (MaxFALL), 0 when unknown.
		f32 MaxFrameAverageLight = 0.f;

		//! Coordinates within 0 and 1, luminances within what the interfaces can hold.
		bool isValid() const
		{
			const core::vector2df* const points[4] = { &RedPrimary, &GreenPrimary, &BluePrimary, &WhitePoint };
			for (u32 i = 0; i < 4; ++i)
				if (!(points[i]->X >= 0.f && points[i]->X <= 1.f && points[i]->Y >= 0.f && points[i]->Y <= 1.f))
					return false;
			return MinLuminance >= 0.f && MinLuminance < MaxLuminance && MaxLuminance <= 65535.f &&
				MaxContentLight >= 0.f && MaxContentLight <= 65535.f &&
				MaxFrameAverageLight >= 0.f && MaxFrameAverageLight <= 65535.f;
		}
	};

} // end namespace video
} // end namespace irr

#endif
