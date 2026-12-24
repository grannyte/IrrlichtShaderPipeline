// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanRenderTarget.h"

#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanTexture.h"
#include "CNullDriver.h" // getIntegerClearColor
#include "os.h"

namespace irr
{
	namespace video
	{
		// ============================== CVulkanDepthBufferPool ==============================

		CVulkanDepthBufferPool::CVulkanDepthBufferPool(const SVulkanContext& context,
			VkFormat preferredFormat)
			: Context(context)
		{
			DepthFormat = pickDepthFormat(preferredFormat);
			if (DepthFormat == VK_FORMAT_UNDEFINED)
				os::Printer::log("CVulkanDepthBufferPool: no usable depth format on this device", ELL_ERROR);
		}

		CVulkanDepthBufferPool::~CVulkanDepthBufferPool()
		{
			clear();
		}

		VkFormat CVulkanDepthBufferPool::pickDepthFormat(VkFormat preferred) const
		{
			if (Context.PhysicalDevice == VK_NULL_HANDLE)
				return VK_FORMAT_UNDEFINED;

			// Reversed-Z wants the precision of a float depth, so the D32 variants come first;
			// D24S8 is the fallback every desktop driver has, D16 the last resort.
			const VkFormat candidates[] = { preferred, VK_FORMAT_D32_SFLOAT,
				VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D16_UNORM };

			for (u32 i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i)
			{
				if (candidates[i] == VK_FORMAT_UNDEFINED)
					continue;

				VkFormatProperties properties = {};
				vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, candidates[i], &properties);
				if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
					return candidates[i];
			}
			return VK_FORMAT_UNDEFINED;
		}

		SVulkanRTTDepthBuffer* CVulkanDepthBufferPool::checkDepthBuffer(u32 width, u32 height,
			VkSampleCountFlagBits sampleCount)
		{
			if (width == 0 || height == 0 || DepthFormat == VK_FORMAT_UNDEFINED)
				return 0;

			// The key: same extent and same sample count. Both are hard requirements of the
			// attachment set the buffer will be bound into, so an entry differing in either is
			// unusable and a new one is created instead.
			for (size_t i = 0; i < Buffers.size(); ++i)
			{
				SVulkanRTTDepthBuffer* depth = Buffers[i];
				if (depth->Width == width && depth->Height == height && depth->SampleCount == sampleCount)
					return depth;
			}

			SVulkanRTTDepthBuffer* depth = new SVulkanRTTDepthBuffer();
			depth->Width = width;
			depth->Height = height;
			depth->SampleCount = sampleCount;
			depth->Format = DepthFormat;
			depth->Aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
			if (DepthFormat == VK_FORMAT_D24_UNORM_S8_UINT || DepthFormat == VK_FORMAT_D32_SFLOAT_S8_UINT)
				depth->Aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;

			if (!createDepthBuffer(*depth))
			{
				delete depth;
				return 0;
			}

			Buffers.push_back(depth);
			return depth;
		}

