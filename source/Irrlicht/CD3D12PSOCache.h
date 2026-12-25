// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Cache of Pipeline State Objects, keyed on everything that determines a PSO in D3D12
// (shader bytecode, root signature, blend, depth/stencil, rasterizer, input layout, render
// target formats). Generic - not tied to any particular material system.

#ifndef __C_D3D12_PSO_CACHE_H_INCLUDED__
#define __C_D3D12_PSO_CACHE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3d12.h>
#include <wrl/client.h>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include "CPipelineCacheFile.h"

namespace irr
{
	namespace video
	{
		using Microsoft::WRL::ComPtr;

		//! Everything that determines an ID3D12PipelineState. Two draws with an equal SPSOKey
		//! can reuse the same PSO.
		struct SPSOKey
		{
			size_t VSHash = 0;
			size_t PSHash = 0;
			//! 0 if no geometry shader. StreamOutputHash is independent: non-zero only for a pure
			//! stream-output GS, which needs a distinct PSO from the same blob rasterizing normally.
			size_t GSHash = 0;
			size_t StreamOutputHash = 0;
			//! 0 if no tessellation. HS/DS only ever exist together, so both or neither.
			size_t HSHash = 0;
			size_t DSHash = 0;
			//! Hash of the ID3D12RootSignature* the PSO is created against. Part of the key because
			//! a PSO embeds its root signature and materials no longer share one; safe to compare by
			//! pointer since getOrCreateRootSignature() deduplicates by layout.
			size_t RootSignatureHash = 0;
			//! None: opaque. AlphaBlend: EMT_TRANSPARENT_ALPHA_CHANNEL/VERTEX_ALPHA. AddColor:
			//! EMT_TRANSPARENT_ADD_COLOR. Custom: factors from SMaterial::MaterialTypeParam, see
			//! CD3D12Driver::buildPSOKeyFromMaterial().
			enum class EBlendMode { None, AlphaBlend, AddColor, Custom };
			EBlendMode BlendMode = EBlendMode::None;
			//! RGB factors are read for Custom only; the alpha factors for every blend mode. Separate RGB/alpha
			//! fields because D3D12 validation rejects the "_COLOR" D3D12_BLEND values on
			//! SrcBlendAlpha/DestBlendAlpha, see CD3D12Driver::getD3D12BlendFactor().
			D3D12_BLEND CustomSrcBlend = D3D12_BLEND_ONE;
			D3D12_BLEND CustomDestBlend = D3D12_BLEND_ZERO;
			D3D12_BLEND CustomSrcBlendAlpha = D3D12_BLEND_ONE;
			D3D12_BLEND CustomDestBlendAlpha = D3D12_BLEND_ZERO;
			D3D12_BLEND_OP CustomBlendOp = D3D12_BLEND_OP_ADD;
			D3D12_BLEND_OP CustomBlendOpAlpha = D3D12_BLEND_OP_ADD;
			bool DepthTestEnable = true;
			bool DepthWriteEnable = true;
			//! Defaults to GREATER to match SMaterial's ECFN_GREATER and this fork's inverted depth
			//! convention (see CD3D12Driver::clearZBuffer()).
			D3D12_COMPARISON_FUNC DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
			D3D12_CULL_MODE CullMode = D3D12_CULL_MODE_BACK;
			D3D12_FILL_MODE FillMode = D3D12_FILL_MODE_SOLID;
			D3D12_PRIMITIVE_TOPOLOGY_TYPE TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			//! The highest index cuts an indexed strip, as it always does on D3D11.
			D3D12_INDEX_BUFFER_STRIP_CUT_VALUE StripCut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
			//! Up to D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT targets; single-target callers only
			//! need RTVFormats[0].
			UINT NumRenderTargets = 1;
			DXGI_FORMAT RTVFormats[8] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN,
				DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN };
			DXGI_FORMAT DSVFormat = DXGI_FORMAT_D32_FLOAT;
			//! Must match SampleDesc.Count of every RTV/DSV bound by OMSetRenderTargets() at draw time.
			UINT SampleCount = 1;
			size_t InputLayoutHash = 0;

