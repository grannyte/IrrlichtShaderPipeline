// Copyright (C) 2012 Patryk Nadrowski
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Enabling the optional front ends -- both are off by default and EGSL_PCMP needs neither:
//
// _IRR_COMPILE_WITH_VULKAN_GLSLANG_ (GLSL)
//   Install glslang (Khronos, https://github.com/KhronosGroup/glslang), add its include directory
//   to the project and link glslang, MachineIndependent, GenericCodeGen, OSDependent, SPIRV,
//   SPIRV-Tools, SPIRV-Tools-opt and glslang-default-resource-limits.
//
// _IRR_COMPILE_WITH_VULKAN_DXC_ (HLSL)
//   The vendored DXC at $(SolutionDir)dxc: dxcapi.h from dxc/inc, and dxcompiler.dll + dxil.dll copied
//   beside Irrlicht.dll by the build. No .lib is needed: dxcompiler.dll is opened at run time. The
//   copy in the Windows SDK has no SPIR-V back end and fails on -spirv.

#include "CVulkanShaderCompiler.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <string.h>
#include <stdio.h>
#include <string>
#include "os.h"
#include "IFileSystem.h"
#include "IReadFile.h"

#ifdef _IRR_COMPILE_WITH_VULKAN_GLSLANG_
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#endif

#ifdef _IRR_COMPILE_WITH_VULKAN_DXC_
#include <windows.h>
#include <dxcapi.h>
#include <mutex>
#include <string>
#include "CVulkanHlslLegacy.h"
#endif

namespace irr
{
	namespace video
	{
		namespace
		{
			//! Bytes in source, measuring a null-terminated one when the caller passed 0.
			u32 effectiveLength(const c8* source, u32 sourceLength)
			{
				if (sourceLength > 0)
					return sourceLength;

				return source ? (u32)strlen(source) : 0;
			}

			//! EGSL_PCMP: the blob is already a module, so the only work is to check it looks like
			//! one and copy it word for word. Deliberately dependency-free -- this is the path that
			//! has to keep working with both optional macros off.
			bool copyPrecompiledSpirv(const c8* source, u32 length,
				std::vector<u32>& outSpirv, core::stringc& outError)
			{
				if (length < SpirvHeaderSize)
				{
					outError = "Pre-compiled shader is shorter than a SPIR-V header (20 bytes).";
					return false;
				}

				// SPIR-V is a word stream, so a byte count that is not a multiple of 4 cannot be one.
				if ((length & 3) != 0)
				{
					outError = "Pre-compiled shader length is not a multiple of 4, so it is not SPIR-V.";
					return false;
				}

				u32 magic = 0;
				memcpy(&magic, source, sizeof(magic));

				if (magic != SpirvMagicWord)
				{
					// 0x03022307 is the same word byte-swapped: a module built for the other
					// endianness, which is worth naming separately because it looks like garbage.
					outError = (magic == 0x03022307u)
						? "Pre-compiled shader is a byte-swapped SPIR-V module, built for the opposite endianness."
						: "Pre-compiled shader does not start with the SPIR-V magic word 0x07230203.";
					return false;
				}

				outSpirv.resize(length / 4);
				memcpy(&outSpirv[0], source, length);
				return true;
			}

#if defined(_IRR_COMPILE_WITH_VULKAN_GLSLANG_) || defined(_IRR_COMPILE_WITH_VULKAN_DXC_)
			//! Both front ends default an empty entry point to "main", as the engine's own callers do.
			const c8* effectiveEntryPoint(const c8* entryPoint)
			{
				return (entryPoint && entryPoint[0]) ? entryPoint : "main";
			}
#endif

#ifdef _IRR_COMPILE_WITH_VULKAN_GLSLANG_
			//! glslang keeps per-process pools that must be set up once and torn down once, so the
			//! first compile initialises and CVulkanShaderCompiler::shutdown() finalises.
			bool GlslangInitialised = false;

