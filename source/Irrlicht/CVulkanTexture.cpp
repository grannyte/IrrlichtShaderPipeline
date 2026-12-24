// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanTexture.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_
#include "CImage.h" // CompressedSize, the raw .dds byte count the DDS loader leaves on the image
#include "CVulkanSamplerCache.h" // getVulkanAddressMode
#include "IVideoDriver.h" // STextureViewDesc
#include "os.h"
#include <string.h>

namespace irr
{
	namespace video
	{
		namespace
		{
			//! Size of `level` in a chain starting at `base`, never below 1x1.
			void getMipDimension(const core::dimension2d<u32>& base, u32 level, u32& width, u32& height)
			{
				width = base.Width >> level;
				height = base.Height >> level;
				if (!width)
					width = 1;
				if (!height)
					height = 1;
			}

			//! The bits of a 32 bit float depth as 24 bit UNORM.
			u32 depthToUnorm24(u32 bits)
			{
				f32 depth;
				memcpy(&depth, &bits, sizeof(depth));
				return static_cast<u32>(core::clamp(static_cast<f64>(depth), 0.0, 1.0) * 0xFFFFFF + 0.5);
			}

			//! The way back; the top byte is ignored.
			u32 depthFromUnorm24(u32 texel)
			{
				const f32 depth = static_cast<f32>(static_cast<f64>(texel & 0xFFFFFFu) / 0xFFFFFF);
				u32 bits;
				memcpy(&bits, &depth, sizeof(bits));
				return bits;
			}
		}

		VkFormat CVulkanTexture::getVulkanFormat(ECOLOR_FORMAT format, bool written)
		{
			// D3D11 keeps what the GPU writes R8G8B8A8 and plain textures B8G8R8A8; lock() bytes and
			// shader channels follow. Few devices can store to B8G8R8A8 either.
			if (written && format == ECF_A8R8G8B8)
				return VK_FORMAT_R8G8B8A8_UNORM;
			if (written && format == ECF_A8R8G8B8_SRGB)
				return VK_FORMAT_R8G8B8A8_SRGB;

			switch (format)
			{
			// ECF_A8R8G8B8 is 0xAARRGGBB, i.e. B,G,R,A in memory: B8G8R8A8 reads byte 0
			// as blue and needs no shader swizzle.
			case ECF_A8R8G8B8:      return VK_FORMAT_B8G8R8A8_UNORM;
			case ECF_A8R8G8B8_SRGB: return VK_FORMAT_B8G8R8A8_SRGB;
			case ECF_A8R8G8B8S:     return VK_FORMAT_R8G8B8A8_SNORM;
			// No unpacked 24 bit format is guaranteed to be sampleable, so ECF_R8G8B8 is promoted to
			// A8R8G8B8 (alpha forced to 0xFF, bytes reordered on upload) and the caller updates ColorFormat.
			case ECF_R8G8B8:        return VK_FORMAT_B8G8R8A8_UNORM;
			case ECF_A1R5G5B5:      return VK_FORMAT_A1R5G5B5_UNORM_PACK16;
			case ECF_R5G6B5:        return VK_FORMAT_R5G6B5_UNORM_PACK16;
			case ECF_R8:            return VK_FORMAT_R8_UNORM;
			case ECF_R8S:           return VK_FORMAT_R8_SNORM;
			case ECF_R8G8:          return VK_FORMAT_R8G8_UNORM;
			case ECF_R16:           return VK_FORMAT_R16_UNORM;
			case ECF_R16G16:        return VK_FORMAT_R16G16_UNORM;
			case ECF_R16G16B16A16:  return VK_FORMAT_R16G16B16A16_UNORM;
			case ECF_R16G16B16A16S: return VK_FORMAT_R16G16B16A16_SNORM;
			case ECF_R10G10B10A2:   return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
			case ECF_R11G11B10F:    return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
			case ECF_R9G9B9E5:      return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
			case ECF_R16F:          return VK_FORMAT_R16_SFLOAT;
			case ECF_G16R16F:       return VK_FORMAT_R16G16_SFLOAT;
			case ECF_A16B16G16R16F: return VK_FORMAT_R16G16B16A16_SFLOAT;
			case ECF_R32F:          return VK_FORMAT_R32_SFLOAT;
			case ECF_G32R32F:       return VK_FORMAT_R32G32_SFLOAT;
			case ECF_B32G32R32F:    return VK_FORMAT_R32G32B32_SFLOAT;
			case ECF_A32B32G32R32F: return VK_FORMAT_R32G32B32A32_SFLOAT;
			case ECF_R8_UINT:           return VK_FORMAT_R8_UINT;
			case ECF_R8G8_UINT:         return VK_FORMAT_R8G8_UINT;
			case ECF_R8G8B8A8_UINT:     return VK_FORMAT_R8G8B8A8_UINT;
			case ECF_R16_UINT:          return VK_FORMAT_R16_UINT;
			case ECF_R16G16_UINT:       return VK_FORMAT_R16G16_UINT;
			case ECF_R16G16B16A16_UINT: return VK_FORMAT_R16G16B16A16_UINT;
			case ECF_R32_UINT:          return VK_FORMAT_R32_UINT;
			case ECF_R32G32_UINT:       return VK_FORMAT_R32G32_UINT;
			case ECF_R32G32B32A32_UINT: return VK_FORMAT_R32G32B32A32_UINT;
			case ECF_R8_SINT:           return VK_FORMAT_R8_SINT;
			case ECF_R8G8_SINT:         return VK_FORMAT_R8G8_SINT;
			case ECF_R8G8B8A8_SINT:     return VK_FORMAT_R8G8B8A8_SINT;
			case ECF_R16_SINT:          return VK_FORMAT_R16_SINT;
			case ECF_R16G16_SINT:       return VK_FORMAT_R16G16_SINT;
			case ECF_R16G16B16A16_SINT: return VK_FORMAT_R16G16B16A16_SINT;
			case ECF_R32_SINT:          return VK_FORMAT_R32_SINT;
			case ECF_R32G32_SINT:       return VK_FORMAT_R32G32_SINT;
			case ECF_R32G32B32A32_SINT: return VK_FORMAT_R32G32B32A32_SINT;
			// Block-compressed. ECF_DXT2/4 (premultiplied alpha) share the BC2/BC3 block
			// layout, there is no dedicated VkFormat for them.
			case ECF_DXT1:          return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
			case ECF_DXT1_SRGB:     return VK_FORMAT_BC1_RGBA_SRGB_BLOCK;
			case ECF_DXT2:
			case ECF_DXT3:          return VK_FORMAT_BC2_UNORM_BLOCK;
			case ECF_DXT3_SRGB:     return VK_FORMAT_BC2_SRGB_BLOCK;
			case ECF_DXT4:
			case ECF_DXT5:          return VK_FORMAT_BC3_UNORM_BLOCK;
			case ECF_DXT5_SRGB:     return VK_FORMAT_BC3_SRGB_BLOCK;
			case ECF_BC4_U:         return VK_FORMAT_BC4_UNORM_BLOCK;
			case ECF_BC4_S:         return VK_FORMAT_BC4_SNORM_BLOCK;
			case ECF_BC5_U:         return VK_FORMAT_BC5_UNORM_BLOCK;
			case ECF_BC5_S:         return VK_FORMAT_BC5_SNORM_BLOCK;
			case ECF_BC6_U:         return VK_FORMAT_BC6H_UFLOAT_BLOCK;
			case ECF_BC6_S:         return VK_FORMAT_BC6H_SFLOAT_BLOCK;
			case ECF_BC7_U:         return VK_FORMAT_BC7_UNORM_BLOCK;
			case ECF_BC7_S:         return VK_FORMAT_BC7_SRGB_BLOCK;
			case ECF_D16:           return VK_FORMAT_D16_UNORM;
			case ECF_D32:           return VK_FORMAT_D32_SFLOAT;
			case ECF_D24S8:         return VK_FORMAT_D24_UNORM_S8_UINT;
			case ECF_DF32S8:        return VK_FORMAT_D32_SFLOAT_S8_UINT;
			default:
				os::Printer::log("CVulkanTexture: unsupported ECOLOR_FORMAT", ELL_ERROR);
				return VK_FORMAT_UNDEFINED;
			}
		}

