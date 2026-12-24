// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Vulkan render targets: the attachment set one setRenderTarget() call binds, the VkRenderingInfo
// handed to vk::CmdBeginRendering, and a pool of depth images shared by the targets created without
// one of their own. This backend requires VK_KHR_dynamic_rendering, so there is no VkRenderPass path
// and the attachments are described afresh on every begin; the VkRenderingAttachmentInfo arrays are
// members, not locals, because CmdBeginRendering reads through the pointers.

#ifndef __C_VULKAN_RENDER_TARGET_H_INCLUDED__
#define __C_VULKAN_RENDER_TARGET_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanHelpers.h"
#include "SColor.h"
#include "CSubresourceStates.h"
#include "dimension2d.h"
#include <vector>

namespace irr
{
	namespace video
	{
		class CVulkanTexture;

		//! One pooled depth/stencil image owned by CVulkanDepthBufferPool: never sampled or locked.
		struct SVulkanRTTDepthBuffer
		{
			// Width/Height/SampleCount together are the pool key.
			u32 Width = 0;
			u32 Height = 0;
			VkSampleCountFlagBits SampleCount = VK_SAMPLE_COUNT_1_BIT;
			//! It was cleared with these.
			SSamplePositions SamplePositions;

			VkFormat Format = VK_FORMAT_UNDEFINED;
			VkImage Image = VK_NULL_HANDLE;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			VkImageView View = VK_NULL_HANDLE;
			VkImageAspectFlags Aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
			//! Tracked like the layouts of a CVulkanTexture, so a reuse emits the right barrier.
			VkImageLayout CurrentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		};

		//! Depth/stencil buffers shared by every render target that came without an explicit depth
		//! attachment, indexed by (width, height, sample count) -- the same strategy as the D3D12
		//! driver's pool, refcounting aside: it grows as new keys are met and lives until destroyed.
		class CVulkanDepthBufferPool
		{
		public:
			//! `preferredFormat` is a hint; the device's support decides.
			CVulkanDepthBufferPool(const SVulkanContext& context,
				VkFormat preferredFormat = VK_FORMAT_D32_SFLOAT);

			~CVulkanDepthBufferPool();

			//! The entry matching the key, created on first request; 0 (logged) means "no depth".
			SVulkanRTTDepthBuffer* checkDepthBuffer(u32 width, u32 height,
				VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT);

			//! Nothing is refcounted and nothing waits here: the device has to be idle, as in ~CVulkanDriver().
			void clear();

			//! A recording that used some of them is thrown away: what their layout is now is not known.
			void forgetLayouts()
			{
				for (SVulkanRTTDepthBuffer* depth : Buffers)
					depth->CurrentLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			}

			VkFormat getDepthFormat() const { return DepthFormat; }
			u32 getBufferCount() const { return (u32)Buffers.size(); }

		private:
			// No copying: the entries are raw device objects with single ownership.
			CVulkanDepthBufferPool(const CVulkanDepthBufferPool&);
			CVulkanDepthBufferPool& operator=(const CVulkanDepthBufferPool&);

			bool createDepthBuffer(SVulkanRTTDepthBuffer& depth);
			VkFormat pickDepthFormat(VkFormat preferred) const;

			const SVulkanContext& Context;
			VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
			std::vector<SVulkanRTTDepthBuffer*> Buffers;
		};

		//! One mip and some layers of a texture as an attachment.
		struct SVulkanAttachment
		{
			CVulkanTexture* Texture = nullptr;		//!< Null for a pooled depth buffer.
			SSubresourceRange Range;
			VkImageView View = VK_NULL_HANDLE;
			//! Where the samples of a multisampled target end up when the pass ends.
			VkImageView ResolveView = VK_NULL_HANDLE;
			VkFormat Format = VK_FORMAT_UNDEFINED;
			bool Clear = false;
			SColorf ClearColor;

			void clear(const SColorf& color)
			{
				Clear = true;
				ClearColor = color;
			}
		};

		//! What setRenderTarget() and setRenderPass() bind.
		struct SVulkanPass
		{
			//! The D3D12 limit, and the floor Vulkan guarantees for maxColorAttachments.
			static const u32 MaxColorAttachments = 8;

