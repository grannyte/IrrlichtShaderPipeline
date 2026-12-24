// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CD3D12MaterialRenderer.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3d12shader.h> // D3DReflect(), see reflectCBuffer()
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include "os.h"
#include "IFileSystem.h"
#include "IReadFile.h"
#include "CNullDriver.h"
#include "BindlessShaderInclude.h"

namespace irr
{
	namespace video
	{
		// Mirrors CD3D11MaterialRenderer.cpp's CShaderInclude (same class, duplicated rather than
		// shared: CD3D11MaterialRenderer.cpp doesn't export it outside its own file). Resolves an
		// HLSL "#include \"X\"" to "media/shaders/X" via Irrlicht's IFileSystem -- without this,
		// D3DCompile(..., pInclude=nullptr, ...) simply fails whenever a shader includes a shared
		// .hlsl/.hlsli file instead of inlining everything into one string.
		class CD3D12ShaderInclude : public ID3DInclude
		{
		public:
			CD3D12ShaderInclude(io::IFileSystem* fileSystem) : FileSystem(fileSystem) {}

			STDMETHOD(Close(LPCVOID pData))
			{
				if (pData != BindlessInclude)
					delete[] static_cast<const c8*>(pData);
				return S_OK;
			}

			STDMETHOD(Open(D3D_INCLUDE_TYPE IncludeType, LPCSTR pFileName, LPCVOID pParentData, LPCVOID* ppData, UINT* pBytes))
			{
				if (!strcmp(pFileName, BindlessIncludeName))
				{
					*ppData = BindlessInclude;
					*pBytes = sizeof(BindlessInclude) - 1;
					return S_OK;
				}
				if (!FileSystem)
					return E_FAIL;

				core::stringc path = "media//shaders//";
				path.append(pFileName);
				io::IReadFile* file = FileSystem->createAndOpenFile(path);
				if (!file)
				{
					os::Printer::log("CD3D12ShaderInclude: could not open included file", path.c_str(), ELL_ERROR);
					return S_FALSE;
				}

				u32 size = file->getSize();
				*pBytes = size;
				c8* data = new c8[size + 1];
				file->read(data, size);
				data[size] = '\0';
				*ppData = data;
				file->drop();
				return S_OK;
			}

		private:
			io::IFileSystem* FileSystem;
		};

		//! FXC optimisation flags, selected exactly as CD3D11MaterialRenderer::init() does
		//! Release: O3 + AVOID_FLOW_CONTROL, or PREFER_FLOW_CONTROL when a pixel/compute source carries the marker; Debug: unoptimised
		//! Both: IEEE strictness when a pixel/compute source carries IEEE_STRICT
		static UINT getOptimizationFlags(const c8* pixelSource, const c8* pixelEntry, const c8* computeSource, bool shaderModel51)
		{
			const UINT strict = ((pixelSource && strstr(pixelSource, "IEEE_STRICT") != nullptr) ||
				(computeSource && strstr(computeSource, "IEEE_STRICT") != nullptr)) ? D3DCOMPILE_IEEE_STRICTNESS : 0;
#ifdef _DEBUG
			return D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION | strict;
#else
			// FXC rejects AVOID_FLOW_CONTROL on SM 5.1+ without it; every table slot is a valid or typed-null descriptor.
			UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | (shaderModel51 ? D3DCOMPILE_ALL_RESOURCES_BOUND : 0);
			// Marker must sit in the top-level source, D3DCompile resolves includes later.
			const bool preferFlowControl =
				(pixelSource && strstr(pixelSource, "PREFER_FLOW_CONTROL") != nullptr) ||
				(computeSource && strstr(computeSource, "PREFER_FLOW_CONTROL") != nullptr) ||
				(pixelEntry && strstr(pixelEntry, "pixelNoiseMain") != nullptr);
			flags |= preferFlowControl ? D3DCOMPILE_PREFER_FLOW_CONTROL : D3DCOMPILE_AVOID_FLOW_CONTROL;
			return flags | strict;
#endif
		}

		struct SD3D12StageSource
		{
			E_SHADER_TYPE Stage;
			const c8* Label;
			const c8* Source;
			const c8* EntryPoint;
			const c8* Profile;	//!< of FXC; 0: only DXC can compile the material
			UINT Flags;
			//! Where compileAndReflect() puts the results.
			ComPtr<ID3DBlob>* Code;
			std::vector<SD3D12UserShaderCBuffer>* Buffers;
			std::vector<SD3D12UserShaderVariable>* Variables;
			bool Bindless = false;	//!< filled in by compileStages()
		};

		namespace
		{
			const c8* entryOrMain(const c8* entryPoint)
			{
				return entryPoint && entryPoint[0] ? entryPoint : "main";
			}