		//! The same format with sRGB when it is without, and the reverse; VK_FORMAT_UNDEFINED when there is
		//! none. For the pairs of IImage::getOtherEncoding().
		static VkFormat getOtherEncoding(VkFormat format)
		{
			static const VkFormat pairs[][2] = {
				{ VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB }, { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB },
				{ VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_SRGB_BLOCK }, { VK_FORMAT_BC2_UNORM_BLOCK, VK_FORMAT_BC2_SRGB_BLOCK },
				{ VK_FORMAT_BC3_UNORM_BLOCK, VK_FORMAT_BC3_SRGB_BLOCK }, { VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC7_SRGB_BLOCK } };
			for (u32 i = 0; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
				for (u32 j = 0; j < 2; ++j)
					if (pairs[i][j] == format)
						return pairs[i][1 - j];
			return VK_FORMAT_UNDEFINED;
		}

		VkFormat CVulkanTexture::getCreatedFormat(const SVulkanContext& context, ECOLOR_FORMAT format, bool written)
		{
			const VkFormat result = getVulkanFormat(format, written);
			// AMD has no 24 bit depth. lock() still hands out D24S8 texels.
			if (result == VK_FORMAT_D24_UNORM_S8_UINT)
			{
				VkFormatProperties properties = {};
				vk::GetPhysicalDeviceFormatProperties(context.PhysicalDevice, result, &properties);
				if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
					return VK_FORMAT_D32_SFLOAT_S8_UINT;
			}
			return result;
		}

		bool CVulkanTexture::isDepthFormat(VkFormat format)
		{
			switch (format)
			{
			case VK_FORMAT_D16_UNORM:
			case VK_FORMAT_D32_SFLOAT:
			case VK_FORMAT_D24_UNORM_S8_UINT:
			case VK_FORMAT_D32_SFLOAT_S8_UINT:
				return true;
			default:
				return false;
			}
		}

		CVulkanTexture::CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
			IImage* image, u32 flags, const io::path& name)
			: ITexture(name), Context(context), Upload(upload)
		{
			DriverType = EDT_VULKAN;
			TextureType = ETT_2D;
			Source = ETS_UNKNOWN;

			if (!image)
			{
				os::Printer::log("CVulkanTexture: null image", ELL_ERROR);
				return;
			}

			OriginalSize = Size = image->getDimension();
			const ECOLOR_FORMAT sourceFormat = image->getColorFormat();
			Format = getVulkanFormat(sourceFormat);
			if (Format == VK_FORMAT_UNDEFINED)
				return; // already logged

			HasAlpha = IImage::hasAlphaFormat(sourceFormat);

			const bool expandR8G8B8 = (sourceFormat == ECF_R8G8B8);
			ColorFormat = expandR8G8B8 ? ECF_A8R8G8B8 : sourceFormat;
			Aspect = VK_IMAGE_ASPECT_COLOR_BIT;

			// A block-compressed, wide-format, cube, array or volume .dds arrives as the whole file,
			// not as pixels: the loader leaves the header in place so a driver can read the mip
			// chain, cube faces, slices and depth out of it -- see CImageLoaderDDS and
			// CD3D12Texture, which does the same.
			if (image->isCompressed())
			{
				const u8* bytes = static_cast<const u8*>(image->lock());
				const u32 byteCount = static_cast<CImage*>(image)->CompressedSize;
				const bool uploaded = bytes && uploadDdsFile(bytes, byteCount);
				image->unlock();
				if (!uploaded)
				{
					os::Printer::log("CVulkanTexture: could not upload the .dds file", name, ELL_ERROR);
					return;
				}
				createSampler(true, MipLevelCount > 1, 0,
					(TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY || TextureType == ETT_3D) ?
					ETC_CLAMP_TO_EDGE : ETC_REPEAT);
				return;
			}

			// The blit chain writes each level with a filtered downscale, which neither
			// works on block-compressed data nor on a format the device cannot filter.
			MipMaps = (flags & ETCF_CREATE_MIP_MAPS) != 0
				&& !IImage::isCompressedFormat(ColorFormat) && supportsLinearBlit();
			MipLevelCount = MipMaps ? computeMipLevels(Size.Width, Size.Height) : 1;

			// TRANSFER_SRC is unconditional: the blit chain reads level n-1, and lock()
			// copies the image back into its staging buffer.
			if (!createImage(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
				return;

			if (!createImageView())
				return;

			void* pixels = image->lock();
			if (pixels)
			{
				uploadImageData(pixels, image->getPitch(), image->getImageDataSizeInBytes(), expandR8G8B8);
				image->unlock();
			}

			Pitch = expandR8G8B8 ? (Size.Width * 4) : image->getPitch();

			if (MipLevelCount > 1)
				generateMips(true, 0, LayerCount);

			createSampler(true, MipLevelCount > 1, 0, ETC_REPEAT);
		}

		CVulkanTexture::CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
			const core::dimension2d<u32>& size, ECOLOR_FORMAT format, bool renderTarget,
			const io::path& name, u32 arrayLayers, bool storage, u32 sampleCount)
			: CVulkanTexture(context, upload, size, format, renderTarget, name, arrayLayers, storage,
				sampleCount, ETT_2D)
		{
		}

		CVulkanTexture::CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
			const core::dimension2d<u32>& size, ECOLOR_FORMAT format, bool renderTarget,
			const io::path& name, u32 arrayLayers, bool storage, u32 sampleCount, E_TEXTURE_TYPE type,
			u32 mipLevels, bool readSamples, const std::shared_ptr<SVulkanTransientBlock>& block)
			: ITexture(name), Context(context), Upload(upload), Block(block)
		{
			DriverType = EDT_VULKAN;
			LayerCount = arrayLayers ? arrayLayers : 1;
			TextureType = (LayerCount > 1) ? ETT_2D_ARRAY : ETT_2D;
			if (type == ETT_3D)
			{
				TextureType = ETT_3D;
				Depth = LayerCount;
				LayerCount = 1;
			}
			else if (type == ETT_CUBE && LayerCount == 6)
				TextureType = ETT_CUBE;
			else if (type == ETT_CUBE_ARRAY && LayerCount % 6 == 0)
				TextureType = ETT_CUBE_ARRAY;
			else if (type == ETT_CUBE || type == ETT_CUBE_ARRAY)
				os::Printer::log("CVulkanTexture: a cube needs a multiple of 6 layers, falling back to ETT_2D_ARRAY",
					name, ELL_WARNING);
			Source = ETS_UNKNOWN;

			OriginalSize = Size = size;
			// ECF_UNKNOWN is what addRenderTargetTexture() passes when it does not care.
			ColorFormat = (format == ECF_UNKNOWN) ? ECF_A8R8G8B8 : format;
			Format = getCreatedFormat(Context, ColorFormat, renderTarget || storage);
			if (Format == VK_FORMAT_UNDEFINED)
				return;
			IsDepthStencil = isDepthFormat(Format);
			IsRenderTarget = renderTarget;
			HasAlpha = IImage::hasAlphaFormat(ColorFormat);
			Pitch = size.Width * getBytesPerPixel();

			// A depth format can never be a color attachment, and only the combined
			// formats carry a stencil aspect.
			VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
			if (IsDepthStencil)
			{
				usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
				Aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
				if (Format == VK_FORMAT_D24_UNORM_S8_UINT || Format == VK_FORMAT_D32_SFLOAT_S8_UINT)
					Aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
			}
			else
			{
				if (renderTarget)
					usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
				Aspect = VK_IMAGE_ASPECT_COLOR_BIT;
			}

			// STORAGE is what a compute shader's image store needs; the format has to support it in
			// optimal tiling, which every float and 8 bit UNORM colour format does on real hardware.
			if (storage && !IsDepthStencil)
			{
				if (!supportsStorage())
					return;
				usage |= VK_IMAGE_USAGE_STORAGE_BIT;
				IsUnorderedAccess = true;
			}

			// The caller (addRenderTargetTexture) validated the count against the device limits.
			if (renderTarget && sampleCount > 1 && sampleCount <= 64 && (sampleCount & (sampleCount - 1)) == 0)
			{
				SampleCount = static_cast<VkSampleCountFlagBits>(sampleCount);
				// A depth target is sampled as a multisampled image (no averaging makes sense for
				// depth), a colour target keeps a single-sample image to resolve into.
				if (IsDepthStencil || readSamples)
					ImageSamples = SampleCount;
			}

			// As on the D3D drivers, a depth texture or volume gets a chain only when one is asked for.
			if (renderTarget && mipLevels != 1 && SampleCount == VK_SAMPLE_COUNT_1_BIT &&
				((IsDepthStencil || TextureType == ETT_3D) ? mipLevels > 1 : supportsLinearBlit()))
			{
				const u32 fullChain = computeMipLevels(Size.Width, Size.Height, Depth);
				MipLevelCount = (mipLevels && mipLevels < fullChain) ? mipLevels : fullChain;
				MipMaps = MipLevelCount > 1;
			}

			// The slices of a volume are attached as layers.
			if (!createImage(usage, (TextureType == ETT_3D) ? VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT : 0) || Block || !createImageView())
				return;
			if (SampleCount > ImageSamples &&
				!createMultisampleImage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
				return;

			clearNewImage();
			createSampler(true, MipLevelCount > 1, 0, ETC_CLAMP_TO_EDGE);
		}

		CVulkanTexture::CVulkanTexture(CVulkanTexture* texture, const STextureViewDesc& desc)
			: ITexture(texture->getName().getPath()), Context(texture->Context), Upload(texture->Upload),
			Owner(const_cast<CVulkanTexture*>(texture->getOwner()))
		{
			Owner->grab();
			const bool volume = desc.Type == ETT_3D;
			Part = SSubresourceRange(desc.FirstMip, desc.MipCount, volume ? 0 : desc.FirstSlice, volume ? 1 : desc.SliceCount);
			Part = texture->getOwnerRange(Part);

			DriverType = EDT_VULKAN;
			TextureType = desc.Type;
			Source = ETS_UNKNOWN;
			OriginalSize = Size = core::dimension2d<u32>(core::max_(texture->Size.Width >> desc.FirstMip, 1u),
				core::max_(texture->Size.Height >> desc.FirstMip, 1u));
			Depth = core::max_(texture->Depth >> desc.FirstMip, 1u);
			LayerCount = Part.SliceCount;
			MipLevelCount = desc.MipCount;
			MipMaps = MipLevelCount > 1;
			ColorFormat = desc.Format;
			Format = texture->Format;
			if (ColorFormat != texture->ColorFormat)
				Format = getOtherEncoding(Format);
			Aspect = texture->Aspect;
			HasAlpha = texture->HasAlpha;
			IsRenderTarget = texture->IsRenderTarget;
			IsDepthStencil = texture->IsDepthStencil;
			Pitch = texture->Pitch >> desc.FirstMip;
			Image = Owner->Image;
			if (createImageView())
				createSampler(true, MipLevelCount > 1, 0, ETC_CLAMP_TO_EDGE);
		}

		CVulkanTexture::CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
			const core::vector3d<u32>& size, ECOLOR_FORMAT format, const io::path& name, u32 mipLevels)
			: ITexture(name), Context(context), Upload(upload)
		{
			DriverType = EDT_VULKAN;
			TextureType = ETT_3D;
			Source = ETS_UNKNOWN;
			OriginalSize = Size = core::dimension2d<u32>(size.X, size.Y);
			Depth = size.Z;
			ColorFormat = (format == ECF_UNKNOWN) ? ECF_A8R8G8B8 : format;
			Format = getVulkanFormat(ColorFormat, true);
			if (Format == VK_FORMAT_UNDEFINED || isDepthFormat(Format) || !supportsStorage())
				return;
			HasAlpha = IImage::hasAlphaFormat(ColorFormat);
			Pitch = size.X * getBytesPerPixel();
			MipLevelCount = core::min_(core::max_(mipLevels, 1u), computeMipLevels(size.X, size.Y, size.Z));
			MipMaps = MipLevelCount > 1;

			if (!createImage(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !createImageView())
				return;
			if (MipLevelCount > 1)
			{
				StorageViews.resize(MipLevelCount, VK_NULL_HANDLE);
				for (u32 mip = 0; mip < MipLevelCount; ++mip)
					if (!createView(Image, VK_IMAGE_VIEW_TYPE_3D, Aspect, mip, 1, 0, 1, StorageViews[mip]))
						return;
			}
			// Last: it tells the caller that every view is there.
			IsUnorderedAccess = true;

			clearNewImage();
			createSampler(true, MipLevelCount > 1, 0, ETC_CLAMP_TO_EDGE);
		}

		// The slices are the ETT_2D textures CNullDriver::getTexture(files, type) loaded one by one;
		// each one's whole mip chain is copied into its layer, so the array carries the same mips
		// its slices did (all of them, or none when any slice lacks a chain).
		CVulkanTexture::CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
			const core::array<ITexture*>& slices, E_TEXTURE_TYPE type, const io::path& name)
			: ITexture(name), Context(context), Upload(upload)
		{
			DriverType = EDT_VULKAN;
			Source = ETS_UNKNOWN;
			// No API has arrays of volumes: ETT_3D_ARRAY is a volume, as on D3D12.
			if (type == ETT_3D_ARRAY)
				type = ETT_3D;
			TextureType = type;
			const bool volume = (type == ETT_3D);

			const u32 count = slices.size();
			if (count == 0)
			{
				os::Printer::log("CVulkanTexture: an array texture needs at least one slice", name, ELL_ERROR);
				return;
			}
			if (type == ETT_CUBE && count != 6)
			{
				os::Printer::log("CVulkanTexture: a cube map needs exactly 6 slices", name, ELL_ERROR);
				return;
			}
			if (type == ETT_CUBE_ARRAY && (count % 6) != 0)
			{
				os::Printer::log("CVulkanTexture: a cube array needs a multiple of 6 slices", name, ELL_ERROR);
				return;
			}
			if (type != ETT_CUBE && type != ETT_CUBE_ARRAY && type != ETT_2D_ARRAY && !volume)
			{
				os::Printer::log("CVulkanTexture: only ETT_2D_ARRAY, ETT_CUBE, ETT_CUBE_ARRAY and ETT_3D "
					"can be built from slices", name, ELL_ERROR);
				return;
			}

			// Every slice has to be one of ours, of one size and one format: vkCmdCopyImage moves
			// texels without conversion.
			CVulkanTexture* first = nullptr;
			for (u32 i = 0; i < count; ++i)
			{
				ITexture* slice = slices[i];
				if (!slice || slice->getDriverType() != EDT_VULKAN ||
					!static_cast<CVulkanTexture*>(slice)->hasDeviceResource())
				{
					os::Printer::log("CVulkanTexture: array slice is not a usable Vulkan texture", name, ELL_ERROR);
					return;
				}
				CVulkanTexture* native = static_cast<CVulkanTexture*>(slice);
				if (volume && isDepthFormat(native->getVkFormat()))
				{
					os::Printer::log("CVulkanTexture: a volume cannot have a depth format", name, ELL_ERROR);
					return;
				}
				if (!first)
					first = native;
				else if (native->getSize() != first->getSize() || native->getVkFormat() != first->getVkFormat())
				{
					os::Printer::log("CVulkanTexture: array slices differ in size or format", name, ELL_ERROR);
					return;
				}
			}

			LayerCount = volume ? 1 : count;
			Depth = volume ? count : 1;
			OriginalSize = Size = first->getSize();
			ColorFormat = first->getColorFormat();
			Format = first->getVkFormat();
			Aspect = first->getAspectMask();
			HasAlpha = first->hasAlpha();
			Pitch = first->getPitch();
			IsDepthStencil = isDepthFormat(Format);

			// The chain is copied, not rebuilt, so the array has exactly the levels every slice has. A
			// volume halves its depth as well, which the slices' own levels do not.
			MipLevelCount = volume ? 1 : first->getMipLevelCount();
			for (u32 i = 1; i < count; ++i)
				MipLevelCount = core::min_(MipLevelCount, static_cast<CVulkanTexture*>(slices[i])->getMipLevelCount());
			MipMaps = MipLevelCount > 1;

			if (!createImage(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !createImageView())
				return;

			// Ordered: the slices are existing textures, possibly rendered to earlier this frame.
			for (u32 i = 0; i < count; ++i)
				if (slices[i]->isRenderTarget() || slices[i]->isUnorderedAccess())
					Upload.followScene();
			VkCommandBuffer commandBuffer = Upload.beginOrdered();
			if (commandBuffer == VK_NULL_HANDLE)
				return;
			Upload.noteUse(commandBuffer, ComputeUse, true);

			transitionImageLayout(commandBuffer, Image, VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, Aspect, MipLevelCount, LayerCount);

			std::vector<VkImageCopy> regions(MipLevelCount);
			for (u32 layer = 0; layer < count; ++layer)
			{
				CVulkanTexture* slice = static_cast<CVulkanTexture*>(slices[layer]);
				slice->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

				for (u32 level = 0; level < MipLevelCount; ++level)
				{
					u32 width = 0, height = 0;
					getMipDimension(Size, level, width, height);

					VkImageCopy& region = regions[level];
					region = VkImageCopy();
					region.srcSubresource.aspectMask = Aspect;
					region.srcSubresource.mipLevel = level;
					region.srcSubresource.baseArrayLayer = 0;
					region.srcSubresource.layerCount = 1;
					region.dstSubresource = region.srcSubresource;
					if (volume)
						region.dstOffset.z = static_cast<s32>(layer);
					else
						region.dstSubresource.baseArrayLayer = layer;
					region.extent.width = width;
					region.extent.height = height;
					region.extent.depth = 1;
				}
				vk::CmdCopyImage(commandBuffer, slice->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, MipLevelCount, regions.data());

				slice->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			}

			transitionImageLayout(commandBuffer, Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, Aspect, MipLevelCount, LayerCount);
			Layouts.reset(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, MipLevelCount, LayerCount);
			Upload.endOrdered(commandBuffer);

			createSampler(true, MipLevelCount > 1, 0, (type == ETT_2D_ARRAY) ? ETC_REPEAT : ETC_CLAMP_TO_EDGE);
		}

		CVulkanTexture::CVulkanTexture(const SVulkanContext& context, IVulkanUploadContext& upload,
			const core::dimension2d<u32>& size, ECOLOR_FORMAT format, u32 mipLevels, u32 arrayLayers,
			bool renderTarget, VkImageCreateFlags tiledFlags, const io::path& name, STiledTextureTag)
			: ITexture(name), Context(context), Upload(upload), Tiled(std::make_unique<STiledTextureRecord>())
		{
			DriverType = EDT_VULKAN;
			LayerCount = arrayLayers ? arrayLayers : 1;
			TextureType = (LayerCount > 1) ? ETT_2D_ARRAY : ETT_2D;
			Source = ETS_UNKNOWN;
			OriginalSize = Size = size;
			ColorFormat = (format == ECF_UNKNOWN) ? ECF_A8R8G8B8 : format;
			Format = getVulkanFormat(ColorFormat, renderTarget);
			if (Format == VK_FORMAT_UNDEFINED || isDepthFormat(Format))
				return;
			IsRenderTarget = renderTarget;
			HasAlpha = IImage::hasAlphaFormat(ColorFormat);
			Pitch = size.Width * getBytesPerPixel();
			const u32 fullChain = computeMipLevels(size.Width, size.Height);
			MipLevelCount = (mipLevels && mipLevels < fullChain) ? mipLevels : fullChain;
			MipMaps = MipLevelCount > 1;

			VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
			if (renderTarget)
				usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
			if (!createImage(usage, tiledFlags) || !queryTileShape() || !createImageView())
				return;

			// Into the layout every texture is in between two uses; there is no texel to clear yet.
			VkCommandBuffer commandBuffer = Upload.beginUpload();
			if (commandBuffer == VK_NULL_HANDLE)
				return;
			transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			Upload.endUpload(commandBuffer);
			createSampler(true, MipLevelCount > 1, 0, ETC_CLAMP_TO_EDGE);
		}

		bool CVulkanTexture::queryTileShape()
		{
			u32 count = 0;
			vk::GetImageSparseMemoryRequirements(Context.Device, Image, &count, nullptr);
			std::vector<VkSparseImageMemoryRequirements> requirements(count);
			if (count)
				vk::GetImageSparseMemoryRequirements(Context.Device, Image, &count, requirements.data());
			VkMemoryRequirements memory = {};
			vk::GetImageMemoryRequirements(Context.Device, Image, &memory);

			const VkSparseImageMemoryRequirements* color = nullptr;
			for (u32 i = 0; i < count; ++i)
			{
				if (requirements[i].formatProperties.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT)
					color = &requirements[i];
				if ((requirements[i].formatProperties.aspectMask & VK_IMAGE_ASPECT_METADATA_BIT) &&
					!bindSparseMetadata(requirements[i]))
					return false;
			}
			// The alignment is the size of a sparse block, the only size the interface knows.
			if (!color || memory.alignment != TILED_RESOURCE_TILE_BYTES)
			{
				os::Printer::log("CVulkanTexture: the device has no 64 KB tiles for this image",
					getName().getPath(), ELL_ERROR);
				return false;
			}

			Tiled->Size = Size;
			Tiled->MipLevels = MipLevelCount;
			Tiled->ArraySlices = LayerCount;
			Tiled->MemoryTypeBits = memory.memoryTypeBits;
			Tiled->SingleMipTail = (color->formatProperties.flags & VK_SPARSE_IMAGE_FORMAT_SINGLE_MIPTAIL_BIT) != 0;
			Tiled->MipTailOffset = color->imageMipTailOffset;
			Tiled->MipTailStride = Tiled->SingleMipTail ? 0 : color->imageMipTailStride;

			STileShape& shape = Tiled->Shape;
			shape.TexelsWide = color->formatProperties.imageGranularity.width;
			shape.TexelsHigh = color->formatProperties.imageGranularity.height;
			shape.TexelsDeep = color->formatProperties.imageGranularity.depth;
			shape.TilesWide = Tiled->tilesWide(0);
			shape.TilesHigh = Tiled->tilesHigh(0);
			shape.TilesDeep = 1;
			shape.MipTailStart = core::min_(color->imageMipTailFirstLod, MipLevelCount);
			shape.MipTailTiles = (shape.MipTailStart < MipLevelCount) ?
				static_cast<u32>(color->imageMipTailSize / TILED_RESOURCE_TILE_BYTES) : 0;
			shape.TotalTiles = shape.MipTailTiles * (Tiled->SingleMipTail ? 1 : LayerCount);
			for (u32 mip = 0; mip < shape.MipTailStart; ++mip)
				shape.TotalTiles += Tiled->tilesWide(mip) * Tiled->tilesHigh(mip) * LayerCount;
			return true;
		}

		bool CVulkanTexture::bindSparseMetadata(const VkSparseImageMemoryRequirements& metadata)
		{
			const VkDeviceSize size = metadata.imageMipTailSize;
			const u32 parts = (metadata.formatProperties.flags & VK_SPARSE_IMAGE_FORMAT_SINGLE_MIPTAIL_BIT) ? 1 : LayerCount;
			if (size == 0)
				return true;

			VkMemoryRequirements requirements = {};
			vk::GetImageMemoryRequirements(Context.Device, Image, &requirements);
			VkMemoryAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			allocInfo.allocationSize = size * parts;
			allocInfo.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties,
				requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (allocInfo.memoryTypeIndex == 0xffffffffu || vulkanFailed("CVulkanTexture: sparse image metadata",
				vk::AllocateMemory(Context.Device, &allocInfo, nullptr, &Memory)))
				return false;

			std::vector<VkSparseMemoryBind> binds(parts);
			for (u32 i = 0; i < parts; ++i)
			{
				binds[i].resourceOffset = metadata.imageMipTailOffset + metadata.imageMipTailStride * i;
				binds[i].size = size;
				binds[i].memory = Memory;
				binds[i].memoryOffset = size * i;
				binds[i].flags = VK_SPARSE_MEMORY_BIND_METADATA_BIT;
			}
			VkSparseImageOpaqueMemoryBindInfo opaque = {};
			opaque.image = Image;
			opaque.bindCount = parts;
			opaque.pBinds = binds.data();
			VkBindSparseInfo bindInfo = {};
			bindInfo.sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO;
			bindInfo.imageOpaqueBindCount = 1;
			bindInfo.pImageOpaqueBinds = &opaque;
			return Upload.bindSparse(bindInfo);
		}

		CVulkanTexture::~CVulkanTexture()
		{
			if (Link.leave())
				CVulkanTexture::releaseDeviceObjects();
			// Not above: this may delete a pool, which the driver could still be about to empty.
			if (Tiled)
				Tiled->release();
			if (Owner)
				Owner->drop();
		}

		void CVulkanTexture::releaseDeviceObjects()
		{
			DriverType = EDT_NULL;
			if (Context.Device == VK_NULL_HANDLE)
				return;

			if (ComputeUse.Indexed || BindlessIndex != ~0u)
				Upload.forgetBindless(this, nullptr, BindlessIndex);
			MappedData = nullptr;
			if (Staging.Buffer != VK_NULL_HANDLE)
				StagingBuffers.push_back(Staging);
			for (size_t i = 0; i < StagingBuffers.size(); ++i)
			{
				vk::UnmapMemory(Context.Device, StagingBuffers[i].Memory);
				Upload.retireBuffer(StagingBuffers[i].Buffer, StagingBuffers[i].Memory);
			}
			StagingBuffers.clear();
			Staging = SStagingBuffer();
			for (SReadbackSlot& readback : Readbacks)
				releaseReadback(readback);
#ifdef VK_USE_PLATFORM_WIN32_KHR
			if (Shared)
			{
				SVulkanRetired shared;
				shared.Image = Shared->Image;
				shared.Memory = Shared->Memory;
				shared.Semaphore = Shared->Semaphore;
				Upload.retire(shared);
				Shared.reset();
			}
#endif

			// A draw recorded this frame or still in flight may reference any of these, so nothing is
			// destroyed here. Views are retired before the image they were created over.
			std::vector<VkImageView> views;
			views.swap(StorageViews);
			for (size_t i = 0; i < TargetViews.size(); ++i)
				views.push_back(TargetViews[i].View);
			TargetViews.clear();
			for (size_t i = 0; i < views.size(); ++i)
				if (views[i] != VK_NULL_HANDLE)
				{
					SVulkanRetired view;
					view.View = views[i];
					Upload.retire(view);
				}

			SVulkanRetired multisample;
			multisample.View = MsaaView;
			multisample.Image = MsaaImage;
			multisample.Memory = MsaaMemory;
			Upload.retire(multisample);
			MsaaView = VK_NULL_HANDLE;
			MsaaImage = VK_NULL_HANDLE;
			MsaaMemory = VK_NULL_HANDLE;

			SVulkanRetired self;
			self.View = View;
			self.Sampler = Sampler;
			self.Image = Owner ? VK_NULL_HANDLE : Image;
			self.Memory = Memory;
			self.Held = std::move(Block);
			Upload.retire(self);

			View = VK_NULL_HANDLE;
			Sampler = VK_NULL_HANDLE;
			Image = VK_NULL_HANDLE;
			Memory = VK_NULL_HANDLE;
		}

		void CVulkanTexture::clearNewImage()
		{
			// A freshly created image is in VK_IMAGE_LAYOUT_UNDEFINED, which no read and
			// no attachment accepts; park it in the sampled layout so binding it as a
			// texture is valid before anything has been rendered into it. Zeroed on the way, as every
			// D3D driver hands a new resource out: the memory may hold a dead texture's texels.
			VkCommandBuffer commandBuffer = Upload.beginUpload();
			if (commandBuffer != VK_NULL_HANDLE)
			{
				transitionTo(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
				VkImageSubresourceRange everything = {};
				everything.aspectMask = Aspect;
				everything.levelCount = MipLevelCount;
				everything.layerCount = LayerCount;
				const VkClearColorValue noColor = {};
				const VkClearDepthStencilValue noDepth = {};
				if (IsDepthStencil)
					vk::CmdClearDepthStencilImage(commandBuffer, Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						&noDepth, 1, &everything);
				else
					vk::CmdClearColorImage(commandBuffer, Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
						&noColor, 1, &everything);
				transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
				Upload.endUpload(commandBuffer);
			}
		}

		bool CVulkanTexture::supportsStorage() const
		{
			VkFormatProperties properties = {};
			vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, Format, &properties);
			if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)
				return true;
			os::Printer::log("CVulkanTexture: this format cannot be a storage image on this device",
				getName().getPath(), ELL_ERROR);
			return false;
		}

