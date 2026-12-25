// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CDxcLibrary.h"
#if defined(_IRR_COMPILE_WITH_VULKAN_DXC_) || defined(_IRR_COMPILE_WITH_D3D12_DXC_)

#include <mutex>
#include <stdio.h>
#include "os.h"
#include "IFileSystem.h"
#include "IReadFile.h"
#include "BindlessShaderInclude.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			//! dxcompiler.dll is resolved at run time rather than linked, so a build with this macro
			//! on still starts on a machine without DXC -- the shader compile fails, nothing else.
			HMODULE DxcLibrary = 0;
			DxcCreateInstanceProc DxcCreateInstanceFn = 0;
			//! Shader materials are registered from several threads at once.
			std::mutex DxcLibraryMutex;

			//! The copy the build puts beside this module first: a test host's executable sits elsewhere.
			HMODULE loadDxcBesideModule()
			{
				HMODULE self = 0;
				if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
					reinterpret_cast<LPCWSTR>(&loadDxcBesideModule), &self))
					return 0;
				wchar_t path[MAX_PATH];
				const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
				if (length == 0 || length >= MAX_PATH)
					return 0;
				std::wstring directory(path, length);
				const size_t slash = directory.find_last_of(L"\\/");
				if (slash == std::wstring::npos)
					return 0;
				directory.resize(slash + 1);
				// Altered search path: its dxil.dll is resolved from the same directory.
				return LoadLibraryExW((directory + L"dxcompiler.dll").c_str(), 0, LOAD_WITH_ALTERED_SEARCH_PATH);
			}

			core::stringc narrow(const wchar_t* text)
			{
				const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, 0, 0, 0, 0);
				if (needed <= 1)
					return core::stringc();

				std::string result((size_t)(needed - 1), '\0');
				WideCharToMultiByte(CP_UTF8, 0, text, -1, &result[0], needed, 0, 0);
				return core::stringc(result.c_str());
			}
		}

		DxcCreateInstanceProc loadDxcLibrary(core::stringc& outError)
		{
			std::lock_guard<std::mutex> lock(DxcLibraryMutex);
			if (DxcCreateInstanceFn)
				return DxcCreateInstanceFn;

			DxcLibrary = loadDxcBesideModule();
			if (!DxcLibrary)
				DxcLibrary = LoadLibraryA("dxcompiler.dll");

			if (!DxcLibrary)
			{
				outError = "dxcompiler.dll could not be loaded; HLSL shaders cannot be compiled.";
				return 0;
			}

			DxcCreateInstanceFn = (DxcCreateInstanceProc)GetProcAddress(DxcLibrary, "DxcCreateInstance");

			if (!DxcCreateInstanceFn)
			{
				FreeLibrary(DxcLibrary);
				DxcLibrary = 0;
				outError = "dxcompiler.dll exports no DxcCreateInstance; it is not a DXC library.";
				return 0;
			}

			return DxcCreateInstanceFn;
		}

		std::wstring widen(const c8* text)
		{
			const int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, 0, 0);

			if (needed <= 1)
				return std::wstring();

			std::wstring result((size_t)(needed - 1), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, text, -1, &result[0], needed);
			return result;
		}

		namespace
		{
			core::stringc getFileName(const core::stringc& path)
			{
				const s32 slash = path.findLast('/');
				return slash >= 0 ? path.subString(slash + 1, (s32)path.size() - slash - 1) : path;
			}

			bool readFile(io::IFileSystem* fileSystem, const core::stringc& path, std::vector<c8>& out)
			{
				out.clear();
				if (fileSystem)
				{
					if (!fileSystem->existFile(io::path(path.c_str())))
						return false;
					io::IReadFile* file = fileSystem->createAndOpenFile(io::path(path.c_str()));
					if (!file)
						return false;
					const long size = file->getSize();
					if (size > 0)
					{
						out.resize((size_t)size);
						if (file->read(out.data(), (u32)size) != (s32)size)
							out.clear();
					}
					file->drop();
					return size >= 0;
				}

				FILE* file = fopen(path.c_str(), "rb");
				if (!file)
					return false;
				fseek(file, 0, SEEK_END);
				const long size = ftell(file);
				fseek(file, 0, SEEK_SET);
				if (size > 0)
				{
					out.resize((size_t)size);
					if (fread(out.data(), 1, (size_t)size, file) != (size_t)size)
						out.clear();
				}
				fclose(file);
				return true;
			}
		}

		CShaderIncludes::Reader getDxcIncludeReader(io::IFileSystem* fileSystem, const c8* baseDirectory)
		{
			core::stringc directory = baseDirectory ? baseDirectory : "";
			if (directory.size() && directory.lastChar() != '/' && directory.lastChar() != '\\')
				directory += '/';
			return [fileSystem, directory](const std::string& wanted, std::vector<c8>& out)
			{
				const core::stringc name = wanted.c_str(), baseName = getFileName(name);
				if (baseName == BindlessIncludeName)
				{
					out.assign(BindlessInclude, BindlessInclude + sizeof(BindlessInclude) - 1);
					return true;
				}

				// CD3D11's include handler looks in media/shaders/ only, so the full name is tried there too.
				core::stringc candidates[5];
				candidates[0] = directory.size() ? directory + baseName : core::stringc("media/shaders/") + name;
				candidates[1] = name;
				candidates[2] = core::stringc("media/shaders/") + name;
				candidates[3] = core::stringc("media/shaders/") + baseName;
				candidates[4] = directory + name;
				for (const core::stringc& candidate : candidates)
					if (candidate.size() && readFile(fileSystem, candidate, out))
						return true;
				return false;
			};
		}

		HRESULT STDMETHODCALLTYPE CIrrDxcIncludeHandler::LoadSource(LPCWSTR pFilename, IDxcBlob** ppIncludeSource)
		{
			if (!ppIncludeSource)
				return E_POINTER;
			*ppIncludeSource = 0;

			// DXC hands over "./name" for a quoted include and may have joined it with its own
			// notion of the current directory; only the name the shader wrote matters here.
			core::stringc name = narrow(pFilename);
			name.replace('\\', '/');
			while (name.size() > 2 && name[0] == '.' && name[1] == '/')
				name = name.subString(2, (s32)name.size() - 2);

			std::vector<c8> bytes;
			if (!Includes.open(name.c_str(), bytes))
			{
				os::Printer::log("HLSL compiler: could not open included shader file", name.c_str(), ELL_ERROR);
				return E_FAIL;
			}
			std::string text(bytes.begin(), bytes.end());
			if (Rewriter && getFileName(name) != BindlessIncludeName)
				Rewriter(text);
			IDxcBlobEncoding* blob = 0;
			if (FAILED(Utils->CreateBlob(text.data(), (UINT32)text.size(), DXC_CP_UTF8, &blob)) || !blob)
				return E_OUTOFMEMORY;
			*ppIncludeSource = blob;
			return S_OK;
		}
	} // end namespace video
} // end namespace irr

#endif