			//! Every stage of a material by the same compiler: a pipeline does not take DXIL and DXBC together.
			//! With `bindless` they may include IrrBindless.hlsl.
			bool compileStages(SD3D12StageSource* stages, u32 count, io::IFileSystem* fileSystem,
				const SD3D12DxilSupport& dxil, bool bindless, ComPtr<ID3DBlob>* outCode)
			{
				const bool dxcOnly = !stages[0].Profile;
				static const c8* const bindlessProfiles[EST_COUNT] = { "vs_5_1", "gs_5_1", "ps_5_1", "hs_5_1", "ds_5_1", "cs_5_1" };
				for (u32 i = 0; i < count; ++i)
				{
					stages[i].Bindless = bindless && namesBindless(stages[i].Source);
					if (!stages[i].Bindless)
						continue;
					// Unbounded arrays need 5.1. Not every descriptor is there: no read without its condition.
					stages[i].Profile = bindlessProfiles[stages[i].Stage];
					stages[i].Flags &= ~(D3DCOMPILE_AVOID_FLOW_CONTROL | D3DCOMPILE_ALL_RESOURCES_BOUND | D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY);
					stages[i].Flags |= D3DCOMPILE_ENABLE_UNBOUNDED_DESCRIPTOR_TABLES;
				}

				bool done = dxil.isEnabled();
				for (u32 i = 0; i < count && done; ++i)
				{
					core::stringc error;
					done = CD3D12DxilCompiler::compile(dxil, stages[i].Source, stages[i].EntryPoint, stages[i].Stage,
						stages[i].Flags, fileSystem, outCode[i], error, stages[i].Bindless);
					if (!done)
					{
						core::stringc message = "CD3D12MaterialRenderer: ";
						message += stages[i].Label;
						message += dxcOnly ? " compilation: " : " does not compile as shader model 6, FXC takes the material: ";
						os::Printer::log(message.c_str(), error.c_str(), dxcOnly ? ELL_ERROR : ELL_WARNING);
					}
				}
				if (done || dxcOnly)
					return done;

				// Without a file system a shader has IrrBindless.hlsl only.
				CD3D12ShaderInclude includeHandler(fileSystem);
				static const D3D_SHADER_MACRO bindlessMacros[] = { { "IRR_BINDLESS", "1" }, { nullptr, nullptr } };
				for (u32 i = 0; i < count; ++i)
				{
					ComPtr<ID3DBlob> errors;
					if (FAILED(D3DCompile(stages[i].Source, strlen(stages[i].Source), stages[i].Label,
						stages[i].Bindless ? bindlessMacros : nullptr, &includeHandler, stages[i].EntryPoint, stages[i].Profile, stages[i].Flags, 0,
						outCode[i].ReleaseAndGetAddressOf(), &errors)))
					{
						core::stringc message = "CD3D12MaterialRenderer: ";
						message += stages[i].Label;
						message += " compilation: ";
						os::Printer::log(message.c_str(),
							errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no diagnostics", ELL_ERROR);
						return false;
					}
				}
				return true;
			}

			struct SBuiltInStage
			{
				ComPtr<ID3DBlob> Code, Dxil;	//!< Dxil: see getBuiltInDxil()
				const c8* Source = nullptr;
				const c8* EntryPoint = nullptr;
				E_SHADER_TYPE Stage = EST_VERTEX_SHADER;
				UINT Flags = 0;
			};
			std::mutex BuiltInMutex;
			std::map<std::string, SBuiltInStage> BuiltInStages;

			//! One stage of the built-in shaders. Materials share most entry points and FXC takes its
			//! time, so each is compiled once per process.
			bool compileBuiltInStage(const c8* source, const c8* entryPoint, const c8* profile, UINT flags,
				ComPtr<ID3DBlob>& outCode)
			{
				const std::string key = std::string(entryPoint) + ' ' + profile + ' ' + std::to_string(flags) + ' ' +
					std::to_string(reinterpret_cast<size_t>(source));
				std::lock_guard<std::mutex> lock(BuiltInMutex);
				SBuiltInStage& stage = BuiltInStages[key];
				stage.Source = source;
				stage.EntryPoint = entryPoint;
				stage.Stage = profile[0] == 'v' ? EST_VERTEX_SHADER : EST_PIXEL_SHADER;
				stage.Flags = flags;
				ComPtr<ID3DBlob>& code = stage.Code;
				if (!code)
				{
					ComPtr<ID3DBlob> errors;
					if (FAILED(D3DCompile(source, strlen(source), "D3D12DefaultShaderHLSL", nullptr, nullptr, entryPoint,
						profile, flags, 0, &code, &errors)))
					{
						core::stringc message = "CD3D12MaterialRenderer: built-in shader ";
						message += entryPoint;
						message += ": ";
						os::Printer::log(message.c_str(),
							errors ? static_cast<const char*>(errors->GetBufferPointer()) : "no diagnostics", ELL_ERROR);
						code.Reset();
					}
				}
				outCode = code;
				return code != nullptr;
			}
		}

		CD3D12MaterialRenderer::~CD3D12MaterialRenderer()
		{
			if (CallBack)
				CallBack->drop();
			if (StreamOutputVertexType)
				StreamOutputVertexType->drop();
		}

		void* CD3D12MaterialRenderer::getShaderByteCode() const
		{
			if (VS)
				return VS->GetBufferPointer();
			if (GS)
				return GS->GetBufferPointer();
			return nullptr;
		}

		u32 CD3D12MaterialRenderer::getShaderByteCodeSize() const
		{
			if (VS)
				return static_cast<u32>(VS->GetBufferSize());
			if (GS)
				return static_cast<u32>(GS->GetBufferSize());
			return 0;
		}

