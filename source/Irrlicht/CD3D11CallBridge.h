#ifndef __C_DIRECTX11_CALLBRIDGE_H_INCLUDED__
#define __C_DIRECTX11_CALLBRIDGE_H_INCLUDED__

#include "IrrCompileConfig.h"

#ifdef _IRR_WINDOWS_

#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include "CD3D11MaterialRenderer.h"
#include "irrMap.h"
#include <map>
#include <utility>
#include <d3d11_3.h>

struct ID3D11DeviceContext;
struct ID3D11Device;

namespace irr
{
	namespace video
	{
		//! D3D11_BLEND_DESC plus the 11.1+ state that travels with it: a logic op (through
		//! ID3D11Device1::CreateBlendState1) and the OMSetBlendState() sample mask. The compare
		//! operators memcmp the whole struct, so every byte is set by reset().
		struct SD3D11_BLEND_DESC : public D3D11_BLEND_DESC
		{
			//! SMaterial::LogicOp, applied to every target; BlendEnable is forced off with it.
			BOOL LogicOpEnable;
			D3D11_LOGIC_OP LogicOp;
			//! SMaterial::SampleMask.
			UINT SampleMask;

			SD3D11_BLEND_DESC()
			{
				reset();
			}

			inline bool operator==(const SD3D11_BLEND_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_BLEND_DESC)) == 0;
			}

