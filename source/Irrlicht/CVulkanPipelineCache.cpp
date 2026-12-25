// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanPipelineCache.h"
#include "CVulkanPipelineStore.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_
#include "os.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			// Same mixing constant and shift pattern as SVulkanPipelineKey::computeHash().
			inline void combineHash(size_t& h, size_t v)
			{
				h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
			}

			// A combined depth/stencil format has to be named as the stencil attachment too, see
			// VkPipelineRenderingCreateInfo::stencilAttachmentFormat below.
			inline bool formatHasStencil(VkFormat format)
			{
				return format == VK_FORMAT_S8_UINT || format == VK_FORMAT_D16_UNORM_S8_UINT ||
					format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT;
			}

			// For structures of 32-bit fields only: no padding to compare.
			template <class T>
			bool sameContent(const std::vector<T>& a, const T* b, u32 count)
			{
				return a.size() == count && (!count || !memcmp(a.data(), b, count * sizeof(T)));
			}

			//! The only structure SVulkanVertexInputState chains.
			VkPipelineVertexInputDivisorStateCreateInfoEXT getDivisors(const VkPipelineVertexInputStateCreateInfo& vertexInput)
			{
				return vertexInput.pNext ? *static_cast<const VkPipelineVertexInputDivisorStateCreateInfoEXT*>(vertexInput.pNext) :
					VkPipelineVertexInputDivisorStateCreateInfoEXT();
			}

			bool sameBindings(const std::vector<VkDescriptorSetLayoutBinding>& a,
				const VkDescriptorSetLayoutBinding* b, u32 count)
			{
				if (a.size() != count)
					return false;
				for (u32 i = 0; i < count; ++i)
					if (a[i].binding != b[i].binding || a[i].descriptorType != b[i].descriptorType ||
						a[i].descriptorCount != b[i].descriptorCount || a[i].stageFlags != b[i].stageFlags)
						return false;
				return true;
			}
		}

		size_t hashVertexInputState(const VkPipelineVertexInputStateCreateInfo& vertexInput)
		{
			size_t h = vertexInput.vertexBindingDescriptionCount;
			combineHash(h, vertexInput.vertexAttributeDescriptionCount);
			for (u32 i = 0; i < vertexInput.vertexBindingDescriptionCount; ++i)
			{
				const VkVertexInputBindingDescription& binding = vertexInput.pVertexBindingDescriptions[i];
				combineHash(h, static_cast<size_t>(binding.binding));
				combineHash(h, static_cast<size_t>(binding.stride));
				combineHash(h, static_cast<size_t>(binding.inputRate));
			}
			for (u32 i = 0; i < vertexInput.vertexAttributeDescriptionCount; ++i)
			{
				const VkVertexInputAttributeDescription& attribute = vertexInput.pVertexAttributeDescriptions[i];
				combineHash(h, static_cast<size_t>(attribute.location));
				combineHash(h, static_cast<size_t>(attribute.binding));
				combineHash(h, static_cast<size_t>(attribute.format));
				combineHash(h, static_cast<size_t>(attribute.offset));
			}
			const VkPipelineVertexInputDivisorStateCreateInfoEXT divisors = getDivisors(vertexInput);
			for (u32 i = 0; i < divisors.vertexBindingDivisorCount; ++i)
			{
				combineHash(h, static_cast<size_t>(divisors.pVertexBindingDivisors[i].binding));
				combineHash(h, static_cast<size_t>(divisors.pVertexBindingDivisors[i].divisor));
			}
			return h;
		}

		size_t hashDescriptorSetLayoutBindings(const VkDescriptorSetLayoutBinding* bindings, u32 bindingCount)
		{
			size_t h = bindingCount;
			for (u32 i = 0; i < bindingCount; ++i)
			{
				combineHash(h, static_cast<size_t>(bindings[i].binding));
				combineHash(h, static_cast<size_t>(bindings[i].descriptorType));
				combineHash(h, static_cast<size_t>(bindings[i].descriptorCount));
				combineHash(h, static_cast<size_t>(bindings[i].stageFlags));
				// pImmutableSamplers intentionally not hashed, see CVulkanPipelineCache.h.
			}
			return h;
		}

		size_t hashPipelineLayoutKey(const VkDescriptorSetLayout* setLayouts, u32 setLayoutCount,
			const VkPushConstantRange* pushConstantRange)
		{
			// Hashing the set layout handles is enough because getOrCreateDescriptorSetLayout()
			// already deduplicates them: equal binding lists always yield the very same handle.
			size_t h = setLayoutCount;
			for (u32 i = 0; i < setLayoutCount; ++i)
				combineHash(h, vulkanHandleHash(setLayouts[i]));
			if (pushConstantRange)
			{
				combineHash(h, static_cast<size_t>(pushConstantRange->stageFlags));
				combineHash(h, static_cast<size_t>(pushConstantRange->offset));
				combineHash(h, static_cast<size_t>(pushConstantRange->size));
			}
			return h;
		}

		VkDescriptorSetLayout CVulkanPipelineLayoutCache::getOrCreateDescriptorSetLayout(
			const SVulkanContext& context, const VkDescriptorSetLayoutBinding* bindings, u32 bindingCount)
		{
			const size_t hash = hashDescriptorSetLayoutBindings(bindings, bindingCount);
			std::lock_guard<std::mutex> lock(Mutex);
			std::vector<SSetLayout>& bucket = DescriptorSetLayouts[hash];
			for (const SSetLayout& entry : bucket)
				if (sameBindings(entry.Bindings, bindings, bindingCount))
					return entry.Layout;

			if (!context.Device)
			{
				os::Printer::log("CVulkanPipelineLayoutCache::getOrCreateDescriptorSetLayout: no device",
					ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			VkDescriptorSetLayoutCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
			info.bindingCount = bindingCount;
			info.pBindings = bindingCount ? bindings : nullptr;

			VkDescriptorSetLayout layout = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanPipelineLayoutCache: vkCreateDescriptorSetLayout",
				vk::CreateDescriptorSetLayout(context.Device, &info, nullptr, &layout)))
				return VK_NULL_HANDLE;

			Device = context.Device;
			const SSetLayout entry = { std::vector<VkDescriptorSetLayoutBinding>(bindings, bindings + bindingCount), layout };
			bucket.push_back(entry);
			SetLayoutHashes[layout] = hash;
			return layout;
		}

		VkPipelineLayout CVulkanPipelineLayoutCache::getOrCreatePipelineLayout(const SVulkanContext& context,
			const VkDescriptorSetLayout* setLayouts, u32 setLayoutCount,
			const VkPushConstantRange* pushConstantRange)
		{
			const size_t hash = hashPipelineLayoutKey(setLayouts, setLayoutCount, pushConstantRange);
			const VkPushConstantRange pushConstants = pushConstantRange ? *pushConstantRange : VkPushConstantRange();
			std::lock_guard<std::mutex> lock(Mutex);
			std::vector<SPipelineLayout>& bucket = PipelineLayouts[hash];
			for (const SPipelineLayout& entry : bucket)
				if (sameContent(entry.SetLayouts, setLayouts, setLayoutCount) &&
					!memcmp(&entry.PushConstants, &pushConstants, sizeof(pushConstants)))
					return entry.Layout;

			if (!context.Device)
			{
				os::Printer::log("CVulkanPipelineLayoutCache::getOrCreatePipelineLayout: no device", ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			VkPipelineLayoutCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			info.setLayoutCount = setLayoutCount;
			info.pSetLayouts = setLayoutCount ? setLayouts : nullptr;
			info.pushConstantRangeCount = pushConstantRange ? 1 : 0;
			info.pPushConstantRanges = pushConstantRange;

			VkPipelineLayout layout = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanPipelineLayoutCache: vkCreatePipelineLayout",
				vk::CreatePipelineLayout(context.Device, &info, nullptr, &layout)))
				return VK_NULL_HANDLE;

			Device = context.Device;
			const SPipelineLayout entry = { std::vector<VkDescriptorSetLayout>(setLayouts, setLayouts + setLayoutCount),
				pushConstants, layout };
			bucket.push_back(entry);

			// The same by content, for the file.
			u64 content = hashPipelineBytes(&pushConstants, sizeof(pushConstants));
			for (u32 i = 0; i < setLayoutCount; ++i)
			{
				const auto known = SetLayoutHashes.find(setLayouts[i]);
				// The others are those of CVulkanDriver::createBindlessLayouts(), always the same in the same place.
				const u64 part[2] = { i, known == SetLayoutHashes.end() ? ~0ull : (u64)known->second };
				content = hashPipelineBytes(part, sizeof(part), content);
			}
			context.PipelineStore->identify(layout, content);
			return layout;
		}

		void CVulkanPipelineLayoutCache::clear()
		{
			if (Device)
			{
				for (auto& bucket : PipelineLayouts)
					for (SPipelineLayout& entry : bucket.second)
						vk::DestroyPipelineLayout(Device, entry.Layout, nullptr);
				for (auto& bucket : DescriptorSetLayouts)
					for (SSetLayout& entry : bucket.second)
						vk::DestroyDescriptorSetLayout(Device, entry.Layout, nullptr);
			}
			PipelineLayouts.clear();
			DescriptorSetLayouts.clear();
			SetLayoutHashes.clear();
			Device = VK_NULL_HANDLE;
		}

		VkPipeline CVulkanPipelineCache::getOrCreate(const SVulkanContext& context,
			const SVulkanPipelineKey& key, VkShaderModule vertexShader, VkShaderModule fragmentShader,
			const VkPipelineVertexInputStateCreateInfo& vertexInput, VkPipelineLayout pipelineLayout,
			VkShaderModule geometryShader, VkShaderModule tessControlShader, VkShaderModule tessEvalShader,
			const SVulkanStageEntryPoints* entryPoints)
		{
			const VkPipelineVertexInputDivisorStateCreateInfoEXT divisors = getDivisors(vertexInput);
			const size_t hash = key.computeHash();
			auto it = Cache.find(hash);
			if (it != Cache.end())
				for (const SEntry& entry : it->second)
					if (entry.Key == key &&
						sameContent(entry.Bindings, vertexInput.pVertexBindingDescriptions,
							vertexInput.vertexBindingDescriptionCount) &&
						sameContent(entry.Attributes, vertexInput.pVertexAttributeDescriptions,
							vertexInput.vertexAttributeDescriptionCount) &&
						sameContent(entry.Divisors, divisors.pVertexBindingDivisors, divisors.vertexBindingDivisorCount))
						return entry.Pipeline;

			if (!context.Device || !vertexShader || !fragmentShader || !pipelineLayout)
			{
				os::Printer::log("CVulkanPipelineCache::getOrCreate: null parameter, pipeline not created",
					ELL_ERROR);
				return VK_NULL_HANDLE;
			}
			if (!context.HasDynamicRendering)
			{
				os::Printer::log("CVulkanPipelineCache::getOrCreate: dynamic rendering unavailable,"
					" pipeline not created", ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			const SVulkanStageEntryPoints names = entryPoints ? *entryPoints : SVulkanStageEntryPoints();
			SVulkanPipelineShaders shaders;
			shaders.Vertex = SVulkanPipelineShaders::SStage(vertexShader, names.Vertex);
			shaders.Fragment = SVulkanPipelineShaders::SStage(fragmentShader, names.Fragment);
			shaders.Geometry = SVulkanPipelineShaders::SStage(geometryShader, names.Geometry);
			shaders.TessControl = SVulkanPipelineShaders::SStage(tessControlShader, names.TessControl);
			shaders.TessEval = SVulkanPipelineShaders::SStage(tessEvalShader, names.TessEval);
			shaders.Layout = pipelineLayout;
			const VkPipeline pipeline = context.PipelineStore->getGraphics(key, shaders, vertexInput);
			if (pipeline == VK_NULL_HANDLE)
				return VK_NULL_HANDLE;

			SEntry entry;
			entry.Key = key;
			entry.Bindings.assign(vertexInput.pVertexBindingDescriptions,
				vertexInput.pVertexBindingDescriptions + vertexInput.vertexBindingDescriptionCount);
			entry.Attributes.assign(vertexInput.pVertexAttributeDescriptions,
				vertexInput.pVertexAttributeDescriptions + vertexInput.vertexAttributeDescriptionCount);
			entry.Divisors.assign(divisors.pVertexBindingDivisors, divisors.pVertexBindingDivisors + divisors.vertexBindingDivisorCount);
			entry.Pipeline = pipeline;
			Cache[hash].push_back(std::move(entry));
			return pipeline;
		}

		VkPipeline createVulkanGraphicsPipeline(const SVulkanContext& context, const SVulkanPipelineKey& key,
			const SVulkanPipelineShaders& shaders, const VkPipelineVertexInputStateCreateInfo& vertexInput,
			SVulkanCreationFeedback& feedback)
		{
			// At most five stages, packed contiguously: an absent optional module simply adds nothing,
			// which is how Vulkan expresses what D3D12 expresses with an empty bytecode slot.
			VkPipelineShaderStageCreateInfo stages[5] = {};
			u32 stageCount = 0;
			auto addStage = [&](VkShaderStageFlagBits stage, const SVulkanPipelineShaders::SStage& shader)
			{
				if (shader.Module == VK_NULL_HANDLE)
					return;
				VkPipelineShaderStageCreateInfo& info = stages[stageCount++];
				info.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
				info.stage = stage;
				info.module = shader.Module;
				info.pName = shader.EntryPoint.c_str();
			};
			addStage(key.Mesh ? VK_SHADER_STAGE_MESH_BIT_EXT : VK_SHADER_STAGE_VERTEX_BIT, shaders.Vertex);
			addStage(key.Mesh ? VK_SHADER_STAGE_TASK_BIT_EXT : VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, shaders.TessControl);
			addStage(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, shaders.TessEval);
			addStage(VK_SHADER_STAGE_GEOMETRY_BIT, shaders.Geometry);
			// Without rasterization a pipeline has no fragment state, and may not have the stage either.
			if (!key.RasterizerDiscard)
				addStage(VK_SHADER_STAGE_FRAGMENT_BIT, shaders.Fragment);

			VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};
			inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
			inputAssembly.topology = key.Topology;
			// Restart on a list or patch topology is a validation error without VK_EXT_primitive_topology_list_restart.
			inputAssembly.primitiveRestartEnable =
				(key.Topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP ||
				key.Topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP ||
				key.Topology == VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY ||
				key.Topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY ||
				key.Topology == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN) ? VK_TRUE : VK_FALSE;

			VkPipelineTessellationStateCreateInfo tessellation = {};
			tessellation.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
			tessellation.patchControlPoints = key.PatchControlPoints;

			// Viewport and scissor are dynamic (vkCmdSetViewport/vkCmdSetScissor), so the pipeline only
			// declares their count: one each, or the setViewPorts() count when the multiViewport
			// feature is on (the driver keys the count only then).
			VkPipelineViewportStateCreateInfo viewportState = {};
			viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
			viewportState.viewportCount = key.ViewportCount ? key.ViewportCount : 1;
			viewportState.scissorCount = viewportState.viewportCount;

			VkDynamicState dynamicStates[7] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
			u32 dynamicStateCount = 2;
			// Only where they are read, since a draw has to set every state its pipeline declares.
			if (key.StencilTestEnable)
				dynamicStates[dynamicStateCount++] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
			if (key.usesBlendConstants())
				dynamicStates[dynamicStateCount++] = VK_DYNAMIC_STATE_BLEND_CONSTANTS;
			if (key.DepthBounds)
				dynamicStates[dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_BOUNDS;
			if (key.ShadingRate)
				dynamicStates[dynamicStateCount++] = VK_DYNAMIC_STATE_FRAGMENT_SHADING_RATE_KHR;
			if (key.SampleLocations)
				dynamicStates[dynamicStateCount++] = VK_DYNAMIC_STATE_SAMPLE_LOCATIONS_EXT;
			VkPipelineDynamicStateCreateInfo dynamicState = {};
			dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
			dynamicState.dynamicStateCount = dynamicStateCount;
			dynamicState.pDynamicStates = dynamicStates;

			VkPipelineRasterizationStateCreateInfo rasterization = {};
			rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
			rasterization.depthClampEnable = key.DepthClamp ? VK_TRUE : VK_FALSE;
			// A stream-output material captures its primitives and rasterizes nothing.
			rasterization.rasterizerDiscardEnable = key.RasterizerDiscard ? VK_TRUE : VK_FALSE;
			rasterization.polygonMode = key.PolygonMode;
			rasterization.cullMode = key.CullMode;
			rasterization.frontFace = key.FrontFace;
			rasterization.depthBiasEnable = (key.DepthBiasConstant != 0.0f || key.DepthBiasSlope != 0.0f) ?
				VK_TRUE : VK_FALSE;
			rasterization.depthBiasConstantFactor = key.DepthBiasConstant;
			rasterization.depthBiasClamp = key.DepthBiasClamp;
			rasterization.depthBiasSlopeFactor = key.DepthBiasSlope;
			rasterization.lineWidth = 1.0f;

			// SMaterial::ConservativeRaster: overestimate, the D3D meaning. The driver only sets the
			// key bit when the extension is on, this is a second guard.
			VkPipelineRasterizationConservativeStateCreateInfoEXT conservative = {};
			conservative.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_CONSERVATIVE_STATE_CREATE_INFO_EXT;
			conservative.conservativeRasterizationMode = VK_CONSERVATIVE_RASTERIZATION_MODE_OVERESTIMATE_EXT;
			if (key.ConservativeRaster && context.HasConservativeRaster)
				rasterization.pNext = &conservative;

			VkPipelineMultisampleStateCreateInfo multisample = {};
			multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
			// Must match the sample count of every image the draw renders into, or the draw is invalid.
			multisample.rasterizationSamples = key.SampleCount;
			multisample.sampleShadingEnable = VK_FALSE;
			multisample.minSampleShading = 1.0f;
			multisample.alphaToCoverageEnable = key.AlphaToCoverage ? VK_TRUE : VK_FALSE;
			multisample.alphaToOneEnable = VK_FALSE;
			// SMaterial::SampleMask; one 32-bit word covers every sample count the driver creates.
			const VkSampleMask sampleMask = key.SampleMask;
			multisample.pSampleMask = &sampleMask;
			const SVulkanSampleLocations locations(SSamplePositions(), key.SampleCount); // the draws replace them
			VkPipelineSampleLocationsStateCreateInfoEXT sampleLocations = {};
			sampleLocations.sType = VK_STRUCTURE_TYPE_PIPELINE_SAMPLE_LOCATIONS_STATE_CREATE_INFO_EXT;
			sampleLocations.sampleLocationsEnable = VK_TRUE;
			sampleLocations.sampleLocationsInfo = locations.Info;
			if (key.SampleLocations)
				multisample.pNext = &sampleLocations;

			VkPipelineDepthStencilStateCreateInfo depthStencil = {};
			depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
			depthStencil.depthTestEnable = key.DepthTestEnable ? VK_TRUE : VK_FALSE;
			depthStencil.depthWriteEnable = key.DepthWriteEnable ? VK_TRUE : VK_FALSE;
			depthStencil.depthCompareOp = key.DepthCompareOp;
			depthStencil.depthBoundsTestEnable = key.DepthBounds ? VK_TRUE : VK_FALSE;
			depthStencil.stencilTestEnable = key.StencilTestEnable ? VK_TRUE : VK_FALSE;
			depthStencil.front.failOp = key.StencilFailOp;
			depthStencil.front.passOp = key.StencilPassOp;
			depthStencil.front.depthFailOp = key.StencilDepthFailOp;
			depthStencil.front.compareOp = key.StencilCompareOp;
			depthStencil.front.compareMask = key.StencilReadMask;
			depthStencil.front.writeMask = key.StencilWriteMask;
			depthStencil.back = depthStencil.front;
			depthStencil.back.failOp = key.StencilBackFailOp;
			depthStencil.back.passOp = key.StencilBackPassOp;
			depthStencil.back.depthFailOp = key.StencilBackDepthFailOp;
			depthStencil.back.compareOp = key.StencilBackCompareOp;

			// Blend - one set of parameters from the material, replicated to every active attachment
			// unless a blend of its own (TargetOverrideMask) replaces it on that slot, the
			// per-target form CD3D11Driver::setRenderTarget(array) offers. Four material modes are
			// covered (see SVulkanPipelineKey::EBlendMode); anything else falls back to None.
			VkPipelineColorBlendAttachmentState blendAttachment = {};
			blendAttachment.colorWriteMask = key.ColorWriteMask;
			switch (key.BlendMode)
			{
			case SVulkanPipelineKey::EBlendMode::AlphaBlend:
				blendAttachment.blendEnable = VK_TRUE;
				blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
				blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
				blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			case SVulkanPipelineKey::EBlendMode::AddColor:
				// EMT_TRANSPARENT_ADD_COLOR: pure additive blend, not alpha-weighted.
				blendAttachment.blendEnable = VK_TRUE;
				blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
				blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
				blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
				blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			case SVulkanPipelineKey::EBlendMode::Custom:
				// EMT_ONETEXTURE_BLEND, or SMaterial::BlendFactor, decoded by the caller.
				blendAttachment.blendEnable = VK_TRUE;
				blendAttachment.srcColorBlendFactor = key.CustomSrcColorFactor;
				blendAttachment.dstColorBlendFactor = key.CustomDstColorFactor;
				blendAttachment.colorBlendOp = key.CustomBlendOp;
				blendAttachment.srcAlphaBlendFactor = key.CustomSrcAlphaFactor;
				blendAttachment.dstAlphaBlendFactor = key.CustomDstAlphaFactor;
				blendAttachment.alphaBlendOp = key.CustomAlphaBlendOp;
				break;
			case SVulkanPipelineKey::EBlendMode::None:
			default:
				blendAttachment.blendEnable = VK_FALSE;
				blendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
				blendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				blendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
				blendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
				blendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				blendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
				break;
			}

			const u32 colorCount = key.ColorAttachmentCount < 8 ? key.ColorAttachmentCount : 8;
			VkPipelineColorBlendAttachmentState blendAttachments[8];
			for (u32 i = 0; i < colorCount; ++i)
			{
				blendAttachments[i] = blendAttachment;
				// Without independentBlend every attachment must be identical; the driver only sets
				// override bits when the feature is on, this is a second guard.
				if (!(key.TargetOverrideMask & (1u << i)) || !context.HasIndependentBlend)
					continue;
				VkPipelineColorBlendAttachmentState& target = blendAttachments[i];
				target.blendEnable = key.TargetBlendEnable[i] ? VK_TRUE : VK_FALSE;
				target.srcColorBlendFactor = key.TargetSrcFactor[i];
				target.dstColorBlendFactor = key.TargetDstFactor[i];
				target.colorBlendOp = key.TargetBlendOp[i];
				target.srcAlphaBlendFactor = key.TargetSrcAlphaFactor[i];
				target.dstAlphaBlendFactor = key.TargetDstAlphaFactor[i];
				target.alphaBlendOp = key.TargetAlphaBlendOp[i];
				target.colorWriteMask = key.TargetWriteMask[i];
			}
			for (u32 i = 0; i < colorCount; ++i)
			{
				if (!blendAttachments[i].blendEnable)
					continue;
				VkFormatProperties properties = {};
				vk::GetPhysicalDeviceFormatProperties(context.PhysicalDevice, key.ColorFormats[i], &properties);
				if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)
					continue;
				// An integer format, say. Without independentBlend all have to stay the same.
				blendAttachments[i].blendEnable = VK_FALSE;
				for (u32 other = 0; other < colorCount && !context.HasIndependentBlend; ++other)
					blendAttachments[other].blendEnable = VK_FALSE;
			}

			// The mask of the pass on top. Without independentBlend that of the first target serves for all.
			for (u32 i = 0; i < colorCount; ++i)
				blendAttachments[i].colorWriteMask &= (key.PassColorMask >> (context.HasIndependentBlend ? 4 * i : 0)) & 15;

			VkPipelineColorBlendStateCreateInfo colorBlend = {};
			colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
			// SMaterial::LogicOp: the op applies to every attachment and blending is ignored, as in
			// D3D where the two are exclusive per slot. Key bit only set with the logicOp feature.
			const bool logicOp = key.LogicOpEnable && context.HasLogicOp;
			colorBlend.logicOpEnable = logicOp ? VK_TRUE : VK_FALSE;
			colorBlend.logicOp = logicOp ? key.LogicOp : VK_LOGIC_OP_NO_OP;
			if (logicOp)
				for (u32 i = 0; i < colorCount; ++i)
					blendAttachments[i].blendEnable = VK_FALSE;
			colorBlend.attachmentCount = colorCount;
			colorBlend.pAttachments = colorCount ? blendAttachments : nullptr;

			// Dynamic rendering replaces the VkRenderPass: the attachment formats the pipeline is
			// compiled against are chained here instead of read from a render pass object.
			VkFormat colorFormats[8];
			for (u32 i = 0; i < colorCount; ++i)
				colorFormats[i] = key.ColorFormats[i];

			VkPipelineRenderingCreateInfo renderingInfo = {};
			renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
			renderingInfo.viewMask = key.ViewMask;
			renderingInfo.colorAttachmentCount = colorCount;
			renderingInfo.pColorAttachmentFormats = colorCount ? colorFormats : nullptr;
			renderingInfo.depthAttachmentFormat = key.DepthFormat;
			renderingInfo.stencilAttachmentFormat = formatHasStencil(key.DepthFormat) ?
				key.DepthFormat : VK_FORMAT_UNDEFINED;

			VkGraphicsPipelineCreateInfo desc = {};
			desc.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
			desc.pNext = feedback.chain(&renderingInfo, stageCount);
			if (key.RateImage)
				desc.flags |= VK_PIPELINE_CREATE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
			desc.stageCount = stageCount;
			desc.pStages = stages;
			desc.pVertexInputState = key.Mesh ? nullptr : &vertexInput;
			desc.pInputAssemblyState = key.Mesh ? nullptr : &inputAssembly;
			desc.pTessellationState = (shaders.TessControl.Module && shaders.TessEval.Module) ? &tessellation : nullptr;
			desc.pViewportState = &viewportState;
			desc.pRasterizationState = &rasterization;
			desc.pMultisampleState = &multisample;
			desc.pDepthStencilState = &depthStencil;
			desc.pColorBlendState = &colorBlend;
			desc.pDynamicState = &dynamicState;
			desc.layout = shaders.Layout;
			// No render pass and no subpass index: both are replaced by renderingInfo above.
			desc.renderPass = VK_NULL_HANDLE;

			VkPipeline pipeline = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanPipelineCache: vkCreateGraphicsPipelines",
				vk::CreateGraphicsPipelines(context.Device, context.PipelineCache, 1, &desc, nullptr, &pipeline)))
				return VK_NULL_HANDLE;
			return pipeline;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