		// BUILT-IN shaders compile at Shader Model 5.1, not 5.0: they declare their cbuffers in a
		// dedicated register space ("register(b0, space4)", see CD3D12DefaultShaders.h /
		// DriverConstantRegisterSpace), and the "spaceN" syntax only exists from SM 5.1 onward --
		// it's a compile error under 5_0. SM 5.1 is available on all D3D12 hardware, so there's no
		// compatibility cost.
		//
		// USER shaders, on the other hand, still compile at whatever target the caller requested
		// (compileFromHLSL(), typically 5_0): they use no register space, only the default space0,
		// which 5_0 can express just fine.
		bool CD3D12MaterialRenderer::compileBuiltIn(const c8* hlslSource, const c8* vertexShaderEntryPoint,
			const c8* pixelShaderEntryPoint, const c8* vertexShaderEntryPoint2TCoords, const c8* pixelShaderEntryPointUV2)
		{
			const UINT compileFlags = getOptimizationFlags(hlslSource, pixelShaderEntryPoint, nullptr, true);
			if (!compileBuiltInStage(hlslSource, vertexShaderEntryPoint, "vs_5_1", compileFlags, VS) ||
				!compileBuiltInStage(hlslSource, pixelShaderEntryPoint, "ps_5_1", compileFlags, PS))
				return false;

			// EVT_2TCOORDS variant, optional (see the file header comment).
			if (vertexShaderEntryPoint2TCoords && pixelShaderEntryPointUV2 &&
				(!compileBuiltInStage(hlslSource, vertexShaderEntryPoint2TCoords, "vs_5_1", compileFlags, VS2TCoords) ||
				!compileBuiltInStage(hlslSource, pixelShaderEntryPointUV2, "ps_5_1", compileFlags, PS2TCoords)))
				return false;

#ifdef _DEBUG
			DebugVSSource = hlslSource;
			DebugVSEntryPoint = vertexShaderEntryPoint;
			DebugPSSource = hlslSource;
			DebugPSEntryPoint = pixelShaderEntryPoint;
#endif

			return true;
		}

		ID3DBlob* CD3D12MaterialRenderer::getBuiltInDxil(ID3DBlob* code, const SD3D12DxilSupport& dxil)
		{
			std::lock_guard<std::mutex> lock(BuiltInMutex);
			for (auto& entry : BuiltInStages)
			{
				SBuiltInStage& stage = entry.second;
				if (!code || stage.Code.Get() != code)
					continue;
				core::stringc error;
				if (!stage.Dxil && !CD3D12DxilCompiler::compile(dxil, stage.Source, stage.EntryPoint, stage.Stage, stage.Flags, nullptr, stage.Dxil, error))
				{
					os::Printer::log("CD3D12MaterialRenderer: built-in shader as shader model 6", error.c_str(), ELL_ERROR);
					stage.Dxil = code; // said once
				}
				return stage.Dxil.Get();
			}
			return code;
		}

