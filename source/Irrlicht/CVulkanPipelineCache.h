// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Cache of graphics pipelines, keyed on everything that determines a VkPipeline (shader modules,
// pipeline layout, blend, depth/stencil, rasterization, vertex input, attachment formats), plus the
// layout caches those pipelines are built against. Generic - not tied to any material system.

#ifndef __C_VULKAN_PIPELINE_CACHE_H_INCLUDED__
#define __C_VULKAN_PIPELINE_CACHE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "irrTypes.h"
#include "CVulkanHelpers.h"
#include "CPipelineCacheFile.h"
#include <vector>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <mutex>

namespace irr
{
	namespace video
	{
		//! Descriptor set holding the driver's own uniforms. Sets 0..3 belong to user shaders, which are
		//! authored for D3D11 and declare "register(bN)" - register space 0..3, one space per set once
		//! compiled to SPIR-V. Same split, for the same reason, as the DriverConstantRegisterSpace
		//! CD3D12MaterialRenderer.h documents: a shared set would overlap and fail pipeline creation.
		static const u32 DriverDescriptorSet = 4;

		//! Sets 0..3, so also the value of DriverDescriptorSet. A pipeline layout has no holes: callers
		//! pass an empty (zero-binding) layout for every user set a given shader leaves unused.
		static const u32 MaxUserDescriptorSets = 4;

		//! Hashes a Vulkan handle for the key fields below - a pointer on 64-bit builds, a uint64_t
		//! elsewhere, hence the two overloads.
#if defined(VK_USE_64_BIT_PTR_DEFINES) && VK_USE_64_BIT_PTR_DEFINES == 1
		inline size_t vulkanHandleHash(const void* handle)
		{
			return reinterpret_cast<size_t>(handle);
		}
#else
		inline size_t vulkanHandleHash(u64 handle)
		{
			return static_cast<size_t>(handle ^ (handle >> 32));
		}
#endif

		//! Everything that determines a VkPipeline. Two draws with an equal SVulkanPipelineKey can
		//! reuse the same pipeline.
		struct SVulkanPipelineKey
		{
			//! vulkanHandleHash() of the VkShaderModule, not a hash of the SPIR-V: a module is created
			//! once per shader and lives as long as the material owning it, so the handle identifies it.
			size_t VSHash = 0;
			size_t PSHash = 0;
			size_t GSHash = 0; //!< 0 if no geometry shader.
			//! 0 if no tessellation. HS/DS only ever exist together, so both or neither.
			size_t HSHash = 0;
			size_t DSHash = 0;
			//! Hash of the VkPipelineLayout the pipeline is created against. Part of the key because a
			//! pipeline embeds its layout and materials no longer share one; safe to compare by handle
			//! since getOrCreatePipelineLayout() deduplicates by set layouts + push constant range.
			size_t PipelineLayoutHash = 0;
			//! None: opaque. AlphaBlend: EMT_TRANSPARENT_ALPHA_CHANNEL/VERTEX_ALPHA. AddColor:
			//! EMT_TRANSPARENT_ADD_COLOR. Custom: factors decoded from SMaterial::MaterialTypeParam.
			enum class EBlendMode { None, AlphaBlend, AddColor, Custom };
			EBlendMode BlendMode = EBlendMode::None;
			//! Only meaningful when BlendMode == Custom. Colour and alpha carry separate factors: the
			//! "_COLOR" factors are not accepted on the alpha slot.
			VkBlendFactor CustomSrcColorFactor = VK_BLEND_FACTOR_ONE;
			VkBlendFactor CustomDstColorFactor = VK_BLEND_FACTOR_ZERO;
			VkBlendFactor CustomSrcAlphaFactor = VK_BLEND_FACTOR_ONE;
			VkBlendFactor CustomDstAlphaFactor = VK_BLEND_FACTOR_ZERO;
			VkBlendOp CustomBlendOp = VK_BLEND_OP_ADD;
			VkBlendOp CustomAlphaBlendOp = VK_BLEND_OP_ADD;
			bool DepthTestEnable = true;
			bool DepthWriteEnable = true;
			//! Defaults to GREATER to match SMaterial's ECFN_GREATER and this fork's inverted depth
			//! convention (near plane at 1.0, far at 0.0).
			VkCompareOp DepthCompareOp = VK_COMPARE_OP_GREATER;
			VkCullModeFlags CullMode = VK_CULL_MODE_BACK_BIT;
			//! Irrlicht winds front faces clockwise, unlike Vulkan's counter-clockwise default.
			VkFrontFace FrontFace = VK_FRONT_FACE_CLOCKWISE;
			VkPolygonMode PolygonMode = VK_POLYGON_MODE_FILL;
			//! The full topology, not a class of them: unlike D3D12, Vulkan bakes list/strip/fan in.
			VkPrimitiveTopology Topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
			//! VkPipelineTessellationStateCreateInfo::patchControlPoints; read only with a PATCH_LIST topology.
			u32 PatchControlPoints = 3;
			//! Up to 8 colour attachments; single-target callers only need ColorFormats[0].
			u32 ColorAttachmentCount = 1;
			VkFormat ColorFormats[8] = { VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
				VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED };
			//! VK_FORMAT_UNDEFINED for a pass with no depth attachment.
			VkFormat DepthFormat = VK_FORMAT_D32_SFLOAT;
			//! Must match the sample count of every image the draw renders into.
			VkSampleCountFlagBits SampleCount = VK_SAMPLE_COUNT_1_BIT;
			//! hashVertexInputState() of the bindings/attributes handed to getOrCreate().
			size_t VertexLayoutHash = 0;
			//! Written to every active colour attachment - no independent per-attachment masks here.
			VkColorComponentFlags ColorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
				VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

