// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_D3D11_MATERIAL_RENDERER_H_INCLUDED__
#define __C_D3D11_MATERIAL_RENDERER_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_WINDOWS_

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_
#include "os.h"

#include "IGPUProgrammingServices.h"

#include "IMaterialRenderer.h"
#include "ID3D11MaterialRendererServices.h"
#include "SMaterialConstants.h"

#include <d3d11.h>
#include "CD3D11VertexDescriptor.h"
#include <vector>
#include <algorithm>

typedef struct _D3D11_SHADER_BUFFER_DESC D3D11_SHADER_BUFFER_DESC;

namespace irr
{
	namespace io
	{
		class IFileSystem;
	}

	namespace video
	{
		inline void logFormatError(HRESULT hr, irr::core::stringc msg);
		class IVideoDriver;
		class IShaderConstantSetCallBack;
		class IMaterialRenderer;
		class CD3D11VertexDeclaration;
		class CD3D11CallBridge;

		struct SShaderBuffer
		{
			SShaderBuffer()
				: data(NULL), name(""), size(-1)
			{
			}

			~SShaderBuffer()
			{
				os::Printer::log((irr::core::stringc("SShaderBuffer:") + name).c_str());
			}

			void AddRef()
			{
				if (data)
					data->AddRef();
			};

			void Release()
			{
				if (data)
					if (!data->Release())
					{
						delete this;
					}
			};

			// name of the buffer
			core::stringc name;

			// size in bytes
			s32 size;

			// size in bytes
			u32 bindPoint;

			// data on the gpu
			ID3D11Buffer* data;
		};

		struct SShader
		{
			SShader()
				: shader(NULL)
			{
				samplersUsed = 0;
				texturesUsed = 0;
				buffersUsed = 0;
				typedBuffersUsed = 0;
			}

			~SShader()
			{
				bufferArray.clear();
			}

			void AddRef()
			{
				const u32 size = bufferArray.size();

				for (u32 i = 0; i < size; ++i)
					bufferArray[i]->AddRef();

				if (shader)
					shader->AddRef();
			}

			void Release()
			{
				const u32 size = bufferArray.size();

				for (u32 i = 0; i < size; ++i)
				{
					bufferArray[i]->Release();
				}

				if (shader)
					if (!shader->Release())
					{
						delete this;
					}
			}
			//! Writes the values of a draw to the constant buffers.
			/** \param layout Those of this stage, in the order of bufferArray */
			void upload(ID3D11DeviceContext* context, const std::vector<SShaderConstantBuffer>& layout, const SMaterialConstants& values) const
			{
				for (size_t i = 0; i < bufferArray.size(); ++i)
				{
					D3D11_MAPPED_SUBRESOURCE mappedData;
					ZeroMemory(&mappedData, sizeof(D3D11_MAPPED_SUBRESOURCE));
					const HRESULT hr = context->Map(bufferArray[i]->data, 0, D3D11_MAP_WRITE_DISCARD, 0, &mappedData);
					if (FAILED(hr))
					{
						logFormatError(hr, core::stringc("Could not map constant buffer ") + bufferArray[i]->name);
						return;
					}
					memcpy(mappedData.pData, values.getData(layout[i]), layout[i].Size);
					context->Unmap(bufferArray[i]->data, 0);
				}
			}

			// constant buffers in the shader
			std::vector<SShaderBuffer*> bufferArray;

			//! The same by register, null where there is none
			std::vector<ID3D11Buffer*> buffs;
			//
			u32 samplersUsed;
			u32 texturesUsed;
			//! t# registers of a StructuredBuffer, ByteAddressBuffer or Buffer<T>; the last kind again apart.
			u32 buffersUsed;
			u32 typedBuffersUsed;
			u32 multisampledUsed = 0;	//!< The textures declared as Texture2DMS.
			bool StreamOutput = false;	//!< A geometry shader whose primitives are captured and never drawn.

			IUnknown* shader;

			irr::core::stringc Name;

			irr::core::stringc Code;
		};

		//! Class for using vertex and pixel shaders via HLSL with D3D11
		class CD3D11MaterialRenderer : public IMaterialRenderer
		{
		public:

			//! Public constructor
			CD3D11MaterialRenderer(ID3D11Device* device, video::IVideoDriver* driver, CD3D11CallBridge* bridgeCalls, s32& outMaterialTypeNr,
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
				const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName, E_GEOMETRY_SHADER_TYPE gsCompileTarget,
				scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType, u32 verticesOut, CD3D11VertexDescriptor* vertexTypeOut,				// Only for DirectX 11
				IShaderConstantSetCallBack* callback, IMaterialRenderer* baseRenderer, s32 userData, io::IFileSystem* fileSystem, E_GPU_SHADING_LANGUAGE ShadingLang);

			CD3D11MaterialRenderer(ID3D11Device* device, video::IVideoDriver* driver, CD3D11CallBridge* bridgeCalls, s32& outMaterialTypeNr,
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
				const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName, E_GEOMETRY_SHADER_TYPE gsCompileTarget,
				const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
				const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
				scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType, u32 verticesOut, CD3D11VertexDescriptor* vertexTypeOut,				// Only for DirectX 11
				IShaderConstantSetCallBack* callback, IMaterialRenderer* baseRenderer, s32 userData, io::IFileSystem* fileSystem, E_GPU_SHADING_LANGUAGE ShadingLang);

