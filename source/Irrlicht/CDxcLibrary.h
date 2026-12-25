// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// dxcompiler.dll, shared by the drivers that compile HLSL with it: SPIR-V for Vulkan, DXIL for D3D12.
// Only for files that have dxc/inc on their include path.

#ifndef __C_DXC_LIBRARY_H_INCLUDED__
#define __C_DXC_LIBRARY_H_INCLUDED__

#include "IrrCompileConfig.h"
#if defined(_IRR_COMPILE_WITH_VULKAN_DXC_) || defined(_IRR_COMPILE_WITH_D3D12_DXC_)

#include <windows.h>
#include <dxcapi.h>
#include <functional>
#include <string>
#include <vector>
#include "irrString.h"
#include "CShaderCache.h"

namespace irr
{
	namespace io
	{
		class IFileSystem;
	}

	namespace video
	{
		//! The entry point of dxcompiler.dll, 0 with a message when it cannot be loaded.
		/** The library is loaded on the first call and stays loaded: several devices may be using it. */
		DxcCreateInstanceProc loadDxcLibrary(core::stringc& outError);

		//! DXC takes wide strings only.
		std::wstring widen(const c8* text);

		//! Reads the file an HLSL `#include "x"` names, for CShaderIncludes.
		/** Through the engine's file system (so an archive-mounted shader tree works too): the including
		file's own directory first, then the name as written, then media/shaders/. Without a file system
		the same candidates go through fopen(). IrrBindless.hlsl is built in.
		\param baseDirectory Directory of the source, 0 for one in memory. */
		CShaderIncludes::Reader getDxcIncludeReader(io::IFileSystem* fileSystem, const c8* baseDirectory);

		//! Gives DXC the files of a CShaderIncludes.
		class CIrrDxcIncludeHandler : public IDxcIncludeHandler
		{
		public:
			CIrrDxcIncludeHandler(IDxcUtils* utils, CShaderIncludes& includes,
				const std::function<void(std::string&)>& rewriter = std::function<void(std::string&)>())
				: Utils(utils), Includes(includes), Rewriter(rewriter), RefCount(1)
			{
			}

			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
			{
				if (!ppvObject)
					return E_POINTER;
				if (riid == __uuidof(IUnknown) || riid == __uuidof(IDxcIncludeHandler))
				{
					*ppvObject = static_cast<IDxcIncludeHandler*>(this);
					AddRef();
					return S_OK;
				}
				*ppvObject = 0;
				return E_NOINTERFACE;
			}

			ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&RefCount); }

			ULONG STDMETHODCALLTYPE Release() override
			{
				// Stack-allocated by the caller, which holds the initial reference: never deleted here.
				return (ULONG)InterlockedDecrement(&RefCount);
			}

			HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR pFilename, IDxcBlob** ppIncludeSource) override;

		private:
			IDxcUtils* Utils;
			CShaderIncludes& Includes;
			std::function<void(std::string&)> Rewriter; //!< applied to every included text, if any
			LONG RefCount;
		};

	} // end namespace video
} // end namespace irr

#endif
#endif