		bool CVulkanTexture::createImage(VkImageUsageFlags usage, VkImageCreateFlags flags)
		{
			const VkPhysicalDeviceLimits& limits = Context.DeviceProperties.limits;
			const bool cube = TextureType == ETT_CUBE || TextureType == ETT_CUBE_ARRAY;
			const u32 maxSize = (TextureType == ETT_3D) ? limits.maxImageDimension3D :
				(cube ? limits.maxImageDimensionCube : limits.maxImageDimension2D);
			if (!Size.Width || !Size.Height || !Depth || Size.Width > maxSize || Size.Height > maxSize ||
				Depth > maxSize || LayerCount > limits.maxImageArrayLayers)
			{
				os::Printer::log("CVulkanTexture: the device cannot create an image of this size",
					getName().getPath(), ELL_ERROR);
				return false;
			}

			VkImageCreateInfo imageInfo = {};
			imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			imageInfo.imageType = (TextureType == ETT_3D) ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
			imageInfo.format = Format;
			imageInfo.extent.width = Size.Width;
			imageInfo.extent.height = Size.Height;
			imageInfo.extent.depth = Depth;
			imageInfo.mipLevels = MipLevelCount;
			imageInfo.arrayLayers = LayerCount;
			imageInfo.samples = ImageSamples;
			imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
			imageInfo.usage = usage;
			// Whatever SRenderPassDesc::ShadingRateImage takes.
			if (Context.HasShadingRateImages && Format == VK_FORMAT_R8_UINT && TextureType == ETT_2D && LayerCount == 1 &&
				MipLevelCount == 1 && !IsRenderTarget && !Tiled)
				imageInfo.usage |= VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;
			imageInfo.flags = flags | (IsDepthStencil ? getSampleLocationFlag(Context, ImageSamples) : 0);
			imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			if (!IsRenderTarget && !IsDepthStencil)
				Context.shareBetweenQueues(imageInfo);
			imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			// A cube view can only be created over an image that was declared cube compatible.
			if (cube)
				imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
			// For a view with or without sRGB. The list says that no other format will come.
			const VkFormat formats[] = { Format, getOtherEncoding(Format) };
			VkImageFormatListCreateInfo formatList = {};
			formatList.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
			formatList.viewFormatCount = 2;
			formatList.pViewFormats = formats;
			if (formats[1] != VK_FORMAT_UNDEFINED)
			{
				imageInfo.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
				if (Context.DeviceProperties.apiVersion >= VK_API_VERSION_1_2)
					imageInfo.pNext = &formatList;
			}

			if (Tiled)
			{
				// Which formats and usages can be sparse is up to the device.
				VkImageFormatProperties properties = {};
				if (vk::GetPhysicalDeviceImageFormatProperties(Context.PhysicalDevice, Format, imageInfo.imageType,
					imageInfo.tiling, usage, imageInfo.flags, &properties) != VK_SUCCESS)
				{
					os::Printer::log("CVulkanTexture: the device cannot tile a texture of this format",
						getName().getPath(), ELL_ERROR);
					return false;
				}
			}

			if (vulkanFailed("vkCreateImage", vk::CreateImage(Context.Device, &imageInfo, nullptr, &Image)))
			{
				Image = VK_NULL_HANDLE;
				return false;
			}
			Layouts.reset(VK_IMAGE_LAYOUT_UNDEFINED, MipLevelCount, LayerCount);
			if (Tiled)
				return true;

			VkMemoryRequirements requirements = {};
			vk::GetImageMemoryRequirements(Context.Device, Image, &requirements);
			if (Block)
			{
				// At the start of the memory any alignment is right.
				Block->add(requirements.size);
				Block->MemoryTypes &= requirements.memoryTypeBits;
				return true;
			}

			VkMemoryAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			allocInfo.allocationSize = requirements.size;
			allocInfo.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties,
				requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (allocInfo.memoryTypeIndex == 0xffffffffu)
			{
				os::Printer::log("CVulkanTexture: no device local memory type for image", ELL_ERROR);
				vk::DestroyImage(Context.Device, Image, nullptr);
				Image = VK_NULL_HANDLE;
				return false;
			}

			if (vulkanFailed("vkAllocateMemory", vk::AllocateMemory(Context.Device, &allocInfo, nullptr, &Memory)) ||
				vulkanFailed("vkBindImageMemory", vk::BindImageMemory(Context.Device, Image, Memory, 0)))
			{
				if (Memory != VK_NULL_HANDLE)
					vk::FreeMemory(Context.Device, Memory, nullptr);
				vk::DestroyImage(Context.Device, Image, nullptr);
				Memory = VK_NULL_HANDLE;
				Image = VK_NULL_HANDLE;
				return false;
			}
			return true;
		}

