// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The shader side of IVideoDriver::getBindlessIndex(): the file that every #include handler of the
// drivers has built in.

#ifndef __BINDLESS_SHADER_INCLUDE_H_INCLUDED__
#define __BINDLESS_SHADER_INCLUDE_H_INCLUDED__

#include <string.h>
#include "irrTypes.h"

namespace irr
{
	namespace video
	{
		static const c8* const BindlessIncludeName = "IrrBindless.hlsl";

		//! Vulkan: the set of the textures, one binding for each kind, and the one of the buffers.
		static const u32 BindlessTextureSet = 5;
		static const u32 BindlessBufferSet = 6;
		//! Direct3D 12: the register spaces of the four kinds of texture, then the one of the buffers.
		static const u32 BindlessFirstSpace = 100;
		static const u32 BindlessTextureKinds = 4;

		//! The driver defines IRR_BINDLESS for a source that names the file, if it can compile it.
		static const c8 BindlessInclude[] = R"(
#ifndef IRR_BINDLESS_INCLUDED
#define IRR_BINDLESS_INCLUDED

#ifndef IRR_BINDLESS
#error "IrrBindless.hlsl: this driver has no EVDF_BINDLESS, or the shader source itself does not name the file"
#endif

// What has an index of IVideoDriver::getBindlessIndex(), in the array of its kind.
// An index that differs between pixels, vertices or threads must be marked:
//   IrrTextures2D[NonUniformResourceIndex(i)].Sample(s, uv)
#ifdef IRR_VULKAN
[[vk::binding(0, 5)]] Texture2D IrrTextures2D[];
[[vk::binding(1, 5)]] Texture2DArray IrrTextures2DArray[];
[[vk::binding(2, 5)]] TextureCube IrrTexturesCube[];
[[vk::binding(3, 5)]] Texture3D IrrTextures3D[];
[[vk::binding(0, 6)]] ByteAddressBuffer IrrBuffers[];
#else
Texture2D IrrTextures2D[] : register(t0, space100);
Texture2DArray IrrTextures2DArray[] : register(t0, space101);
TextureCube IrrTexturesCube[] : register(t0, space102);
Texture3D IrrTextures3D[] : register(t0, space103);
ByteAddressBuffer IrrBuffers[] : register(t0, space104);
#endif

#endif
)";

		//! Whether a shader source includes the file. Only the source itself is searched.
		inline bool namesBindless(const c8* source)
		{
			return source && strstr(source, BindlessIncludeName);
		}

	} // end namespace video
} // end namespace irr

#endif