			//! E_SHADER_TYPE -> EShLanguage. EST_STREAM_OUTPUT_SHADER has no counterpart: Vulkan
			//! expresses stream-out through transform feedback, not through a stage of its own.
			bool glslangStage(E_SHADER_TYPE stage, EShLanguage& outLanguage)
			{
				switch (stage)
				{
				case EST_VERTEX_SHADER: outLanguage = EShLangVertex; return true;
				case EST_GEOMETRY_SHADER: outLanguage = EShLangGeometry; return true;
				case EST_PIXEL_SHADER: outLanguage = EShLangFragment; return true;
				case EST_HULL_SHADER: outLanguage = EShLangTessControl; return true;
				case EST_DOMAIN_SHADER: outLanguage = EShLangTessEvaluation; return true;
				case EST_COMPUTE_SHADER: outLanguage = EShLangCompute; return true;
				default: return false;
				}
			}

			bool compileGlslWithGlslang(const c8* source, u32 length, const c8* entryPoint,
				E_SHADER_TYPE stage, std::vector<u32>& outSpirv, core::stringc& outError)
			{
				EShLanguage language = EShLangVertex;

				if (!glslangStage(stage, language))
				{
					outError = "No Vulkan shader stage corresponds to this E_SHADER_TYPE.";
					return false;
				}

				if (!GlslangInitialised)
				{
					if (!glslang::InitializeProcess())
					{
						outError = "glslang::InitializeProcess() failed.";
						return false;
					}

					GlslangInitialised = true;
				}

				glslang::TShader shader(language);
				const char* const sourceStrings[1] = { source };
				const int sourceLengths[1] = { (int)length };
				shader.setStringsWithLengths(sourceStrings, sourceLengths, 1);
				shader.setEntryPoint(entryPoint);
				shader.setSourceEntryPoint(entryPoint);

				// Vulkan 1.0 / SPIR-V 1.0 as the target: the floor every Vulkan implementation
				// accepts, and nothing the engine's own shaders declare needs more than that.
				shader.setEnvInput(glslang::EShSourceGlsl, language, glslang::EShClientVulkan, 100);
				shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
				shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);

				const EShMessages messages = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);

				// 450 is only the fallback version, used when the source omits its own #version.
				if (!shader.parse(glslang::GetDefaultResources(), 450, false, messages))
				{
					outError = shader.getInfoLog();
					outError += shader.getInfoDebugLog();
					return false;
				}

				glslang::TProgram program;
				program.addShader(&shader);

				if (!program.link(messages))
				{
					outError = program.getInfoLog();
					outError += program.getInfoDebugLog();
					return false;
				}

				glslang::SpvOptions options;
				options.disableOptimizer = true;
				options.stripDebugInfo = false;

				spv::SpvBuildLogger logger;
				glslang::GlslangToSpv(*program.getIntermediate(language), outSpirv, &logger, &options);

				if (outSpirv.empty())
				{
					outError = "glslang produced no SPIR-V: ";
					outError += logger.getAllMessages().c_str();
					return false;
				}

				return true;
			}
#endif // _IRR_COMPILE_WITH_VULKAN_GLSLANG_

#ifdef _IRR_COMPILE_WITH_VULKAN_DXC_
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

			bool loadDxcLibrary(core::stringc& outError)
			{
				std::lock_guard<std::mutex> lock(DxcLibraryMutex);
				if (DxcCreateInstanceFn)
					return true;

				DxcLibrary = loadDxcBesideModule();
				if (!DxcLibrary)
					DxcLibrary = LoadLibraryA("dxcompiler.dll");

				if (!DxcLibrary)
				{
					outError = "dxcompiler.dll could not be loaded; HLSL shaders cannot be compiled.";
					return false;
				}

				DxcCreateInstanceFn = (DxcCreateInstanceProc)GetProcAddress(DxcLibrary, "DxcCreateInstance");

				if (!DxcCreateInstanceFn)
				{
					FreeLibrary(DxcLibrary);
					DxcLibrary = 0;
					outError = "dxcompiler.dll exports no DxcCreateInstance; it is not a DXC library.";
					return false;
				}

				return true;
			}

