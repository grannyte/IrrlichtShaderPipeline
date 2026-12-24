// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_VULKAN_TEXTURE_H_INCLUDED__
#define __C_VULKAN_TEXTURE_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "ITexture.h"
#include "IImage.h"
#include "SMaterialLayer.h" // E_TEXTURE_CLAMP
#include "irrArray.h"
#include "CVulkanHelpers.h"
#include "CTiledResourceHelpers.h"
#include "CTextureRegionHelpers.h"
#include "CSharedTextureHelpers.h"
#include "CSubresourceStates.h"
#include "CTransientTargetHelpers.h"
#include <memory>
#include <mutex>
#include <vector>

namespace irr
{
	namespace video
	{
		struct STextureViewDesc;

		//! Each target holds it, and what is left of one in the retire list.
		struct SVulkanTransientBlock : STransientBlock
		{
			explicit SVulkanTransientBlock(VkDevice device) : Device(device) {}
			~SVulkanTransientBlock()
			{
				if (Memory != VK_NULL_HANDLE)
					vk::FreeMemory(Device, Memory, nullptr);
			}
			SVulkanTransientBlock(const SVulkanTransientBlock&) = delete;
			SVulkanTransientBlock& operator=(const SVulkanTransientBlock&) = delete;

			const VkDevice Device;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			u32 MemoryTypes = 0xffffffff;	//!< Those that every image can be in.
		};

		class CVulkanTexture : public ITexture, private IDeviceObject
		{
		public:
			//! Loading path. ETCF_CREATE_MIP_MAPS in `flags` builds and fills the mip chain.
			CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
				IImage* image, u32 flags, const io::path& name);

			//! Empty, render target or storage texture, single mip. A depth format gives a
			//! depth/stencil attachment, anything else a color one; both stay sampled.
			//! `arrayLayers` > 1 makes an ETT_2D_ARRAY whose layers are reachable one at a time
			//! as attachments; `storage` adds STORAGE usage for compute writes
			//! (isUnorderedAccess()). `sampleCount` > 1 (a power of two the caller has checked
			//! against the device) makes a multisampled colour target: the samples live in a second
			//! image that is the attachment (getAttachmentView()) and is resolved into this one at the
			//! end of every pass, so sampling, lock() and copyTexture() see single-sample texels -- the
			//! explicit-resolve scheme CD3D12Texture uses. A multisampled depth texture has no resolve
			//! companion: the image itself carries the samples.
			CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
				const core::dimension2d<u32>& size, ECOLOR_FORMAT format,
				bool renderTarget, const io::path& name, u32 arrayLayers = 1, bool storage = false,
				u32 sampleCount = 1);