			// Stencil shadow volumes and SMaterial::Stencil. The reference is set per draw.
			bool StencilTestEnable = false;
			u32 StencilReadMask = 0xFF;
			u32 StencilWriteMask = 0xFF;
			VkStencilOp StencilFailOp = VK_STENCIL_OP_KEEP;
			VkStencilOp StencilDepthFailOp = VK_STENCIL_OP_KEEP;
			VkStencilOp StencilPassOp = VK_STENCIL_OP_KEEP;
			VkCompareOp StencilCompareOp = VK_COMPARE_OP_ALWAYS;
			VkStencilOp StencilBackFailOp = VK_STENCIL_OP_KEEP;
			VkStencilOp StencilBackDepthFailOp = VK_STENCIL_OP_KEEP;
			VkStencilOp StencilBackPassOp = VK_STENCIL_OP_KEEP;
			VkCompareOp StencilBackCompareOp = VK_COMPARE_OP_ALWAYS;

			bool writesStencil() const
			{
				return StencilTestEnable && StencilWriteMask && (StencilFailOp != VK_STENCIL_OP_KEEP ||
					StencilDepthFailOp != VK_STENCIL_OP_KEEP || StencilPassOp != VK_STENCIL_OP_KEEP ||
					StencilBackFailOp != VK_STENCIL_OP_KEEP || StencilBackDepthFailOp != VK_STENCIL_OP_KEEP ||
					StencilBackPassOp != VK_STENCIL_OP_KEEP);
			}
			bool writesDepth() const { return DepthTestEnable && DepthWriteEnable; }

			//! CNullDriver::getPolygonOffset(). Constant and slope zero disables depth bias.
			f32 DepthBiasConstant = 0.0f;
			f32 DepthBiasSlope = 0.0f;
			f32 DepthBiasClamp = 0.0f;
			//! SMaterial::DepthClamp (depthClamp feature).
			bool DepthClamp = false;
			//! SMaterial::DepthBoundsMin/Max ask for the test. The limits are set per draw.
			bool DepthBounds = false;
			//! VkRenderingInfo::viewMask of the pass.
			u32 ViewMask = 0;
			//! SMaterial::ShadingRate is not ESR_1X1, or RateImage. The rate is set per draw.
			bool ShadingRate = false;
			//! The pass has a shading rate image.
			bool RateImage = false;
			//! Not the standard sample positions. Which ones is set per draw.
			bool SampleLocations = false;

