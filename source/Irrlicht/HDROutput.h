// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __HDR_OUTPUT_H_INCLUDED__
#define __HDR_OUTPUT_H_INCLUDED__

#include "irrTypes.h"
#include "irrMath.h"
#include "SIrrCreationParameters.h"

#include <cmath>
#include <cstring>

namespace irr
{
namespace video
{
	//! CPU side of the HDR swapchain encodings, shared by the drivers' createScreenShot().
	namespace hdr
	{
		//! Luminance of 1.0 in scRGB.
		const f32 SCRGB_WHITE_NITS = 80.f;

		inline f32 halfToFloat(u16 half)
		{
			const u32 exponent = (half >> 10) & 0x1f;
			const u32 mantissa = half & 0x3ff;
			f32 value;
			if (exponent == 0)
				value = std::ldexp((f32)mantissa, -24);
			else if (exponent == 31)
				value = mantissa ? 0.f : 65504.f; // NaN has no colour, infinity is just very bright
			else
				value = std::ldexp((f32)(mantissa | 0x400), (s32)exponent - 25);
			return (half & 0x8000) ? -value : value;
		}

		//! SMPTE ST 2084 (PQ) signal in [0,1] to nits.
		inline f32 pqToNits(f32 signal)
		{
			const f32 m1 = 2610.f / 16384.f;
			const f32 m2 = 2523.f / 4096.f * 128.f;
			const f32 c1 = 3424.f / 4096.f;
			const f32 c2 = 2413.f / 4096.f * 32.f;
			const f32 c3 = 2392.f / 4096.f * 32.f;
			const f32 p = std::pow(core::clamp(signal, 0.f, 1.f), 1.f / m2);
			return 10000.f * std::pow(core::max_(p - c1, 0.f) / (c2 - c3 * p), 1.f / m1);
		}

		//! Linear [0,1] to an sRGB encoded byte, clamping what is outside.
		inline u8 linearToSRGB8(f32 value)
		{
			value = core::clamp(value, 0.f, 1.f);
			const f32 encoded = value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.f / 2.4f) - 0.055f;
			return (u8)(encoded * 255.f + 0.5f);
		}

		//! One row of a scRGB (16-bit float RGBA) or HDR10 (R10G10B10A2) back buffer to ECF_A8R8G8B8.
		/** An SDR rendition: whiteNits becomes 255 and brighter values clip.
		\param space ESCS_SCRGB_LINEAR or ESCS_HDR10_ST2084, the encoding of src. */
		inline void convertRowToA8R8G8B8(const void* src, E_SWAPCHAIN_COLOR_SPACE space, u32 width, f32 whiteNits, u8* dst)
		{
			const u8* in = static_cast<const u8*>(src);
			if (whiteNits <= 0.f)
				whiteNits = SCRGB_WHITE_NITS;

			for (u32 x = 0; x < width; ++x, dst += 4)
			{
				f32 r, g, b;
				if (space == ESCS_SCRGB_LINEAR)
				{
					u16 texel[4];
					memcpy(texel, in + x * sizeof(texel), sizeof(texel));
					const f32 scale = SCRGB_WHITE_NITS / whiteNits;
					r = halfToFloat(texel[0]) * scale;
					g = halfToFloat(texel[1]) * scale;
					b = halfToFloat(texel[2]) * scale;
					dst[3] = (u8)(core::clamp(halfToFloat(texel[3]), 0.f, 1.f) * 255.f + 0.5f);
				}
				else
				{
					u32 texel;
					memcpy(&texel, in + x * sizeof(texel), sizeof(texel));
					const f32 r2020 = pqToNits((texel & 0x3ff) / 1023.f) / whiteNits;
					const f32 g2020 = pqToNits(((texel >> 10) & 0x3ff) / 1023.f) / whiteNits;
					const f32 b2020 = pqToNits(((texel >> 20) & 0x3ff) / 1023.f) / whiteNits;
					// Rec.2020 to Rec.709 primaries (ITU-R BT.2087).
					r = 1.660491f * r2020 - 0.587641f * g2020 - 0.072850f * b2020;
					g = -0.124550f * r2020 + 1.132900f * g2020 - 0.008349f * b2020;
					b = -0.018151f * r2020 - 0.100579f * g2020 + 1.118730f * b2020;
					dst[3] = (u8)((texel >> 30) * 85);
				}
				// ECF_A8R8G8B8 is B,G,R,A in memory.
				dst[0] = linearToSRGB8(b);
				dst[1] = linearToSRGB8(g);
				dst[2] = linearToSRGB8(r);
			}
		}
	} // end namespace hdr
} // end namespace video
} // end namespace irr

#endif