		//! Adds the cbuffers among the `count` resources of a shader, or of a function in a library.
		/** \param shared What is there already is of other shaders that use the same buffers: one at the same register has
		to be the same one, or this returns false. */
		template <class T> static bool addCBuffers(T& reflector, UINT count, bool shared,
			std::vector<SD3D12UserShaderCBuffer>& outBuffers, std::vector<SD3D12UserShaderVariable>& outVariables)
		{
			for (UINT i = 0; i < count; ++i)
			{
				D3D12_SHADER_INPUT_BIND_DESC bindDesc = {};
				reflector.GetResourceBindingDesc(i, &bindDesc);
				if (bindDesc.Type != D3D_SIT_CBUFFER)
					continue;

				if (bindDesc.BindPoint >= MaxUserShaderCBVSlotsPerStage)
				{
					os::Printer::log("CD3D12MaterialRenderer: cbuffer register outside the b0..b7 table, "
						"skipped -- see MaxUserShaderCBVSlotsPerStage: ", bindDesc.Name, ELL_WARNING);
					continue;
				}

				// The root signature only reserves tables for a bounded set of spaces (see
				// MaxUserShaderRegisterSpaces) -- it's built once at device creation, not per-shader,
				// so a shader can't just declare any space it likes. Rejecting here with a clear
				// message is far better than letting it reach CreateGraphicsPipelineState: under the
				// D3D12 debug layer that mismatch has been observed to crash the whole process (a
				// fail-fast inside Microsoft's own D3D12SDKLayers.dll while it reports the error),
				// not just fail this one shader.
				if (bindDesc.Space >= MaxUserShaderRegisterSpaces)
				{
					os::Printer::log("CD3D12MaterialRenderer: cbuffer register space not reserved by the "
						"root signature (raise MaxUserShaderRegisterSpaces and mirror into "
						"CD3D12Driver::createRootSignature()/bindDrawState() if this space is genuinely "
						"needed), skipped: ", bindDesc.Name, ELL_ERROR);
					continue;
				}

				ID3D12ShaderReflectionConstantBuffer* cbuffer = reflector.GetConstantBufferByName(bindDesc.Name);
				D3D12_SHADER_BUFFER_DESC bufferDesc = {};
				cbuffer->GetDesc(&bufferDesc);

				s32 bufferIndex = 0;
				while (bufferIndex < (s32)outBuffers.size() && (outBuffers[bufferIndex].BindPoint != bindDesc.BindPoint ||
					outBuffers[bufferIndex].Space != bindDesc.Space))
					++bufferIndex;
				const bool duplicate = bufferIndex < (s32)outBuffers.size();
				if (duplicate && !shared)
				{
					os::Printer::log("CD3D12MaterialRenderer: two cbuffers reflected at the same "
						"register/space, keeping the first, skipped: ", bindDesc.Name, ELL_WARNING);
					continue;
				}
				const auto inBuffer = [&](const SD3D12UserShaderVariable& v) { return v.Buffer == bufferIndex; };
				bool same = !duplicate || (outBuffers[bufferIndex].Name == bindDesc.Name && outBuffers[bufferIndex].Size == bufferDesc.Size &&
					std::count_if(outVariables.begin(), outVariables.end(), inBuffer) == (ptrdiff_t)bufferDesc.Variables);
				if (!duplicate)
				{
					SD3D12UserShaderCBuffer newBuffer;
					newBuffer.Name = bindDesc.Name;
					newBuffer.BindPoint = bindDesc.BindPoint;
					newBuffer.Space = bindDesc.Space;
					newBuffer.Size = bufferDesc.Size;
					outBuffers.push_back(newBuffer);
				}

				for (UINT v = 0; v < bufferDesc.Variables; ++v)
				{
					ID3D12ShaderReflectionVariable* var = cbuffer->GetVariableByIndex(v);
					D3D12_SHADER_VARIABLE_DESC varDesc = {};
					var->GetDesc(&varDesc);

					SD3D12UserShaderVariable sv;
					sv.Name = varDesc.Name;
					sv.Buffer = bufferIndex;
					sv.Offset = varDesc.StartOffset;
					sv.Size = varDesc.Size;

					// See SD3D12UserShaderVariable::TransposeFloats: this is where column-major
					// float4x4 (HLSL's default) is detected, so it can be transposed on write like
					// CD3D11MaterialRenderer::setVariable() does.
					if (ID3D12ShaderReflectionType* varType = var->GetType())
					{
						D3D12_SHADER_TYPE_DESC typeDesc = {};
						if (SUCCEEDED(varType->GetDesc(&typeDesc)))
						{
							// Restricted to what a core::matrix4 fills: float4x4 and float4x3.
							if (typeDesc.Class == D3D_SVC_MATRIX_COLUMNS && typeDesc.Type == D3D_SVT_FLOAT &&
								typeDesc.Rows == 4 && (typeDesc.Columns == 4 || typeDesc.Columns == 3))
								sv.TransposeFloats = static_cast<u8>(4 * typeDesc.Columns);
						}
					}

					if (duplicate)
						same = same && std::find(outVariables.begin(), outVariables.end(), sv) != outVariables.end();
					else
						outVariables.push_back(sv);
				}
				if (!same)
				{
					os::Printer::log("CD3D12MaterialRenderer: the shaders of the material declare different things at one "
						"register: ", bindDesc.Name, ELL_ERROR);
					return false;
				}
			}

			return true;
		}

		bool CD3D12MaterialRenderer::reflectCBuffer(ID3DBlob* code, std::vector<SD3D12UserShaderCBuffer>& outBuffers,
			std::vector<SD3D12UserShaderVariable>& outVariables)
		{
			outBuffers.clear();
			outVariables.clear();
			if (!code)
				return true; // stage absent (PS/VS optional in the generic API) -- nothing to reflect

			ComPtr<ID3D12ShaderReflection> reflector;
			HRESULT hr = CD3D12DxilCompiler::reflect(code, IID_PPV_ARGS(&reflector));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12MaterialRenderer: reflection failed on a user shader", ELL_ERROR);
				return false;
			}

			D3D12_SHADER_DESC shaderDesc = {};
			reflector->GetDesc(&shaderDesc);
			return addCBuffers(*reflector.Get(), shaderDesc.BoundResources, false, outBuffers, outVariables);
		}

		bool CD3D12MaterialRenderer::reflectTextureDimensions(ID3DBlob* code, bool& declaresUAV)
		{
			declaresUAV = false;
			ComPtr<ID3D12ShaderReflection> reflector;
			if (!code || FAILED(CD3D12DxilCompiler::reflect(code, IID_PPV_ARGS(&reflector))))
				return true;

			D3D12_SHADER_DESC shaderDesc = {};
			reflector->GetDesc(&shaderDesc);

			D3D12_SIGNATURE_PARAMETER_DESC parameter;
			for (UINT i = 0; i < shaderDesc.InputParameters; ++i)
				NamesSlice = NamesSlice || (SUCCEEDED(reflector->GetInputParameterDesc(i, &parameter)) &&
					parameter.SystemValueType == D3D_NAME_RENDER_TARGET_ARRAY_INDEX);
			for (UINT i = 0; i < shaderDesc.OutputParameters; ++i)
				NamesSlice = NamesSlice || (SUCCEEDED(reflector->GetOutputParameterDesc(i, &parameter)) &&
					parameter.SystemValueType == D3D_NAME_RENDER_TARGET_ARRAY_INDEX);
			return recordResources(*reflector.Get(), shaderDesc.BoundResources, declaresUAV);
		}