			inline bool operator!=(const SD3D11_BLEND_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_BLEND_DESC)) != 0;
			}

			inline bool operator<(const SD3D11_BLEND_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_BLEND_DESC)) < 0;
			}

			inline void reset()
			{
				LogicOpEnable = FALSE;
				LogicOp = D3D11_LOGIC_OP_NOOP;
				SampleMask = 0xffffffffu;
				AlphaToCoverageEnable = false;
				IndependentBlendEnable = false;
				RenderTarget[0].BlendEnable = false;
				RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
				RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
				RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
				RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
				RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
				RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
				RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
				memcpy(&RenderTarget[1], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
				memcpy(&RenderTarget[2], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
				memcpy(&RenderTarget[3], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
				memcpy(&RenderTarget[4], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
				memcpy(&RenderTarget[5], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
				memcpy(&RenderTarget[6], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
				memcpy(&RenderTarget[7], &RenderTarget[0], sizeof(D3D11_RENDER_TARGET_BLEND_DESC));
			}
		};

		// Rasterizer
		struct SD3D11_RASTERIZER_DESC : public D3D11_RASTERIZER_DESC
		{
			//! SMaterial::ConservativeRaster, through ID3D11Device3::CreateRasterizerState2.
			BOOL ConservativeRaster;
			//! Samples of a pass without a target, through the same call; 0 for those of the targets.
			UINT ForcedSampleCount;

			SD3D11_RASTERIZER_DESC()
			{
				reset();
			}

			inline bool operator==(const SD3D11_RASTERIZER_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_RASTERIZER_DESC)) == 0;
			}

			inline bool operator!=(const SD3D11_RASTERIZER_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_RASTERIZER_DESC)) != 0;
			}

			inline bool operator<(const SD3D11_RASTERIZER_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_RASTERIZER_DESC)) < 0;
			}

			inline void reset()
			{
				ConservativeRaster = FALSE;
				ForcedSampleCount = 0;
				FillMode = D3D11_FILL_SOLID;
				CullMode = D3D11_CULL_BACK;
				FrontCounterClockwise = false;
				DepthBias = 0;
				DepthBiasClamp = 0;
				SlopeScaledDepthBias = 0;
				DepthClipEnable = true;
				ScissorEnable = false;
				MultisampleEnable = false;
				AntialiasedLineEnable = false;
			}
		};

		// Depth stencil
		struct SD3D11_DEPTH_STENCIL_DESC : public D3D11_DEPTH_STENCIL_DESC
		{
			SD3D11_DEPTH_STENCIL_DESC()
			{
				reset();
			}

			inline bool operator==(const SD3D11_DEPTH_STENCIL_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_DEPTH_STENCIL_DESC)) == 0;
			}

			inline bool operator!=(const SD3D11_DEPTH_STENCIL_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_DEPTH_STENCIL_DESC)) != 0;
			}

			inline bool operator<(const SD3D11_DEPTH_STENCIL_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_DEPTH_STENCIL_DESC)) < 0;
			}

			inline bool operator>(const SD3D11_DEPTH_STENCIL_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_DEPTH_STENCIL_DESC)) > 0;
			}

			inline void reset()
			{
				DepthEnable = true;
				DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
				DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
				StencilEnable = false;
				StencilReadMask = D3D11_DEFAULT_STENCIL_READ_MASK;
				StencilWriteMask = D3D11_DEFAULT_STENCIL_WRITE_MASK;
				FrontFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
				FrontFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
				FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
				FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
				BackFace.StencilFailOp = D3D11_STENCIL_OP_KEEP;
				BackFace.StencilDepthFailOp = D3D11_STENCIL_OP_KEEP;
				BackFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
				BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
			}
		};

		// Samplers
		struct SD3D11_SAMPLER_DESC : public D3D11_SAMPLER_DESC
		{
			SD3D11_SAMPLER_DESC()
			{
				reset();
			}

			inline bool operator==(const SD3D11_SAMPLER_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_SAMPLER_DESC)) == 0;
			}

			inline bool operator!=(const SD3D11_SAMPLER_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_SAMPLER_DESC)) != 0;
			}

			inline bool operator<(const SD3D11_SAMPLER_DESC& other) const
			{
				return memcmp(this, &other, sizeof(SD3D11_SAMPLER_DESC)) < 0;
			}

			inline void reset()
			{
				Filter = D3D11_FILTER_ANISOTROPIC;
				AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
				AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
				AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
				MipLODBias = 0;
				MaxAnisotropy = 16;
				ComparisonFunc = D3D11_COMPARISON_NEVER;
				for (u32 i = 0; i < 4; ++i)
					BorderColor[i] = 0.0f;
				MinLOD = 0.0f;
				MaxLOD = D3D11_FLOAT32_MAX;
			}
		};

		class CD3D11VertexDeclaration;
		class CD3D11Driver;
		class IVertexDescriptor;

		//! This bridge between Irlicht pseudo DX calls and true DX calls.
		class CD3D11CallBridge
		{
		public:
			CD3D11CallBridge(ID3D11Device* device, CD3D11Driver* driver, ID3D11DeviceContext* explicitContext = 0);
			~CD3D11CallBridge();

			//! By register, from b0. The context keeps none beyond `count` that a shader of now reads.
			void setConstantBuffers(E_SHADER_TYPE stage, ID3D11Buffer* const* buffers, u32 count);
			void setVertexShader(SShader* shader);
			void setPixelShader(SShader* shader);
			void setGeometryShader(SShader* shader);
			void setHullShader(SShader* shader);
			void setDomainShader(SShader* shader);
			void setComputeShader(SShader* shader);

			void setBlendState(const SD3D11_BLEND_DESC& BlendDesc, const SColorf& constant);
			void setDepthStencilState(const SD3D11_DEPTH_STENCIL_DESC& depthStencilDesc, u8 stencilRef);
			//! ScissorEnable follows setScissors().
			void setRasterizerState(const SD3D11_RASTERIZER_DESC& rasterizerDesc);

			void setShaderResources(SD3D11_SAMPLER_DESC SamplerDesc[MATERIAL_MAX_TEXTURES], ITexture* shaderViews[MATERIAL_MAX_TEXTURES]);
			//! Forget a cached texture binding, so the next material set rebinds it.
			//! Of the texture and all its views: the context no longer has what the cache says.
			void invalidateTextureBinding(ITexture* texture);

			//! Takes the texture and all its views out of every shader slot, before it becomes an output.
			void unbindTexture(ITexture* texture);
			//! Same, on every live bridge (immediate and deferred). Call before destroying a texture:
			//! the cache holds raw pointers, so a freed one is dereferenced on the next draw.
			static void invalidateTextureBindingEverywhere(ITexture* texture);
			void setPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY top);
			void setInputLayout(IVertexDescriptor* vtxDescriptor, IMaterialRenderer* r);

			//! True if a vertex shader is currently bound. Diagnostic seam: a draw with none is what
			//! the debug layer reports as DEVICE_DRAW_VERTEX_SHADER_NOT_SET, a call too late to trace.
			bool hasVertexShader() const { return shaders[EST_VERTEX_SHADER] != 0; }

			//! The slots of `multisampled`, one bit each, where the shader of a stage declares the other kind of texture.
			u32 getMultisampleMismatch(E_SHADER_TYPE stage, u32 multisampled) const
			{
				return shaders[stage] ? (shaders[stage]->multisampledUsed ^ multisampled) & shaders[stage]->texturesUsed : 0;
			}

			//! True for a material whose primitives go to stream output buffers and nowhere else.
			bool hasStreamOutputShader() const
			{
				return shaders[EST_GEOMETRY_SHADER] != 0 && shaders[EST_GEOMETRY_SHADER]->StreamOutput;
			}

			//! True if both tessellation stages are bound. D3D11 then requires a patch topology.
			bool hasTessellationStages() const
			{
				return shaders[EST_HULL_SHADER] != 0 && shaders[EST_DOMAIN_SHADER] != 0;
			}

			ID3D11SamplerState* getSamplerState(u32 idx);

			//! Compute shader resources were set on the context directly, over the material's: the next
			//! compute material binds its own again.
			void forgetComputeTextures(u32 count);

			//! Takes the buffers of the last draw off the graphics stages: they may be written next.
			void unbindBuffers();

			void setViewPorts(const D3D11_VIEWPORT* viewports, u32 count);
			//! One per viewport; none switches the scissor test off.
			void setScissors(const D3D11_RECT* scissors, u32 count);

			//! Drop every cached binding so the next setter re-issues its D3D call. Use after
			//! FinishCommandList/ExecuteCommandList, which reset real state behind this cache's back.
			void invalidateCache();

			//! Force depth-stencil/blend/rasterizer/viewport/topology/input-layout back onto the device from this bridge's own cache -- needed after ExecuteCommandList, which changes real state without going through these setters. Deliberately excludes shaders/textures/samplers -- see the .cpp.
			void forceReapplyAll();

		private:
			//! Synchronise le cache d'etat avec le device au demarrage (voir le .cpp : sans cela le
			//! cache pretend detenir des etats que le device n'a jamais recus).
			void applyInitialStates();

			//! Binds what a stage does not have yet out of the given slots of the current textures and
			//! samplers. Every stage has bindings of its own, and one without a shader gets none, so what
			//! changed since the last material says nothing about what a stage still holds.
			void bindResources(E_SHADER_TYPE stage, const SShader* shader, u32 textures, u32 samplers);
			//! What the shader declares as a buffer: the driver's graphics slots, not the material's textures.
			void bindBuffers(E_SHADER_TYPE stage, const SShader* shader);

			ID3D11DeviceContext* Context;
			ID3D11Device* Device;
			//! Device1 creates the logic-op blend states, Device3 the conservative rasterizer
			//! states; null on an older runtime, and the flags are then ignored.
			ID3D11Device1* Device1;
			ID3D11Device3* Device3;
			CD3D11Driver* Driver;

			SShader* shaders[EST_COUNT];
			ID3D11Buffer* ConstantBuffers[EST_COUNT][D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT];

			//! What the context has in each stage. UnknownTexture: changed behind this cache.
			ITexture* StageTextures[EST_COUNT][MATERIAL_MAX_TEXTURES];
			bool HoldsBuffers = false; //!< a graphics stage does; its StageTextures say UnknownTexture
			ID3D11SamplerState* StageSamplers[EST_COUNT][MATERIAL_MAX_TEXTURES];

			SD3D11_DEPTH_STENCIL_DESC DepthStencilDesc;
			u8 StencilRef = 0;
			core::map<SD3D11_DEPTH_STENCIL_DESC, ID3D11DepthStencilState*> DepthStencilMap;

			SD3D11_BLEND_DESC BlendDesc;
			SColorf BlendConstant;
			core::map<SD3D11_BLEND_DESC, ID3D11BlendState*> BlendMap;

			ITexture* CurrentTextures[MATERIAL_MAX_TEXTURES];
			u32 CurrentMultisampled;	//!< One bit per CurrentTextures with getNumMultiSamples().
			ID3D11SamplerState* SamplerStates[MATERIAL_MAX_TEXTURES];
			SD3D11_SAMPLER_DESC SamplerDesc[MATERIAL_MAX_TEXTURES];
			core::map<SD3D11_SAMPLER_DESC, ID3D11SamplerState*> SamplerMap;

			SD3D11_RASTERIZER_DESC RasterizerDesc;
			core::map<SD3D11_RASTERIZER_DESC, ID3D11RasterizerState*> RasterizerMap;

			ID3D11InputLayout* InputLayout;

			D3D11_PRIMITIVE_TOPOLOGY Topology;

			IVertexDescriptor* VtxDescriptor;
			size_t StepRateHash = 0;
			//! By vertex descriptor, its step rates and shader byte code: a layout holds the offsets of one vertex type.
			std::map<std::tuple<IVertexDescriptor*, size_t, void*>, ID3D11InputLayout*> LayoutMap;
			void* ShaderByteCode;
			size_t ShaderByteCodeSize;

			//! 0: unknown, the next setViewPorts() goes through.
			u32 ViewportCount = 0;
			D3D11_VIEWPORT Viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
			u32 ScissorCount = 0;
			D3D11_RECT Scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		};

	}
}

#endif
#endif
#endif