			//! SMaterial::AntiAliasing & EAAM_ALPHA_TO_COVERAGE: the fragment's alpha becomes its
			//! sample coverage mask. Meaningful on a multisampled target, harmless on a single-sample one.
			bool AlphaToCoverage = false;

			//! A stream-output geometry material: primitives are captured by transform feedback and
			//! never rasterized, the D3D11_SO_NO_RASTERIZED_STREAM of the D3D drivers.
			bool RasterizerDiscard = false;

			//! SMaterial::LogicOp: replaces blending on every attachment when enabled (logicOp feature).
			bool LogicOpEnable = false;
			VkLogicOp LogicOp = VK_LOGIC_OP_NO_OP;
			//! SMaterial::ConservativeRaster (VK_EXT_conservative_rasterization, overestimate).
			bool ConservativeRaster = false;
			//! SMaterial::SampleMask, VkPipelineMultisampleStateCreateInfo::pSampleMask.
			u32 SampleMask = 0xffffffffu;
			//! The vertex module is a mesh shader and the tessellation control module, if any, an
			//! amplification shader. Vertex input and topology do not matter then.
			bool Mesh = false;
			//! setViewPorts(): the count is pipeline state even with dynamic viewports.
			u32 ViewportCount = 1;

			//! Per-attachment blend of an MRT draw, from SMaterial::setTargetBlend() or else the IRenderTarget
			//! entries of setRenderTarget(array). Bit i of TargetOverrideMask set means attachment i takes the
			//! fields below instead of the material blend; the driver never sets bit 0 (the first
			//! target follows the material, as on D3D11). Needs the independentBlend feature.
			u8 TargetOverrideMask = 0;
			bool TargetBlendEnable[8] = {};
			VkBlendFactor TargetSrcFactor[8] = { VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE,
				VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE };
			VkBlendFactor TargetDstFactor[8] = { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO,
				VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO };
			VkBlendFactor TargetSrcAlphaFactor[8] = {};
			VkBlendFactor TargetDstAlphaFactor[8] = {};
			VkBlendOp TargetBlendOp[8] = {};
			VkBlendOp TargetAlphaBlendOp[8] = {};
			VkColorComponentFlags TargetWriteMask[8] = {};

			//! Whether vkCmdSetBlendConstants() has to precede a draw.
			bool usesBlendConstants() const
			{
				auto constant = [](VkBlendFactor factor)
				{
					return factor >= VK_BLEND_FACTOR_CONSTANT_COLOR && factor <= VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
				};
				for (u32 i = 1; TargetOverrideMask && i < 8; ++i)
					if ((TargetOverrideMask & (1u << i)) && (constant(TargetSrcFactor[i]) || constant(TargetDstFactor[i]) ||
						constant(TargetSrcAlphaFactor[i]) || constant(TargetDstAlphaFactor[i])))
						return true;
				return BlendMode == EBlendMode::Custom && (constant(CustomSrcColorFactor) || constant(CustomDstColorFactor) ||
					constant(CustomSrcAlphaFactor) || constant(CustomDstAlphaFactor));
			}

			//! Of the render pass and SMaterial::TargetColorMask, CNullDriver::combineColorMasks().
			u32 PassColorMask = 0xffffffffu;