		template <class T> bool CD3D12MaterialRenderer::recordResources(T& reflector, UINT resources, bool& declaresUAV)
		{
			for (UINT i = 0; i < resources; ++i)
			{
				D3D12_SHADER_INPUT_BIND_DESC bindDesc = {};
				reflector.GetResourceBindingDesc(i, &bindDesc);
				switch (bindDesc.Type)
				{
				case D3D_SIT_UAV_RWTYPED:
				case D3D_SIT_UAV_RWSTRUCTURED:
				case D3D_SIT_UAV_RWBYTEADDRESS:
				case D3D_SIT_UAV_APPEND_STRUCTURED:
				case D3D_SIT_UAV_CONSUME_STRUCTURED:
				case D3D_SIT_UAV_RWSTRUCTURED_WITH_COUNTER:
					declaresUAV = declaresUAV || bindDesc.Space == 0;
					break;
				default:
					break;
				}
				UsesBindless = UsesBindless || (bindDesc.Space >= BindlessFirstSpace && bindDesc.Space <= BindlessFirstSpace + BindlessTextureKinds);
				const bool rays = bindDesc.Type == D3D_SIT_RTACCELERATIONSTRUCTURE;
				const bool untyped = bindDesc.Type == D3D_SIT_STRUCTURED || bindDesc.Type == D3D_SIT_BYTEADDRESS;
				if ((bindDesc.Type != D3D_SIT_TEXTURE && bindDesc.Type != D3D_SIT_UAV_RWTYPED && !untyped && !rays) || bindDesc.Space != 0)
					continue;
				const bool buffer = !rays && (untyped || bindDesc.Dimension == D3D_SRV_DIMENSION_BUFFER);

				// A Texture2D arr[N] declaration occupies BindCount consecutive registers (0 = unbounded).
				const UINT count = bindDesc.BindCount ? bindDesc.BindCount : static_cast<UINT>(TextureDimensions.size());
				for (UINT r = bindDesc.BindPoint; r < bindDesc.BindPoint + count && r < TextureDimensions.size(); ++r)
				{
					if (bindDesc.Type == D3D_SIT_UAV_RWTYPED)
					{
						// D3D_SRV_DIMENSION numbers what a UAV can be the way D3D12_UAV_DIMENSION does.
						if (UAVTextureDimensions[r] == D3D12_UAV_DIMENSION_UNKNOWN)
							UAVTextureDimensions[r] = static_cast<D3D12_UAV_DIMENSION>(bindDesc.Dimension);
					}
					else
					{
						if (!CNullDriver::mergeResourceKind(ResourceKinds, r, untyped ? CNullDriver::ESRK_BUFFER :
							rays ? CNullDriver::ESRK_ACCELERATION_STRUCTURE : buffer ? CNullDriver::ESRK_TYPED_BUFFER : CNullDriver::ESRK_TEXTURE))
							return false;
						if (buffer)
							BuffersUsed |= 1u << r;
						if (TextureDimensions[r] == D3D12_SRV_DIMENSION_UNKNOWN)
							TextureDimensions[r] = rays ? D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE :
								buffer ? D3D12_SRV_DIMENSION_BUFFER : static_cast<D3D12_SRV_DIMENSION>(bindDesc.Dimension);
					}
				}
			}
			return true;
		}

