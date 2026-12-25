// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanSamplerCache.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_
#include "irrMath.h"
#include "SMaterial.h"
#include "os.h"

namespace irr
{
	namespace video
	{
		VkSamplerAddressMode getVulkanAddressMode(const SVulkanContext& context, u8 clamp)
		{
			switch (clamp)
			{
			case ETC_REPEAT:                   return VK_SAMPLER_ADDRESS_MODE_REPEAT;
			case ETC_CLAMP:
			case ETC_CLAMP_TO_EDGE:            return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			case ETC_CLAMP_TO_BORDER:          return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
			case ETC_MIRROR:                   return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
			case ETC_MIRROR_CLAMP:
			case ETC_MIRROR_CLAMP_TO_EDGE:
			case ETC_MIRROR_CLAMP_TO_BORDER:   return context.HasMirrorClamp ?
				VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
			default:                           return VK_SAMPLER_ADDRESS_MODE_REPEAT;
			}
		}

		VkCompareOp getVulkanCompareOp(u8 func)
		{
			switch (func)
			{
			case ECFN_LESSEQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
			case ECFN_EQUAL: return VK_COMPARE_OP_EQUAL;
			case ECFN_LESS: return VK_COMPARE_OP_LESS;
			case ECFN_NOTEQUAL: return VK_COMPARE_OP_NOT_EQUAL;
			case ECFN_GREATEREQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
			case ECFN_GREATER: return VK_COMPARE_OP_GREATER;
			case ECFN_NEVER: return VK_COMPARE_OP_NEVER;
			case ECFN_ALWAYS:
			case ECFN_DISABLED:
			default: return VK_COMPARE_OP_ALWAYS;
			}
		}