			bool operator==(const SVulkanPipelineKey& other) const
			{
				if (TargetOverrideMask != other.TargetOverrideMask || PassColorMask != other.PassColorMask)
					return false;
				for (u32 i = 0; i < 8; ++i)
				{
					if (!(TargetOverrideMask & (1u << i)))
						continue;
					if (TargetBlendEnable[i] != other.TargetBlendEnable[i] ||
						TargetSrcFactor[i] != other.TargetSrcFactor[i] ||
						TargetDstFactor[i] != other.TargetDstFactor[i] ||
						TargetSrcAlphaFactor[i] != other.TargetSrcAlphaFactor[i] ||
						TargetDstAlphaFactor[i] != other.TargetDstAlphaFactor[i] ||
						TargetBlendOp[i] != other.TargetBlendOp[i] ||
						TargetAlphaBlendOp[i] != other.TargetAlphaBlendOp[i] ||
						TargetWriteMask[i] != other.TargetWriteMask[i])
						return false;
				}
				return VSHash == other.VSHash && PSHash == other.PSHash && Mesh == other.Mesh &&
					AlphaToCoverage == other.AlphaToCoverage &&
					RasterizerDiscard == other.RasterizerDiscard &&
					LogicOpEnable == other.LogicOpEnable && LogicOp == other.LogicOp &&
					ConservativeRaster == other.ConservativeRaster &&
					SampleMask == other.SampleMask && ViewportCount == other.ViewportCount &&
					GSHash == other.GSHash &&
					HSHash == other.HSHash && DSHash == other.DSHash &&
					PipelineLayoutHash == other.PipelineLayoutHash &&
					BlendMode == other.BlendMode &&
					CustomSrcColorFactor == other.CustomSrcColorFactor &&
					CustomDstColorFactor == other.CustomDstColorFactor &&
					CustomSrcAlphaFactor == other.CustomSrcAlphaFactor &&
					CustomDstAlphaFactor == other.CustomDstAlphaFactor &&
					CustomBlendOp == other.CustomBlendOp &&
					CustomAlphaBlendOp == other.CustomAlphaBlendOp &&
					DepthTestEnable == other.DepthTestEnable &&
					DepthWriteEnable == other.DepthWriteEnable &&
					DepthCompareOp == other.DepthCompareOp &&
					CullMode == other.CullMode && FrontFace == other.FrontFace &&
					PolygonMode == other.PolygonMode &&
					Topology == other.Topology &&
					PatchControlPoints == other.PatchControlPoints &&
					ColorAttachmentCount == other.ColorAttachmentCount &&
					std::equal(std::begin(ColorFormats), std::end(ColorFormats), std::begin(other.ColorFormats)) &&
					DepthFormat == other.DepthFormat &&
					SampleCount == other.SampleCount &&
					VertexLayoutHash == other.VertexLayoutHash &&
					ColorWriteMask == other.ColorWriteMask &&
					StencilTestEnable == other.StencilTestEnable &&
					StencilReadMask == other.StencilReadMask &&
					StencilWriteMask == other.StencilWriteMask &&
					StencilFailOp == other.StencilFailOp &&
					StencilDepthFailOp == other.StencilDepthFailOp &&
					StencilPassOp == other.StencilPassOp &&
					StencilCompareOp == other.StencilCompareOp &&
					StencilBackFailOp == other.StencilBackFailOp &&
					StencilBackDepthFailOp == other.StencilBackDepthFailOp &&
					StencilBackPassOp == other.StencilBackPassOp &&
					StencilBackCompareOp == other.StencilBackCompareOp &&
					DepthClamp == other.DepthClamp && DepthBounds == other.DepthBounds &&
					ViewMask == other.ViewMask &&
					ShadingRate == other.ShadingRate && RateImage == other.RateImage &&
					SampleLocations == other.SampleLocations &&
					DepthBiasClamp == other.DepthBiasClamp &&
					DepthBiasConstant == other.DepthBiasConstant &&
					DepthBiasSlope == other.DepthBiasSlope;
			}

			//! Of what is known when a shader is registered.
			u64 getShadersHash() const
			{
				const u64 parts[] = { VSHash, PSHash, GSHash, HSHash, DSHash, PipelineLayoutHash };
				return hashPipelineBytes(parts, sizeof(parts));
			}

