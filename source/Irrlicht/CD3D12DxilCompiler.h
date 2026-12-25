// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// HLSL to DXIL, shader model 6, through dxcompiler.dll: what SIrrlichtCreationParameters::
// PreferShaderModel6 turns on for user shaders. FXC stops at shader model 5.1.

#ifndef __C_D3D12_DXIL_COMPILER_H_INCLUDED__
#define __C_D3D12_DXIL_COMPILER_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3d12.h>
#include <d3dcommon.h>
#include <wrl/client.h>
#include "irrString.h"
#include "EShaderTypes.h"

namespace irr
{
	namespace io
	{
		class IFileSystem;
	}

	namespace video
	{
		class CShaderCache;

		//! What the device takes, see CD3D12DxilCompiler::probe().
		struct SD3D12DxilSupport
		{
			u32 Model = 0;			//!< minor version of the shader model 6 to compile for, +1; 0: FXC only
			bool Native16Bit = false;	//!< float16_t and friends
			bool Int64 = false;		//!< int64_t and uint64_t
			bool isEnabled() const { return Model != 0; }
		};

		class CD3D12DxilCompiler
		{
		public:
			//! What this device and the dxcompiler.dll at hand can do together.
			/** \param outReason Why the result is not enabled. */
			static SD3D12DxilSupport probe(ID3D12Device* device, core::stringc& outReason);

			//! Compiles one stage.
			/** \param fxcFlags The D3DCOMPILE_ flags FXC would get: optimisation, debug
			information, flow control and IEEE strictness are passed on.
			\param entryPoint Not for EST_RAY_TRACING_SHADER, whose functions tell their stage.
			\param cache 0 to compile in any case.
			\param bindless Defines IRR_BINDLESS for IrrBindless.hlsl.
			\param outError Diagnostics of the compiler when it returns false. */
			static bool compile(const SD3D12DxilSupport& support, const c8* source, const c8* entryPoint,
				E_SHADER_TYPE stage, UINT fxcFlags, CShaderCache* cache, io::IFileSystem* fileSystem,
				Microsoft::WRL::ComPtr<ID3DBlob>& outCode, core::stringc& outError, bool bindless = false);

			//! D3DReflect() for either kind of bytecode: d3dcompiler_47.dll does not read DXIL.
			static HRESULT reflect(ID3DBlob* code, REFIID interfaceId, void** outReflector);
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