		VkSampler CVulkanSamplerCache::getOrCreate(const SVulkanContext& context,
			const SMaterialLayer& layer, bool useMipMaps, u8 anisotropyLimit)
		{
			// The D3D drivers' order: bilinear, then trilinear, then anisotropic, which a limit of 1
			// turns into trilinear.
			SVulkanSamplerKey key;
			key.BilinearFilter = layer.BilinearFilter;
			key.TrilinearFilter = !layer.BilinearFilter &&
				(layer.TrilinearFilter || (layer.AnisotropicFilter && anisotropyLimit <= 1));
			key.AnisotropicFilter = (key.BilinearFilter || key.TrilinearFilter) ? 0 :
				core::min_(layer.AnisotropicFilter, anisotropyLimit);
			key.TextureWrapU = layer.TextureWrapU;
			key.TextureWrapV = layer.TextureWrapV;
			key.TextureWrapW = layer.TextureWrapW;
			key.LODBias = layer.LODBias;
			key.UseMipMaps = useMipMaps;
			// The reduction mode only when the device offers it; a layer asking without it samples
			// the ordinary average (warned by the driver's queryFeature() contract, not here).
			key.MinMaxFilter = (context.HasSamplerFilterMinmax && !layer.CompareFunc) ? layer.MinMaxFilter : (u8)ETMINF_AVERAGE;
			key.CompareFunc = layer.CompareFunc;
			if (layer.TextureWrapU == ETC_CLAMP_TO_BORDER || layer.TextureWrapV == ETC_CLAMP_TO_BORDER ||
				layer.TextureWrapW == ETC_CLAMP_TO_BORDER)
				key.BorderColor = layer.BorderColor.color;
			key.MinLodEighths = static_cast<u16>(core::clamp(layer.MinLod * 8.f, 0.f, 8.f * 15.f));
			// No texture has a level past 15.
			if (layer.MaxLod < 16.f)
				key.MaxLodEighths = core::max_(static_cast<u16>(core::max_(layer.MaxLod * 8.f, 0.f)), key.MinLodEighths);

			auto cached = Cache.find(key);
			if (cached != Cache.end())
				return cached->second;

			if (!context.Device)
			{
				os::Printer::log("CVulkanSamplerCache::getOrCreate: no device", ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			if (Cache.size() >= MaxCachedSamplers)
			{
				if (!CapWarned)
				{
					CapWarned = true;
					os::Printer::log("CVulkanSamplerCache: sampler cap reached, no further "
						"combination will be created (see MaxCachedSamplers)", ELL_WARNING);
				}
				return VK_NULL_HANDLE;
			}

			VkSamplerCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			// The default SMaterialLayer has both flags off and 16 here.
			const bool anisotropicOnly = key.AnisotropicFilter > 0;
			info.magFilter = (key.BilinearFilter || key.TrilinearFilter || anisotropicOnly) ?
				VK_FILTER_LINEAR : VK_FILTER_NEAREST;
			info.minFilter = info.magFilter;
			// Bilinear takes mip-point, trilinear mip-linear; anisotropic gets mip-linear too, the
			// closest match to D3D12_FILTER_ANISOTROPIC.
			info.mipmapMode = (key.TrilinearFilter || anisotropicOnly) ?
				VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
			info.addressModeU = getVulkanAddressMode(context, key.TextureWrapU);
			info.addressModeV = getVulkanAddressMode(context, key.TextureWrapV);
			info.addressModeW = getVulkanAddressMode(context, key.TextureWrapW);
			info.compareEnable = key.CompareFunc ? VK_TRUE : VK_FALSE;
			info.compareOp = key.CompareFunc ? getVulkanCompareOp(key.CompareFunc) : VK_COMPARE_OP_ALWAYS;

			// Three border colours are core, any other one takes an extension and a limited resource.
			const SColor borderColor(key.BorderColor);
			VkSamplerCustomBorderColorCreateInfoEXT customBorder = {};
			customBorder.sType = VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT;
			if (borderColor.color == 0)
				info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
			else if (borderColor.color == 0xFF000000u)
				info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
			else if (borderColor.color == 0xFFFFFFFFu)
				info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
			else if (CustomBorders < context.MaxCustomBorderSamplers)
			{
				const SColorf color(borderColor);
				customBorder.customBorderColor.float32[0] = color.r;
				customBorder.customBorderColor.float32[1] = color.g;
				customBorder.customBorderColor.float32[2] = color.b;
				customBorder.customBorderColor.float32[3] = color.a;
				info.borderColor = VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
				info.pNext = &customBorder;
			}
			else
				info.borderColor = borderColor.getAlpha() < 128 ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK :
					(borderColor.getLuminance() < 128.f ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE);
			info.maxAnisotropy = 1.0f;
			// SMaterialLayer::MinLod: the finest mip the sampler may reach (tiled textures whose
			// finer mips are not resident yet). Meaningless with mip maps off.
			info.minLod = key.UseMipMaps ? static_cast<f32>(key.MinLodEighths) * 0.125f : 0.0f;
			// Mip maps off means mip 0 only, whatever LOD the hardware computes.
			info.maxLod = !key.UseMipMaps ? 0.0f : (key.MaxLodEighths == SVulkanSamplerKey::NoMaxLod ?
				VK_LOD_CLAMP_NONE : static_cast<f32>(key.MaxLodEighths) * 0.125f);

			// SMaterialLayer::MinMaxFilter: min/max reduction over the footprint (1.2 core structure,
			// the EXT alias has the same layout). Only keyed when the device offers it.
			VkSamplerReductionModeCreateInfo reduction = {};
			reduction.sType = VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO;
			reduction.reductionMode = key.MinMaxFilter == ETMINF_MINIMUM ?
				VK_SAMPLER_REDUCTION_MODE_MIN : VK_SAMPLER_REDUCTION_MODE_MAX;
			if (key.MinMaxFilter != ETMINF_AVERAGE)
			{
				reduction.pNext = info.pNext;
				info.pNext = &reduction;
			}
			// Same eighths-of-a-level scaling as the other drivers; maxSamplerLodBias is a limit,
			// not a suggestion, and an s8 bias can reach ~15.9.
			const f32 maxBias = context.DeviceProperties.limits.maxSamplerLodBias;
			info.mipLodBias = core::clamp(static_cast<f32>(key.LODBias) * 0.125f, -maxBias, maxBias);

			// samplerAnisotropy is an optional device feature; maxSamplerAnisotropy stays at 1.0
			// when it was not enabled, which also caps the requested level.
			const f32 maxSupported = context.DeviceProperties.limits.maxSamplerAnisotropy;
			if (anisotropicOnly && maxSupported > 1.0f)
			{
				info.anisotropyEnable = VK_TRUE;
				info.maxAnisotropy = core::max_(1.0f, core::min_(static_cast<f32>(key.AnisotropicFilter), maxSupported));
			}

			VkSampler sampler = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanSamplerCache: vkCreateSampler",
				vk::CreateSampler(context.Device, &info, nullptr, &sampler)))
				return VK_NULL_HANDLE;

			Device = context.Device;
			Cache[key] = sampler;
			if (info.borderColor == VK_BORDER_COLOR_FLOAT_CUSTOM_EXT)
				++CustomBorders;

			if (Cache.size() > ExpectedSamplerCount && !CountWarned)
			{
				CountWarned = true;
				os::Printer::log("CVulkanSamplerCache: unusually many distinct sampler combinations",
					core::stringc(static_cast<u32>(Cache.size())).c_str(), ELL_WARNING);
			}
			return sampler;
		}

		void CVulkanSamplerCache::clear(const SVulkanContext& context)
		{
			if (context.Device)
				Device = context.Device;
			destroyAll();
		}

		void CVulkanSamplerCache::destroyAll()
		{
			if (Device)
			{
				for (auto& entry : Cache)
					vk::DestroySampler(Device, entry.second, nullptr);
			}
			Cache.clear();
			Device = VK_NULL_HANDLE;
			CountWarned = CapWarned = false;
			CustomBorders = 0;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