		bool CVulkanDepthBufferPool::createDepthBuffer(SVulkanRTTDepthBuffer& depth)
		{
			VkImageCreateInfo imageInfo = {};
			imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			imageInfo.imageType = VK_IMAGE_TYPE_2D;
			imageInfo.format = depth.Format;
			imageInfo.extent.width = depth.Width;
			imageInfo.extent.height = depth.Height;
			imageInfo.extent.depth = 1;
			imageInfo.mipLevels = 1;
			imageInfo.arrayLayers = 1;
			imageInfo.samples = depth.SampleCount;
			imageInfo.flags = getSampleLocationFlag(Context, depth.SampleCount);
			imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
			// Never sampled: a caller that wants to read its depth back passes an explicit
			// CVulkanTexture instead, which carries VK_IMAGE_USAGE_SAMPLED_BIT.
			imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
			imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

			if (vulkanFailed("CVulkanDepthBufferPool: vkCreateImage",
				vk::CreateImage(Context.Device, &imageInfo, nullptr, &depth.Image)))
			{
				depth.Image = VK_NULL_HANDLE;
				return false;
			}
			depth.CurrentLayout = VK_IMAGE_LAYOUT_UNDEFINED;

			VkMemoryRequirements requirements = {};
			vk::GetImageMemoryRequirements(Context.Device, depth.Image, &requirements);

			VkMemoryAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			allocInfo.allocationSize = requirements.size;
			allocInfo.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties,
				requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (allocInfo.memoryTypeIndex == 0xffffffffu)
			{
				os::Printer::log("CVulkanDepthBufferPool: no device local memory type for depth image", ELL_ERROR);
				vk::DestroyImage(Context.Device, depth.Image, nullptr);
				depth.Image = VK_NULL_HANDLE;
				return false;
			}

			if (vulkanFailed("CVulkanDepthBufferPool: vkAllocateMemory",
					vk::AllocateMemory(Context.Device, &allocInfo, nullptr, &depth.Memory)) ||
				vulkanFailed("CVulkanDepthBufferPool: vkBindImageMemory",
					vk::BindImageMemory(Context.Device, depth.Image, depth.Memory, 0)))
			{
				if (depth.Memory != VK_NULL_HANDLE)
					vk::FreeMemory(Context.Device, depth.Memory, nullptr);
				vk::DestroyImage(Context.Device, depth.Image, nullptr);
				depth.Memory = VK_NULL_HANDLE;
				depth.Image = VK_NULL_HANDLE;
				return false;
			}

			VkImageViewCreateInfo viewInfo = {};
			viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			viewInfo.image = depth.Image;
			viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			viewInfo.format = depth.Format;
			// Full aspect, stencil included: this view is only ever an attachment, and the
			// depth/stencil attachment layouts cover both aspects at once.
			viewInfo.subresourceRange.aspectMask = depth.Aspect;
			viewInfo.subresourceRange.levelCount = 1;
			viewInfo.subresourceRange.layerCount = 1;

			if (vulkanFailed("CVulkanDepthBufferPool: vkCreateImageView",
				vk::CreateImageView(Context.Device, &viewInfo, nullptr, &depth.View)))
			{
				depth.View = VK_NULL_HANDLE;
				vk::FreeMemory(Context.Device, depth.Memory, nullptr);
				vk::DestroyImage(Context.Device, depth.Image, nullptr);
				depth.Memory = VK_NULL_HANDLE;
				depth.Image = VK_NULL_HANDLE;
				return false;
			}
			return true;
		}

		void CVulkanDepthBufferPool::clear()
		{
			if (Context.Device == VK_NULL_HANDLE)
			{
				Buffers.clear();
				return;
			}

			for (size_t i = 0; i < Buffers.size(); ++i)
			{
				SVulkanRTTDepthBuffer* depth = Buffers[i];
				if (depth->View != VK_NULL_HANDLE)
					vk::DestroyImageView(Context.Device, depth->View, nullptr);
				if (depth->Image != VK_NULL_HANDLE)
					vk::DestroyImage(Context.Device, depth->Image, nullptr);
				if (depth->Memory != VK_NULL_HANDLE)
					vk::FreeMemory(Context.Device, depth->Memory, nullptr);
				delete depth;
			}
			Buffers.clear();
		}

		// =============================== CVulkanRenderTarget ================================

		void CVulkanRenderTarget::set(const SVulkanPass& pass)
		{
			for (u32 i = 0; i < pass.ColorCount; ++i)
				pass.Color[i].Texture->grab();
			if (pass.Depth.Texture)
				pass.Depth.Texture->grab();
			if (pass.RateImage)
				pass.RateImage->grab();
			reset();
			Pass = pass;
		}

		void CVulkanRenderTarget::reset()
		{
			for (u32 i = 0; i < Pass.ColorCount; ++i)
				Pass.Color[i].Texture->drop();
			if (Pass.Depth.Texture)
				Pass.Depth.Texture->drop();
			if (Pass.RateImage)
				Pass.RateImage->drop();
			Pass = SVulkanPass();
			RateImageBegun = false;
		}

