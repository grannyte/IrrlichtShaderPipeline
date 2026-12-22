// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// What the three tiled-resource implementations (CD3D11Driver, CD3D12Driver, CVulkanDriver)
// share: the bookkeeping that keeps a tile pool alive while a texture maps into it, refuses to
// shrink a pool under a mapped tile, and validates regions against a texture's tile shape. The
// API calls themselves (UpdateTileMappings / vkQueueBindSparse / CopyTiles...) stay in the drivers.

#ifndef __C_TILED_RESOURCE_HELPERS_H_INCLUDED__
#define __C_TILED_RESOURCE_HELPERS_H_INCLUDED__

#include "ITilePool.h"
#include "ITexture.h"
#include "os.h"
#include <map>
#include <vector>
#include <utility>

namespace irr
{
	namespace video
	{
		//! Bytes per tile, the same on D3D11, D3D12 and (standard sparse block) Vulkan.
		enum { TILED_RESOURCE_TILE_BYTES = 65536 };

		//! Selects the tiled-texture constructor of CD3D11Texture / CD3D12Texture / CVulkanTexture.
		struct STiledTextureTag {};

		//! The part of a tile pool the three drivers have in common: a mapped-tile count per pool
		//! tile, so resize() can refuse to shrink under a live mapping and a driver can tell which
		//! chunks of backing memory are still referenced.
		class CTilePoolBase : public ITilePool
		{
		public:
			virtual u32 getTileCount() const _IRR_OVERRIDE_ { return TileCount; }
			virtual u64 getTileSizeInBytes() const _IRR_OVERRIDE_ { return TILED_RESOURCE_TILE_BYTES; }

			//! True when no tile at or past `tileCount` is mapped by any texture.
			bool canShrinkTo(u32 tileCount) const
			{
				for (size_t i = tileCount; i < MappedCount.size(); ++i)
					if (MappedCount[i])
						return false;
				return true;
			}

			//! Bumped/dropped by STiledTextureRecord::account(); the size follows TileCount.
			std::vector<u32> MappedCount;

		protected:
			u32 TileCount = 0;
		};

		//! What a tiled texture carries about itself (its driver texture owns the record): its shape,
		//! and which pool tile each of its tiles is mapped to, so a remap releases the previous
		//! mapping's count and a pool stays referenced (grab()) while anything maps into it.
		struct STiledTextureRecord
		{
			STileShape Shape;
			core::dimension2d<u32> Size;
			u32 MipLevels = 1;
			u32 ArraySlices = 1;
			//! Vulkan only: where the packed mip tail lives in the opaque address space of the image,
			//! and the memory types the image accepts (a pool's type has to be among them).
			u64 MipTailOffset = 0;
			u64 MipTailStride = 0;
			bool SingleMipTail = false;
			u32 MemoryTypeBits = 0;

			//! Tile key (see tileKey()) -> the pool tile it is mapped to.
			std::map<u64, std::pair<CTilePoolBase*, u32> > Mapped;
			//! Mapped tiles per pool, one grab() per pool while non-zero.
			std::map<CTilePoolBase*, u32> PoolRefs;

			static u64 tileKey(u32 subresource, u32 x, u32 y, u32 z)
			{
				return ((u64)subresource << 42) | ((u64)z << 28) | ((u64)y << 14) | (u64)x;
			}

			//! Tiles across one axis of mip `mip`, from the mip 0 texel size and the tile's texel size.
			static u32 tilesAcross(u32 texels, u32 mip, u32 tileTexels)
			{
				const u32 mipTexels = core::max_(1u, texels >> mip);
				return tileTexels ? (mipTexels + tileTexels - 1) / tileTexels : 0;
			}

			u32 tilesWide(u32 mip) const { return tilesAcross(Size.Width, mip, Shape.TexelsWide); }
			u32 tilesHigh(u32 mip) const { return tilesAcross(Size.Height, mip, Shape.TexelsHigh); }

			bool isMipTail(u32 mip) const { return mip >= Shape.MipTailStart; }

			//! Records that the tile `key` now maps to `poolTile` of `pool` (or nothing when pool is 0),
			//! keeping both pools' mapped counts and the record's pool references straight.
			void account(u64 key, CTilePoolBase* pool, u32 poolTile)
			{
				std::map<u64, std::pair<CTilePoolBase*, u32> >::iterator it = Mapped.find(key);
				if (it != Mapped.end())
				{
					CTilePoolBase* old = it->second.first;
					if (it->second.second < old->MappedCount.size() && old->MappedCount[it->second.second])
						--old->MappedCount[it->second.second];
					std::map<CTilePoolBase*, u32>::iterator ref = PoolRefs.find(old);
					if (ref != PoolRefs.end() && --ref->second == 0)
					{
						PoolRefs.erase(ref);
						old->drop();
					}
					Mapped.erase(it);
				}
				if (pool)
				{
					if (poolTile < pool->MappedCount.size())
						++pool->MappedCount[poolTile];
					if (PoolRefs[pool]++ == 0)
						pool->grab();
					Mapped[key] = std::make_pair(pool, poolTile);
				}
			}

			//! Forgets every mapping (the texture is going away): pool counts and references released.
			void release()
			{
				for (std::map<u64, std::pair<CTilePoolBase*, u32> >::iterator it = Mapped.begin(); it != Mapped.end(); ++it)
				{
					CTilePoolBase* pool = it->second.first;
					if (it->second.second < pool->MappedCount.size() && pool->MappedCount[it->second.second])
						--pool->MappedCount[it->second.second];
				}
				Mapped.clear();
				for (std::map<CTilePoolBase*, u32>::iterator it = PoolRefs.begin(); it != PoolRefs.end(); ++it)
					it->first->drop();
				PoolRefs.clear();
			}

			//! Bounds-checks the regions (and the pool tile runs they map to, when pool is set). A
			//! mip-tail region is linear: X..X+Width within the tail, Y = Z = 0, Height = Depth = 1.
			bool validate(const STileRegion* regions, u32 regionCount, const CTilePoolBase* pool,
				const u32* poolTileIndices, const char* who) const
			{
				if (!regions || regionCount == 0 || (pool && !poolTileIndices))
				{
					os::Printer::log(who, "no regions", ELL_ERROR);
					return false;
				}
				for (u32 i = 0; i < regionCount; ++i)
				{
					const STileRegion& r = regions[i];
					bool ok = r.MipLevel < MipLevels && r.ArraySlice < ArraySlices && r.getTileCount() > 0;
					if (ok && isMipTail(r.MipLevel))
						ok = r.MipLevel == Shape.MipTailStart && r.Y == 0 && r.Z == 0 && r.Height == 1 && r.Depth == 1 &&
							(u64)r.X + r.Width <= Shape.MipTailTiles;
					else if (ok)
						ok = (u64)r.X + r.Width <= tilesWide(r.MipLevel) && (u64)r.Y + r.Height <= tilesHigh(r.MipLevel) &&
							r.Z == 0 && r.Depth == 1;
					if (!ok)
					{
						os::Printer::log(who, "tile region outside the texture", ELL_ERROR);
						return false;
					}
					if (pool && (u64)poolTileIndices[i] + r.getTileCount() > pool->getTileCount())
					{
						os::Printer::log(who, "pool tile run outside the pool", ELL_ERROR);
						return false;
					}
				}
				return true;
			}
		};

	} // end namespace video
} // end namespace irr

#endif