			//! SMaterial::Stencil, or the shadow volume passes. The reference value is set per draw.
			bool StencilEnable = false;
			UINT8 StencilReadMask = 0xFF;
			UINT8 StencilWriteMask = 0xFF;
			D3D12_DEPTH_STENCILOP_DESC StencilFront = { D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP,
				D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
			D3D12_DEPTH_STENCILOP_DESC StencilBack = StencilFront;
			bool writesStencil() const
			{
				auto writes = [](const D3D12_DEPTH_STENCILOP_DESC& face)
				{
					return face.StencilFailOp != D3D12_STENCIL_OP_KEEP || face.StencilDepthFailOp != D3D12_STENCIL_OP_KEEP ||
						face.StencilPassOp != D3D12_STENCIL_OP_KEEP;
				};
				return StencilEnable && StencilWriteMask && (writes(StencilFront) || writes(StencilBack));
			}
			bool writesDepth() const { return DepthTestEnable && DepthWriteEnable; }

			UINT8 RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

			//! CNullDriver::getPolygonOffset().
			INT DepthBias = 0;
			FLOAT SlopeScaledDepthBias = 0.0f;
			FLOAT DepthBiasClamp = 0.0f;
			//! SMaterial::DepthClamp.
			bool DepthClamp = false;
			//! SMaterial::DepthBoundsMin/Max ask for the test. The limits are set per draw.
			bool DepthBounds = false;
			//! VSHash is that of the mesh shader, HSHash that of the amplification shader. No input layout.
			bool Mesh = false;
			//! CNullDriver::getViewCount() of the ViewMask of the pass, 0 without one. View n draws to slice n.
			UINT8 ViewCount = 0;
			//! Of what is known when a shader is registered.
			u64 getShadersHash() const
			{
				const u64 parts[] = { VSHash, PSHash, GSHash, HSHash, DSHash, RootSignatureHash };
				return hashPipelineBytes(parts, sizeof(parts));
			}
			//! Whether D3D12_GRAPHICS_PIPELINE_STATE_DESC lacks something of this pipeline.
			bool needsStream() const { return DepthBounds || Mesh || ViewCount; }

			//! SMaterial::AntiAliasing & EAAM_ALPHA_TO_COVERAGE, as CD3D11Driver::setBasicRenderStates().
			bool AlphaToCoverage = false;
			//! Rasterizer MultisampleEnable: -1 follows SampleCount > 1, 0/1 force it. Same as D3D11.
			INT8 MultisampleEnable = -1;
			//! Rasterizer AntialiasedLineEnable (SMaterial::AntiAliasing & EAAM_LINE_SMOOTH).
			bool AntialiasedLine = false;

			//! SMaterial::LogicOp: replaces blending on every target when enabled.
			bool LogicOpEnable = false;
			D3D12_LOGIC_OP LogicOp = D3D12_LOGIC_OP_NOOP;
			//! SMaterial::ConservativeRaster.
			bool ConservativeRaster = false;
			//! SMaterial::SampleMask, D3D12_GRAPHICS_PIPELINE_STATE_DESC::SampleMask.
			UINT SampleMask = UINT_MAX;

			//! Per-target blend of an MRT draw, from SMaterial::setTargetBlend() or else the IRenderTarget
			//! entries of setRenderTarget(array). Bit i of TargetOverrideMask set means RenderTarget[i] takes the
			//! fields below instead of the material blend (IndependentBlendEnable goes TRUE); bit 0
			//! is never set, the first target follows the material as on D3D11.
			UINT8 TargetOverrideMask = 0;
			BOOL TargetBlendEnable[8] = {};
			D3D12_BLEND TargetSrcBlend[8] = { D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE,
				D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE };
			D3D12_BLEND TargetDestBlend[8] = { D3D12_BLEND_ZERO, D3D12_BLEND_ZERO, D3D12_BLEND_ZERO, D3D12_BLEND_ZERO,
				D3D12_BLEND_ZERO, D3D12_BLEND_ZERO, D3D12_BLEND_ZERO, D3D12_BLEND_ZERO };
			D3D12_BLEND TargetSrcBlendAlpha[8] = {};
			D3D12_BLEND TargetDestBlendAlpha[8] = {};
			D3D12_BLEND_OP TargetBlendOp[8] = {};
			D3D12_BLEND_OP TargetBlendOpAlpha[8] = {};
			UINT8 TargetWriteMask[8] = {};
			//! CNullDriver::combineColorMasks(): what a render pass and SMaterial::TargetColorMask let through of the
			//! write masks above.
			UINT PassColorMask = 0xffffffff;

			bool operator==(const SPSOKey& other) const
			{
				if (TargetOverrideMask != other.TargetOverrideMask)
					return false;
				for (UINT i = 0; i < 8; ++i)
				{
					if (!(TargetOverrideMask & (1u << i)))
						continue;
					if (TargetBlendEnable[i] != other.TargetBlendEnable[i] ||
						TargetSrcBlend[i] != other.TargetSrcBlend[i] ||
						TargetDestBlend[i] != other.TargetDestBlend[i] ||
						TargetSrcBlendAlpha[i] != other.TargetSrcBlendAlpha[i] ||
						TargetDestBlendAlpha[i] != other.TargetDestBlendAlpha[i] ||
						TargetBlendOp[i] != other.TargetBlendOp[i] ||
						TargetBlendOpAlpha[i] != other.TargetBlendOpAlpha[i] ||
						TargetWriteMask[i] != other.TargetWriteMask[i])
						return false;
				}
				return PassColorMask == other.PassColorMask && VSHash == other.VSHash && PSHash == other.PSHash &&
					AlphaToCoverage == other.AlphaToCoverage &&
					MultisampleEnable == other.MultisampleEnable && AntialiasedLine == other.AntialiasedLine &&
					LogicOpEnable == other.LogicOpEnable && LogicOp == other.LogicOp &&
					ConservativeRaster == other.ConservativeRaster && SampleMask == other.SampleMask &&
					GSHash == other.GSHash && StreamOutputHash == other.StreamOutputHash &&
					HSHash == other.HSHash && DSHash == other.DSHash &&
					RootSignatureHash == other.RootSignatureHash &&
					BlendMode == other.BlendMode &&
					CustomSrcBlend == other.CustomSrcBlend &&
					CustomDestBlend == other.CustomDestBlend &&
					CustomSrcBlendAlpha == other.CustomSrcBlendAlpha &&
					CustomDestBlendAlpha == other.CustomDestBlendAlpha &&
					CustomBlendOp == other.CustomBlendOp &&
					CustomBlendOpAlpha == other.CustomBlendOpAlpha &&
					DepthTestEnable == other.DepthTestEnable &&
					DepthWriteEnable == other.DepthWriteEnable &&
					DepthFunc == other.DepthFunc &&
					CullMode == other.CullMode && FillMode == other.FillMode &&
					TopologyType == other.TopologyType && StripCut == other.StripCut &&
					NumRenderTargets == other.NumRenderTargets &&
					std::equal(std::begin(RTVFormats), std::end(RTVFormats), std::begin(other.RTVFormats)) &&
					DSVFormat == other.DSVFormat &&
					SampleCount == other.SampleCount &&
					InputLayoutHash == other.InputLayoutHash &&
					StencilEnable == other.StencilEnable &&
					StencilReadMask == other.StencilReadMask &&
					StencilWriteMask == other.StencilWriteMask &&
					memcmp(&StencilFront, &other.StencilFront, sizeof(StencilFront)) == 0 &&
					memcmp(&StencilBack, &other.StencilBack, sizeof(StencilBack)) == 0 &&
					RenderTargetWriteMask == other.RenderTargetWriteMask &&
					DepthBias == other.DepthBias &&
					SlopeScaledDepthBias == other.SlopeScaledDepthBias &&
					DepthBiasClamp == other.DepthBiasClamp && DepthClamp == other.DepthClamp &&
					DepthBounds == other.DepthBounds && Mesh == other.Mesh &&
					ViewCount == other.ViewCount;
			}

			//! Combines all fields; equal keys have equal hashes, the caches compare the keys themselves.
			size_t computeHash() const
			{
				size_t h = VSHash;
				auto combine = [&h](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
				combine(PSHash);
				combine(GSHash);
				combine(StreamOutputHash);
				combine(HSHash);
				combine(DSHash);
				combine(RootSignatureHash);
				combine(static_cast<size_t>(BlendMode));
				combine(static_cast<size_t>(CustomSrcBlend));
				combine(static_cast<size_t>(CustomDestBlend));
				combine(static_cast<size_t>(CustomSrcBlendAlpha));
				combine(static_cast<size_t>(CustomDestBlendAlpha));
				combine(static_cast<size_t>(CustomBlendOp));
				combine(static_cast<size_t>(CustomBlendOpAlpha));
				combine(static_cast<size_t>(DepthTestEnable));
				combine(static_cast<size_t>(DepthWriteEnable));
				combine(static_cast<size_t>(DepthFunc));
				combine(static_cast<size_t>(CullMode));
				combine(static_cast<size_t>(FillMode));
				combine(static_cast<size_t>(TopologyType));
				combine(static_cast<size_t>(StripCut));
				combine(static_cast<size_t>(NumRenderTargets));
				for (UINT i = 0; i < 8; ++i)
					combine(static_cast<size_t>(RTVFormats[i]));
				combine(static_cast<size_t>(DSVFormat));
				combine(static_cast<size_t>(SampleCount));
				combine(InputLayoutHash);
				combine(static_cast<size_t>(StencilEnable));
				combine(static_cast<size_t>(StencilReadMask));
				combine(static_cast<size_t>(StencilWriteMask));
				for (const D3D12_DEPTH_STENCILOP_DESC* face : { &StencilFront, &StencilBack })
				{
					combine(static_cast<size_t>(face->StencilFailOp));
					combine(static_cast<size_t>(face->StencilDepthFailOp));
					combine(static_cast<size_t>(face->StencilPassOp));
					combine(static_cast<size_t>(face->StencilFunc));
				}
				combine(static_cast<size_t>(RenderTargetWriteMask));
				combine(static_cast<size_t>(DepthBias));
				// static_cast<size_t> on a negative FLOAT is UB - go through a same-width signed int.
				combine(static_cast<size_t>(*reinterpret_cast<const INT32*>(&SlopeScaledDepthBias)));
				combine(static_cast<size_t>(*reinterpret_cast<const INT32*>(&DepthBiasClamp)));
				combine(static_cast<size_t>(DepthClamp));
				combine(static_cast<size_t>(DepthBounds));
				combine(static_cast<size_t>(Mesh));
				combine(static_cast<size_t>(ViewCount));
				combine(static_cast<size_t>(AlphaToCoverage));
				combine(static_cast<size_t>(MultisampleEnable + 1));
				combine(static_cast<size_t>(AntialiasedLine));
				combine(static_cast<size_t>(LogicOpEnable));
				combine(static_cast<size_t>(LogicOp));
				combine(static_cast<size_t>(ConservativeRaster));
				combine(static_cast<size_t>(SampleMask));
				combine(static_cast<size_t>(PassColorMask));
				combine(static_cast<size_t>(TargetOverrideMask));
				for (UINT i = 0; i < 8; ++i)
				{
					if (!(TargetOverrideMask & (1u << i)))
						continue;
					combine(static_cast<size_t>(TargetBlendEnable[i]));
					combine(static_cast<size_t>(TargetSrcBlend[i]));
					combine(static_cast<size_t>(TargetDestBlend[i]));
					combine(static_cast<size_t>(TargetSrcBlendAlpha[i]));
					combine(static_cast<size_t>(TargetDestBlendAlpha[i]));
					combine(static_cast<size_t>(TargetBlendOp[i]));
					combine(static_cast<size_t>(TargetBlendOpAlpha[i]));
					combine(static_cast<size_t>(TargetWriteMask[i]));
				}
				return h;
			}
		};

		//! Hashes an input layout for SPSOKey::InputLayoutHash.
		size_t hashInputLayout(const D3D12_INPUT_ELEMENT_DESC* elements, UINT count);

		class CD3D12PipelineLibrary;
		struct SD3D12PipelineInputs;

		//! The description of the pipeline `key` stands for, all but what needsStream() is about. Points into `inputs`.
		void fillD3D12PipelineDesc(D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc, const SPSOKey& key,
			const SD3D12PipelineInputs& inputs);

		//! The PSOs one context draws with, looked up on every draw without a lock. Whatever is missing
		//! comes from the CD3D12PipelineLibrary all contexts share.
		class CD3D12PSOCache
		{
		public:
			//! Returns the existing PSO for this key, or gets one from the library (blocking when it has
			//! to be compiled). Returns nullptr on failure (already logged).
			ID3D12PipelineState* getOrCreate(CD3D12PipelineLibrary& library, const SPSOKey& key,
				const SD3D12PipelineInputs& inputs);

			void clear() { Cache.clear(); }
			size_t size() const { return Cache.size(); }

		private:
			struct SEntry
			{
				SPSOKey Key;
				std::vector<D3D12_INPUT_ELEMENT_DESC> Layout; //!< SemanticName is the caller's static string.
				ComPtr<ID3D12PipelineState> PSO;
			};
			//! By SPSOKey::computeHash(); more than one entry only when two keys collide.
			std::unordered_map<size_t, std::vector<SEntry>> Cache;
		};

	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