		bool CVulkanRenderTarget::uses(const CVulkanTexture* texture, const SSubresourceRange& range) const
		{
			const auto shows = [&](const SVulkanAttachment& attachment)
			{
				return texture->getOwner() == attachment.Texture->getOwner() &&
					texture->getOwnerRange(range).overlaps(attachment.Texture->getOwnerRange(attachment.Range));
			};
			for (u32 i = 0; i < Pass.ColorCount; ++i)
				if (shows(Pass.Color[i]))
					return true;
			if (Pass.RateImage && texture->overlaps(Pass.RateImage))
				return true;
			return Pass.Depth.Texture && !Pass.ReadOnlyDepth && shows(Pass.Depth);
		}

		VkImageLayout CVulkanRenderTarget::getSampledLayout(const CVulkanTexture* texture) const
		{
			return Pass.ReadOnlyDepth && texture->getOwner() == Pass.Depth.Texture->getOwner() ?
				Pass.getDepthLayout() : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}

		SSamplePositions* CVulkanRenderTarget::getDepthSamplePositions() const
		{
			return Pass.Depth.Texture ? &Pass.Depth.Texture->getSamplePositions() :
				Pass.PooledDepth ? &Pass.PooledDepth->SamplePositions : nullptr;
		}

		void CVulkanRenderTarget::bind(VkCommandBuffer commandBuffer)
		{
			if (commandBuffer == VK_NULL_HANDLE)
				return;

			for (u32 i = 0; i < Pass.ColorCount; ++i)
			{
				// Both images of a multisampled target: the samples are the attachment, the
				// single-sample image the resolve destination, and a resolve destination has to be in
				// an attachment layout as well.
				Pass.Color[i].Texture->transitionMultisampleTo(commandBuffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
				Pass.Color[i].Texture->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, Pass.Color[i].Range);
			}

			if (Pass.Depth.Texture)
			{
				Pass.Depth.Texture->transitionTo(commandBuffer, Pass.getDepthLayout(), Pass.Depth.Range);
			}
			else if (SVulkanRTTDepthBuffer* pooled = Pass.PooledDepth)
			{
				// The pool entry tracks its own layout, so a buffer reused by a second target
				// this frame transitions from where it actually is, not from UNDEFINED.
				transitionImageLayout(commandBuffer, pooled->Image, pooled->CurrentLayout,
					VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, pooled->Aspect);
				pooled->CurrentLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			}
		}