			//! As above with the texture type asked for: ETT_CUBE (6 layers) and ETT_CUBE_ARRAY (a
			//! multiple of 6) are honoured, ETT_3D makes a volume `arrayLayers` deep, anything else with
			//! layers falls back to ETT_2D_ARRAY. `mipLevels` other than 1 (0 for the full chain) gives a
			//! single-sample render target a chain for regenerateMipMapLevels(), which a format the device
			//! cannot blit does without. A depth format or a volume gets one only for more than one level.
			CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
				const core::dimension2d<u32>& size, ECOLOR_FORMAT format,
				bool renderTarget, const io::path& name, u32 arrayLayers, bool storage,
				u32 sampleCount, E_TEXTURE_TYPE type, u32 mipLevels = 1, bool readSamples = false,
				const std::shared_ptr<SVulkanTransientBlock>& block = nullptr);

			//! Empty ETT_3D storage texture, zeroed, writable one mip at a time (getStorageView()).
			CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
				const core::vector3d<u32>& size, ECOLOR_FORMAT format, const io::path& name, u32 mipLevels);

			//! Cube map / 2D array / cube array / volume built from already-uploaded Vulkan textures of
			//! one size and format: every slice's mip chain is copied on the GPU into one layer. `type`
			//! is ETT_CUBE (6 slices), ETT_CUBE_ARRAY (a multiple of 6), ETT_2D_ARRAY or ETT_3D, whose
			//! slices are the depth of a volume without mips.
			CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
				const core::array<ITexture*>& slices, E_TEXTURE_TYPE type, const io::path& name);

			//! Tiled texture: a sparse image, its tiles mapped by CVulkanDriver::updateTileMappings().
			//! `mipLevels` 0 gives the full chain. Colour formats only.
			CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
				const core::dimension2d<u32>& size, ECOLOR_FORMAT format, u32 mipLevels, u32 arrayLayers,
				bool renderTarget, VkImageCreateFlags tiledFlags, const io::path& name, STiledTextureTag);

			//! A view, see IVideoDriver::createTextureView(). `desc` went through checkTextureView().
			CVulkanTexture(CVulkanTexture* texture, const STextureViewDesc& desc);

			virtual ~CVulkanTexture();

			//! The texture a view is of, which has the image and the layouts. Otherwise this.
			const CVulkanTexture* getOwner() const { return Owner ? Owner : this; }
			//! A range of this in terms of getOwner().
			SSubresourceRange getOwnerRange(const SSubresourceRange& range = SSubresourceRange()) const
			{
				return Owner ? range.within(Part) : range;
			}
			//! Whether this shows something of a range of `other`.
			bool overlaps(const CVulkanTexture* other, const SSubresourceRange& range = SSubresourceRange()) const
			{
				return getOwner() == other->getOwner() && getOwnerRange().overlaps(other->getOwnerRange(range));
			}

			//! CVulkanDriver::addTransientTargets(): the constructor given a block has only made the image and added
			//! what it needs to the block. This binds it to the memory there.
			bool placeInBlock();
			//! What a transient target shares, null for every other texture.
			SVulkanTransientBlock* getTransientBlock() const { return getOwner()->Block.get(); }
			//! Takes over the memory of the block, outside a rendering instance. Not for a view.
			void startTransient(VkCommandBuffer commandBuffer);

			//! Shape and tile mappings of a tiled texture; null for every other one.
			STiledTextureRecord* getTiledRecord() const { return Tiled.get(); }

			//! Maps a staging buffer holding one mip level of one layer; the image itself is never
			//! mapped (optimal tiling has no CPU layout). A level past the last one goes on in the next
			//! layer: callers from before `layer` pass mip + layer * getMipLevelCount(). ETLM_WRITE_ONLY
			//! never waits for the GPU, reading does. A volume level is its slices back to back, a D24S8 texel has its stencil in the top byte.
			virtual void* lock(E_TEXTURE_LOCK_MODE mode = ETLM_READ_WRITE, u32 mipmapLevel = 0, u32 layer = 0,
				E_TEXTURE_LOCK_FLAGS lockFlags = ETLF_FLIP_Y_UP_RTT) _IRR_OVERRIDE_;
			virtual void unlock() _IRR_OVERRIDE_;

			//! Re-blits the chain from the current mip 0 of every layer; `mipmapData` is ignored.
			virtual void regenerateMipMapLevels(void* mipmapData = 0) _IRR_OVERRIDE_;
			virtual void regenerateMipMapLevels(u32 firstSlice, u32 sliceCount) _IRR_OVERRIDE_;

			//! ECOLOR_FORMAT -> VkFormat, VK_FORMAT_UNDEFINED (logged) when unsupported.
			//! Public so the driver can describe attachments with the same table. `written`: the
			//! channel order of render targets and storage images.
			static VkFormat getVulkanFormat(ECOLOR_FORMAT format, bool written = false);
			//! The same, with the depth format that stands in for one the device lacks.
			static VkFormat getCreatedFormat(const SVulkanContext& context, ECOLOR_FORMAT format, bool written);

			static bool isDepthFormat(VkFormat format);

			//! The real sizes of the image, for the region calls.
			STextureShape getShape() const;

			//! CVulkanDriver::beginTextureReadback()
			struct SReadbackSlot
			{
				VkBuffer Buffer = VK_NULL_HANDLE;	//!< kept for the next copy that fits
				VkDeviceMemory Memory = VK_NULL_HANDLE;
				VkDeviceSize Capacity = 0;
				const u8* Mapped = nullptr;
				STextureRegionLayout Layout;
				bool Started = false;
				SVulkanTicket Ticket;
				SRecordingToken Recording;		//!< from a deferred context: holds the upload serial instead
			};
			SReadbackSlot Readbacks[4];