			//! Combines all fields; equal keys have equal hashes, the cache compares the keys themselves.
			size_t computeHash() const
			{
				size_t h = VSHash;
				auto combine = [&h](size_t v) { h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2); };
				combine(PSHash);
				combine(GSHash);
				combine(HSHash);
				combine(DSHash);
				combine(PipelineLayoutHash);
				combine(static_cast<size_t>(BlendMode));
				combine(static_cast<size_t>(CustomSrcColorFactor));
				combine(static_cast<size_t>(CustomDstColorFactor));
				combine(static_cast<size_t>(CustomSrcAlphaFactor));
				combine(static_cast<size_t>(CustomDstAlphaFactor));
				combine(static_cast<size_t>(CustomBlendOp));
				combine(static_cast<size_t>(CustomAlphaBlendOp));
				combine(static_cast<size_t>(DepthTestEnable));
				combine(static_cast<size_t>(DepthWriteEnable));
				combine(static_cast<size_t>(DepthCompareOp));
				combine(static_cast<size_t>(CullMode));
				combine(static_cast<size_t>(FrontFace));
				combine(static_cast<size_t>(PolygonMode));
				combine(static_cast<size_t>(Topology));
				combine(static_cast<size_t>(PatchControlPoints));
				combine(static_cast<size_t>(ColorAttachmentCount));
				for (u32 i = 0; i < 8; ++i)
					combine(static_cast<size_t>(ColorFormats[i]));
				combine(static_cast<size_t>(DepthFormat));
				combine(static_cast<size_t>(SampleCount));
				combine(VertexLayoutHash);
				combine(static_cast<size_t>(ColorWriteMask));
				combine(static_cast<size_t>(StencilTestEnable));
				combine(static_cast<size_t>(StencilReadMask));
				combine(static_cast<size_t>(StencilWriteMask));
				combine(static_cast<size_t>(StencilFailOp));
				combine(static_cast<size_t>(StencilDepthFailOp));
				combine(static_cast<size_t>(StencilPassOp));
				combine(static_cast<size_t>(StencilCompareOp));
				combine(static_cast<size_t>(StencilBackFailOp));
				combine(static_cast<size_t>(StencilBackDepthFailOp));
				combine(static_cast<size_t>(StencilBackPassOp));
				combine(static_cast<size_t>(StencilBackCompareOp));
				combine(static_cast<size_t>(DepthClamp));
				combine(static_cast<size_t>(DepthBounds));
				combine(static_cast<size_t>(ViewMask));
				combine(static_cast<size_t>(ShadingRate));
				combine(static_cast<size_t>(RateImage));
				combine(static_cast<size_t>(SampleLocations));
				// static_cast<size_t> on a negative f32 is UB - go through a same-width signed int.
				combine(static_cast<size_t>(*reinterpret_cast<const s32*>(&DepthBiasConstant)));
				combine(static_cast<size_t>(*reinterpret_cast<const s32*>(&DepthBiasSlope)));
				combine(static_cast<size_t>(*reinterpret_cast<const s32*>(&DepthBiasClamp)));
				combine(static_cast<size_t>(AlphaToCoverage));
				combine(static_cast<size_t>(RasterizerDiscard));
				combine(static_cast<size_t>(LogicOpEnable));
				combine(static_cast<size_t>(LogicOp));
				combine(static_cast<size_t>(ConservativeRaster));
				combine(static_cast<size_t>(SampleMask));
				combine(static_cast<size_t>(ViewportCount));
				combine(static_cast<size_t>(Mesh));
				combine(static_cast<size_t>(PassColorMask));
				combine(static_cast<size_t>(TargetOverrideMask));
				for (u32 i = 0; i < 8; ++i)
				{
					if (!(TargetOverrideMask & (1u << i)))
						continue;
					combine(static_cast<size_t>(TargetBlendEnable[i]));
					combine(static_cast<size_t>(TargetSrcFactor[i]));
					combine(static_cast<size_t>(TargetDstFactor[i]));
					combine(static_cast<size_t>(TargetSrcAlphaFactor[i]));
					combine(static_cast<size_t>(TargetDstAlphaFactor[i]));
					combine(static_cast<size_t>(TargetBlendOp[i]));
					combine(static_cast<size_t>(TargetAlphaBlendOp[i]));
					combine(static_cast<size_t>(TargetWriteMask[i]));
				}
				return h;
			}
		};

