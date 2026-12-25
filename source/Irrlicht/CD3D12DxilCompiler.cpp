// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CD3D12DxilCompiler.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3dcompiler.h>
#include <string.h>
#include <string>
#include <vector>
#include "CDxcLibrary.h"
#include "BindlessShaderInclude.h"

namespace irr
{
	namespace video
	{
		using Microsoft::WRL::ComPtr;

#ifdef _IRR_COMPILE_WITH_D3D12_DXC_
		namespace
		{
			//! A container without a digest was never validated, and the runtime refuses it.
			bool isSigned(ID3DBlob* code)
			{
				static const u8 none[16] = {};
				return code->GetBufferSize() > 20 && memcmp(static_cast<const u8*>(code->GetBufferPointer()) + 4, none, 16) != 0;
			}

			bool isDxil(ID3DBlob* code)
			{
				// "DXBC", digest, version, size, part count, then the offset of every part.
				const u8* const bytes = static_cast<const u8*>(code->GetBufferPointer());
				const size_t size = code->GetBufferSize();
				u32 parts = 0;
				if (size < 32 || memcmp(bytes, "DXBC", 4))
					return false;
				memcpy(&parts, bytes + 28, 4);
				for (u32 i = 0; i < parts && 32 + 4 * (size_t)i + 4 <= size; ++i)
				{
					u32 offset = 0;
					memcpy(&offset, bytes + 32 + 4 * (size_t)i, 4);
					if ((size_t)offset + 4 <= size && !memcmp(bytes + offset, "DXIL", 4))
						return true;
				}
				return false;
			}
		}
#endif

		SD3D12DxilSupport CD3D12DxilCompiler::probe(ID3D12Device* device, core::stringc& outReason)
		{
			SD3D12DxilSupport support;
#ifdef _IRR_COMPILE_WITH_D3D12_DXC_
			// A runtime older than the model asked about answers E_INVALIDARG instead of its own maximum.
			D3D12_FEATURE_DATA_SHADER_MODEL model = {};
			HRESULT hr = E_INVALIDARG;
			for (u32 asked = 0x6f; asked >= 0x60 && hr == E_INVALIDARG; --asked)
			{
				model.HighestShaderModel = static_cast<D3D_SHADER_MODEL>(asked);
				hr = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model));
			}
			D3D12_FEATURE_DATA_D3D12_OPTIONS1 options1 = {};
			if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options1, sizeof(options1))))
				options1 = {};
			if (FAILED(hr) || model.HighestShaderModel < 0x60 || !options1.WaveOps)
			{
				outReason = "the device has no shader model 6 with wave intrinsics";
				return support;
			}
			D3D12_FEATURE_DATA_D3D12_OPTIONS4 options4 = {};
			if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS4, &options4, sizeof(options4))))
				support.Native16Bit = options4.Native16BitShaderOpsSupported && model.HighestShaderModel >= 0x62;
			support.Int64 = options1.Int64ShaderOps != 0;
			support.Model = model.HighestShaderModel - 0x60 + 1;

			// An older dxcompiler.dll may not know the newest models, or not sign what is a preview to it.
			ComPtr<ID3DBlob> code;
			for (; support.Model; --support.Model)
			{
				if (!compile(support, "[numthreads(1, 1, 1)] void main() {}", "main", EST_COMPUTE_SHADER, 0, 0, 0, code, outReason))
					continue;
				if (isSigned(code.Get()))
					break;
				outReason = "dxcompiler.dll cannot sign its shaders, is dxil.dll missing beside it?";
			}
			support.Native16Bit = support.Native16Bit && support.Model > 2;
			support.Int64 = support.Int64 && support.isEnabled();
#else
			(void)device;
			outReason = "built without _IRR_COMPILE_WITH_D3D12_DXC_";
