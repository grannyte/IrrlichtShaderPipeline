// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CFxcCompiler.h"
#if defined(_IRR_COMPILE_WITH_DIRECT3D_11_) || defined(_IRR_COMPILE_WITH_DIRECT3D_12_)

#include <d3dcompiler.h>
#include <string.h>
#include "BindlessShaderInclude.h"
#include "CShaderCache.h"
#include "IFileSystem.h"
#include "IReadFile.h"
#include "os.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			bool readInclude(io::IFileSystem* fileSystem, const std::string& name, std::vector<c8>& out)
			{
				if (name == BindlessIncludeName)
				{
					out.assign(BindlessInclude, BindlessInclude + sizeof(BindlessInclude) - 1);
					return true;
				}
				io::IReadFile* const file = fileSystem ?
					fileSystem->createAndOpenFile(core::stringc("media//shaders//") + name.c_str()) : 0;
				if (!file)
					return false;
				out.resize(file->getSize());
				const bool whole = out.empty() || file->read(out.data(), (u32)out.size()) == (s32)out.size();
				file->drop();
				return whole;
			}

			class CFxcInclude : public ID3DInclude
			{
			public:
				explicit CFxcInclude(CShaderIncludes& includes) : Includes(includes) {}

				STDMETHOD(Close(LPCVOID data))
				{
					delete[] static_cast<const c8*>(data);
					return S_OK;
				}

				STDMETHOD(Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* outData, UINT* outSize))
				{
					std::vector<c8> content;
					if (!Includes.open(name, content))
					{
						os::Printer::log("Could not open included shader program file", name, ELL_ERROR);
						return E_FAIL;
					}
					c8* const data = new c8[content.size() + 1];
					if (!content.empty())
						memcpy(data, content.data(), content.size());
					data[content.size()] = 0;
					*outData = data;
					*outSize = (UINT)content.size();
					return S_OK;
				}

			private:
				CShaderIncludes& Includes;
			};

			//! D3DCOMPILE_DEBUG writes other bytes on every run, all of them in what this takes away.
			bool isSameWithoutDebugInfo(const std::vector<u8>& a, const std::vector<u8>& b)
			{
				ID3DBlob *strippedA = 0, *strippedB = 0;
				const bool same = SUCCEEDED(D3DStripShader(a.data(), a.size(), D3DCOMPILER_STRIP_DEBUG_INFO, &strippedA)) &&
					SUCCEEDED(D3DStripShader(b.data(), b.size(), D3DCOMPILER_STRIP_DEBUG_INFO, &strippedB)) &&
					strippedA->GetBufferSize() == strippedB->GetBufferSize() &&
					!memcmp(strippedA->GetBufferPointer(), strippedB->GetBufferPointer(), strippedA->GetBufferSize());
				if (strippedA)
					strippedA->Release();
				if (strippedB)
					strippedB->Release();
				return same;
			}
		}

		HRESULT compileWithFxc(CShaderCache& cache, io::IFileSystem* fileSystem, const c8* source, const c8* sourceName,
			const D3D_SHADER_MACRO* macros, const c8* entryPoint, const c8* profile, UINT flags,
			ID3DBlob** outCode, ID3DBlob** outErrors)
		{
			*outCode = 0;
			*outErrors = 0;

			CShaderCacheKey key("DXBC");
			key.addLibrary(D3DCOMPILER_DLL_W);
			key.addText(source);
			key.addText(sourceName);
			key.addText(entryPoint);
			key.addText(profile);
			key.addNumber(flags);
			for (const D3D_SHADER_MACRO* macro = macros; macro && macro->Name; ++macro)
			{
				key.addText(macro->Name);
				key.addText(macro->Definition);
			}

			CShaderIncludes includes([fileSystem](const std::string& name, std::vector<c8>& out) { return readInclude(fileSystem, name, out); });
			HRESULT result = S_OK;
			std::vector<u8> code;
			const bool compiled = cache.get(key, includes, entryPoint, [&](std::vector<u8>& out, bool&)
			{
				CFxcInclude include(includes);
				result = D3DCompile(source, strlen(source), sourceName, macros, &include, entryPoint, profile, flags, 0, outCode, outErrors);
				if (FAILED(result) || !*outCode)
					return false;
				const u8* const bytes = static_cast<const u8*>((*outCode)->GetBufferPointer());
				out.assign(bytes, bytes + (*outCode)->GetBufferSize());
				(*outCode)->Release();
				*outCode = 0;
				return true;
			}, code, flags & D3DCOMPILE_DEBUG ? CShaderCache::Comparer(isSameWithoutDebugInfo) : CShaderCache::Comparer());
			if (!compiled)
				return FAILED(result) ? result : E_FAIL;
			result = D3DCreateBlob(code.size(), outCode);
			if (SUCCEEDED(result))
				memcpy((*outCode)->GetBufferPointer(), code.data(), code.size());
			return result;
		}

	} // end namespace video
} // end namespace irr

#endif
