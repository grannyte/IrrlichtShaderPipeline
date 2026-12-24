// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// What updateTextureRegion(), copyTextureRegion() and beginTextureReadback() have in common on
// D3D11, D3D12 and Vulkan: the checks of a region and the layout of its texels in memory.

#ifndef __C_TEXTURE_REGION_HELPERS_H_INCLUDED__
#define __C_TEXTURE_REGION_HELPERS_H_INCLUDED__

#include "ITexture.h"
#include "os.h"
#include <atomic>
#include <memory>
#include <string.h>

namespace irr
{
	namespace video
	{
		//! Set once a deferred context's recording has been submitted, to a fence value of the driver.
		//! 0 before that, and for good when the recording is thrown away.
		typedef std::shared_ptr<std::atomic<u64>> SRecordingToken;

		//! Texels of a region in memory, in rows of blocks for a block-compressed format.
		struct STextureRegionLayout
		{
			u32 RowBytes = 0;
			u32 Rows = 0;
			u32 Slices = 0;

			u64 getTotalBytes() const { return static_cast<u64>(RowBytes) * Rows * Slices; }

			void copy(void* dst, size_t dstRowPitch, size_t dstSlicePitch,
				const void* src, size_t srcRowPitch, size_t srcSlicePitch) const
			{
				for (u32 z = 0; z < Slices; ++z)
					for (u32 y = 0; y < Rows; ++y)
						memcpy(static_cast<u8*>(dst) + z * dstSlicePitch + y * dstRowPitch,
							static_cast<const u8*>(src) + z * srcSlicePitch + y * srcRowPitch, RowBytes);
			}
		};

		//! The GPU resource behind a texture, filled in by its driver.
		struct STextureShape
		{
			u32 Width = 0, Height = 0, Depth = 1;	//!< of level 0; Depth 1 unless a volume
			u32 MipLevels = 1;
			u32 Slices = 1;		//!< of an array or cube map
			u32 Samples = 1;
			u32 BlockSize = 1;	//!< texels per block side, 4 for a block-compressed format
			u32 BlockBytes = 0;	//!< bytes per block, or per texel; 0: no layout in memory
			u32 NativeFormat = 0;
			bool IsDepth = false;
			bool IsVolume = false;

			//! Fills in the 0 sizes of `region`. False (logged) when this texture has no such region.
			bool resolve(STextureRegion& region, const c8* caller) const
			{
				if (IsDepth || Samples > 1 || !BlockBytes)
				{
					os::Printer::log(caller, IsDepth ? "a depth texture has no regions, lock() reads it as a whole" :
						Samples > 1 ? "a multisampled texture has no regions" : "the format has no layout in memory", ELL_ERROR);
					return false;
				}
				if (region.MipLevel >= MipLevels || region.ArraySlice >= Slices)
				{
					os::Printer::log(caller, "no such mip level or slice", ELL_ERROR);
					return false;
				}
				const u32 width = core::max_(Width >> region.MipLevel, 1u), height = core::max_(Height >> region.MipLevel, 1u);
				if (!resolveSide(region.X, region.Width, width) || !resolveSide(region.Y, region.Height, height) ||
					!resolveSide(region.Z, region.Depth, core::max_(Depth >> region.MipLevel, 1u)))
				{
					os::Printer::log(caller, "the region is not inside the mip level", ELL_ERROR);
					return false;
				}
				if (region.X % BlockSize || region.Y % BlockSize ||
					(region.Width % BlockSize && region.X + region.Width != width) ||
					(region.Height % BlockSize && region.Y + region.Height != height))
				{
					os::Printer::log(caller, "the region cuts through blocks of 4x4 texels", ELL_ERROR);
					return false;
				}
				return true;
			}

			STextureRegionLayout getLayout(const STextureRegion& region) const
			{
				STextureRegionLayout layout;
				layout.RowBytes = alignToBlocks(region.Width) / BlockSize * BlockBytes;
				layout.Rows = alignToBlocks(region.Height) / BlockSize;
				layout.Slices = region.Depth;
				return layout;
			}

			//! The boxes and footprints of D3D cover whole blocks, also where the level ends inside one.
			u32 alignToBlocks(u32 texels) const { return (texels + BlockSize - 1) / BlockSize * BlockSize; }

		private:
			static bool resolveSide(u32 start, u32& size, u32 whole)
			{
				if (start >= whole)
					return false;
				if (!size)
					size = whole - start;
				return size <= whole - start;
			}
		};

		//! Regions of a copy, both filled in: the size is that of `srcRegion`.
		inline bool resolveTextureCopy(const STextureShape& dst, STextureRegion& dstRegion,
			const STextureShape& src, STextureRegion& srcRegion, const c8* caller)
		{
			if (dst.NativeFormat != src.NativeFormat)
			{
				os::Printer::log(caller, "the formats of the textures differ", ELL_ERROR);
				return false;
			}
			if (!src.resolve(srcRegion, caller))
				return false;
			dstRegion.Width = srcRegion.Width;
			dstRegion.Height = srcRegion.Height;
			dstRegion.Depth = srcRegion.Depth;
			return dst.resolve(dstRegion, caller);
		}
	}
}

#endif