			CD3D11MaterialRenderer::CD3D11MaterialRenderer(ID3D11Device* device, video::IVideoDriver* driver, CD3D11CallBridge* bridgeCalls, s32& outMaterialTypeNr,
				const c8* computeShaderProgram, const c8* computeShaderEntryPointName, E_COMPUTE_SHADER_TYPE csCompileTarget,
				scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType, u32 verticesOut, CD3D11VertexDescriptor* vertexTypeOut,				// Only for DirectX 11
				IShaderConstantSetCallBack* callback, IMaterialRenderer* baseRenderer, s32 userData, io::IFileSystem* fileSystem, E_GPU_SHADING_LANGUAGE ShadingLang);
			//! Destructor
			virtual ~CD3D11MaterialRenderer();

			virtual bool OnRender(IMaterialRendererServices* service, IVertexDescriptor* vtxtype)_IRR_OVERRIDE_;

			virtual bool OnCompute(IMaterialRendererServices* service) _IRR_OVERRIDE_;



			virtual void OnSetMaterial(const video::SMaterial& material, const video::SMaterial& lastMaterial, bool resetAllRenderstates, video::IMaterialRendererServices* services)_IRR_OVERRIDE_;

			virtual void OnUnsetMaterial()_IRR_OVERRIDE_;

			bool isTransparent() const
			{
				return BaseRenderer ? BaseRenderer->isTransparent() : false;
			}

			//! The compiled shader that input layouts are made for, null if there is none.
			/** \param vtxtype That of the draw, as in OnRender() */
			virtual ID3D10Blob* getSignature(IVertexDescriptor* vtxtype) const { return buffer; }

			//! Whether the shaders are the engine's, which get the color of a vertex as it is: see CD3D11CallBridge::setInputLayout().
			bool isBuiltIn() const { return BuiltIn; }

			virtual std::shared_ptr<const SShaderConstantLayout> getConstantLayout() const override
			{
				return BuiltIn ? std::shared_ptr<const SShaderConstantLayout>() : Constants;
			}

		protected:
			CD3D11MaterialRenderer(ID3D11Device* device, video::IVideoDriver* driver, CD3D11CallBridge* bridgeCalls, IShaderConstantSetCallBack* callback, IMaterialRenderer* baseRenderer, io::IFileSystem* fileSystem = 0, s32 userData = 0);

			bool init(const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName, E_VERTEX_SHADER_TYPE vsCompileTarget,
				const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram = NULL, const c8* geometryShaderEntryPointName = NULL, E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_COUNT,
				const c8* hullShaderProgram = NULL, const c8* hullShaderEntryPointName = NULL, E_HULL_SHADER_TYPE hsCompileTarget = EHST_COUNT,
				const c8* domainShaderProgram = NULL, const c8* domainShaderEntryPointName = NULL, E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_COUNT,
				const c8* computeShaderProgram = NULL, const c8* computeShaderEntryPointName = NULL, E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_COUNT);

			bool createShader(const char* code, const char* entryPointName, const char* targetName, UINT flags, E_SHADER_TYPE type);

			SShaderBuffer* createConstantBuffer(D3D11_SHADER_BUFFER_DESC& bufferDesc, E_SHADER_TYPE  type);

			void createResources(ID3D10Blob* program, E_SHADER_TYPE type);

			//! Sets the constants and binds the shaders. Writes to no member: other contexts may draw meanwhile.
			/** \param stages Null where there is no shader, by E_SHADER_TYPE
			\param layout Of their constants */
			bool render(IMaterialRendererServices* service, IVertexDescriptor* vtxtype, SShader* const* stages,
				const std::shared_ptr<SShaderConstantLayout>& layout);

			//! The part that a dispatch has as well.
			void setConstants(ID3D11MaterialRendererServices* service, SShader* const* stages, const std::shared_ptr<SShaderConstantLayout>& layout);

			void addMacros(core::array<D3D_SHADER_MACRO>& macroArray);

			bool compileShader(LPCVOID pSrcData, SIZE_T SrcDataSize, LPCSTR pSourceName, const D3D_SHADER_MACRO* pDefines, ID3DInclude* pInclude,
				LPCSTR pEntrypoint, LPCSTR pTarget, UINT Flags1, UINT Flags2, ID3DBlob** ppCode);

			E_GPU_SHADING_LANGUAGE Lang;

			// DX 11 objects
			ID3D11Device* Device;
			ID3D11DeviceContext* Context;

			IShaderConstantSetCallBack* CallBack;
			// Irrlicht objects
			IVideoDriver* Driver;
			IMaterialRenderer* BaseRenderer;

			s32 UserData;

			ID3D10Blob* buffer;

			ID3DInclude* includer;

			SShader* shaders[EST_COUNT];

			//! Of the shaders above, made by init()
			std::shared_ptr<SShaderConstantLayout> Constants;

			//! Whether the engine sets all the constants, and an application can not.
			bool BuiltIn = false;

			CD3D11CallBridge* BridgeCalls;

			CD3D11VertexDescriptor* StreamOutputFormat;
		};
	} // end namespace video
} // end namespace irr

#endif
#endif
#endif