		//! Hashes a vertex input state for SVulkanPipelineKey::VertexLayoutHash.
		size_t hashVertexInputState(const VkPipelineVertexInputStateCreateInfo& vertexInput);

		//! Hashes a binding list for the descriptor set layout cache: binding/type/count/stages of
		//! each entry. pImmutableSamplers is not hashed - no caller here uses immutable samplers.
		size_t hashDescriptorSetLayoutBindings(const VkDescriptorSetLayoutBinding* bindings, u32 bindingCount);

		//! Hashes the (set layouts, push constant range) pair for the pipeline layout cache.
		size_t hashPipelineLayoutKey(const VkDescriptorSetLayout* setLayouts, u32 setLayoutCount,
			const VkPushConstantRange* pushConstantRange);

		//! Descriptor set layouts and pipeline layouts, deduplicated so materials declaring the same
		//! bindings share one object - the counterpart of CD3D12Driver::getOrCreateRootSignature().
		//! Owns every handle it returns; callers only ever hold copies. Materials are registered from
		//! several threads, hence the lock.
		class CVulkanPipelineLayoutCache
		{
		public:
			//! Returns the existing layout for this binding list, or creates one (VK_NULL_HANDLE on
			//! failure, already logged). An empty list is valid: it plugs a user set left unused.
			VkDescriptorSetLayout getOrCreateDescriptorSetLayout(const SVulkanContext& context,
				const VkDescriptorSetLayoutBinding* bindings, u32 bindingCount);

			//! Returns the existing pipeline layout for this combination, or creates one (VK_NULL_HANDLE
			//! on failure, already logged). `setLayouts` is indexed by set number, so reaching the
			//! driver's own uniforms means DriverDescriptorSet+1 entries; `pushConstantRange` is optional.
			VkPipelineLayout getOrCreatePipelineLayout(const SVulkanContext& context,
				const VkDescriptorSetLayout* setLayouts, u32 setLayoutCount,
				const VkPushConstantRange* pushConstantRange = nullptr);

			//! Destroys every cached layout; the pipelines built against them must already be gone.
			void clear();

			~CVulkanPipelineLayoutCache() { clear(); }

		private:
			//! Captured on first creation so clear() takes no argument, like CD3D12PSOCache::clear().
			VkDevice Device = VK_NULL_HANDLE;
			struct SSetLayout
			{
				std::vector<VkDescriptorSetLayoutBinding> Bindings;
				VkDescriptorSetLayout Layout;
			};
			struct SPipelineLayout
			{
				std::vector<VkDescriptorSetLayout> SetLayouts;
				VkPushConstantRange PushConstants; //!< All zero without one.
				VkPipelineLayout Layout;
			};
			std::mutex Mutex;
			//! By hash; more than one entry only when two contents collide.
			std::unordered_map<size_t, std::vector<SSetLayout>> DescriptorSetLayouts;
			std::unordered_map<size_t, std::vector<SPipelineLayout>> PipelineLayouts;
			//! What the set layouts are, by content.
			std::unordered_map<VkDescriptorSetLayout, size_t> SetLayoutHashes;
		};

		//! The entry point of each stage a pipeline is built from. HLSL authored for D3D names them
		//! per stage ("vsMain", "psMain", "gsMain"), so one name for all is not enough.
		struct SVulkanStageEntryPoints
		{
			const c8* Vertex = "main";
			const c8* TessControl = "main";
			const c8* TessEval = "main";
			const c8* Geometry = "main";
			const c8* Fragment = "main";
		};

		//! The shaders of a graphics pipeline and the layout they are used with.
		struct SVulkanPipelineShaders
		{
			struct SStage
			{
				VkShaderModule Module = VK_NULL_HANDLE;
				std::string EntryPoint;

