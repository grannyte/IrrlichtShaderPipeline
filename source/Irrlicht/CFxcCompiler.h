// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// D3DCompile() as both Direct3D drivers call it.

#ifndef __C_FXC_COMPILER_H_INCLUDED__
#define __C_FXC_COMPILER_H_INCLUDED__

#include "IrrCompileConfig.h"
#if defined(_IRR_COMPILE_WITH_DIRECT3D_11_) || defined(_IRR_COMPILE_WITH_DIRECT3D_12_)

#include <windows.h>
#include <d3dcommon.h>
#include "irrTypes.h"

namespace irr
{
	namespace io
	{
		class IFileSystem;
	}

	namespace video
	{
		class CShaderCache;

		//! Compiles one entry point, or takes it from the cache.
		/** \param fileSystem Where an #include "x" is read, as media/shaders/x. Without one there is IrrBindless.hlsl only.
		\param sourceName For diagnostics.
		\param macros Ends with an empty one, 0 for none.
		\param outCode To be released. Every call gives one of its own: the drivers tell shaders apart by its address.
		\param outErrors What the compiler had to say, 0 for nothing. Nothing is said of a shader from the cache. */
		HRESULT compileWithFxc(CShaderCache& cache, io::IFileSystem* fileSystem, const c8* source, const c8* sourceName,
			const D3D_SHADER_MACRO* macros, const c8* entryPoint, const c8* profile, UINT flags,
			ID3DBlob** outCode, ID3DBlob** outErrors);

	} // end namespace video
} // end namespace irr

#endif
#endif