		bool CD3D12MaterialRenderer::compileFromHLSL(
			const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
			const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName, E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
			const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
			io::IFileSystem* fileSystem, const SD3D12DxilSupport& dxil, bool bindless)
		{
			if (!vertexShaderProgram || !vertexShaderProgram[0])
			{
				os::Printer::log("CD3D12MaterialRenderer::compileFromHLSL: vertex shader is required", ELL_ERROR);
				return false;
			}
			// pixelShaderProgram is optional: a pure stream-output GS (see
			// StreamOutputVertexType/RasterizedStream=D3D12_SO_NO_RASTERIZED_STREAM on the
			// CD3D12Driver::getPSOForMaterial() side) legitimately has no pixel shader -- nothing
			// ever reaches the rasterizer. choosePixelShaderForMaterial() already falls back to the
			// built-in "solid" PS when PS is empty (see its comment), so no change is needed on the
			// PSO-building side.
			bool hasPixel = pixelShaderProgram && pixelShaderProgram[0];

			// D3D12 requires Shader Model 5.0 minimum (root signature 1.1) -- same fallback as
			// CD3D11MaterialRenderer::init() for a target < 4.0, including the
			// D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY flag (without it, HLSL written in the
			// pre-SM4 style, e.g. vs_1_1..vs_3_0 syntax/intrinsics, can fail to compile even once
			// the target is bumped to vs_5_0/ps_5_0).
			UINT compileFlags = 0;
			if (vsCompileTarget < EVST_VS_4_0 || vsCompileTarget >= EVST_COUNT ||
				(hasPixel && (psCompileTarget < EPST_PS_4_0 || psCompileTarget >= EPST_COUNT)))
			{
				compileFlags |= D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY;
				vsCompileTarget = EVST_VS_5_0;
				psCompileTarget = EPST_PS_5_0;
			}

			compileFlags |= getOptimizationFlags(hasPixel ? pixelShaderProgram : nullptr, pixelShaderEntryPointName, nullptr, false);
			// Only an SM 5.1 vertex stage needs it for AVOID_FLOW_CONTROL; the other stages compile at 5.0.
			const UINT vsFlags = compileFlags | (vsCompileTarget == EVST_VS_5_1 && !(compileFlags & D3DCOMPILE_SKIP_OPTIMIZATION) ? D3DCOMPILE_ALL_RESOURCES_BOUND : 0);

			const bool hasGeometry = geometryShaderProgram && geometryShaderProgram[0];
			if (gsCompileTarget < EGST_GS_4_0 || gsCompileTarget >= EGST_COUNT)
				gsCompileTarget = EGST_GS_5_0; // no pre-SM4 geometry shader, nothing to fall back to

			// HS/DS only exist together (see the HS/DS comment in CD3D12MaterialRenderer.h) -- only
			// one of the two supplied is treated as an invalid user shader rather than silently
			// ignored, so the caller isn't left believing tessellation works while a stage is
			// missing.
			const bool hasHull = hullShaderProgram && hullShaderProgram[0];
			const bool hasDomain = domainShaderProgram && domainShaderProgram[0];
			if (hasHull != hasDomain)
			{
				os::Printer::log("CD3D12MaterialRenderer::compileFromHLSL: hull and domain shader "
					"must be supplied together (D3D12 tessellation requires both stages)", ELL_ERROR);
				return false;
			}
			if (hsCompileTarget < EHST_HS_5_0 || hsCompileTarget >= EHST_COUNT)
				hsCompileTarget = EHST_HS_5_0;
			if (dsCompileTarget < EDST_DS_5_0 || dsCompileTarget >= EDST_COUNT)
				dsCompileTarget = EDST_DS_5_0;

			SD3D12StageSource stages[5];
			u32 count = 0;
			stages[count++] = { EST_VERTEX_SHADER, "user vertex shader", vertexShaderProgram, entryOrMain(vertexShaderEntryPointName),
				VERTEX_SHADER_TYPE_NAMES[vsCompileTarget], vsFlags, &VS, &VSBuffers, &VSVariables };
			if (hasPixel)
				stages[count++] = { EST_PIXEL_SHADER, "user pixel shader", pixelShaderProgram, entryOrMain(pixelShaderEntryPointName),
					PIXEL_SHADER_TYPE_NAMES[psCompileTarget], compileFlags, &PS, &PSBuffers, &PSVariables };
			if (hasGeometry)
				stages[count++] = { EST_GEOMETRY_SHADER, "user geometry shader", geometryShaderProgram, entryOrMain(geometryShaderEntryPointName),
					GEOMETRY_SHADER_TYPE_NAMES[gsCompileTarget], compileFlags, &GS, &GSBuffers, &GSVariables };
			if (hasHull)
			{
				stages[count++] = { EST_HULL_SHADER, "user hull shader", hullShaderProgram, entryOrMain(hullShaderEntryPointName),
					HULL_SHADER_TYPE_NAMES[hsCompileTarget], compileFlags, &HS, &HSBuffers, &HSVariables };
				stages[count++] = { EST_DOMAIN_SHADER, "user domain shader", domainShaderProgram, entryOrMain(domainShaderEntryPointName),
					DOMAIN_SHADER_TYPE_NAMES[dsCompileTarget], compileFlags, &DS, &DSBuffers, &DSVariables };
			}

			// Without a pixel shader of its own the material is drawn with the built-in one, which is FXC's.
			if (!compileAndReflect(stages, count, fileSystem, hasPixel ? dxil : SD3D12DxilSupport(), bindless))
				return false;

#ifdef _DEBUG
			DebugVSSource = vertexShaderProgram;
			DebugVSEntryPoint = vertexShaderEntryPointName && vertexShaderEntryPointName[0] ? vertexShaderEntryPointName : "main";
			if (hasPixel)
			{
				DebugPSSource = pixelShaderProgram;
				DebugPSEntryPoint = pixelShaderEntryPointName && pixelShaderEntryPointName[0] ? pixelShaderEntryPointName : "main";
			}
			if (hasGeometry)
			{
				DebugGSSource = geometryShaderProgram;
				DebugGSEntryPoint = geometryShaderEntryPointName && geometryShaderEntryPointName[0] ? geometryShaderEntryPointName : "main";
			}
			if (hasHull)
			{
				DebugHSSource = hullShaderProgram;
				DebugHSEntryPoint = hullShaderEntryPointName && hullShaderEntryPointName[0] ? hullShaderEntryPointName : "main";
			}
			if (hasDomain)
			{
				DebugDSSource = domainShaderProgram;
				DebugDSEntryPoint = domainShaderEntryPointName && domainShaderEntryPointName[0] ? domainShaderEntryPointName : "main";
			}
#endif

			// Opaque by default: a user shader has no blend state "baked" of its own -- see
			// SMaterial::BlendOperation/BlendFactor to customize, applied generically by
			// CD3D12Driver::buildPSOKeyFromMaterial() regardless of MaterialType.
			BlendMode = SPSOKey::EBlendMode::None;
			return true;
		}

		bool CD3D12MaterialRenderer::compileAndReflect(SD3D12StageSource* stages, u32 count,
			io::IFileSystem* fileSystem, const SD3D12DxilSupport& dxil, bool bindless)
		{
			ComPtr<ID3DBlob> code[5];
			if (!compileStages(stages, count, fileSystem, dxil, bindless, code))
				return false;
			TextureDimensions = {};
			for (u32 i = 0; i < count; ++i)
			{
				if (!reflectCBuffer(code[i].Get(), *stages[i].Buffers, *stages[i].Variables))
					return false;
				bool declaresUAV;
				if (!reflectTextureDimensions(code[i].Get(), declaresUAV))
					return false;
				if (declaresUAV && stages[i].Stage == EST_PIXEL_SHADER)
					UsesPixelUAVs = true;
			}
			for (u32 i = 0; i < count; ++i)
				*stages[i].Code = code[i];
			return true;
		}