#ifdef VK_USE_PLATFORM_WIN32_KHR
			//! CVulkanDriver::addSharedTexture()
			struct SSharedMemory
			{
				VkImage Image = VK_NULL_HANDLE;
				VkDeviceMemory Memory = VK_NULL_HANDLE;
				VkSemaphore Semaphore = VK_NULL_HANDLE;	//!< a timeline, or the fence of a D3D device
				SSharedHandles Handles;
				u64 Last = 0;
			};
			std::unique_ptr<SSharedMemory> Shared;
#endif
			//! Hands the buffer of a slot to the retire list.
			void releaseReadback(SReadbackSlot& readback);

			VkImage getImage() const { return Image; }
			//! The view over every mip and layer: 2D, 2D_ARRAY, CUBE, CUBE_ARRAY or 3D per getTextureType().
			VkImageView getImageView() const { return View; }
			//! VulkanMultisampledView when the samples are read one by one.
			VkImageViewType getViewType() const { return ViewType; }
			virtual u32 getNumMultiSamples() const _IRR_OVERRIDE_ { return ImageSamples > VK_SAMPLE_COUNT_1_BIT ? ImageSamples : 0; }
			//! One mip of some layers as an attachment, made on first use and kept. The slices of a volume
			//! count as layers. A 2D view of one layer, a 2D array view of several; null when out of range.
			VkImageView getTargetView(u32 mip, u32 firstLayer, u32 layerCount);
			//! The part of the image that attachment covers, in terms of the tracked layouts.
			SSubresourceRange getTargetRange(u32 mip, u32 firstLayer, u32 layerCount) const;
			//! The samples of a multisampled colour target, resolved into getTargetView() when a pass ends;
			//! null for every other texture.
			VkImageView getMultisampleView() const { return MsaaView; }
			//! Samples a pass rendering into this texture rasterizes at; 1 for everything but a
			//! multisampled render target.
			VkSampleCountFlagBits getSampleCount() const { return SampleCount; }

			//! A multisampled depth texture was cleared with these.
			SSamplePositions& getSamplePositions() { return (Owner ? Owner : this)->SamplePositions; }
			//! Layout barrier on the multisampled companion image, a no-op when there is none.
			void transitionMultisampleTo(VkCommandBuffer commandBuffer, VkImageLayout newLayout);
			//! One mip of a storage texture, what a UAV binding writes; null past the last one.
			VkImageView getStorageView(u32 mip) const;
			VkSampler getSampler() const { return Sampler; }
			VkFormat getVkFormat() const { return Format; }
			//! Whether SMaterialLayer::MinMaxFilter works on this format; some devices have it for one channel only.
			bool supportsMinMaxFilter() const;
			//! Whether every mip and layer is in one layout. In the order of recording: a deferred context finds
			//! and leaves textures in the sampled layout.
			bool isInLayout(VkImageLayout layout, const SSubresourceRange& range = SSubresourceRange()) const
			{
				return getOwner()->Layouts.is(layout, getOwnerRange(range));
			}
			VkImageAspectFlags getAspectMask() const { return Aspect; }
			u32 getMipLevelCount() const { return MipLevelCount; }
			u32 getLayerCount() const { return LayerCount; }
			//! Slices of a volume, 1 for everything else.
			u32 getDepth() const { return Depth; }

			//! False when the image could not be created; a constructor cannot report that
			//! otherwise, so the caller must check this and drop the object.
			bool hasDeviceResource() const { return Image != VK_NULL_HANDLE; }

			//! Barriers that bring the range to a layout. No-op if already there.
			void transitionTo(VkCommandBuffer commandBuffer, VkImageLayout newLayout,
				const SSubresourceRange& range = SSubresourceRange());

			//! False for what is rendered to: such an image belongs to the family of the graphics queue, for
			//! sharing one costs its compression.
			bool isForComputeQueue() const;
			bool isOutput() const { return getOwner()->IsRenderTarget || getOwner()->IsDepthStencil; }
			//! See CVulkanDriver::getBindlessIndex(). A view has its own.
			u32 BindlessIndex = ~0u;
			SVulkanComputeUse& getComputeUse() { return (Owner ? Owner : this)->ComputeUse; }
			//! For IVulkanUploadContext::beginOrdered(). A target is null, so always in order: a pass that finds
			//! it in the right layout leaves no mark.
			const SVulkanComputeUse* getFillUse()
			{
				const CVulkanTexture& owner = *getOwner();
				return owner.IsRenderTarget || owner.IsUnorderedAccess ? nullptr : &owner.ComputeUse;
			}

			//! For a layout change recorded elsewhere: calls barrier(old layout, part) for the parts that need one,
			//! counted in the image.
			template <class F>
			void changeLayout(VkCommandBuffer commandBuffer, VkImageLayout layout, const SSubresourceRange& range, F barrier)
			{
				CVulkanTexture* const owner = Owner ? Owner : this;
				owner->Layouts.set(getOwnerRange(range), layout, barrier);
				if (owner->ComputeUse.Indexed)
					Upload.noteBindlessLayout(commandBuffer, owner, owner->isInLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
			}
			//! What getStorageView() of that mip writes to.
			SSubresourceRange getStorageRange(u32 mip) const { return SSubresourceRange(mip, 1, 0, SSubresourceRange::Rest); }

			//! Rebuilds the sampler from SMaterialLayer settings, no-op if unchanged.
			bool createSampler(bool bilinear, bool trilinear, u8 anisotropic, E_TEXTURE_CLAMP wrap);

		private:
			void releaseDeviceObjects() _IRR_OVERRIDE_;
			bool createImage(VkImageUsageFlags usage, VkImageCreateFlags flags = 0);
			//! Fills Tiled from the new sparse image. False (logged) without 64 KB tiles.
			bool queryTileShape();
			//! Memory for what some devices keep beside the texels of a sparse image; it has to be
			//! there before the first use, tiles or not.
			bool bindSparseMetadata(const VkSparseImageMemoryRequirements& metadata);
			bool createImageView();
			bool createView(VkImage image, VkImageViewType type, VkImageAspectFlags aspect, u32 firstMip,
				u32 mipCount, u32 firstLayer, u32 layerCount, VkImageView& view) const;
			//! Zeroes every mip and layer of a new image and leaves it in the sampled layout.
			void clearNewImage();
			//! The device can write this format from a shader; logged when it cannot.
			bool supportsStorage() const;
			//! The multisampled companion of a colour render target (SampleCount samples, one mip,
			//! LayerCount layers) and its view.
			bool createMultisampleImage(VkImageUsageFlags usage);

			//! Fills the new image, ending in SHADER_READ_ONLY_OPTIMAL. Takes `staging` over.
			bool fillNewImage(const SVulkanStaging& staging, const VkBufferImageCopy* regions, u32 count);

			//! Staging buffer + fillNewImage() of mip 0 of layer 0.
			//! `expandR8G8B8` widens 24 bit source rows to 32 bit with alpha 0xFF.
			bool uploadImageData(const void* data, u32 sourcePitchBytes, u32 dataSizeBytes,
				bool expandR8G8B8);

			//! The raw-file path of CImageLoaderDDS (block-compressed, wide format, cube map, array
			//! or volume), which hands over the RAW .dds file (header included,
			//! CImage::CompressedSize bytes) rather than pixels, the way DDSTextureLoader12 consumes
			//! it on D3D12. Parses the header, creates the image with every mip level, cube face,
			//! array slice and depth slice the file carries, and uploads them all in one copy. False
			//! (logged) on a malformed or truncated file.
			bool uploadDdsFile(const u8* bytes, u32 byteCount);


			//! floor(log2(max(w,h,d))) + 1, i.e. a chain down to 1x1x1.
			static u32 computeMipLevels(u32 width, u32 height, u32 depth = 1);

			//! vkCmdBlitImage needs the format blittable and linearly filterable in optimal tiling.
			bool supportsLinearBlit() const;

			//! `fresh`: called while loading, before anything can have recorded a use of the image.
			void generateMips(bool fresh, u32 firstLayer, u32 layerCount);

			//! Bytes per pixel of ColorFormat, 0 for a block-compressed format.
			u32 getBytesPerPixel() const;

			const SVulkanContext& Context;
			IVulkanUploadContext& Upload;
			CVulkanTexture* Owner = nullptr;	//!< Of a view, grabbed; never a view itself.
			SSubresourceRange Part;	//!< What a view shows of it.
			CLiveDeviceObjects::CLink Link{ Upload.getLiveObjects(), *this };

			std::unique_ptr<STiledTextureRecord> Tiled;
			std::shared_ptr<SVulkanTransientBlock> Block;

			VkImage Image = VK_NULL_HANDLE;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			VkImageView View = VK_NULL_HANDLE;
			VkImageViewType ViewType = VK_IMAGE_VIEW_TYPE_2D;
			//! getTargetView(), behind a lock: contexts recording on several threads may each bind a slice.
			struct STargetView
			{
				u32 Mip, FirstLayer, LayerCount;
				VkImageView View;
			};
			std::vector<STargetView> TargetViews;
			std::mutex TargetViewMutex;
			//! Per-mip views of a storage texture with a chain.
			std::vector<VkImageView> StorageViews;
			VkSampler Sampler = VK_NULL_HANDLE;
			VkFormat Format = VK_FORMAT_UNDEFINED;
			CSubresourceStates<VkImageLayout> Layouts{ VK_IMAGE_LAYOUT_UNDEFINED };
			VkImageAspectFlags Aspect = VK_IMAGE_ASPECT_COLOR_BIT;
			u32 MipLevelCount = 1;
			u32 LayerCount = 1;
			//! Slices of an ETT_3D texture; 1 for everything else.
			u32 Depth = 1;

			//! Sample count of the attachment a pass renders into (see getSampleCount()).
			VkSampleCountFlagBits SampleCount = VK_SAMPLE_COUNT_1_BIT;
			SSamplePositions SamplePositions;
			SVulkanComputeUse ComputeUse;
			//! Samples of Image itself: SampleCount for a depth texture and one whose samples are read, 1 otherwise --
			//! a multisampled colour target keeps Image single-sample as the resolve destination.
			VkSampleCountFlagBits ImageSamples = VK_SAMPLE_COUNT_1_BIT;
			//! The multisampled companion of a colour render target, see the constructor comment.
			VkImage MsaaImage = VK_NULL_HANDLE;
			VkDeviceMemory MsaaMemory = VK_NULL_HANDLE;
			VkImageView MsaaView = VK_NULL_HANDLE;
			VkImageLayout MsaaLayout = VK_IMAGE_LAYOUT_UNDEFINED;

			// Settings the current sampler was built with, tested by createSampler().
			bool SamplerBilinear = true;
			bool SamplerTrilinear = false;
			u8 SamplerAnisotropic = 0;
			E_TEXTURE_CLAMP SamplerWrap = ETC_REPEAT;

			// The mapped lock()/unlock() staging buffer, one of StagingBuffers while locked.
			struct SStagingBuffer
			{
				VkBuffer Buffer = VK_NULL_HANDLE;
				VkDeviceMemory Memory = VK_NULL_HANDLE;
				VkDeviceSize Capacity = 0;
				u8* Mapped = nullptr;
				SVulkanTicket LastUse;	//!< The copy to or from it recorded last.
			};
			//! Kept from the second lock on: a texture rewritten every frame cycles through a few of
			//! them instead of allocating memory each time.
			std::vector<SStagingBuffer> StagingBuffers;
			SStagingBuffer Staging;
			u32 LockCount = 0;
			void* MappedData = nullptr;
			bool acquireStaging(VkDeviceSize size);
			//! Back to StagingBuffers, or to the retire list.
			void releaseStaging();

			//! The buffer side of a lock: a copy region per aspect, and the bytes they cover.
			struct SLockLayout
			{
				u32 Width = 0, Height = 0, Depth = 1;
				u32 RowPitch = 0;
				VkDeviceSize ColorBytes = 0;	//!< colour or depth, what the caller sees
				VkDeviceSize TotalBytes = 0;	//!< plus one byte of stencil per texel for D24S8
				VkBufferImageCopy Regions[2] = {};
				u32 RegionCount = 1;
			};
			SLockLayout Lock;
			E_TEXTURE_LOCK_MODE LastLockMode = ETLM_READ_WRITE;
		};

	}
}

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
