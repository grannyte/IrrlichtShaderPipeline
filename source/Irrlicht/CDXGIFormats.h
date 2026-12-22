// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_DXGI_FORMATS_H_INCLUDED__
#define __C_DXGI_FORMATS_H_INCLUDED__

#include "SColor.h"
#include "IVertexDescriptor.h"
#include <dxgiformat.h>

//! What the engine's formats are in DXGI, for the Direct3D 11 and 12 drivers.

namespace irr
{
	namespace video
	{
		//! The DXGI format of a color format, DXGI_FORMAT_UNKNOWN if there is none.
		/** ECF_A8R8G8B8 and ECF_A8R8G8B8_SRGB come back in the channel order of render targets,
		see getSampledDXGIFormat(). Depth formats come back as the typed format of the depth view. */
		inline DXGI_FORMAT getDXGIFormat(ECOLOR_FORMAT format)
		{
			switch (format)
			{
			case ECF_A8R8G8B8:         return DXGI_FORMAT_R8G8B8A8_UNORM;
			case ECF_A8R8G8B8_SRGB:    return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
			// No 24 bit DXGI format: promoted, alpha 0xFF on upload.
			case ECF_R8G8B8:           return DXGI_FORMAT_R8G8B8A8_UNORM;
			case ECF_A1R5G5B5:         return DXGI_FORMAT_B5G5R5A1_UNORM;
			case ECF_R5G6B5:           return DXGI_FORMAT_B5G6R5_UNORM;
			case ECF_A8R8G8B8S:        return DXGI_FORMAT_R8G8B8A8_SNORM;
			case ECF_R8:               return DXGI_FORMAT_R8_UNORM;
			case ECF_R8S:              return DXGI_FORMAT_R8_SNORM;
			case ECF_R8G8:             return DXGI_FORMAT_R8G8_UNORM;
			case ECF_R16:              return DXGI_FORMAT_R16_UNORM;
			case ECF_R16G16:           return DXGI_FORMAT_R16G16_UNORM;
			case ECF_R16G16B16A16:     return DXGI_FORMAT_R16G16B16A16_UNORM;
			case ECF_R16G16B16A16S:    return DXGI_FORMAT_R16G16B16A16_SNORM;
			case ECF_R10G10B10A2:      return DXGI_FORMAT_R10G10B10A2_UNORM;
			case ECF_R11G11B10F:       return DXGI_FORMAT_R11G11B10_FLOAT;
			case ECF_R9G9B9E5:         return DXGI_FORMAT_R9G9B9E5_SHAREDEXP;
			case ECF_R16F:             return DXGI_FORMAT_R16_FLOAT;
			case ECF_G16R16F:          return DXGI_FORMAT_R16G16_FLOAT;
			case ECF_A16B16G16R16F:    return DXGI_FORMAT_R16G16B16A16_FLOAT;
			case ECF_R32F:             return DXGI_FORMAT_R32_FLOAT;
			case ECF_G32R32F:          return DXGI_FORMAT_R32G32_FLOAT;
			case ECF_B32G32R32F:       return DXGI_FORMAT_R32G32B32_FLOAT;
			case ECF_A32B32G32R32F:    return DXGI_FORMAT_R32G32B32A32_FLOAT;
			case ECF_R8_UINT:           return DXGI_FORMAT_R8_UINT;
			case ECF_R8G8_UINT:         return DXGI_FORMAT_R8G8_UINT;
			case ECF_R8G8B8A8_UINT:     return DXGI_FORMAT_R8G8B8A8_UINT;
			case ECF_R16_UINT:          return DXGI_FORMAT_R16_UINT;
			case ECF_R16G16_UINT:       return DXGI_FORMAT_R16G16_UINT;
			case ECF_R16G16B16A16_UINT: return DXGI_FORMAT_R16G16B16A16_UINT;
			case ECF_R32_UINT:          return DXGI_FORMAT_R32_UINT;
			case ECF_R32G32_UINT:       return DXGI_FORMAT_R32G32_UINT;
			case ECF_R32G32B32A32_UINT: return DXGI_FORMAT_R32G32B32A32_UINT;
			case ECF_R8_SINT:           return DXGI_FORMAT_R8_SINT;
			case ECF_R8G8_SINT:         return DXGI_FORMAT_R8G8_SINT;
			case ECF_R8G8B8A8_SINT:     return DXGI_FORMAT_R8G8B8A8_SINT;
			case ECF_R16_SINT:          return DXGI_FORMAT_R16_SINT;
			case ECF_R16G16_SINT:       return DXGI_FORMAT_R16G16_SINT;
			case ECF_R16G16B16A16_SINT: return DXGI_FORMAT_R16G16B16A16_SINT;
			case ECF_R32_SINT:          return DXGI_FORMAT_R32_SINT;
			case ECF_R32G32_SINT:       return DXGI_FORMAT_R32G32_SINT;
			case ECF_R32G32B32A32_SINT: return DXGI_FORMAT_R32G32B32A32_SINT;
			// Block-compressed. DXT2/DXT4 (premultiplied alpha) share BC2/BC3 with DXT3/DXT5.
			case ECF_DXT1:             return DXGI_FORMAT_BC1_UNORM;
			case ECF_DXT1_SRGB:        return DXGI_FORMAT_BC1_UNORM_SRGB;
			case ECF_DXT2:
			case ECF_DXT3:             return DXGI_FORMAT_BC2_UNORM;
			case ECF_DXT3_SRGB:        return DXGI_FORMAT_BC2_UNORM_SRGB;
			case ECF_DXT4:
			case ECF_DXT5:             return DXGI_FORMAT_BC3_UNORM;
			case ECF_DXT5_SRGB:        return DXGI_FORMAT_BC3_UNORM_SRGB;
			case ECF_BC4_U:            return DXGI_FORMAT_BC4_UNORM;
			case ECF_BC4_S:            return DXGI_FORMAT_BC4_SNORM;
			case ECF_BC5_U:            return DXGI_FORMAT_BC5_UNORM;
			case ECF_BC5_S:            return DXGI_FORMAT_BC5_SNORM;
			case ECF_BC6_U:            return DXGI_FORMAT_BC6H_UF16;
			case ECF_BC6_S:            return DXGI_FORMAT_BC6H_SF16;
			case ECF_BC7_U:            return DXGI_FORMAT_BC7_UNORM;
			case ECF_BC7_S:            return DXGI_FORMAT_BC7_UNORM_SRGB;
			case ECF_D16:              return DXGI_FORMAT_D16_UNORM;
			case ECF_D32:              return DXGI_FORMAT_D32_FLOAT;
			case ECF_D24S8:            return DXGI_FORMAT_D24_UNORM_S8_UINT;
			case ECF_DF32S8:           return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
			default:                   return DXGI_FORMAT_UNKNOWN;
			}
		}