			//! E_SHADER_TYPE -> DXC target profile. Shader Model 6.0 throughout: the lowest model the
			//! DXIL-era compiler accepts, and the SPIR-V back end ignores the number anyway.
			const wchar_t* dxcTargetProfile(E_SHADER_TYPE stage)
			{
				switch (stage)
				{
				case EST_VERTEX_SHADER: return L"vs_6_0";
				case EST_GEOMETRY_SHADER: return L"gs_6_0";
				case EST_PIXEL_SHADER: return L"ps_6_0";
				case EST_HULL_SHADER: return L"hs_6_0";
				case EST_DOMAIN_SHADER: return L"ds_6_0";
				case EST_COMPUTE_SHADER: return L"cs_6_0";
				default: return 0;
				}
			}

			//! DXC takes wide strings only, and the entry point arrives as c8*.
			std::wstring widen(const c8* text)
			{
				const int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, 0, 0);

				if (needed <= 1)
					return std::wstring();

				std::wstring result((size_t)(needed - 1), L'\0');
				MultiByteToWideChar(CP_UTF8, 0, text, -1, &result[0], needed);
				return result;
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

			//! Resolves an HLSL `#include "x"` the way CD3D12ShaderInclude does, through the engine's
			//! file system (so an archive-mounted shader tree works too): the including file's own
			//! directory first, then the name as written, then media/shaders/. Without a file system
			//! the same candidates go through fopen().
			class CIrrDxcIncludeHandler : public IDxcIncludeHandler
			{
			public:
				CIrrDxcIncludeHandler(IDxcUtils* utils, io::IFileSystem* fileSystem, const c8* baseDirectory,
					CVulkanHlslLegacyRewriter* rewriter = 0)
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

				HRESULT STDMETHODCALLTYPE LoadSource(LPCWSTR pFilename, IDxcBlob** ppIncludeSource) override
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
					core::stringc baseName = name;
					const s32 slash = name.findLast('/');
					if (slash >= 0)
						baseName = name.subString(slash + 1, (s32)name.size() - slash - 1);

					// CD3D11's include handler looks in media/shaders/ only, so the full name is tried there too.
					core::stringc candidates[5];
					candidates[0] = BaseDirectory + baseName;
					candidates[1] = name;
					candidates[2] = core::stringc("media/shaders/") + name;
					candidates[3] = core::stringc("media/shaders/") + baseName;
					candidates[4] = BaseDirectory + name;

					std::vector<c8> bytes;
					for (u32 i = 0; i < 5; ++i)
					{
						if (candidates[i].size() == 0 || !readFile(candidates[i], bytes))
							continue;

						std::string text(bytes.begin(), bytes.end());
						if (Rewriter)
							Rewriter->rewriteInclude(text);
						IDxcBlobEncoding* blob = 0;
						if (FAILED(Utils->CreateBlob(text.data(), (UINT32)text.size(), DXC_CP_UTF8, &blob)) || !blob)
							return E_OUTOFMEMORY;
						*ppIncludeSource = blob;
						return S_OK;
					}

					os::Printer::log("CVulkanShaderCompiler: could not open included shader file", name.c_str(), ELL_ERROR);
					return E_FAIL;
				}

			private:
				bool readFile(const core::stringc& path, std::vector<c8>& out)
				{
					out.clear();
					if (FileSystem)
					{
						if (!FileSystem->existFile(io::path(path.c_str())))
							return false;
						io::IReadFile* file = FileSystem->createAndOpenFile(io::path(path.c_str()));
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

				IDxcUtils* Utils;
				io::IFileSystem* FileSystem;
				core::stringc BaseDirectory;
				CVulkanHlslLegacyRewriter* Rewriter;
				LONG RefCount;
			};

			//! One DXC run: the SPIR-V words, or the compiler's own diagnostics untouched.
			bool runDxc(IDxcCompiler3* compiler, const std::string& text, const std::vector<const wchar_t*>& arguments,
				IDxcIncludeHandler* includeHandler, std::vector<u32>& outSpirv, core::stringc& outError)
			{
				DxcBuffer sourceBuffer;
				sourceBuffer.Ptr = text.data();
				sourceBuffer.Size = text.size();
				sourceBuffer.Encoding = DXC_CP_UTF8;

				IDxcResult* result = 0;
				const HRESULT compiled = compiler->Compile(&sourceBuffer, const_cast<LPCWSTR*>(arguments.data()),
					(UINT32)arguments.size(), includeHandler, IID_PPV_ARGS(&result));
				if (FAILED(compiled) || !result)
				{
					outError = "IDxcCompiler3::Compile() failed before it could report diagnostics.";
					return false;
				}

				HRESULT status = S_OK;
				result->GetStatus(&status);
				if (FAILED(status))
				{
					IDxcBlobUtf8* errors = 0;
					result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), 0);
					if (errors && errors->GetStringLength() > 0)
						outError = errors->GetStringPointer();
					else
						outError = "DXC rejected the shader but produced no error text.";
					if (errors)
						errors->Release();
					result->Release();
					return false;
				}

