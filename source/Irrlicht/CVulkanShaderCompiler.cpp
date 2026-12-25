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
#include "CVulkanHelpers.h"
#include "BindlessShaderInclude.h"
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
#include "CDxcLibrary.h"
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
			//! E_SHADER_TYPE -> DXC target profile without its minor version; 6.0 is the lowest DXC takes.
			const wchar_t* dxcTargetProfile(E_SHADER_TYPE stage)
			{
				switch (stage)
				{
				case EST_VERTEX_SHADER: return L"vs_6_";
				case EST_GEOMETRY_SHADER: return L"gs_6_";
				case EST_PIXEL_SHADER: return L"ps_6_";
				case EST_HULL_SHADER: return L"hs_6_";
				case EST_DOMAIN_SHADER: return L"ds_6_";
				case EST_COMPUTE_SHADER: return L"cs_6_";
				case EST_MESH_SHADER: return L"ms_6_";
				case EST_AMPLIFICATION_SHADER: return L"as_6_";
				case EST_RAY_TRACING_SHADER: return L"lib_6_";
				default: return 0;
				}
			}

			//! The capabilities come first in a module, one instruction of two words each.
			bool declaresCapability(const std::vector<u32>& spirv, u32 capability)
			{
				const u32 instruction = (2u << 16) | 17;
				for (size_t i = SpirvHeaderSize / 4; i + 1 < spirv.size() && spirv[i] == instruction; i += 2)
					if (spirv[i + 1] == capability)
						return true;
				return false;
			}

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

			//! Position of a graphics stage in the per-stage b# binding ranges. As the constant setters, a mesh
			//! shader takes that of the vertex shader and an amplification shader that of the hull shader.
			u32 graphicsStageIndex(E_SHADER_TYPE stage)
			{
				switch (stage)
				{
				case EST_PIXEL_SHADER: return 1;
				case EST_GEOMETRY_SHADER: return 2;
				case EST_HULL_SHADER: case EST_AMPLIFICATION_SHADER: return 3;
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

#ifndef _DEBUG
			//! What FXC does with AVOID_FLOW_CONTROL/PREFER_FLOW_CONTROL, which DXC ignores for SPIR-V: a
			//! hint on every branch without a [branch] or [flatten] of its own. As with FXC, a branch
			//! around a loop or a side effect is not asked to be flattened.
			void hintSelections(std::vector<u32>& spirv, bool preferFlowControl)
			{
				const u32 headerWords = SpirvHeaderSize / 4, flatten = 1, dontFlatten = 2;
				if (spirv.size() < headerWords)
					return;
				std::vector<bool> local(spirv[3], false); // pointers to memory of the invocation alone
				struct SOpenSelection { size_t Control; u32 Merge; bool Movable; };
				std::vector<SOpenSelection> open;
				u32 words = 0;
				for (size_t i = headerWords; i < spirv.size(); i += words)
				{
					const u32* const op = &spirv[i];
					words = op[0] >> 16;
					if (!words || i + words > spirv.size())
						return;
					bool fixed = false;
					switch (op[0] & 0xffff)
					{
					case 59: // OpVariable: Private or Function
						if (words >= 4 && op[2] < local.size())
							local[op[2]] = op[3] == 6 || op[3] == 7;
						break;
					case 65: case 66: // OpAccessChain, OpInBoundsAccessChain
						if (words >= 4 && op[2] < local.size() && op[3] < local.size())
							local[op[2]] = local[op[3]];
						break;
					case 62: case 63: // OpStore, OpCopyMemory
						fixed = op[1] >= local.size() || !local[op[1]];
						break;
					case 57: case 99: // OpFunctionCall, OpImageWrite
					case 218: case 219: case 220: case 221: // geometry stream
					case 224: case 225: // barriers
					case 246: case 251: case 252: // OpLoopMerge, OpSwitch, OpKill
					case 4416: case 5364: case 5365: case 5380: // terminate, interlock, demote
					case 5294: case 5295: // OpEmitMeshTasksEXT, OpSetMeshOutputsEXT
					case 4473: case 4474: case 4475: case 4476: case 4477: // ray query
						fixed = true;
						break;
					case 247: // OpSelectionMerge
						if (words >= 3 && !op[2])
						{
							if (preferFlowControl)
								spirv[i + 2] = dontFlatten;
							else
							{
								const SOpenSelection selection = { i + 2, op[1], true };
								open.push_back(selection);
							}
						}
						break;
					case 248: // OpLabel
					case 56: // OpFunctionEnd
						while (!open.empty() && ((op[0] & 0xffff) == 56 || open.back().Merge == op[1]))
						{
							if (open.back().Movable)
								spirv[open.back().Control] = flatten;
							open.pop_back();
						}
						break;
					default:
						fixed = ((op[0] & 0xffff) >= 227 && (op[0] & 0xffff) <= 242) || // atomics
							((op[0] & 0xffff) >= 333 && (op[0] & 0xffff) <= 366); // wave intrinsics
						break;
					}
					for (size_t s = 0; fixed && s < open.size(); ++s)
						open[s].Movable = false;
				}
			}
#endif

			//! To be raised when CVulkanHlslLegacyRewriter, hintSelections() or the retries of compileHlslWithDxc() change:
			//! saved shaders went through them.
			const u32 SpirvRevision = 1;

			bool compileHlslWithDxc(const c8* source, u32 length, const c8* entryPoint,
				E_SHADER_TYPE stage, std::vector<u32>& outSpirv, core::stringc& outError,
				io::IFileSystem* includeFileSystem, const c8* includeDirectory, bool reflectSemantics,
				const SVulkanHlslStageOptions* options = 0, CShaderCache* cache = 0)
			{
				const wchar_t* const profilePrefix = dxcTargetProfile(stage);
				if (!profilePrefix)
				{
					outError = "No HLSL target profile corresponds to this E_SHADER_TYPE.";
					return false;
				}
				const SVulkanHlslTarget target = options ? options->Target : SVulkanHlslTarget();
				const std::wstring profile = profilePrefix + std::to_wstring(target.Model);
				const std::wstring environment = L"-fspv-target-env=vulkan1." + std::to_wstring(target.Environment % 10);

				const DxcCreateInstanceProc DxcCreateInstanceFn = loadDxcLibrary(outError);
				if (!DxcCreateInstanceFn)
					return false;

				const bool rays = stage == EST_RAY_TRACING_SHADER;
				const bool graphics = stage != EST_COMPUTE_SHADER && !rays;
				const bool legacy = graphics && stage != EST_MESH_SHADER && stage != EST_AMPLIFICATION_SHADER;
				std::string text(source, length);
				CVulkanHlslLegacyRewriter rewriter(stage, entryPoint);
				if (legacy)
					rewriter.rewriteMain(text, options ? options->SourceName : 0);
				CShaderIncludes includes(getDxcIncludeReader(includeFileSystem, includeDirectory));

				const std::wstring entry = widen(entryPoint);
				const std::wstring maxTextures = L"MAX_TEXTURES=" + std::to_wstring(_IRR_MATERIAL_MAX_TEXTURES_);
				// t#/s# are the material layer in every stage, b# per stage in graphics (see VulkanGraphicsCbvBindingBase).
				const std::wstring cbvShift = std::to_wstring(graphics ?
					VulkanGraphicsCbvBindingBase + VulkanGraphicsCbvBindingsPerStage * graphicsStageIndex(stage) : 32u);

				// -HV 2018: FXC's language rules (non-short-circuit vector logic) rather than HLSL 2021's.
				std::vector<const wchar_t*> arguments =
				{
					L"-T", profile.c_str(), L"-spirv", environment.c_str(), L"-HV", L"2018",
					L"-D", L"IRR_VULKAN=1", L"-D", maxTextures.c_str(),
					L"-fvk-t-shift", L"0", L"all", L"-fvk-u-shift", L"16", L"all",
					L"-fvk-b-shift", cbvShift.c_str(), L"all", L"-fvk-s-shift", L"48", L"all",
				};
				if (!rays) // whose functions tell their stage
				{
					arguments.push_back(L"-E");
					arguments.push_back(entry.c_str());
				}
				if (graphics)
					arguments.push_back(L"-fvk-auto-shift-bindings");
				if (stage == EST_PIXEL_SHADER)
				{
					arguments.push_back(L"-D");
					arguments.push_back(L"IRR_VULKAN_PIXEL=1");
					arguments.push_back(L"-fvk-use-dx-position-w");
				}
				const bool bindless = options && options->Bindless && namesBindless(text.c_str());
				if (bindless)
				{
					arguments.push_back(L"-D");
					arguments.push_back(L"IRR_BINDLESS=1");
				}
				if (options && options->InvertY)
					arguments.push_back(L"-fvk-invert-y");
				if (options && options->DrawParameters && stage == EST_VERTEX_SHADER)
				{
					arguments.push_back(L"-fvk-support-nonzero-base-vertex");
					arguments.push_back(L"-fvk-support-nonzero-base-instance");
				}
				if (options && options->DirectXLayout)
					arguments.push_back(L"-fvk-use-dx-layout");
				if (reflectSemantics)
					arguments.push_back(L"-fspv-reflect");
				// As on D3D12: it makes `half` 16 bits wide too, so only for a source that names the types.
				if (target.Native16Bit && (text.find("float16_t") != std::string::npos || text.find("int16_t") != std::string::npos))
					arguments.push_back(L"-enable-16bit-types");

				// The FXC flags of CD3D11MaterialRenderer::init(); for -Gfa/-Gfp see hintSelections().
#ifdef _DEBUG
				const size_t optimization = arguments.size();
				arguments.push_back(rewriter.usesLegacySamplers() ? L"-O1" : L"-Od");
				arguments.push_back(L"-Zi");
#else
				// Not every descriptor of the bindless arrays is there: no read without its condition.
				const bool preferFlowControl = bindless || (graphics ? (options && options->PreferFlowControl) :
					containsText(source, length, "PREFER_FLOW_CONTROL"));
				arguments.push_back(L"-O3");
#endif
				// IEEE_STRICT, as on D3D11/D3D12: no contraction, so a CPU twin can match the shader bit for bit.
				if (graphics ? (options && options->IeeeStrict) : containsText(source, length, "IEEE_STRICT"))
					arguments.push_back(L"-Gis");

				const bool formatless = options && options->FormatlessStorage;
				if (formatless)
					arguments.push_back(L"-fspv-use-unknown-image-format");

				const CShaderCache::Compiler run = [&](std::vector<u8>& code, bool&)
				{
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
					CIrrDxcIncludeHandler includeHandler(utils, includes,
						legacy ? [&rewriter](std::string& text) { rewriter.rewriteInclude(text); } : std::function<void(std::string&)>());

					bool compiled = runDxc(compiler, text, arguments, utils ? &includeHandler : 0, outSpirv, outError);
#ifdef _DEBUG
					// A D3D9 sampler met only in an include: -Od cannot legalize its emulating struct.
					if (!compiled && rewriter.usesLegacySamplers() && arguments[optimization] != std::wstring(L"-O1"))
					{
						arguments[optimization] = L"-O1";
						compiled = runDxc(compiler, text, arguments, utils ? &includeHandler : 0, outSpirv, outError);
					}
#endif
					// An atomic on a storage image is the one access that needs a format; DXC's validator says so.
					// The view of a Buffer<T> is chosen by the declared format, which the flag drops as well.
					if (formatless && (compiled ? hasFormatlessTexelBuffer(outSpirv) :
						outError.find("OpImageTexelPointer") >= 0))
					{
						arguments.pop_back();
						compiled = runDxc(compiler, text, arguments, utils ? &includeHandler : 0, outSpirv, outError);
					}
					if (utils)
						utils->Release();
					compiler->Release();
					if (compiled && !target.StageIO16 && declaresCapability(outSpirv, 4436)) // StorageInputOutput16
					{
						outError = "this device passes no 16 bit values between two stages, use 32 bit ones there";
						return false;
					}
					// What shader model 6.5 adds and the device was not asked for.
					if (compiled && target.Model >= 5 && declaresCapability(outSpirv, 5297))
					{
						outError = "WaveMultiPrefix*() is not supported";
						return false;
					}
					if (compiled && !target.RayQuery && declaresCapability(outSpirv, 4472))
					{
						outError = "ray queries need EVDF_RAY_QUERY";
						return false;
					}
#ifndef _DEBUG
					// A branch around TraceRay() can not be flattened.
					if (compiled && (!rays || preferFlowControl))
						hintSelections(outSpirv, preferFlowControl);
#endif
					if (compiled)
					{
						const u8* const bytes = reinterpret_cast<const u8*>(outSpirv.data());
						code.assign(bytes, bytes + outSpirv.size() * sizeof(u32));
					}
					return compiled;
				};

				std::vector<u8> code;
				bool store = true;
				if (!cache)
					return run(code, store);
				CShaderCacheKey key("SPIR-V");
				key.addNumber(SpirvRevision);
				key.addLibrary(L"dxcompiler.dll");
				key.addBytes(source, length);
				key.addText(text.c_str());
				key.addText(entryPoint);
				key.addNumber(stage);
				key.addText(options ? options->SourceName : 0);
				for (const wchar_t* argument : arguments)
					key.addText(argument);
				// What no argument tells: they refuse or alter the result.
				key.addNumber(target.StageIO16);
				key.addNumber(target.RayQuery);
#ifndef _DEBUG
				key.addNumber(preferFlowControl);
#endif
				if (!cache->get(key, includes, entryPoint, run, code))
					return false;
				outSpirv.resize(code.size() / sizeof(u32));
				memcpy(outSpirv.data(), code.data(), outSpirv.size() * sizeof(u32));
				return true;
			}
#endif // _IRR_COMPILE_WITH_VULKAN_DXC_
		}

		bool CVulkanShaderCompiler::compileToSpirv(const c8* source, u32 sourceLength,
			const c8* entryPoint, E_SHADER_TYPE stage, E_GPU_SHADING_LANGUAGE lang,
			std::vector<u32>& outSpirv, core::stringc& outError,
			io::IFileSystem* includeFileSystem, const c8* includeDirectory, bool reflectSemantics,
			const SVulkanHlslStageOptions* hlslOptions, CShaderCache* cache)
		{
			(void)cache;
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
						outSpirv, outError, includeFileSystem, includeDirectory, reflectSemantics, hlslOptions, cache))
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
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