			SVulkanAttachment Color[MaxColorAttachments];
			u32 ColorCount = 0;
			SVulkanAttachment Depth;
			SVulkanRTTDepthBuffer* PooledDepth = nullptr;	//!< What Depth.View belongs to when it has no Texture.
			bool ClearStencil = false;	//!< Depth.Clear is the depth alone.
			bool ReadOnlyDepth = false;
			bool ReadOnlyStencil = false;	//!< Only when Depth has one.
			u32 Layers = 1;
			u32 ViewMask = 0;	//!< SRenderPassDesc::ViewMask
			//! VkClearRect::layerCount of a clear inside the pass. With a mask it goes to every view by itself.
			u32 getClearLayers() const { return ViewMask ? 1 : Layers; }
			CVulkanTexture* RateImage = nullptr;	//!< SRenderPassDesc::ShadingRateImage
			u32 RateTileSize = 0;
			//! Whether a bit that is not set lies below one that is.
			bool hasViewGap() const { return (ViewMask & (ViewMask + 1)) != 0; }
			VkSampleCountFlagBits Samples = VK_SAMPLE_COUNT_1_BIT;
			core::dimension2d<u32> Size;
			u32 ColorMask = 0xffffffff;	//!< CNullDriver::packColorMasks()

			bool hasStencil() const
			{
				return Depth.Format == VK_FORMAT_D24_UNORM_S8_UINT || Depth.Format == VK_FORMAT_D32_SFLOAT_S8_UINT;
			}
			//! Whether nothing of the depth buffer is kept.
			bool clearsDepth() const { return Depth.Clear && (ClearStencil || !hasStencil()); }
			VkImageLayout getDepthLayout() const
			{
				if (ReadOnlyStencil)
					return ReadOnlyDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_STENCIL_READ_ONLY_OPTIMAL;
				return !ReadOnlyDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL :
					hasStencil() ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
			}
		};

		//! The bound SVulkanPass: its layout transitions and its VkRenderingInfo.
		class CVulkanRenderTarget
		{
		public:
			~CVulkanRenderTarget() { reset(); }

			//! Grabs the textures: what the application drops meanwhile stays until another pass is bound.
			void set(const SVulkanPass& pass);
			void reset();
			const SVulkanPass& getPass() const { return Pass; }

			//! Colour attachments to COLOR_ATTACHMENT_OPTIMAL and depth to
			//! SVulkanPass::getDepthLayout(), ready for CmdBeginRendering.
			void bind(VkCommandBuffer commandBuffer);

			//! Attachments back to SHADER_READ_ONLY_OPTIMAL so the next pass can sample them; a pooled
			//! depth buffer has no sampled usage and stays.
			void unbind(VkCommandBuffer commandBuffer);

			//! The shading rate image into its layout before vkCmdBeginRendering, and back after vkCmdEndRendering.
			/** Its tracked layout stays the sampled one: a texture that a deferred context only reads may be
			filled by another thread before the recording is executed. */
			void beginRateImage(VkCommandBuffer commandBuffer);
			void endRateImage(VkCommandBuffer commandBuffer);

			//! A populated VkRenderingInfo for vk::CmdBeginRendering, its arrays owned here and valid
			//! until the next call to this method. storeOp is always STORE; without `clear` everything is
			//! loaded, for a pass that goes on.
			const VkRenderingInfo& getRenderingInfo(bool clear);

			u32 getColorAttachmentCount() const { return Pass.ColorCount; }

			//! VK_FORMAT_UNDEFINED without depth: a pipeline declaring one while none is bound is rejected.
			VkFormat getDepthFormat() const { return Pass.Depth.Format; }

			const core::dimension2d<u32>& getSize() const { return Pass.Size; }

			//! The positions the depth buffer was cleared with, 0 without one.
			SSamplePositions* getDepthSamplePositions() const;

			//! Whether `texture` shows some of an attachment, colour or explicit depth, that draws may write.
			bool uses(const CVulkanTexture* texture, const SSubresourceRange& range = SSubresourceRange()) const;

			//! What a texture that is not in use is sampled in: the layout of the read-only depth for all of
			//! that texture, so that every view of it agrees.
			VkImageLayout getSampledLayout(const CVulkanTexture* texture) const;

		private:
			SVulkanPass Pass;
			bool RateImageBegun = false;

			// Storage read through by CmdBeginRendering, hence members and not locals.
			VkRenderingAttachmentInfo ColorAttachments[SVulkanPass::MaxColorAttachments] = {};
			VkRenderingAttachmentInfo DepthAttachment = {};
			VkRenderingAttachmentInfo StencilAttachment = {};
			VkRenderingFragmentShadingRateAttachmentInfoKHR RateAttachment = {};
			VkRenderingInfo RenderingInfo = {};
		};

	}
}

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