				IDxcBlob* object = 0;
				result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), 0);
				const bool haveWords = object && object->GetBufferSize() >= SpirvHeaderSize
					&& (object->GetBufferSize() & 3) == 0;
				if (haveWords)
				{
					outSpirv.resize(object->GetBufferSize() / 4);
					memcpy(&outSpirv[0], object->GetBufferPointer(), object->GetBufferSize());
				}
				else
					outError = "DXC reported success but returned no usable SPIR-V object.";
				if (object)
					object->Release();
				result->Release();
				return haveWords;
			}

			//! Position of a graphics stage in the per-stage b# binding ranges.
			u32 graphicsStageIndex(E_SHADER_TYPE stage)
			{
				switch (stage)
				{
				case EST_PIXEL_SHADER: return 1;
				case EST_GEOMETRY_SHADER: return 2;
				case EST_HULL_SHADER: return 3;
				case EST_DOMAIN_SHADER: return 4;
				default: return 0;
				}
			}

			bool containsText(const c8* source, u32 length, const c8* what)
			{
				if (!source || !what)
					return false;
				const std::string text(source, length ? length : (u32)strlen(source));
				return text.find(what) != std::string::npos;
			}

			bool compileHlslWithDxc(const c8* source, u32 length, const c8* entryPoint,
				E_SHADER_TYPE stage, std::vector<u32>& outSpirv, core::stringc& outError,
				io::IFileSystem* includeFileSystem, const c8* includeDirectory, bool reflectSemantics,
				const SVulkanHlslStageOptions* options = 0)
			{
				const wchar_t* const profile = dxcTargetProfile(stage);
				if (!profile)
				{
					outError = "No HLSL target profile corresponds to this E_SHADER_TYPE.";
					return false;
				}

				if (!loadDxcLibrary(outError))
					return false;

				IDxcCompiler3* compiler = 0;
				if (FAILED(DxcCreateInstanceFn(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler))) || !compiler)
				{
					outError = "DxcCreateInstance(CLSID_DxcCompiler) failed.";
					return false;
				}

				// Without a utils object DXC refuses every #include.
				IDxcUtils* utils = 0;
				if (FAILED(DxcCreateInstanceFn(CLSID_DxcUtils, IID_PPV_ARGS(&utils))))
					utils = 0;

				const bool graphics = stage != EST_COMPUTE_SHADER;
				std::string text(source, length);
				CVulkanHlslLegacyRewriter rewriter(stage, entryPoint);
				if (graphics)
					rewriter.rewriteMain(text, options ? options->SourceName : 0);
				CIrrDxcIncludeHandler includeHandler(utils, includeFileSystem, includeDirectory, graphics ? &rewriter : 0);

				const std::wstring entry = widen(entryPoint);
				const std::wstring maxTextures = L"MAX_TEXTURES=" + std::to_wstring(_IRR_MATERIAL_MAX_TEXTURES_);
				// t#/s# are the material layer in every stage, b# per stage in graphics (see VulkanGraphicsCbvBindingBase).
				const std::wstring cbvShift = std::to_wstring(graphics ?
					VulkanGraphicsCbvBindingBase + VulkanGraphicsCbvBindingsPerStage * graphicsStageIndex(stage) : 32u);

				// -HV 2018: FXC's language rules (non-short-circuit vector logic) rather than HLSL 2021's.
				std::vector<const wchar_t*> arguments =
				{
					L"-E", entry.c_str(), L"-T", profile, L"-spirv", L"-fspv-target-env=vulkan1.0", L"-HV", L"2018",
					L"-D", L"IRR_VULKAN=1", L"-D", maxTextures.c_str(),
					L"-fvk-t-shift", L"0", L"all", L"-fvk-u-shift", L"16", L"all",
					L"-fvk-b-shift", cbvShift.c_str(), L"all", L"-fvk-s-shift", L"48", L"all",
				};
				if (graphics)
					arguments.push_back(L"-fvk-auto-shift-bindings");
				if (stage == EST_PIXEL_SHADER)
				{
					arguments.push_back(L"-D");
					arguments.push_back(L"IRR_VULKAN_PIXEL=1");
					arguments.push_back(L"-fvk-use-dx-position-w");
				}
				if (options && options->InvertY)
					arguments.push_back(L"-fvk-invert-y");
				if (reflectSemantics)
					arguments.push_back(L"-fspv-reflect");

				// The FXC flags of CD3D11MaterialRenderer::init(); DXC's SPIR-V back end ignores -Gfa/-Gfp.