#endif
			return support;
		}

		bool CD3D12DxilCompiler::compile(const SD3D12DxilSupport& support, const c8* source, const c8* entryPoint,
			E_SHADER_TYPE stage, UINT fxcFlags, CShaderCache* cache, io::IFileSystem* fileSystem, ComPtr<ID3DBlob>& outCode,
			core::stringc& outError, bool bindless)
		{
			outCode.Reset();
#ifdef _IRR_COMPILE_WITH_D3D12_DXC_
			const wchar_t* prefix = 0;
			switch (stage)
			{
			case EST_VERTEX_SHADER: prefix = L"vs_6_"; break;
			case EST_PIXEL_SHADER: prefix = L"ps_6_"; break;
			case EST_GEOMETRY_SHADER: prefix = L"gs_6_"; break;
			case EST_HULL_SHADER: prefix = L"hs_6_"; break;
			case EST_DOMAIN_SHADER: prefix = L"ds_6_"; break;
			case EST_COMPUTE_SHADER: prefix = L"cs_6_"; break;
			case EST_MESH_SHADER: prefix = L"ms_6_"; break;
			case EST_AMPLIFICATION_SHADER: prefix = L"as_6_"; break;
			case EST_RAY_TRACING_SHADER: prefix = L"lib_6_"; break;
			default: break;
			}
			if (!support.isEnabled() || !prefix)
			{
				outError = "no shader model 6 profile for this stage";
				return false;
			}
			const DxcCreateInstanceProc create = loadDxcLibrary(outError);
			if (!create)
				return false;


			const std::wstring profile = prefix + std::to_wstring(support.Model - 1);
			const std::wstring entry = widen(entryPoint);
			// -HV 2018: FXC's language rules (non-short-circuit vector logic) rather than HLSL 2021's.
			std::vector<const wchar_t*> arguments = { L"-T", profile.c_str(), L"-HV", L"2018" };
			if (stage != EST_RAY_TRACING_SHADER)
				arguments.insert(arguments.end(), { L"-E", entry.c_str() });
			else
			{
				// Of itself DXC gives no register to what a library declares without one.
				arguments.insert(arguments.end(), { L"-auto-binding-space", L"0" });
				// 6.7 asks for [raypayload] on every payload, which the models before it do not know.
				if (support.Model > 7)
					arguments.push_back(L"-disable-payload-qualifiers");
			}
			if (fxcFlags & D3DCOMPILE_SKIP_OPTIMIZATION)
				arguments.push_back(L"-Od");
			else
				arguments.push_back(L"-O3");
			if (fxcFlags & D3DCOMPILE_DEBUG)
			{
				arguments.push_back(L"-Zi");
				arguments.push_back(L"-Qembed_debug");
			}
			if (fxcFlags & D3DCOMPILE_AVOID_FLOW_CONTROL)
			{
				// Refused without the second one; every table slot is a valid or typed-null descriptor.
				arguments.push_back(L"-Gfa");
				arguments.push_back(L"-all_resources_bound");
			}
			if (bindless)
				arguments.push_back(L"-DIRR_BINDLESS=1");
			if (fxcFlags & D3DCOMPILE_PREFER_FLOW_CONTROL)
				arguments.push_back(L"-Gfp");
			if (fxcFlags & D3DCOMPILE_IEEE_STRICTNESS)
				arguments.push_back(L"-Gis");
			// The switch also makes `half` 16 bits wide and so moves constants: only for a source that
			// names one of the types it exists for (float16_t, int16_t, uint16_t).
			if (support.Native16Bit && (strstr(source, "float16_t") || strstr(source, "int16_t")))
				arguments.push_back(L"-enable-16bit-types");

			CShaderIncludes includes(getDxcIncludeReader(fileSystem, 0));
			const CShaderCache::Compiler run = [&](std::vector<u8>& code, bool& store)
			{
				ComPtr<IDxcCompiler3> compiler;
				ComPtr<IDxcUtils> utils;
				if (FAILED(create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))) || FAILED(create(CLSID_DxcUtils, IID_PPV_ARGS(&utils))))
				{
					outError = "DxcCreateInstance() failed";
					return false;
				}
				CIrrDxcIncludeHandler includeHandler(utils.Get(), includes);
				DxcBuffer text = {};
				text.Ptr = source;
				text.Size = strlen(source);
				text.Encoding = DXC_CP_UTF8;
				ComPtr<IDxcResult> result;
				if (FAILED(compiler->Compile(&text, arguments.data(), static_cast<UINT32>(arguments.size()), &includeHandler,
					IID_PPV_ARGS(&result))) || !result)
				{
					outError = "IDxcCompiler3::Compile() failed before it could report diagnostics";
					return false;
				}
				HRESULT status = E_FAIL;
				result->GetStatus(&status);
				ComPtr<IDxcBlob> object;
				if (FAILED(status) || FAILED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), 0)) || !object ||
					!object->GetBufferSize())
				{
					ComPtr<IDxcBlobUtf8> errors;
					if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), 0)) && errors && errors->GetStringLength())
						outError = errors->GetStringPointer();
					else
						outError = "DXC rejected the shader but produced no error text";
					return false;
				}
				// IDxcBlob and ID3DBlob are one interface under two names.
				if (FAILED(object.As(&outCode)))
				{
					outError = "the compiled shader is no ID3DBlob";
					return false;
				}
				const u8* const bytes = static_cast<const u8*>(object->GetBufferPointer());
				code.assign(bytes, bytes + object->GetBufferSize());
				store = isSigned(outCode.Get());
				return true;
			};

			std::vector<u8> code;
			bool store = true;
			if (!cache)
				return run(code, store);
			CShaderCacheKey key("DXIL");
			key.addLibrary(L"dxcompiler.dll");
			// Signs the code. Newer versions of the compiler do that themselves.
			key.addLibrary(L"dxil.dll", false);
			key.addText(source);
			for (const wchar_t* argument : arguments)
				key.addText(argument);
			if (!cache->get(key, includes, entryPoint, run, code))
				return false;
			if (!outCode)
			{
				if (FAILED(D3DCreateBlob(code.size(), &outCode)))
				{
					outError = "no memory for the shader";
					return false;
				}
				memcpy(outCode->GetBufferPointer(), code.data(), code.size());
			}
			return true;
#else
			(void)support; (void)source; (void)entryPoint; (void)stage; (void)fxcFlags; (void)cache; (void)fileSystem; (void)bindless;
			outError = "built without _IRR_COMPILE_WITH_D3D12_DXC_";
			return false;
#endif
		}

		HRESULT CD3D12DxilCompiler::reflect(ID3DBlob* code, REFIID interfaceId, void** outReflector)
		{
#ifdef _IRR_COMPILE_WITH_D3D12_DXC_
			if (isDxil(code))
			{
				core::stringc error;
				const DxcCreateInstanceProc create = loadDxcLibrary(error);
				ComPtr<IDxcUtils> utils;
				if (!create || FAILED(create(CLSID_DxcUtils, IID_PPV_ARGS(&utils))))
					return E_FAIL;
				DxcBuffer buffer = {};
				buffer.Ptr = code->GetBufferPointer();
				buffer.Size = code->GetBufferSize();
				buffer.Encoding = DXC_CP_ACP;
				return utils->CreateReflection(&buffer, interfaceId, outReflector);
			}
#endif
			return D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), interfaceId, outReflector);
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