		bool CVulkanTexture::createView(VkImage image, VkImageViewType type, VkImageAspectFlags aspect,
			u32 firstMip, u32 mipCount, u32 firstLayer, u32 layerCount, VkImageView& view) const
		{
			VkImageViewCreateInfo viewInfo = {};
			viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			viewInfo.image = image;
			viewInfo.viewType = type;
			viewInfo.format = Format;
			viewInfo.subresourceRange.aspectMask = aspect;
			viewInfo.subresourceRange.baseMipLevel = firstMip;
			viewInfo.subresourceRange.levelCount = mipCount;
			viewInfo.subresourceRange.baseArrayLayer = firstLayer;
			viewInfo.subresourceRange.layerCount = layerCount;
			// Not every usage of the image goes with sRGB.
			VkImageViewUsageCreateInfo usage = {};
			usage.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO;
			usage.usage = VK_IMAGE_USAGE_SAMPLED_BIT | (IsRenderTarget ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0);
			if (Owner && Format != Owner->Format)
				viewInfo.pNext = &usage;
			if (vulkanFailed("vkCreateImageView", vk::CreateImageView(Context.Device, &viewInfo, nullptr, &view)))
			{
				view = VK_NULL_HANDLE;
				return false;
			}
			return true;
		}

		bool CVulkanTexture::createImageView()
		{
			VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
			switch (TextureType)
			{
			case ETT_CUBE:       type = VK_IMAGE_VIEW_TYPE_CUBE; break;
			case ETT_CUBE_ARRAY: type = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; break;
			case ETT_2D_ARRAY:   type = VK_IMAGE_VIEW_TYPE_2D_ARRAY; break;
			case ETT_3D:         type = VK_IMAGE_VIEW_TYPE_3D; break;
			default:             break;
			}
			// A stencil aspect is never sampled here, so a combined depth/stencil view
			// exposes depth only - the shader reads a single channel.
			const VkImageAspectFlags aspect = (Aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ?
				VK_IMAGE_ASPECT_DEPTH_BIT : Aspect;
			ViewType = ImageSamples > VK_SAMPLE_COUNT_1_BIT ? VulkanMultisampledView : type;
			return createView(Image, type, aspect, Part.FirstMip, MipLevelCount, Part.FirstSlice, LayerCount, View);
		}

		VkImageView CVulkanTexture::getTargetView(u32 mip, u32 firstLayer, u32 layerCount)
		{
			const u32 layers = (TextureType == ETT_3D) ? core::max_(Depth >> core::min_(mip, 31u), 1u) : LayerCount;
			if (mip >= MipLevelCount || !layerCount || firstLayer >= layers || layerCount > layers - firstLayer)
				return VK_NULL_HANDLE;

			std::lock_guard<std::mutex> lock(TargetViewMutex);
			for (size_t i = 0; i < TargetViews.size(); ++i)
				if (TargetViews[i].Mip == mip && TargetViews[i].FirstLayer == firstLayer && TargetViews[i].LayerCount == layerCount)
					return TargetViews[i].View;

			// The depth-only aspect rule of createImageView() applies to a sampled view; an attachment
			// view over a combined format names both aspects.
			STargetView view = { mip, firstLayer, layerCount, VK_NULL_HANDLE };
			if (createView(Image, (layerCount > 1) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
				Aspect, Part.FirstMip + mip, 1, Part.FirstSlice + firstLayer, layerCount, view.View))
				TargetViews.push_back(view);
			return view.View;
		}

		SSubresourceRange CVulkanTexture::getTargetRange(u32 mip, u32 firstLayer, u32 layerCount) const
		{
			// A volume has one layout per mip.
			return (TextureType == ETT_3D) ? SSubresourceRange(mip, 1, 0, 1) : SSubresourceRange(mip, 1, firstLayer, layerCount);
		}

		bool CVulkanTexture::createMultisampleImage(VkImageUsageFlags usage)
		{
			VkImageCreateInfo imageInfo = {};
			imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			imageInfo.imageType = VK_IMAGE_TYPE_2D;
			imageInfo.format = Format;
			imageInfo.extent.width = Size.Width;
			imageInfo.extent.height = Size.Height;
			imageInfo.extent.depth = 1;
			imageInfo.mipLevels = 1; // a multisampled image has no mip chain
			imageInfo.arrayLayers = LayerCount;
			imageInfo.samples = SampleCount;
			imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
			imageInfo.usage = usage;
			imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

			if (vulkanFailed("vkCreateImage (multisample)", vk::CreateImage(Context.Device, &imageInfo, nullptr, &MsaaImage)))
			{
				MsaaImage = VK_NULL_HANDLE;
				return false;
			}
			MsaaLayout = VK_IMAGE_LAYOUT_UNDEFINED;

			VkMemoryRequirements requirements = {};
			vk::GetImageMemoryRequirements(Context.Device, MsaaImage, &requirements);

			VkMemoryAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			allocInfo.allocationSize = requirements.size;
			allocInfo.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties,
				requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (allocInfo.memoryTypeIndex == 0xffffffffu ||
				vulkanFailed("vkAllocateMemory (multisample)", vk::AllocateMemory(Context.Device, &allocInfo, nullptr, &MsaaMemory)) ||
				vulkanFailed("vkBindImageMemory (multisample)", vk::BindImageMemory(Context.Device, MsaaImage, MsaaMemory, 0)))
			{
				if (MsaaMemory != VK_NULL_HANDLE)
					vk::FreeMemory(Context.Device, MsaaMemory, nullptr);
				vk::DestroyImage(Context.Device, MsaaImage, nullptr);
				MsaaMemory = VK_NULL_HANDLE;
				MsaaImage = VK_NULL_HANDLE;
				return false;
			}

			return createView(MsaaImage, (LayerCount > 1) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
				Aspect, 0, 1, 0, LayerCount, MsaaView);
		}

		void CVulkanTexture::transitionMultisampleTo(VkCommandBuffer commandBuffer, VkImageLayout newLayout)
		{
			if (MsaaImage == VK_NULL_HANDLE || newLayout == MsaaLayout)
				return;
			transitionImageLayout(commandBuffer, MsaaImage, MsaaLayout, newLayout, Aspect, 1, LayerCount);
			MsaaLayout = newLayout;
		}

		VkImageView CVulkanTexture::getStorageView(u32 mip) const
		{
			if (MipLevelCount == 1 && mip == 0)
				return View;
			return mip < StorageViews.size() ? StorageViews[mip] : VK_NULL_HANDLE;
		}

		bool CVulkanTexture::createSampler(bool bilinear, bool trilinear, u8 anisotropic, E_TEXTURE_CLAMP wrap)
		{
			if (Sampler != VK_NULL_HANDLE && bilinear == SamplerBilinear && trilinear == SamplerTrilinear &&
				anisotropic == SamplerAnisotropic && wrap == SamplerWrap)
				return true;

			const VkSamplerAddressMode address = getVulkanAddressMode(Context, wrap);
			const bool linear = bilinear || trilinear;

			VkSamplerCreateInfo samplerInfo = {};
			samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			samplerInfo.magFilter = linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
			samplerInfo.minFilter = samplerInfo.magFilter;
			samplerInfo.mipmapMode = trilinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
			samplerInfo.addressModeU = address;
			samplerInfo.addressModeV = address;
			samplerInfo.addressModeW = address;
			samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
			samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
			samplerInfo.maxAnisotropy = 1.0f;
			samplerInfo.maxLod = static_cast<f32>(MipLevelCount);

			// samplerAnisotropy is an optional device feature; maxSamplerAnisotropy stays
			// at 1.0 when it was not enabled, which also caps the requested level.
			const f32 maxSupported = Context.DeviceProperties.limits.maxSamplerAnisotropy;
			if (anisotropic > 1 && maxSupported > 1.0f)
			{
				samplerInfo.anisotropyEnable = VK_TRUE;
				samplerInfo.maxAnisotropy = core::min_(static_cast<f32>(anisotropic), maxSupported);
			}

			VkSampler sampler = VK_NULL_HANDLE;
			if (vulkanFailed("vkCreateSampler", vk::CreateSampler(Context.Device, &samplerInfo, nullptr, &sampler)))
				return false;

			// The previous sampler may still be referenced by a descriptor set in flight.
			SVulkanRetired previous;
			previous.Sampler = Sampler;
			Upload.retire(previous);

			Sampler = sampler;
			SamplerBilinear = bilinear;
			SamplerTrilinear = trilinear;
			SamplerAnisotropic = anisotropic;
			SamplerWrap = wrap;
			return true;
		}

		bool CVulkanTexture::uploadImageData(const void* data, u32 sourcePitchBytes, u32 dataSizeBytes,
			bool expandR8G8B8)
		{
			const VkDeviceSize uploadSize = expandR8G8B8 ?
				static_cast<VkDeviceSize>(Size.Width) * Size.Height * 4 : dataSizeBytes;
			if (!data || !uploadSize)
				return false;

			SVulkanStaging staging;
			void* mapped = nullptr;
			if (!createVulkanStaging(Context, uploadSize, staging, mapped))
				return false;

			if (expandR8G8B8)
			{
				// 24 -> 32 bit widening, alpha forced opaque. The source is R,G,B in memory; D3D11
				// stores the promoted texture B,G,R,A (an A8R8G8B8 texel), so the bytes are reversed.
				const u8* source = static_cast<const u8*>(data);
				u8* dest = static_cast<u8*>(mapped);
				for (u32 y = 0; y < Size.Height; ++y)
				{
					const u8* sourceRow = source + static_cast<size_t>(y) * sourcePitchBytes;
					for (u32 x = 0; x < Size.Width; ++x)
					{
						*dest++ = sourceRow[x * 3 + 2];
						*dest++ = sourceRow[x * 3 + 1];
						*dest++ = sourceRow[x * 3 + 0];
						*dest++ = 0xff;
					}
				}
			}
			else
			{
				memcpy(mapped, data, static_cast<size_t>(uploadSize));
			}
			vk::UnmapMemory(Context.Device, staging.Memory);

			VkBufferImageCopy region = {};
			region.imageSubresource.aspectMask = Aspect;
			region.imageSubresource.layerCount = 1;
			region.imageExtent.width = Size.Width;
			region.imageExtent.height = Size.Height;
			region.imageExtent.depth = 1;
			return fillNewImage(staging, &region, 1);
		}

		bool CVulkanTexture::fillNewImage(const SVulkanStaging& staging, const VkBufferImageCopy* regions, u32 count)
		{
			// The copy queue reads at multiples of 4 bytes only.
			bool aligned = true;
			for (u32 i = 0; i < count; ++i)
				aligned = aligned && regions[i].bufferOffset % 4 == 0;
			VkCommandBuffer copy = aligned ? Upload.beginCopy(staging.Size) : VK_NULL_HANDLE;
			const bool aside = copy != VK_NULL_HANDLE;
			if (!aside)
				copy = Upload.beginUpload();
			if (copy == VK_NULL_HANDLE)
			{
				Upload.retireBuffer(staging.Buffer, staging.Memory);
				return false;
			}

			// Every level goes to TRANSFER_DST although maybe only level 0 is written here: the
			// chain must leave this function in one uniform layout, and generateMips()
			// re-transitions it anyway.
			transitionImageLayout(copy, Image, VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, Aspect, MipLevelCount, LayerCount);
			vk::CmdCopyBufferToImage(copy, staging.Buffer, Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);

			// Only the graphics queue knows the stages that read it.
			VkCommandBuffer commandBuffer = copy;
			if (aside)
				commandBuffer = Upload.endCopyAndWait(copy) ? Upload.beginUpload() : VK_NULL_HANDLE;
			if (commandBuffer == VK_NULL_HANDLE)
			{
				Upload.retireBuffer(staging.Buffer, staging.Memory);
				return false;
			}
			transitionImageLayout(commandBuffer, Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, Aspect, MipLevelCount, LayerCount);
			Layouts.reset(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, MipLevelCount, LayerCount);
			Upload.endUpload(commandBuffer, &staging);
			return true;
		}

		namespace
		{
			// The on-disk DDS layout: magic, 124-byte header, optional 20-byte DX10 header, then the
			// surfaces -- for each array slice / cube face, every mip level from the largest down
			// (a volume level is its depth slices back to back), tightly packed.
			enum
			{
				DdsMagic = 0x20534444u, // "DDS "
				DdsHeaderSize = 124,
				DdsFlagMipMapCount = 0x20000,
				DdsFlagDepth = 0x800000,
				DdsPixelFormatFourCC = 0x4,
				DdsCaps2Cubemap = 0x200,
				DdsCaps2CubemapAllFaces = 0xFC00,
				DdsCaps2Volume = 0x200000,
				DdsDx10MiscTextureCube = 0x4,
				DdsDx10DimensionTexture3D = 4,
				FourCCDx10 = 0x30315844u // "DX10"
			};

#pragma pack(push, 1)
			struct SDdsPixelFormat
			{
				u32 Size, Flags, FourCC, RGBBitCount, RBitMask, GBitMask, BBitMask, ABitMask;
			};

			struct SDdsHeader
			{
				u32 Magic;
				u32 Size, Flags, Height, Width, PitchOrLinearSize, Depth, MipMapCount;
				u32 Reserved1[11];
				SDdsPixelFormat PixelFormat;
				u32 Caps, Caps2, Caps3, Caps4, Reserved2;
			};

			struct SDdsHeaderDx10
			{
				u32 DxgiFormat, ResourceDimension, MiscFlag, ArraySize, MiscFlags2;
			};
#pragma pack(pop)

			inline u32 ddsMipExtent(u32 base, u32 level)
			{
				const u32 e = base >> level;
				return e ? e : 1;
			}
		}

		bool CVulkanTexture::uploadDdsFile(const u8* bytes, u32 byteCount)
		{
			if (!bytes || byteCount < sizeof(SDdsHeader))
			{
				os::Printer::log("CVulkanTexture: .dds data too short for a header", ELL_ERROR);
				return false;
			}

			SDdsHeader header;
			memcpy(&header, bytes, sizeof(header));
			if (header.Magic != DdsMagic || header.Size != DdsHeaderSize)
			{
				os::Printer::log("CVulkanTexture: not a .dds header", ELL_ERROR);
				return false;
			}

			u32 dataOffset = sizeof(SDdsHeader);
			u32 arraySize = 1;
			bool cube = (header.Caps2 & DdsCaps2Cubemap) != 0;
			bool volume = ((header.Flags & DdsFlagDepth) && header.Depth > 1) || (header.Caps2 & DdsCaps2Volume) != 0;
			if ((header.PixelFormat.Flags & DdsPixelFormatFourCC) && header.PixelFormat.FourCC == FourCCDx10)
			{
				if (byteCount < dataOffset + sizeof(SDdsHeaderDx10))
				{
					os::Printer::log("CVulkanTexture: .dds data too short for its DX10 header", ELL_ERROR);
					return false;
				}
				SDdsHeaderDx10 dx10;
				memcpy(&dx10, bytes + dataOffset, sizeof(dx10));
				dataOffset += sizeof(SDdsHeaderDx10);
				if (dx10.ArraySize > 1)
					arraySize = dx10.ArraySize;
				if (dx10.MiscFlag & DdsDx10MiscTextureCube)
					cube = true;
				if (dx10.ResourceDimension == DdsDx10DimensionTexture3D)
					volume = true;
			}
			if (cube && (header.Caps2 & DdsCaps2CubemapAllFaces) != DdsCaps2CubemapAllFaces &&
				!(header.PixelFormat.FourCC == FourCCDx10))
			{
				os::Printer::log("CVulkanTexture: partial cube maps (fewer than 6 faces) are not supported", ELL_ERROR);
				return false;
			}
			if (volume && (cube || arraySize > 1))
			{
				os::Printer::log("CVulkanTexture: a volume .dds cannot also be a cube map or an array", ELL_ERROR);
				return false;
			}

			// The loader already decided ColorFormat from the pixel format / DXGI format; what the
			// header adds is the geometry: dimensions, depth, mip chain, faces and slices.
			Size.Width = header.Width;
			Size.Height = header.Height;
			OriginalSize = Size;
			Depth = (volume && header.Depth) ? header.Depth : 1;
			const u32 faces = cube ? 6 : 1;
			LayerCount = faces * arraySize;
			MipLevelCount = (header.Flags & DdsFlagMipMapCount) && header.MipMapCount > 1 ? header.MipMapCount : 1;
			MipMaps = MipLevelCount > 1;
			if (volume)
				TextureType = ETT_3D;
			else if (cube)
				TextureType = (arraySize > 1) ? ETT_CUBE_ARRAY : ETT_CUBE;
			else if (LayerCount > 1)
				TextureType = ETT_2D_ARRAY;
			HasAlpha = IImage::hasAlphaFormat(ColorFormat);

			// The device has to sample this format at all; BC support is optional in Vulkan.
			VkFormatProperties properties = {};
			vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, Format, &properties);
			if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
			{
				os::Printer::log("CVulkanTexture: the device cannot sample this .dds format", ELL_ERROR);
				return false;
			}

			// Every surface, in file order, so the copy regions can be laid out in one pass. A
			// volume level is one region whose depth covers its slices, stored back to back.
			std::vector<VkBufferImageCopy> regions;
			regions.reserve(LayerCount * MipLevelCount);
			u32 offset = dataOffset;
			for (u32 layer = 0; layer < LayerCount; ++layer)
			{
				for (u32 level = 0; level < MipLevelCount; ++level)
				{
					const u32 width = ddsMipExtent(Size.Width, level);
					const u32 height = ddsMipExtent(Size.Height, level);
					const u32 depth = ddsMipExtent(Depth, level);
					const u32 levelBytes = IImage::getSurfaceSizeInBytes(ColorFormat, width, height) * depth;
					if (levelBytes == 0 || offset + levelBytes > byteCount)
					{
						os::Printer::log("CVulkanTexture: .dds file is shorter than its header claims", ELL_ERROR);
						return false;
					}

					VkBufferImageCopy region = {};
					region.bufferOffset = offset - dataOffset;
					region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
					region.imageSubresource.mipLevel = level;
					region.imageSubresource.baseArrayLayer = layer;
					region.imageSubresource.layerCount = 1;
					region.imageExtent.width = width;
					region.imageExtent.height = height;
					region.imageExtent.depth = depth;
					regions.push_back(region);

					offset += levelBytes;
				}
			}
			const VkDeviceSize dataBytes = offset - dataOffset;
			Pitch = IImage::isCompressedFormat(ColorFormat) ?
				((Size.Width + 3) / 4) * IImage::getBlockBytes(ColorFormat) :
				Size.Width * (IImage::getBitsPerPixelFromFormat(ColorFormat) / 8);

			if (!createImage(VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT) || !createImageView())
				return false;

			SVulkanStaging staging;
			void* mapped = nullptr;
			if (!createVulkanStaging(Context, dataBytes, staging, mapped))
				return false;
			memcpy(mapped, bytes + dataOffset, static_cast<size_t>(dataBytes));
			vk::UnmapMemory(Context.Device, staging.Memory);

			return fillNewImage(staging, regions.data(), static_cast<u32>(regions.size()));
		}

