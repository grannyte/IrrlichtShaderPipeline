// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __I_TILE_POOL_H_INCLUDED__
#define __I_TILE_POOL_H_INCLUDED__

#include "IReferenceCounted.h"
#include "irrTypes.h"

namespace irr
{
	namespace video
	{
		//! Physical backing for tiled textures, in 64 KB tiles. IVideoDriver::createTilePool().
		/** A tiled texture (IVideoDriver::addTiledTexture()) reserves address space only; each of
		its tiles is mapped to a tile of a pool with IVideoDriver::updateTileMappings(), and remapped
		at will without recreating the texture. One pool can back any number of textures. The pool
		object is the same on D3D11 (tile pool buffer), D3D12 (heap) and Vulkan (sparse memory
		blocks). Dropped by the caller; a texture keeps the pools it still maps into. */
		class ITilePool : public virtual IReferenceCounted
		{
		public:
			//! Current capacity, in tiles.
			virtual u32 getTileCount() const = 0;

			//! Grow (or shrink) the pool. Shrinking below a tile that is still mapped fails.
			virtual bool resize(u32 tileCount) = 0;

			//! Bytes per tile: 65536 on every current API.
			virtual u64 getTileSizeInBytes() const = 0;
		};

		//! One box of tiles of one subresource of a tiled texture, in tile units.
		struct STileRegion
		{
			u32 MipLevel = 0;
			u32 ArraySlice = 0;
			//! First tile.
			u32 X = 0;
			u32 Y = 0;
			u32 Z = 0;
			//! Extent in tiles.
			u32 Width = 1;
			u32 Height = 1;
			u32 Depth = 1;

			u32 getTileCount() const { return Width * Height * Depth; }
		};

		//! What IVideoDriver::getTileShape() reports about a tiled texture.
		struct STileShape
		{
			//! Texels per tile (e.g. 128x128x1 for a 32-bit format, 256x256x1 for BC1).
			u32 TexelsWide = 0;
			u32 TexelsHigh = 0;
			u32 TexelsDeep = 0;
			//! Tiles across mip 0 of one array slice.
			u32 TilesWide = 0;
			u32 TilesHigh = 0;
			u32 TilesDeep = 0;
			//! Mips from this one down are stored packed and map as one unit: address them with a
			//! region at MipLevel == MipTailStart, X/Y/Z 0, Width == MipTailTiles. Equal to the
			//! mip count when nothing is packed.
			u32 MipTailStart = 0;
			//! Tiles the packed tail of one array slice occupies.
			u32 MipTailTiles = 0;
			//! Tiles of the whole texture, every slice and mip.
			u32 TotalTiles = 0;
		};

	} // end namespace video
} // end namespace irr

#endif