		//! The format of a texture that is only sampled, for one that getDXGIFormat() returned.
		/** ECF_A8R8G8B8 is 0xAARRGGBB, B,G,R,A in memory, so such a texture is B8G8R8A8 and no shader has to
		swizzle it. Render targets stay R8G8B8A8, like the back buffer. */
		inline DXGI_FORMAT getSampledDXGIFormat(DXGI_FORMAT format)
		{
			switch (format)
			{
			case DXGI_FORMAT_R8G8B8A8_UNORM:      return DXGI_FORMAT_B8G8R8A8_UNORM;
			case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
			default:                              return format;
			}
		}

		//! What a shader reads the depth of a depth format as.
		inline DXGI_FORMAT getDepthViewDXGIFormat(ECOLOR_FORMAT format)
		{
			switch (format)
			{
			case ECF_D16:    return DXGI_FORMAT_R16_UNORM;
			case ECF_D32:    return DXGI_FORMAT_R32_FLOAT;
			case ECF_D24S8:  return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			case ECF_DF32S8: return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
			default:         return DXGI_FORMAT_UNKNOWN;
			}
		}

		//! The color format of a DXGI format, typeless and view formats included, or ECF_UNKNOWN.
		inline ECOLOR_FORMAT getColorFormatOfDXGI(DXGI_FORMAT format)
		{
			switch (format)
			{
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_B8G8R8X8_UNORM:          return ECF_A8R8G8B8;
			case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:     return ECF_A8R8G8B8_SRGB;
			case DXGI_FORMAT_BC1_TYPELESS:            return ECF_DXT1;
			case DXGI_FORMAT_BC2_TYPELESS:            return ECF_DXT3;
			case DXGI_FORMAT_BC3_TYPELESS:            return ECF_DXT5;
			case DXGI_FORMAT_BC4_TYPELESS:            return ECF_BC4_U;
			case DXGI_FORMAT_BC5_TYPELESS:            return ECF_BC5_U;
			case DXGI_FORMAT_BC6H_TYPELESS:           return ECF_BC6_U;
			case DXGI_FORMAT_BC7_TYPELESS:            return ECF_BC7_U;
			case DXGI_FORMAT_R16_TYPELESS:            return ECF_D16;
			case DXGI_FORMAT_R32_TYPELESS:            return ECF_D32;
			case DXGI_FORMAT_R24G8_TYPELESS:
			case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
			case DXGI_FORMAT_X24_TYPELESS_G8_UINT:    return ECF_D24S8;
			case DXGI_FORMAT_R32G8X24_TYPELESS:
			case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
			case DXGI_FORMAT_X32_TYPELESS_G8X24_UINT: return ECF_DF32S8;
			// Two color formats share each of these.
			case DXGI_FORMAT_R8G8B8A8_UNORM:          return ECF_A8R8G8B8;
			case DXGI_FORMAT_BC2_UNORM:               return ECF_DXT3;
			case DXGI_FORMAT_BC3_UNORM:               return ECF_DXT5;
			case DXGI_FORMAT_UNKNOWN:                 return ECF_UNKNOWN;
			default:
				for (u32 i = 0; i < ECF_UNKNOWN; ++i)
					if (getDXGIFormat(static_cast<ECOLOR_FORMAT>(i)) == format)
						return static_cast<ECOLOR_FORMAT>(i);
				return ECF_UNKNOWN;
			}
		}