		void CVulkanTexture::transitionTo(VkCommandBuffer commandBuffer, VkImageLayout newLayout,
			const SSubresourceRange& range)
		{
			if (Image == VK_NULL_HANDLE)
				return;
			if ((Owner ? Owner : this)->Layouts.is(newLayout, getOwnerRange(range)))
				return;
			Upload.noteUse(commandBuffer, getComputeUse(), true);
			// A multisampled depth image needs the positions it was drawn with.
			const bool located = IsDepthStencil && getSampleLocationFlag(Context, ImageSamples);
			changeLayout(commandBuffer, newLayout, range, [&](VkImageLayout before, const SSubresourceRange& part)
			{
				if (located)
				{
					const SVulkanSampleLocations locations(getSamplePositions(), ImageSamples);
					transitionImageLayout(commandBuffer, Image, before, newLayout, Aspect, part.MipCount, part.SliceCount,
						part.FirstMip, part.FirstSlice, &locations.Info);
				}
				else
					transitionImageLayout(commandBuffer, Image, before, newLayout, Aspect, part.MipCount, part.SliceCount,
						part.FirstMip, part.FirstSlice);
			});
		}

		bool CVulkanTexture::placeInBlock()
		{
			if (vulkanFailed("vkBindImageMemory", vk::BindImageMemory(Context.Device, Image, Block->Memory, 0)) || !createImageView())
				return false;
			// As good as true: startTransient() comes before any use.
			Layouts.reset(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, MipLevelCount, LayerCount);
			return createSampler(true, MipLevelCount > 1, 0, ETC_CLAMP_TO_EDGE);
		}

