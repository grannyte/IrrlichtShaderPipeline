// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanMaterialRenderer.h"
#include "CVulkanPipelineStore.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_
#include "CVulkanDefaultShaders.h"
#include "CFixedFunction.h"
#include "os.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			struct SBuiltInMaterialDesc
			{
				E_MATERIAL_TYPE Type;
				SVulkanPipelineKey::EBlendMode BlendMode;
			};

			//! Exhaustive over EMT_SOLID..EMT_ONETEXTURE_BLEND, in this order: the driver registers the rows in sequence.
			//! They all draw with the shaders of CFixedFunction.h.
			const SBuiltInMaterialDesc BuiltInMaterials[] =
			{
				{ EMT_SOLID, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_SOLID_2_LAYER, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP_ADD, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP_M2, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP_M4, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP_LIGHTING, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP_LIGHTING_M2, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_LIGHTMAP_LIGHTING_M4, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_DETAIL_MAP, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_SPHERE_MAP, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_REFLECTION_2_LAYER, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_TRANSPARENT_ADD_COLOR, SVulkanPipelineKey::EBlendMode::AddColor },
				{ EMT_TRANSPARENT_ALPHA_CHANNEL, SVulkanPipelineKey::EBlendMode::AlphaBlend },
				// Alpha test, not blending: punched through, not translucent, so isTransparent() is false.
				{ EMT_TRANSPARENT_ALPHA_CHANNEL_REF, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_TRANSPARENT_VERTEX_ALPHA, SVulkanPipelineKey::EBlendMode::AlphaBlend },
				{ EMT_TRANSPARENT_REFLECTION_2_LAYER, SVulkanPipelineKey::EBlendMode::AlphaBlend },
				{ EMT_NORMAL_MAP_SOLID, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_NORMAL_MAP_TRANSPARENT_ADD_COLOR, SVulkanPipelineKey::EBlendMode::AddColor },
				{ EMT_NORMAL_MAP_TRANSPARENT_VERTEX_ALPHA, SVulkanPipelineKey::EBlendMode::AlphaBlend },
				{ EMT_PARALLAX_MAP_SOLID, SVulkanPipelineKey::EBlendMode::None },
				{ EMT_PARALLAX_MAP_TRANSPARENT_ADD_COLOR, SVulkanPipelineKey::EBlendMode::AddColor },
				{ EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA, SVulkanPipelineKey::EBlendMode::AlphaBlend },
				// Fallback value only: the real factors are per-instance, decoded by the driver.
				{ EMT_ONETEXTURE_BLEND, SVulkanPipelineKey::EBlendMode::Custom },
			};

			const size_t BuiltInMaterialCount = sizeof(BuiltInMaterials) / sizeof(BuiltInMaterials[0]);
		}

		const VkDescriptorSetLayoutBinding* getVulkanDriverUniformBindings(u32& outCount)
		{
			// Hand-written union, never reflected -- see the header. Stage flags follow where the GLSL
			// reads each block: the normal and parallax maps are lit in the fragment stage.
			static const VkDescriptorSetLayoutBinding bindings[EVDU_COUNT] =
			{
				{ EVDU_PER_OBJECT, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr },
				{ EVDU_PER_FRAME, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
					VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
				{ EVDU_CLIP_PLANES, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
				{ EVDU_LIGHTING, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
					VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
				{ EVDU_FOG, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			};

			outCount = EVDU_COUNT;
			return bindings;
		}

		const VkDescriptorSetLayoutBinding* getVulkanMaterialTextureBindings(u32& outCount)
		{
			// Fixed for the same reason: a single-texture shader declares no Layer1Texture, yet every
			// built-in pipeline has to agree on one set 0 layout.
			static const VkDescriptorSetLayoutBinding bindings[VulkanMaterialTextureBindingCount] =
			{
				{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
				{ 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr },
			};

			outCount = VulkanMaterialTextureBindingCount;
			return bindings;
		}

		VkShaderModule CVulkanShaderModuleCache::getOrCreate(const SVulkanContext& context, const c8* name)
		{
			if (!name)
				return VK_NULL_HANDLE;

			auto cached = Modules.find(name);
			if (cached != Modules.end())
				return cached->second;

			// A miss here is a programming error, not a runtime condition: the table is compiled in.
			const SVulkanDefaultShader* shader = getVulkanDefaultShader(name);
			if (!shader)
			{
				core::stringc message = "CVulkanShaderModuleCache: shader inconnu dans la table integree : ";
				message += name;
				os::Printer::log(message.c_str(), ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			if (!context.Device)
			{
				os::Printer::log("CVulkanShaderModuleCache::getOrCreate: pas de device", ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			VkShaderModuleCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
			info.codeSize = shader->CodeSize; // bytes, not words
			info.pCode = shader->Code;

			VkShaderModule module = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanShaderModuleCache: vkCreateShaderModule",
				vk::CreateShaderModule(context.Device, &info, nullptr, &module)))
				return VK_NULL_HANDLE;

			Device = context.Device;
			context.PipelineStore->identify(module, info.pCode, info.codeSize);
			Modules[name] = module;
			return module;
		}

		void CVulkanShaderModuleCache::clear()
		{
			if (Device && vk::DestroyShaderModule)
			{
				for (auto& entry : Modules)
					vk::DestroyShaderModule(Device, entry.second, nullptr);
			}
			Modules.clear();
			Device = VK_NULL_HANDLE;
		}

		bool createVulkanBuiltInMaterialRenderers(const SVulkanContext& context,
			CVulkanShaderModuleCache& moduleCache,
			std::vector<CVulkanMaterialRenderer*>& outRenderers)
		{
			const size_t firstIndex = outRenderers.size();

			for (size_t i = 0; i < BuiltInMaterialCount; ++i)
			{
				const SBuiltInMaterialDesc& desc = BuiltInMaterials[i];

				// Registration order reproduces the E_MATERIAL_TYPE values, as on every backend.
				if (static_cast<size_t>(desc.Type) != firstIndex + i)
				{
					os::Printer::log("CVulkanMaterialRenderer: la table des materiaux integres est "
						"desynchronisee de E_MATERIAL_TYPE", ELL_ERROR);
					return false;
				}

				CVulkanMaterialRenderer* renderer = new CVulkanMaterialRenderer();
				renderer->BaseMaterialType = desc.Type;
				renderer->BlendMode = desc.BlendMode;
				const bool map = isFixedFunctionMap(desc.Type);
				renderer->VertexShaderName = map ? "tangents.vert" : "standard.vert";
				renderer->FragmentShaderName = map ? "tangents.frag" : "solid.frag";
				renderer->VS = moduleCache.getOrCreate(context, renderer->VertexShaderName.c_str());
				renderer->PS = moduleCache.getOrCreate(context, renderer->FragmentShaderName.c_str());
				if (!map)
					renderer->VS2TCoords = moduleCache.getOrCreate(context, "standard_2tcoords.vert");

				const bool ok = renderer->VS != VK_NULL_HANDLE && renderer->PS != VK_NULL_HANDLE &&
					(map || renderer->VS2TCoords != VK_NULL_HANDLE);
				if (!ok)
				{
					renderer->drop();
					os::Printer::log("CVulkanMaterialRenderer: creation d'un module SPIR-V integre a "
						"echoue — createVulkanBuiltInMaterialRenderers() a echoue", ELL_ERROR);
					return false;
				}

				outRenderers.push_back(renderer); // one reference, for the caller to drop()
			}

			return true;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
