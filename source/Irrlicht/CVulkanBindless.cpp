// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The part of CVulkanDriver behind IVideoDriver::getBindlessIndex().
//
// Descriptors. One set with an array for each kind of texture and one with the buffers, both for all
// recorders. Two rather than one for each array, because a device may bind no more than 8 and the driver has 5
// already. A new index is written into them at once: what is recorded or executing does not know it. A
// buffer that gets bigger changes a descriptor that may be in use, so the next reader fills a new set.
//
// Layouts. An image with an index is in the sampled layout for every draw and dispatch that reads the arrays,
// unless that draw has it bound. The driver leaves nearly every image there anyway: BindlessUnready has the
// others, with the recorder that left them. A view has an index of its own; layouts and uses are those of the
// texture it is of.
//
// Order. What such a draw or dispatch reads is not known, so all of them together are one use of
// everything with an index (BindlessUse), where the compute queue is concerned.

#include "CVulkanDriver.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "BindlessShaderInclude.h"
#include "CVulkanTexture.h"
#include "CVulkanHardwareBuffer.h"
#include "IComputebuffer.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			//! Its binding in the set of the textures.
			u32 bindingOf(const CVulkanTexture& texture)
			{
				switch (texture.getViewType())
				{
				case VK_IMAGE_VIEW_TYPE_2D_ARRAY:	return 1;
				case VK_IMAGE_VIEW_TYPE_CUBE:		return 2;
				case VK_IMAGE_VIEW_TYPE_3D:			return 3;
				default:							return 0;
				}
			}
		}

		bool CVulkanDriver::hasBindlessLimits(const VkPhysicalDeviceDescriptorIndexingFeatures& features,
			const VkPhysicalDeviceDescriptorIndexingProperties& limits, u32 boundSets)
		{
			// The ones of a material come on top.
			const u32 textures = BindlessTextureKinds * MaxBindlessIndices + 256;
			const u32 buffers = MaxBindlessIndices + 256;
			return features.runtimeDescriptorArray && features.descriptorBindingPartiallyBound &&
				features.descriptorBindingUpdateUnusedWhilePending && features.descriptorBindingSampledImageUpdateAfterBind &&
				features.descriptorBindingStorageBufferUpdateAfterBind && features.shaderSampledImageArrayNonUniformIndexing &&
				features.shaderStorageBufferArrayNonUniformIndexing && limits.robustBufferAccessUpdateAfterBind &&
				boundSets > BindlessBufferSet &&
				limits.maxUpdateAfterBindDescriptorsInAllPools >= textures + 4 * buffers &&
				limits.maxPerStageUpdateAfterBindResources >= textures + buffers &&
				limits.maxPerStageDescriptorUpdateAfterBindSampledImages >= textures &&
				limits.maxDescriptorSetUpdateAfterBindSampledImages >= textures &&
				limits.maxPerStageDescriptorUpdateAfterBindStorageBuffers >= buffers &&
				limits.maxDescriptorSetUpdateAfterBindStorageBuffers >= buffers;
		}

		bool CVulkanDriver::createBindlessLayouts()
		{
			Context.BindlessLayouts[0] = EmptySetLayout;
			for (u32 kind = 0; kind < BindlessKinds; ++kind)
			{
				VkDescriptorSetLayoutBinding bindings[BindlessTextureKinds] = {};
				VkDescriptorBindingFlags flags[BindlessTextureKinds] = {};
				const u32 count = kind ? 1 : BindlessTextureKinds;
				for (u32 i = 0; i < count; ++i)
				{
					bindings[i].binding = i;
					bindings[i].descriptorType = kind ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
					bindings[i].descriptorCount = MaxBindlessIndices;
					bindings[i].stageFlags = VK_SHADER_STAGE_ALL;
					flags[i] = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT | VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
						VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
				}
				VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {};
				flagsInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
				flagsInfo.bindingCount = count;
				flagsInfo.pBindingFlags = flags;
				VkDescriptorSetLayoutCreateInfo info = {};
				info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
				info.pNext = &flagsInfo;
				info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
				info.bindingCount = count;
				info.pBindings = bindings;
				if (vulkanFailed("CVulkanDriver: bindless set layout",
					vk::CreateDescriptorSetLayout(Context.Device, &info, nullptr, &Context.BindlessLayouts[1 + kind])))
					return false;
			}
			return true;
		}

		void CVulkanDriver::destroyBindless()
		{
			for (u32 kind = 0; kind < BindlessKinds; ++kind)
			{
				if (BindlessPools[kind])
					vk::DestroyDescriptorPool(Context.Device, BindlessPools[kind], nullptr);
				if (Context.BindlessLayouts[1 + kind])
					vk::DestroyDescriptorSetLayout(Context.Device, Context.BindlessLayouts[1 + kind], nullptr);
				BindlessPools[kind] = VK_NULL_HANDLE;
				Context.BindlessLayouts[1 + kind] = VK_NULL_HANDLE;
			}
		}

		bool CVulkanDriver::createBindlessSet(u32 kind)
		{
			VkDescriptorPoolSize size = {};
			size.type = kind ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			size.descriptorCount = (kind ? 1 : BindlessTextureKinds) * MaxBindlessIndices;
			VkDescriptorPoolCreateInfo poolInfo = {};
			poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
			poolInfo.maxSets = 1;
			poolInfo.poolSizeCount = 1;
			poolInfo.pPoolSizes = &size;
			VkDescriptorPool pool = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanDriver: bindless descriptor pool",
				vk::CreateDescriptorPool(Context.Device, &poolInfo, nullptr, &pool)))
				return false;

			VkDescriptorSetAllocateInfo setInfo = {};
			setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			setInfo.descriptorPool = pool;
			setInfo.descriptorSetCount = 1;
			setInfo.pSetLayouts = &Context.BindlessLayouts[1 + kind];
			VkDescriptorSet set = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanDriver: bindless descriptor set",
				vk::AllocateDescriptorSets(Context.Device, &setInfo, &set)))
			{
				vk::DestroyDescriptorPool(Context.Device, pool, nullptr);
				return false;
			}
			BindlessPools[kind] = pool;
			BindlessSets[kind] = set;
			for (u32 i = 0; i < BindlessEntries[kind].size(); ++i)
				describeBindless(kind, i);
			return true;
		}

		void CVulkanDriver::describeBindless(u32 kind, u32 index)
		{
			const SVulkanBindlessEntry& entry = BindlessEntries[kind][index];
			VkDescriptorImageInfo image = {};
			VkDescriptorBufferInfo buffer = {};
			VkWriteDescriptorSet write = {};
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstSet = BindlessSets[kind];
			write.dstArrayElement = index;
			write.descriptorCount = 1;
			if (entry.Texture)
			{
				image.imageView = entry.Texture->getImageView();
				image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				write.dstBinding = bindingOf(*entry.Texture);
				write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
				write.pImageInfo = &image;
			}
			else
			{
				buffer.buffer = entry.Buffer ? entry.Buffer->getBuffer() : VK_NULL_HANDLE;
				if (!buffer.buffer) // nothing has this index
					return;
				buffer.range = VK_WHOLE_SIZE;
				write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
				write.pBufferInfo = &buffer;
			}
			if (entry.Texture || entry.Buffer)
				vk::UpdateDescriptorSets(Context.Device, 1, &write, 0, nullptr);
		}

		u32 CVulkanDriver::getBindlessIndex(ITexture* texture)
		{
			if (!queryFeature(EVDF_BINDLESS))
				return CNullDriver::getBindlessIndex(texture);
			if (!canBeBindless(texture))
				return ~0u;
			CVulkanTexture* const native = texture->getDriverType() == EDT_VULKAN ? static_cast<CVulkanTexture*>(texture) : nullptr;
			if (!native || native->getImageView() == VK_NULL_HANDLE)
			{
				refuse("getBindlessIndex", "not a texture of this driver that shaders can read");
				return ~0u;
			}
			if (native->getTransientBlock())
			{
				// It must not be made readable while another one has the memory.
				refuse("getBindlessIndex", "a target that shares its memory has none");
				return ~0u;
			}
			return ResourceOwner->addBindless(native, nullptr, native->getComputeUse(), native->BindlessIndex, getBindlessRecorder());
		}

		u32 CVulkanDriver::getBindlessIndex(scene::IComputeBuffer* buffer)
		{
			if (!queryFeature(EVDF_BINDLESS))
				return CNullDriver::getBindlessIndex(buffer);
			CVulkanHardwareBuffer* const native = updateComputeBuffer(buffer);
			if (!native || native->size() < 4)
			{
				refuse("getBindlessIndex", "no buffer, or an empty one");
				return ~0u;
			}
			return ResourceOwner->addBindless(nullptr, native, native->ComputeUse, native->BindlessIndex, VK_NULL_HANDLE);
		}

		u32 CVulkanDriver::addBindless(CVulkanTexture* texture, CVulkanHardwareBuffer* buffer, SVulkanComputeUse& use,
			u32& index, VkCommandBuffer recorder)
		{
			std::lock_guard<std::mutex> lock(BindlessMutex);
			if (index != ~0u)
				return index;

			const u32 kind = texture ? 0 : 1;
			if (!BindlessSets[kind] && !createBindlessSet(kind))
				return ~0u;
			if (!BindlessFree[kind].empty())
			{
				index = BindlessFree[kind].back();
				BindlessFree[kind].pop_back();
			}
			else if (BindlessEntries[kind].size() < MaxBindlessIndices)
			{
				index = static_cast<u32>(BindlessEntries[kind].size());
				BindlessEntries[kind].resize(index + 1);
			}
			else
			{
				refuse("getBindlessIndex", "no index is left");
				return ~0u;
			}
			BindlessEntries[kind][index].Texture = texture;
			BindlessEntries[kind][index].Buffer = buffer;
			describeBindless(kind, index);

			// Of what was done with it so far only the writes concern those that read by index.
			if (use.Written > BindlessUse.Written)
				BindlessUse.Written = use.Written.load();
			if (texture)
			{
				CVulkanTexture* const owner = const_cast<CVulkanTexture*>(texture->getOwner());
				if (!use.Indexed && owner->isOutput())
					++BindlessOutputs;
				if (!use.Indexed && !owner->isInLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
					BindlessUnready[owner] = recorder;
			}
			use.Indexed = true;
			return index;
		}

		void CVulkanDriver::replaceBindless()
		{
			BindlessBuffersMoved = true;
		}

		void CVulkanDriver::forgetBindless(CVulkanTexture* texture, CVulkanHardwareBuffer* buffer, u32& index)
		{
			{
				std::lock_guard<std::mutex> lock(BindlessMutex);
				if (texture && texture->getOwner() == texture)
				{
					BindlessUnready.erase(texture);
					if (texture->isOutput())
						--BindlessOutputs;
				}
				if (index == ~0u) // only views had one
					return;
				BindlessEntries[texture ? 0 : 1][index] = SVulkanBindlessEntry();
			}
			SVulkanRetired retired;
			(texture ? retired.BindlessTexture : retired.BindlessBuffer) = index;
			retire(retired);
			index = ~0u;
		}

		void CVulkanDriver::destroyRetired(const SVulkanRetired& retired)
		{
			destroyVulkanRetired(Context.Device, retired);
			if (retired.BindlessTexture == ~0u && retired.BindlessBuffer == ~0u)
				return;
			CVulkanDriver& owner = *ResourceOwner;
			std::lock_guard<std::mutex> lock(owner.BindlessMutex);
			if (retired.BindlessTexture != ~0u)
				owner.BindlessFree[0].push_back(retired.BindlessTexture);
			if (retired.BindlessBuffer != ~0u)
				owner.BindlessFree[1].push_back(retired.BindlessBuffer);
		}

		void CVulkanDriver::noteBindlessLayout(VkCommandBuffer commandBuffer, CVulkanTexture* texture, bool ready)
		{
			std::lock_guard<std::mutex> lock(BindlessMutex);
			if (ready)
				BindlessUnready.erase(texture);
			else
				BindlessUnready[texture] = BindlessRecorders.count(commandBuffer) ? commandBuffer : VK_NULL_HANDLE;
		}

		VkCommandBuffer CVulkanDriver::getBindlessRecorder() const
		{
			return ResourceOwner == this ? VK_NULL_HANDLE : Frames[CurrentFrameIndex].CommandBuffer;
		}

		void CVulkanDriver::readyBindless(VkCommandBuffer commandBuffer, bool skipOutputs)
		{
			CVulkanDriver& owner = *ResourceOwner;
			const VkCommandBuffer recorder = getBindlessRecorder();
			std::vector<std::pair<CVulkanTexture*, SSubresourceRange>> parts;
			const auto find = [&]
			{
				std::lock_guard<std::mutex> lock(owner.BindlessMutex);
				parts.clear();
				for (const auto& entry : owner.BindlessUnready)
				{
					CVulkanTexture* const texture = entry.first;
					if (entry.second != recorder)
						continue;
					if (!skipOutputs || (!isBoundForOutput(texture) && getSampledLayout(texture) == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
						parts.emplace_back(texture, SSubresourceRange());
					else if (getSampledLayout(texture) == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
						// One mip or slice may be drawn to while a view of another is read.
						for (u32 layer = 0; layer < texture->getLayerCount(); ++layer)
							for (u32 mip = 0; mip < texture->getMipLevelCount(); ++mip)
							{
								const SSubresourceRange part(mip, 1, layer, 1);
								if (!texture->isInLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, part) && !isBoundForOutput(texture, part))
									parts.emplace_back(texture, part);
							}
				}
				return !parts.empty();
			};
			if (!find())
				return;

			// Not in the middle of an upload from another thread. BindlessMutex is not held: this orders with the
			// compute queue, which takes other locks.
			std::unique_lock<std::recursive_mutex> uploads(owner.UploadMutex, std::defer_lock);
			if (!recorder)
			{
				uploads.lock();
				find();
			}
			if (SceneOpen && commandBuffer == Frames[CurrentFrameIndex].CommandBuffer)
				suspendRendering();
			for (const auto& part : parts)
				part.first->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, part.second);
		}

		bool CVulkanDriver::isBindlessForComputeQueue()
		{
			// The images of targets belong to the graphics queue, and any of them may be read.
			if (BindlessOutputs)
				return false;
			std::lock_guard<std::mutex> lock(BindlessMutex);
			for (const auto& entry : BindlessUnready)
				if (!entry.first->isForComputeQueue())
					return false;
			return true;
		}

		const VkDescriptorSet* CVulkanDriver::prepareBindless(VkCommandBuffer commandBuffer)
		{
			CVulkanDriver& owner = *ResourceOwner;
			BindlessRead = true;
			readyBindless(commandBuffer, true);
			noteUse(commandBuffer, owner.BindlessUse, false);

			SVulkanRetired retired;
			{
				std::lock_guard<std::mutex> lock(owner.BindlessMutex);
				if (owner.BindlessBuffersMoved.exchange(false) && owner.BindlessPools[1])
				{
					retired.DescriptorPool = owner.BindlessPools[1];
					if (!owner.createBindlessSet(1))
					{
						owner.BindlessBuffersMoved = true;
						return nullptr;
					}
				}
				for (u32 kind = 0; kind < BindlessKinds; ++kind)
				{
					if (!owner.BindlessSets[kind] && !owner.createBindlessSet(kind))
						return nullptr;
					CurrentBindlessSets[kind] = owner.BindlessSets[kind];
				}
			}
			retire(retired);
			return CurrentBindlessSets;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