		void CVulkanTexture::startTransient(VkCommandBuffer commandBuffer)
		{
			Upload.noteUse(commandBuffer, getComputeUse(), true);
			// The image barrier covers what is written through this image only, so another one is for the
			// target that had the memory.
			VkMemoryBarrier memory = {};
			memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			memory.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
			memory.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
			VkImageMemoryBarrier image = {};
			image.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			image.srcAccessMask = memory.srcAccessMask;
			image.dstAccessMask = memory.dstAccessMask;
			image.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			image.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			image.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			image.image = Image;
			image.subresourceRange.aspectMask = Aspect;
			image.subresourceRange.levelCount = MipLevelCount;
			image.subresourceRange.layerCount = LayerCount;
			vk::CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0,
				1, &memory, 0, nullptr, 1, &image);
			Layouts.reset(image.newLayout, MipLevelCount, LayerCount);
		}

		bool CVulkanTexture::isForComputeQueue() const
		{
			const CVulkanTexture& owner = *getOwner();
			bool usable = !isOutput();
			// The layouts that queue may change from.
			owner.Layouts.forEach(getOwnerRange(), [&](VkImageLayout layout, const SSubresourceRange&)
				{ usable = usable && (layout == VK_IMAGE_LAYOUT_GENERAL || layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); });
			return usable;
		}