#ifdef _DEBUG
				const size_t optimization = arguments.size();
				arguments.push_back(rewriter.usesLegacySamplers() ? L"-O1" : L"-Od");
				arguments.push_back(L"-Zi");
#else
				const bool preferFlowControl = graphics ? (options && options->PreferFlowControl) :
					containsText(source, length, "PREFER_FLOW_CONTROL");
				arguments.push_back(L"-O3");
				arguments.push_back(preferFlowControl ? L"-Gfp" : L"-Gfa");
#endif
				// IEEE_STRICT, as on D3D11/D3D12: no contraction, so a CPU twin can match the shader bit for bit.
				if (graphics ? (options && options->IeeeStrict) : containsText(source, length, "IEEE_STRICT"))
					arguments.push_back(L"-Gis");

				bool compiled = runDxc(compiler, text, arguments, utils ? &includeHandler : 0, outSpirv, outError);
#ifdef _DEBUG
				// A D3D9 sampler met only in an include: -Od cannot legalize its emulating struct.
				if (!compiled && rewriter.usesLegacySamplers() && arguments[optimization] != std::wstring(L"-O1"))
				{
					arguments[optimization] = L"-O1";
					compiled = runDxc(compiler, text, arguments, utils ? &includeHandler : 0, outSpirv, outError);
				}
#endif
				if (utils)
					utils->Release();
				compiler->Release();
				return compiled;
			}