		bool CD3D12MaterialRenderer::compileMeshFromHLSL(const SMeshShaderDesc& desc, io::IFileSystem* fileSystem,
			const SD3D12DxilSupport& dxil, bool bindless)
		{
			const UINT flags = getOptimizationFlags(desc.Pixel.Source, desc.Pixel.EntryPoint, nullptr, false);
			SD3D12StageSource stages[3] = {
				{ EST_MESH_SHADER, "mesh shader", desc.Mesh.Source, entryOrMain(desc.Mesh.EntryPoint), nullptr, flags,
					&VS, &VSBuffers, &VSVariables },
				{ EST_PIXEL_SHADER, "pixel shader", desc.Pixel.Source, entryOrMain(desc.Pixel.EntryPoint), nullptr, flags,
					&PS, &PSBuffers, &PSVariables },
				{ EST_AMPLIFICATION_SHADER, "amplification shader", desc.Amplification.Source,
					entryOrMain(desc.Amplification.EntryPoint), nullptr, flags, &HS, &HSBuffers, &HSVariables } };
			Mesh = true;
			return compileAndReflect(stages, desc.Amplification.isUsed() ? 3 : 2, fileSystem, dxil, bindless);
		}

		bool CD3D12MaterialRenderer::compileComputeFromHLSL(const c8* computeShaderProgram,
			const c8* computeShaderEntryPointName, E_COMPUTE_SHADER_TYPE csCompileTarget,
			io::IFileSystem* fileSystem, const SD3D12DxilSupport& dxil, bool bindless)
		{
			if (!computeShaderProgram || !computeShaderProgram[0])
			{
				os::Printer::log("CD3D12MaterialRenderer::compileComputeFromHLSL: compute shader "
					"is required", ELL_ERROR);
				return false;
			}
			if (csCompileTarget < ECST_CS_5_0 || csCompileTarget >= ECST_COUNT)
				csCompileTarget = ECST_CS_5_0; // D3D12 requires Shader Model 5.0 minimum, same reason as compileFromHLSL()

			// D3D11's compute ctor passes vs/ps targets of 0, which sets this flag there too.
			UINT compileFlags = D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY;
			compileFlags |= getOptimizationFlags(nullptr, nullptr, computeShaderProgram, false);

			ComPtr<ID3DBlob> cs;
			SD3D12StageSource stage = { EST_COMPUTE_SHADER, "user compute shader", computeShaderProgram,
				entryOrMain(computeShaderEntryPointName), COMPUTE_SHADER_TYPE_NAMES[csCompileTarget], compileFlags, nullptr, nullptr, nullptr };
			if (!compileStages(&stage, 1, fileSystem, dxil, bindless, &cs))
				return false;

			TextureDimensions = {};
			UAVTextureDimensions = {};
			bool declaresUAV;
			reflectTextureDimensions(cs.Get(), declaresUAV);
			if (!reflectCBuffer(cs.Get(), CSBuffers, CSVariables))
				return false;

			// Unlike the graphics stages (VS/PS/GS/HS/DS), createComputeRootSignature() still only
			// reserves ONE user-cbuffer table, hardcoded to UserShaderRegisterSpace (space0) -- it
			// hasn't been extended to MaxUserShaderRegisterSpaces tables the way the graphics root
			// signature has (see the "COMPUTE root signature" paragraph in
			// MaxUserShaderRegisterSpaces' own comment). reflectCBuffer() alone can't catch this: it
			// accepts any space < MaxUserShaderRegisterSpaces since that check is shared with the
			// graphics stages. Enforce space0-only here specifically, so a compute shader using
			// space1..3 fails compilation with a clear message instead of reflecting "successfully"
			// and then silently getting a null CBV at dispatch time (allocateUserCBVTable() filters
			// by space; only space0 has a real table for compute).
			if (!areComputeBuffersInSpace0())
				return false;

			CS = cs;

#ifdef _DEBUG
			DebugCSSource = computeShaderProgram;
			DebugCSEntryPoint = computeShaderEntryPointName && computeShaderEntryPointName[0] ? computeShaderEntryPointName : "main";
#endif

			return true;
		}

		bool CD3D12MaterialRenderer::areComputeBuffersInSpace0() const
		{
			for (const SD3D12UserShaderCBuffer& buf : CSBuffers)
				if (buf.Space != UserShaderRegisterSpace)
				{
					os::Printer::log("CD3D12MaterialRenderer: the cbuffers of a compute or ray tracing shader must use space0 "
						"-- the compute root signature doesn't support other spaces yet, unlike the graphics stages: ",
						buf.Name.c_str(), ELL_ERROR);
					return false;
				}
			return true;
		}