				SStage() = default;
				SStage(VkShaderModule module, const c8* entryPoint)
					: Module(module), EntryPoint(entryPoint && entryPoint[0] ? entryPoint : "main") {}
			};
			SStage Vertex, Fragment, Geometry, TessControl, TessEval;
			VkPipelineLayout Layout = VK_NULL_HANDLE;
		};

		//! Whether a pipeline came out of SVulkanContext::PipelineCache: to be chained to its create info.
		class SVulkanCreationFeedback
		{
		public:
			explicit SVulkanCreationFeedback(const SVulkanContext& context) : Enabled(context.HasCreationFeedback) {}

			//! In front of `next`, when the device can tell.
			const void* chain(const void* next, u32 stageCount)
			{
				if (!Enabled)
					return next;
				Stages.resize(stageCount);
				Info.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO_EXT;
				Info.pNext = next;
				Info.pPipelineCreationFeedback = &Whole;
				Info.pipelineStageCreationFeedbackCount = stageCount;
				Info.pPipelineStageCreationFeedbacks = Stages.data();
				return &Info;
			}

			bool isKnown() const { return (Whole.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT_EXT) != 0; }
			bool isHit() const
			{
				return isKnown() && (Whole.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT_EXT);
			}

		private:
			bool Enabled;
			VkPipelineCreationFeedbackEXT Whole = {};
			std::vector<VkPipelineCreationFeedbackEXT> Stages;
			VkPipelineCreationFeedbackCreateInfoEXT Info = {};
		};

		//! Creates one. VK_NULL_HANDLE on failure, already logged.
		/** Every pipeline targets dynamic rendering (VK_KHR_dynamic_rendering, core in 1.3), so there is no
		VkRenderPass anywhere in the key. The hashes of `key` are not read. */
		VkPipeline createVulkanGraphicsPipeline(const SVulkanContext& context, const SVulkanPipelineKey& key,
			const SVulkanPipelineShaders& shaders, const VkPipelineVertexInputStateCreateInfo& vertexInput,
			SVulkanCreationFeedback& feedback);

		//! The pipelines one context draws with, looked up on every draw without a lock. Whatever is
		//! missing comes from the CVulkanPipelineStore all contexts share, which owns every pipeline.
		class CVulkanPipelineCache
		{
		public:
			//! Returns the existing pipeline for this key, or gets one from the store (blocking when it has
			//! to be compiled). VK_NULL_HANDLE on failure (already logged). Geometry and tessellation
			//! modules are optional; key.PatchControlPoints is read only when the tessellation pair is set.
			//! A null `entryPoints` means "main" everywhere.
			VkPipeline getOrCreate(const SVulkanContext& context, const SVulkanPipelineKey& key,
				VkShaderModule vertexShader, VkShaderModule fragmentShader,
				const VkPipelineVertexInputStateCreateInfo& vertexInput,
				VkPipelineLayout pipelineLayout,
				VkShaderModule geometryShader = VK_NULL_HANDLE,
				VkShaderModule tessControlShader = VK_NULL_HANDLE,
				VkShaderModule tessEvalShader = VK_NULL_HANDLE,
				const SVulkanStageEntryPoints* entryPoints = nullptr);

			void clear() { Cache.clear(); }

		private:
			//! The key identifies handles and state exactly, and the vertex input only by a hash:
			//! its content is kept beside it.
			struct SEntry
			{
				SVulkanPipelineKey Key;
				std::vector<VkVertexInputBindingDescription> Bindings;
				std::vector<VkVertexInputAttributeDescription> Attributes;
				std::vector<VkVertexInputBindingDivisorDescriptionEXT> Divisors;
				VkPipeline Pipeline;
			};

			//! By SVulkanPipelineKey::computeHash(); more than one entry only when two keys collide.
			std::unordered_map<size_t, std::vector<SEntry>> Cache;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