#endif // _IRR_COMPILE_WITH_VULKAN_DXC_
		}

		bool CVulkanShaderCompiler::compileToSpirv(const c8* source, u32 sourceLength,
			const c8* entryPoint, E_SHADER_TYPE stage, E_GPU_SHADING_LANGUAGE lang,
			std::vector<u32>& outSpirv, core::stringc& outError,
			io::IFileSystem* includeFileSystem, const c8* includeDirectory, bool reflectSemantics,
			const SVulkanHlslStageOptions* hlslOptions)
		{
			(void)includeFileSystem;
			(void)includeDirectory;
			(void)reflectSemantics;
			(void)hlslOptions;
			outSpirv.clear();
			outError = "";

			const u32 length = effectiveLength(source, sourceLength);

			if (!source || length == 0)
			{
				outError = "Shader source is empty.";
				os::Printer::log(outError.c_str(), ELL_ERROR);
				return false;
			}

			switch (lang)
			{
			case EGSL_PCMP:
				if (copyPrecompiledSpirv(source, length, outSpirv, outError))
					return true;
				break;

			case EGSL_DEFAULT:
#if defined(_IRR_COMPILE_WITH_VULKAN_GLSLANG_)
				// GLSL wins when glslang is built in: EGSL_DEFAULT means "the driver's own
				// language", and the Vulkan backend's built-in shaders are GLSL.
				if (compileGlslWithGlslang(source, length, effectiveEntryPoint(entryPoint), stage,
						outSpirv, outError))
					return true;
#elif defined(_IRR_COMPILE_WITH_VULKAN_DXC_)
				// Only DXC is built in, so EGSL_DEFAULT falls back to meaning HLSL -- the same
				// sources the Direct3D backends take, which is the useful reading of "default" here.
				if (compileHlslWithDxc(source, length, effectiveEntryPoint(entryPoint), stage,
						outSpirv, outError, includeFileSystem, includeDirectory, reflectSemantics, hlslOptions))
					return true;
#else
				outError = "The Vulkan driver was built without a shader source compiler. Define "
					"_IRR_COMPILE_WITH_VULKAN_GLSLANG_ for GLSL or _IRR_COMPILE_WITH_VULKAN_DXC_ for "
					"HLSL in IrrCompileConfig.h, or supply pre-compiled SPIR-V with EGSL_PCMP.";
#endif
				break;

			case EGSL_CG:
				outError = "Cg is not supported by the Vulkan driver: it has no SPIR-V back end. Use "
					"GLSL, HLSL or pre-compiled SPIR-V (EGSL_PCMP) instead.";
				break;

			default:
				outError = "Unknown E_GPU_SHADING_LANGUAGE value passed to the Vulkan driver.";
				break;
			}

			outSpirv.clear();
			os::Printer::log(outError.c_str(), ELL_ERROR);
			return false;
		}

		bool CVulkanShaderCompiler::probeHlsl(core::stringc& outError)
		{
#ifdef _IRR_COMPILE_WITH_VULKAN_DXC_
			static const c8 probe[] = "float4 main() : SV_Target { return float4(1.0, 0.0, 1.0, 1.0); }";
			std::vector<u32> spirv;
			return compileHlslWithDxc(probe, (u32)(sizeof(probe) - 1), "main", EST_PIXEL_SHADER, spirv, outError, 0, 0, false);
#else
			outError = "the Vulkan driver was built without _IRR_COMPILE_WITH_VULKAN_DXC_";
			return false;
#endif
		}

		bool CVulkanShaderCompiler::prefersFlowControl(const c8* pixelSource, u32 pixelSourceLength, const c8* pixelEntry)
		{
			// The marker must sit in the top-level file, as on D3D11; pixelNoiseMain predates it.
			if (pixelEntry && strstr(pixelEntry, "pixelNoiseMain"))
				return true;
			if (!pixelSource)
				return false;
			const std::string text(pixelSource, pixelSourceLength ? pixelSourceLength : (u32)strlen(pixelSource));
			return text.find("PREFER_FLOW_CONTROL") != std::string::npos;
		}

		bool CVulkanShaderCompiler::requiresIeeeStrictness(const c8* pixelSource, u32 pixelSourceLength)
		{
			if (!pixelSource)
				return false;
			const std::string text(pixelSource, effectiveLength(pixelSource, pixelSourceLength));
			return text.find("IEEE_STRICT") != std::string::npos;
		}

		bool CVulkanShaderCompiler::isLanguageSupported(E_GPU_SHADING_LANGUAGE lang)
		{
			switch (lang)
			{
			case EGSL_PCMP:
				return true;

			case EGSL_DEFAULT:
#if defined(_IRR_COMPILE_WITH_VULKAN_GLSLANG_) || defined(_IRR_COMPILE_WITH_VULKAN_DXC_)
				return true;
#else
				return false;
#endif

			default: // EGSL_CG, and anything added later
				return false;
			}
		}

		const c8* CVulkanShaderCompiler::getLanguageName(E_GPU_SHADING_LANGUAGE lang)
		{
			switch (lang)
			{
			case EGSL_PCMP:
				return "pre-compiled SPIR-V";

			case EGSL_CG:
				return "Cg (unsupported)";

			case EGSL_DEFAULT:
#if defined(_IRR_COMPILE_WITH_VULKAN_GLSLANG_)
				return "GLSL";
#elif defined(_IRR_COMPILE_WITH_VULKAN_DXC_)
				return "HLSL";
#else
				return "none (no shader source compiler built in)";
#endif
			}

			return "unknown";
		}

		void CVulkanShaderCompiler::shutdown()
		{
#ifdef _IRR_COMPILE_WITH_VULKAN_GLSLANG_
			if (GlslangInitialised)
			{
				glslang::FinalizeProcess();
				GlslangInitialised = false;
			}
#endif

#ifdef _IRR_COMPILE_WITH_VULKAN_DXC_
			std::lock_guard<std::mutex> lock(DxcLibraryMutex);
			if (DxcLibrary)
			{
				FreeLibrary(DxcLibrary);
				DxcLibrary = 0;
				DxcCreateInstanceFn = 0;
			}
#endif
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