		namespace
		{
			//! The function of a library that is this shader, with a line in the log when it is not there.
			ID3D12FunctionReflection* findRayShader(ID3D12LibraryReflection& library, const SRayShaders::SShader& shader, D3D12_FUNCTION_DESC& desc)
			{
				static const UINT kinds[] = { D3D12_SHVER_RAY_GENERATION_SHADER, D3D12_SHVER_MISS_SHADER, D3D12_SHVER_CLOSEST_HIT_SHADER, D3D12_SHVER_ANY_HIT_SHADER };
				D3D12_LIBRARY_DESC all = {};
				library.GetDesc(&all);
				for (UINT i = 0; i < all.FunctionCount; ++i)
				{
					ID3D12FunctionReflection* const function = library.GetFunctionByIndex(i);
					if (!function || FAILED(function->GetDesc(&desc)) || !desc.Name || D3D12_SHVER_GET_TYPE(desc.Version) != kinds[shader.Stage])
						continue;
					// As C++ decorates it: "\1?name@@...".
					const c8* const name = desc.Name + strspn(desc.Name, "\1?");
					const u32 length = shader.EntryPoint.size();
					if (!strncmp(name, shader.EntryPoint.c_str(), length) && (!name[length] || name[length] == '@'))
						return function;
				}
				core::stringc message = "CD3D12MaterialRenderer: the source has no function with [shader(\"";
				message += SRayShaders::getStageName(shader.Stage);
				message += "\")] and this name: ";
				os::Printer::log(message.c_str(), shader.EntryPoint.c_str(), ELL_ERROR);
				return nullptr;
			}
		}

		bool CD3D12MaterialRenderer::compileRayTracing(const SRayTracingDesc& desc, io::IFileSystem* fileSystem,
			const SD3D12DxilSupport& dxil, bool bindless)
		{
			Rays.reset(new SD3D12RayPipeline());
			SRayShaders& shaders = Rays->Shaders;
			shaders.set(desc);
			std::vector<SD3D12StageSource> stages;
			for (const c8* source : shaders.Sources)
				stages.push_back({ EST_RAY_TRACING_SHADER, "ray tracing shader", source, "", nullptr,
					// A branch around TraceRay() can not be flattened.
					getOptimizationFlags(nullptr, nullptr, source, false) & ~(UINT)D3DCOMPILE_AVOID_FLOW_CONTROL, nullptr, nullptr, nullptr });
			Rays->Libraries.resize(stages.size());
			if (!compileStages(stages.data(), (u32)stages.size(), fileSystem, dxil, bindless, Rays->Libraries.data()))
				return false;

			for (u32 library = 0; library < stages.size(); ++library)
			{
				ComPtr<ID3D12LibraryReflection> reflector;
				if (FAILED(CD3D12DxilCompiler::reflect(Rays->Libraries[library].Get(), IID_PPV_ARGS(&reflector))))
				{
					os::Printer::log("CD3D12MaterialRenderer: reflection failed on ray tracing shaders", ELL_ERROR);
					return false;
				}
				for (const SRayShaders::SShader& shader : shaders.Shaders)
				{
					if (shader.Source != library)
						continue;
					D3D12_FUNCTION_DESC desc = {};
					bool declaresUAV = false;
					ID3D12FunctionReflection* const function = findRayShader(*reflector.Get(), shader, desc);
					if (!function || !addCBuffers(*function, desc.BoundResources, true, CSBuffers, CSVariables) ||
						!recordResources(*function, desc.BoundResources, declaresUAV))
						return false;
				}
			}
			return areComputeBuffersInSpace0();
		}

		std::vector<SD3D12UserShaderCBuffer>* CD3D12MaterialRenderer::getStageBuffers(E_D3D12_USER_CBV_STAGE stage)
		{
			// const_cast on the const overload rather than duplicating the switch -- the object is
			// non-const here by construction, so this hands back a legitimately mutable reference.
			return const_cast<std::vector<SD3D12UserShaderCBuffer>*>(
				static_cast<const CD3D12MaterialRenderer*>(this)->getStageBuffers(stage));
		}

		const std::vector<SD3D12UserShaderCBuffer>* CD3D12MaterialRenderer::getStageBuffers(E_D3D12_USER_CBV_STAGE stage) const
		{
			switch (stage)
			{
			case ED3D12UCS_VERTEX:   return &VSBuffers;
			case ED3D12UCS_PIXEL:    return &PSBuffers;
			case ED3D12UCS_GEOMETRY: return &GSBuffers;
			case ED3D12UCS_HULL:     return &HSBuffers;
			case ED3D12UCS_DOMAIN:   return &DSBuffers;
			default:                 return nullptr;
			}
		}

		s32 CD3D12MaterialRenderer::getConstantBufferID(const c8* name, E_SHADER_TYPE stage) const
		{
			const std::vector<SD3D12UserShaderCBuffer>* buffers = nullptr;
			if (stage == EST_VERTEX_SHADER)
				buffers = &VSBuffers;
			else if (stage == EST_PIXEL_SHADER)
				buffers = &PSBuffers;
			else if (stage == EST_GEOMETRY_SHADER)
				buffers = &GSBuffers;
			else if (stage == EST_HULL_SHADER)
				buffers = &HSBuffers;
			else if (stage == EST_DOMAIN_SHADER)
				buffers = &DSBuffers;
			else if (stage == EST_COMPUTE_SHADER)
				buffers = &CSBuffers;
			if (!buffers || !name)
				return -1;

			for (size_t i = 0; i < buffers->size(); ++i)
				if ((*buffers)[i].Name == name)
					return static_cast<s32>(i);
			return -1;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