		u32 CVulkanTexture::getBytesPerPixel() const
		{
			if (IImage::isCompressedFormat(ColorFormat))
				return 0;
			return IImage::getBitsPerPixelFromFormat(ColorFormat) / 8;
		}

		STextureShape CVulkanTexture::getShape() const
		{
			STextureShape shape;
			shape.Width = Size.Width;
			shape.Height = Size.Height;
			shape.Depth = Depth;
			shape.MipLevels = MipLevelCount;
			shape.Slices = LayerCount;
			shape.Samples = SampleCount;
			shape.BlockSize = IImage::isCompressedFormat(ColorFormat) ? 4 : 1;
			shape.BlockBytes = shape.BlockSize > 1 ? IImage::getBlockBytes(ColorFormat) : getBytesPerPixel();
			shape.NativeFormat = Format;
			shape.IsDepth = isDepthFormat(Format);
			shape.IsVolume = TextureType == ETT_3D;
			return shape;
		}

		void CVulkanTexture::releaseReadback(SReadbackSlot& readback)
		{
			if (readback.Mapped)
				vk::UnmapMemory(Context.Device, readback.Memory);
			Upload.retireBuffer(readback.Buffer, readback.Memory);
			readback = SReadbackSlot();
		}

		bool CVulkanTexture::acquireStaging(VkDeviceSize size)
		{
			// The levels of a chain need different sizes; anything large enough will do.
			for (size_t i = 0; i < StagingBuffers.size(); ++i)
				if (StagingBuffers[i].Capacity >= size && Upload.isComplete(StagingBuffers[i].LastUse, false))
				{
					Staging = StagingBuffers[i];
					StagingBuffers.erase(StagingBuffers.begin() + i);
					return true;
				}

			Staging = SStagingBuffer();
			// TRANSFER_DST as well as SRC: the same buffer receives the readback and
			// feeds unlock()'s upload, unlike a D3D12 readback heap.
			if (!createVulkanBuffer(Context, size,
				VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				Staging.Buffer, Staging.Memory))
				return false;
			Staging.Capacity = size;
			void* mapped = nullptr;
			if (vulkanFailed("CVulkanTexture: map staging buffer",
				vk::MapMemory(Context.Device, Staging.Memory, 0, VK_WHOLE_SIZE, 0, &mapped)))
			{
				Upload.retireBuffer(Staging.Buffer, Staging.Memory);
				Staging = SStagingBuffer();
				return false;
			}
			Staging.Mapped = static_cast<u8*>(mapped);
			return true;
		}

		void CVulkanTexture::releaseStaging()
		{
			if (Staging.Buffer == VK_NULL_HANDLE)
				return;
			const size_t kept = 3; // as many as an update per frame can have in flight
			if (LockCount > 1 && StagingBuffers.size() >= kept)
			{
				// Only a size that no longer fits, or a burst of locks, gets here.
				vk::UnmapMemory(Context.Device, StagingBuffers.front().Memory);
				Upload.retireBuffer(StagingBuffers.front().Buffer, StagingBuffers.front().Memory);
				StagingBuffers.erase(StagingBuffers.begin());
			}
			if (LockCount > 1)
				StagingBuffers.push_back(Staging);
			else
			{
				vk::UnmapMemory(Context.Device, Staging.Memory);
				Upload.retireBuffer(Staging.Buffer, Staging.Memory);
			}
			Staging = SStagingBuffer();
		}