		void CVulkanRenderTarget::unbind(VkCommandBuffer commandBuffer)
		{
			if (commandBuffer == VK_NULL_HANDLE)
				return;

			// Straight to the sampled layout: what was just rendered is almost always the input
			// of the next pass, and doing it here saves the draw path a barrier it would
			// otherwise have to emit when the texture is bound.
			for (u32 i = 0; i < Pass.ColorCount; ++i)
				Pass.Color[i].Texture->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, Pass.Color[i].Range);
			if (Pass.Depth.Texture)
				Pass.Depth.Texture->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, Pass.Depth.Range);
		}

		void CVulkanRenderTarget::beginRateImage(VkCommandBuffer commandBuffer)
		{
			if (!Pass.RateImage || RateImageBegun)
				return;
			CVulkanTexture& image = *Pass.RateImage;
			image.transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			transitionImageLayout(commandBuffer, image.getImage(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR, image.getAspectMask());
			RateImageBegun = true;
		}

		void CVulkanRenderTarget::endRateImage(VkCommandBuffer commandBuffer)
		{
			if (!RateImageBegun)
				return;
			RateImageBegun = false;
			transitionImageLayout(commandBuffer, Pass.RateImage->getImage(), VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, Pass.RateImage->getAspectMask());
		}

		const VkRenderingInfo& CVulkanRenderTarget::getRenderingInfo(bool clear)
		{
			auto loadOp = [clear](bool wanted) { return (clear && wanted) ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD; };

			for (u32 i = 0; i < Pass.ColorCount; ++i)
			{
				const SVulkanAttachment& color = Pass.Color[i];
				VkRenderingAttachmentInfo& attachment = ColorAttachments[i];
				attachment = VkRenderingAttachmentInfo();
				attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
				attachment.imageView = color.View;
				attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				attachment.resolveMode = VK_RESOLVE_MODE_NONE;
				// A multisampled target resolves into its single-sample image when the pass ends, so
				// what is sampled afterwards is already averaged -- the ResolveSubresource D3D12 does
				// in resolveIfNeeded(), done by the pass itself.
				if (color.ResolveView != VK_NULL_HANDLE)
				{
					attachment.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
					attachment.resolveImageView = color.ResolveView;
					attachment.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
				}
				attachment.loadOp = loadOp(color.Clear);
				// Always stored: a target only exists to be read by a later pass.
				attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
				const f32 values[4] = { color.ClearColor.r, color.ClearColor.g, color.ClearColor.b, color.ClearColor.a };
				const ECOLOR_FORMAT format = color.Texture ? color.Texture->getColorFormat() : ECF_UNKNOWN;
				for (u32 channel = 0; channel < 4; ++channel)
				{
					// The numbers themselves, as the D3D drivers convert them.
					if (IImage::isSignedIntegerFormat(format))
						attachment.clearValue.color.int32[channel] = (s32)values[channel];
					else if (IImage::isIntegerFormat(format))
						attachment.clearValue.color.uint32[channel] = (u32)core::max_(values[channel], 0.f);
					else
						attachment.clearValue.color.float32[channel] = values[channel];
				}
			}

			const bool hasDepth = Pass.Depth.View != VK_NULL_HANDLE;
			DepthAttachment = VkRenderingAttachmentInfo();
			DepthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
			// An explicit multisampled depth texture carries its samples in its own image, so
			// its view is the attachment as it is.
			DepthAttachment.imageView = Pass.Depth.View;
			DepthAttachment.imageLayout = Pass.getDepthLayout();
			DepthAttachment.resolveMode = VK_RESOLVE_MODE_NONE;
			DepthAttachment.loadOp = loadOp(Pass.Depth.Clear);
			DepthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			// The clear value stays zero, the far plane: this fork uses a reversed-Z convention, hence the
			// ECFN_GREATER default of SMaterial::ZBuffer.
			StencilAttachment = DepthAttachment;
			StencilAttachment.loadOp = loadOp(Pass.ClearStencil);
			if (Pass.ReadOnlyDepth)
				DepthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
			if (Pass.ReadOnlyStencil)
				StencilAttachment.storeOp = VK_ATTACHMENT_STORE_OP_NONE;

			RenderingInfo = VkRenderingInfo();
			RenderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
			RenderingInfo.renderArea.extent.width = Pass.Size.Width;
			RenderingInfo.renderArea.extent.height = Pass.Size.Height;
			RenderingInfo.layerCount = Pass.Layers; // ignored with a view mask
			RenderingInfo.viewMask = Pass.ViewMask;
			RenderingInfo.colorAttachmentCount = Pass.ColorCount;
			// The arrays are members, so these pointers stay valid until the next call here.
			RenderingInfo.pColorAttachments = ColorAttachments;
			RenderingInfo.pDepthAttachment = hasDepth ? &DepthAttachment : nullptr;
			// Stencil is described only when the format actually carries one; pointing a
			// stencil attachment at a depth-only format is invalid.
			RenderingInfo.pStencilAttachment = (hasDepth && Pass.hasStencil()) ? &StencilAttachment : nullptr;

			if (Pass.RateImage)
			{
				RateAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR;
				RateAttachment.imageView = Pass.RateImage->getImageView();
				RateAttachment.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
				RateAttachment.shadingRateAttachmentTexelSize = { Pass.RateTileSize, Pass.RateTileSize };
				RenderingInfo.pNext = &RateAttachment;
			}

			return RenderingInfo;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