		//! What the input assembler reads a vertex attribute as. DXGI_FORMAT_UNKNOWN where there is no such format.
		inline DXGI_FORMAT getVertexDXGIFormat(E_VERTEX_ATTRIBUTE_TYPE type, u32 elementCount)
		{
			// One row per type, one column per element count.
			static const DXGI_FORMAT formats[][4] =
			{
				{ DXGI_FORMAT_R8_SNORM, DXGI_FORMAT_R8G8_SNORM, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R8G8B8A8_SNORM },
				{ DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R8G8B8A8_UNORM },
				{ DXGI_FORMAT_R16_SINT, DXGI_FORMAT_R16G16_SINT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16G16B16A16_SINT },
				{ DXGI_FORMAT_R16_UINT, DXGI_FORMAT_R16G16_UINT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16G16B16A16_UINT },
				{ DXGI_FORMAT_R32_SINT, DXGI_FORMAT_R32G32_SINT, DXGI_FORMAT_R32G32B32_SINT, DXGI_FORMAT_R32G32B32A32_SINT },
				{ DXGI_FORMAT_R32_UINT, DXGI_FORMAT_R32G32_UINT, DXGI_FORMAT_R32G32B32_UINT, DXGI_FORMAT_R32G32B32A32_UINT },
				{ DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT },
				{ DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT }, // EVAT_DOUBLE
				{ DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16G16B16A16_FLOAT },
				{ DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN },
				{ DXGI_FORMAT_R16_SNORM, DXGI_FORMAT_R16G16_SNORM, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16G16B16A16_SNORM },
				{ DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16G16B16A16_UNORM },
				{ DXGI_FORMAT_R8_SINT, DXGI_FORMAT_R8G8_SINT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R8G8B8A8_SINT },
				{ DXGI_FORMAT_R8_UINT, DXGI_FORMAT_R8G8_UINT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R8G8B8A8_UINT },
			};
			static_assert(sizeof(formats) / sizeof(formats[0]) == EVAT_UBYTE_INT + 1, "one row per type");
			return (type <= EVAT_UBYTE_INT && elementCount - 1 < 4) ? formats[type][elementCount - 1] : DXGI_FORMAT_UNKNOWN;
		}

	} // end namespace video
} // end namespace irr

#endif // __C_DXGI_FORMATS_H_INCLUDED__