		void* CVulkanTexture::lock(E_TEXTURE_LOCK_MODE mode, u32 mipmapLevel, u32 layer, E_TEXTURE_LOCK_FLAGS lockFlags)
		{
			if (Image == VK_NULL_HANDLE)
			{
				os::Printer::log("CVulkanTexture::lock: texture without GPU image",
					getName().getPath(), ELL_ERROR);
				return nullptr;
			}
			if (ImageSamples > VK_SAMPLE_COUNT_1_BIT)
			{
				os::Printer::log("CVulkanTexture::lock: a multisampled texture cannot be read",
					getName().getPath(), ELL_WARNING);
				return nullptr;
			}
			// `layer` only moves the pointer in a volume.
			const u32 mipCount = MipLevelCount ? MipLevelCount : 1;
			const u32 slice = TextureType == ETT_3D ? layer : 0;
			layer = TextureType == ETT_3D ? 0 : layer;
			layer += mipmapLevel / mipCount;
			mipmapLevel %= mipCount;
			if (layer >= LayerCount || slice >= core::max_(Depth >> mipmapLevel, 1u))
			{
				os::Printer::log("CVulkanTexture::lock: no such level or slice", getName().getPath(), ELL_WARNING);
				return nullptr;
			}

			if (Owner)
			{
				void* const data = Owner->lock(mode, Part.FirstMip + mipmapLevel, Part.FirstSlice + layer + slice);
				Pitch = Owner->Pitch;
				return data;
			}

			// Block-compressed levels hand out raw 4x4 blocks, one pitch per block row, as CD3D11Texture does.
			const bool compressed = IImage::isCompressedFormat(ColorFormat);
			const u32 bytesPerPixel = getBytesPerPixel();
			if (!compressed && !bytesPerPixel)
			{
				os::Printer::log("CVulkanTexture::lock: format has no CPU layout", ELL_WARNING);
				return nullptr;
			}

			if (MappedData)
				unlock(); // a previous lock was never released

			Lock = SLockLayout();
			getMipDimension(Size, mipmapLevel, Lock.Width, Lock.Height);
			if (TextureType == ETT_3D)
				Lock.Depth = core::max_(Depth >> mipmapLevel, 1u);
			Lock.RowPitch = compressed ? ((Lock.Width + 3) / 4) * IImage::getBlockBytes(ColorFormat) :
				Lock.Width * bytesPerPixel;
			Lock.ColorBytes = static_cast<VkDeviceSize>(Lock.RowPitch) *
				(compressed ? (Lock.Height + 3) / 4 : Lock.Height) * Lock.Depth;
			Lock.TotalBytes = Lock.ColorBytes;

			VkBufferImageCopy& region = Lock.Regions[0];
			// A copy names one aspect at a time.
			region.imageSubresource.aspectMask = (Aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : Aspect;
			region.imageSubresource.mipLevel = mipmapLevel;
			region.imageSubresource.baseArrayLayer = layer;
			region.imageSubresource.layerCount = 1;
			region.imageExtent.width = Lock.Width;
			region.imageExtent.height = Lock.Height;
			region.imageExtent.depth = Lock.Depth;
			if (ColorFormat == ECF_D24S8)
			{
				Lock.Regions[1] = region;
				Lock.Regions[1].imageSubresource.aspectMask = VK_IMAGE_ASPECT_STENCIL_BIT;
				Lock.Regions[1].bufferOffset = Lock.ColorBytes;
				Lock.RegionCount = 2;
				Lock.TotalBytes += static_cast<VkDeviceSize>(Lock.Width) * Lock.Height;
			}

			++LockCount;
			if (!acquireStaging(Lock.TotalBytes))
				return nullptr;

			LastLockMode = mode;
			// Pitch has to describe the level actually handed out, not level 0.
			Pitch = Lock.RowPitch;

			if (mode != ETLM_WRITE_ONLY)
			{
				// Behind the draws that produced this image, which may still sit in the open frame.
				if (IsRenderTarget || IsUnorderedAccess)
					Upload.followScene();
				VkCommandBuffer commandBuffer = Upload.beginOrdered();
				if (commandBuffer == VK_NULL_HANDLE)
				{
					releaseStaging();
					return nullptr;
				}

				const SSubresourceRange level(mipmapLevel, 1, layer, 1);
				transitionTo(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, level);
				vk::CmdCopyImageToBuffer(commandBuffer, Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					Staging.Buffer, Lock.RegionCount, Lock.Regions);

				transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, level);

				VkBufferMemoryBarrier toHost = {};
				toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
				toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
				toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				toHost.buffer = Staging.Buffer;
				toHost.size = VK_WHOLE_SIZE;
				vk::CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
					0, 0, nullptr, 1, &toHost, 0, nullptr);
				Upload.endOrderedAndWait(commandBuffer);
				Staging.LastUse = SVulkanTicket();

				if (Lock.RegionCount == 2)
				{
					u32* texels = reinterpret_cast<u32*>(Staging.Mapped);
					const u8* stencil = Staging.Mapped + Lock.ColorBytes;
					const bool floatDepth = Format == VK_FORMAT_D32_SFLOAT_S8_UINT;
					for (u32 i = 0; i < Lock.Width * Lock.Height; ++i)
						texels[i] = (floatDepth ? depthToUnorm24(texels[i]) : texels[i] & 0xFFFFFFu) |
							(static_cast<u32>(stencil[i]) << 24);
				}
			}

			MappedData = Staging.Mapped;
			return Staging.Mapped + Lock.ColorBytes / Lock.Depth * slice;
		}

		void CVulkanTexture::unlock()
		{
			if (Owner)
				Owner->unlock();
			if (!MappedData)
				return;
			MappedData = nullptr;

			if (LastLockMode != ETLM_READ_ONLY)
			{
				if (Lock.RegionCount == 2)
				{
					u32* texels = reinterpret_cast<u32*>(Staging.Mapped);
					u8* stencil = Staging.Mapped + Lock.ColorBytes;
					const bool floatDepth = Format == VK_FORMAT_D32_SFLOAT_S8_UINT;
					for (u32 i = 0; i < Lock.Width * Lock.Height; ++i)
					{
						stencil[i] = static_cast<u8>(texels[i] >> 24);
						if (floatDepth)
							texels[i] = depthFromUnorm24(texels[i]);
					}
				}

				VkCommandBuffer commandBuffer = Upload.beginOrdered(getFillUse());
				if (commandBuffer != VK_NULL_HANDLE)
				{
					const VkImageSubresourceLayers& target = Lock.Regions[0].imageSubresource;
					const SSubresourceRange level(target.mipLevel, 1, target.baseArrayLayer, 1);
					transitionTo(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, level);
					vk::CmdCopyBufferToImage(commandBuffer, Staging.Buffer, Image,
						VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, Lock.RegionCount, Lock.Regions);
					transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, level);
					Upload.endOrdered(commandBuffer, nullptr, &Staging.LastUse);
				}
			}

			releaseStaging();
		}

		u32 CVulkanTexture::computeMipLevels(u32 width, u32 height, u32 depth)
		{
			u32 levels = 1;
			for (u32 extent = core::max_(width, height, depth); extent > 1; extent >>= 1)
				++levels;
			return levels;
		}

		bool CVulkanTexture::supportsLinearBlit() const
		{
			if (Format == VK_FORMAT_UNDEFINED || Context.PhysicalDevice == VK_NULL_HANDLE)
				return false;

			VkFormatProperties properties = {};
			vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, Format, &properties);
			const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
				VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
			return (properties.optimalTilingFeatures & needed) == needed;
		}

		bool CVulkanTexture::supportsMinMaxFilter() const
		{
			VkFormatProperties properties = {};
			vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, Format, &properties);
			return (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_MINMAX_BIT) != 0;
		}

		void CVulkanTexture::regenerateMipMapLevels(void* mipmapData)
		{
			if (Owner)
			{
				os::Printer::log("CVulkanTexture::regenerateMipMapLevels: not for a view, only for the texture it shows", ELL_ERROR);
				return;
			}
			// mipmapData is ignored: the chain is always rebuilt from the image's own
			// level 0, never from CPU data.
			if (Tiled)
				return; // its mips are the caller's, any of their tiles may be unmapped
			if (MipLevelCount <= 1)
			{
				os::Printer::log("CVulkanTexture::regenerateMipMapLevels: texture has no mip chain "
					"(ETCF_CREATE_MIP_MAPS was not set at creation)", ELL_WARNING);
				return;
			}
			generateMips(false, 0, LayerCount);
		}

		void CVulkanTexture::regenerateMipMapLevels(u32 firstSlice, u32 sliceCount)
		{
			if (Owner)
				regenerateMipMapLevels(); // refuses
			if (Owner || MipLevelCount <= 1 || Tiled)
				return;
			if (sliceCount == 0 || firstSlice >= LayerCount || sliceCount > LayerCount - firstSlice)
			{
				os::Printer::log("CVulkanTexture::regenerateMipMapLevels: slice range out of bounds",
					getName().getPath(), ELL_WARNING);
				return;
			}
			generateMips(false, firstSlice, sliceCount);
		}

		void CVulkanTexture::generateMips(bool fresh, u32 firstLayer, u32 layerCount)
		{
			if (MipLevelCount <= 1 || Image == VK_NULL_HANDLE)
				return;

			if (IsDepthStencil || !supportsLinearBlit())
			{
				os::Printer::log("CVulkanTexture: format cannot be linearly filtered, "
					"mip levels left undefined", ELL_WARNING);
				return;
			}

			// A target was drawn by any thread; a texture that is only loaded may get its mips beside the frame.
			if (!fresh && (IsRenderTarget || IsUnorderedAccess))
				Upload.followScene();
			VkCommandBuffer commandBuffer = fresh ? Upload.beginUpload() : Upload.beginOrdered(getFillUse());
			if (commandBuffer == VK_NULL_HANDLE)
				return;

			transitionTo(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

			// Every layer of the range at once: the barriers and blits below name all of them.
			VkImageMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = Image;
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			barrier.subresourceRange.aspectMask = Aspect;
			barrier.subresourceRange.levelCount = 1;
			barrier.subresourceRange.baseArrayLayer = firstLayer;
			barrier.subresourceRange.layerCount = layerCount;

			s32 levelDepth = static_cast<s32>(Depth);
			s32 levelWidth = static_cast<s32>(Size.Width);
			s32 levelHeight = static_cast<s32>(Size.Height);

			for (u32 level = 1; level < MipLevelCount; ++level)
			{
				// The source level must be readable before it feeds the blit; every other
				// level stays a copy destination.
				barrier.subresourceRange.baseMipLevel = level - 1;
				vk::CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
					VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

				const s32 nextWidth = (levelWidth > 1) ? (levelWidth >> 1) : 1;
				const s32 nextHeight = (levelHeight > 1) ? (levelHeight >> 1) : 1;
				const s32 nextDepth = (levelDepth > 1) ? (levelDepth >> 1) : 1;

				VkImageBlit blit = {};
				blit.srcSubresource.aspectMask = Aspect;
				blit.srcSubresource.mipLevel = level - 1;
				blit.srcSubresource.baseArrayLayer = firstLayer;
				blit.srcSubresource.layerCount = layerCount;
				blit.srcOffsets[1].x = levelWidth;
				blit.srcOffsets[1].y = levelHeight;
				blit.srcOffsets[1].z = levelDepth;
				blit.dstSubresource = blit.srcSubresource;
				blit.dstSubresource.mipLevel = level;
				blit.dstOffsets[1].x = nextWidth;
				blit.dstOffsets[1].y = nextHeight;
				blit.dstOffsets[1].z = nextDepth;
				vk::CmdBlitImage(commandBuffer, Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

				levelWidth = nextWidth;
				levelHeight = nextHeight;
				levelDepth = nextDepth;
			}

			// The last level and the layers outside the range never left TRANSFER_DST; the sources
			// rejoin them there and the whole image moves to the sampled layout.
			barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
			barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			barrier.subresourceRange.baseMipLevel = 0;
			barrier.subresourceRange.levelCount = MipLevelCount - 1;
			vk::CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
			transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

			if (fresh)
				Upload.endUpload(commandBuffer);
			else
				Upload.endOrdered(commandBuffer);
			MipMaps = true;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
