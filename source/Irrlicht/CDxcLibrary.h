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

		//! Resolves an HLSL `#include "x"` the way CD3D12ShaderInclude does, through the engine's
		//! file system (so an archive-mounted shader tree works too): the including file's own
		//! directory first, then the name as written, then media/shaders/. Without a file system
		//! the same candidates go through fopen().
		class CIrrDxcIncludeHandler : public IDxcIncludeHandler
		{
		public:
			CIrrDxcIncludeHandler(IDxcUtils* utils, io::IFileSystem* fileSystem, const c8* baseDirectory,
				const std::function<void(std::string&)>& rewriter = std::function<void(std::string&)>())
				: Utils(utils), FileSystem(fileSystem), BaseDirectory(baseDirectory ? baseDirectory : ""),
				Rewriter(rewriter), RefCount(1)
			{
				if (BaseDirectory.size() && BaseDirectory.lastChar() != '/' && BaseDirectory.lastChar() != '\\')
					BaseDirectory += '/';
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
			bool readFile(const core::stringc& path, std::vector<c8>& out);

			IDxcUtils* Utils;
			io::IFileSystem* FileSystem;
			core::stringc BaseDirectory;
			std::function<void(std::string&)> Rewriter; //!< applied to every included text, if any
			LONG RefCount;
		};

	} // end namespace video
} // end namespace irr

#endif
#endif
