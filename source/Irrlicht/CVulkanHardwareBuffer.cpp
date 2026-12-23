// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanHardwareBuffer.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "os.h"
#include <string.h>

namespace irr
{
	namespace video
	{
		namespace
		{
			const VkMemoryPropertyFlags HostMemoryFlags =
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;

			// Region starts stay aligned for vertex attributes and 32-bit index binds.
			const VkDeviceSize RegionAlignment = 16;
			// Smallest renaming arena, and what one may always double up to when a buffer is updated many
			// times a frame.
			const VkDeviceSize MinArenaSize = 16 * 1024;
			const VkDeviceSize GrownArenaSize = 1024 * 1024;

			//! Same rule as CD3D11HardwareBuffer: a scene::EBT_STREAM source is a stream-output
			//! target, anything else is plain geometry.
			E_HARDWARE_BUFFER_TYPE hardwareTypeOf(scene::E_BUFFER_TYPE type)
			{
				return (type == scene::EBT_STREAM) ? EHBT_STREAM_OUTPUT : EHBT_VERTEX;
			}

			E_HARDWARE_BUFFER_ACCESS accessFromMapping(scene::E_HARDWARE_MAPPING mapping)
			{
				switch (mapping)
				{
				case scene::EHM_STATIC:
					return EHBA_IMMUTABLE;
				case scene::EHM_STAGING:
					return EHBA_SYSTEM_MEMORY;
				default: // EHM_NEVER/EHM_DYNAMIC/EHM_STREAM: CPU writes it, possibly every frame
					return EHBA_DYNAMIC;
				}
			}

			scene::E_HARDWARE_MAPPING mappingFromAccess(E_HARDWARE_BUFFER_ACCESS access)
			{
				switch (access)
				{
				case EHBA_IMMUTABLE:
					return scene::EHM_STATIC;
				case EHBA_DEFAULT:
					return scene::EHM_DYNAMIC;
				case EHBA_SYSTEM_MEMORY:
					return scene::EHM_STAGING;
				default:
					return scene::EHM_STREAM;
				}
			}
		}

		CVulkanHardwareBuffer::CVulkanHardwareBuffer(const SVulkanContext& context,
			IVulkanUploadContext& uploadContext, scene::IVertexBuffer* vertexBuffer)
			: IHardwareBuffer(vertexBuffer->getHardwareMappingHint(), 0,
				vertexBuffer->getVertexCount() * vertexBuffer->getVertexSize(),
				hardwareTypeOf(vertexBuffer->getBufferType()), EDT_VULKAN),
			Context(context), Upload(uploadContext),
			Access(accessFromMapping(vertexBuffer->getHardwareMappingHint()))
		{
			// Stride is the inherited member, kept for the driver's vertex binding.
			Stride = vertexBuffer->getVertexSize();
			createInternalBuffer(vertexBuffer->getVertices());
		}

		CVulkanHardwareBuffer::CVulkanHardwareBuffer(const SVulkanContext& context,
			IVulkanUploadContext& uploadContext, scene::IIndexBuffer* indexBuffer)
			: IHardwareBuffer(indexBuffer->getHardwareMappingHint(), 0,
				indexBuffer->getIndexCount() * indexBuffer->getIndexSize(),
				EHBT_INDEX, EDT_VULKAN),
			Context(context), Upload(uploadContext),
			Access(accessFromMapping(indexBuffer->getHardwareMappingHint())),
			IndexType(indexBuffer->getType())
		{
			Stride = indexBuffer->getIndexSize();
			createInternalBuffer(indexBuffer->getIndices());
		}

		CVulkanHardwareBuffer::CVulkanHardwareBuffer(const SVulkanContext& context,
			IVulkanUploadContext& uploadContext, u32 size, E_HARDWARE_BUFFER_TYPE type,
			E_HARDWARE_BUFFER_ACCESS access, u32 flags, u32 stride, const void* initialData)
			: IHardwareBuffer(mappingFromAccess(access), flags, size, type, EDT_VULKAN),
			Context(context), Upload(uploadContext), Access(access)
		{
			Stride = stride;
			createInternalBuffer(initialData);
		}

		// Nothing below destroys a handle a command may still use: those go through
		// IVulkanUploadContext::retire().
		CVulkanHardwareBuffer::~CVulkanHardwareBuffer()
		{
			if (Link.leave())
				CVulkanHardwareBuffer::releaseDeviceObjects();
		}

		void CVulkanHardwareBuffer::releaseDeviceObjects()
		{
			// No longer any driver's: a mesh drawn by a later one gets a new buffer.
			DriverType = EDT_NULL;
			if (ComputeUse.Indexed)
				Upload.forgetBindless(nullptr, this, BindlessIndex);
			releaseStagingBuffer();
			releaseReadbackSlots();
			releaseCounterBuffer();
			destroyInternalBuffer();
		}

		VkBuffer CVulkanHardwareBuffer::getCounterBuffer(bool create)
		{
			if (CounterBuffer != VK_NULL_HANDLE || !create || Context.Device == VK_NULL_HANDLE)
				return CounterBuffer;

			// Host-visible so it can start out zeroed without a copy; every later write is recorded
			// (setCounterValue()). 16 bytes rather than 4 keeps every minimum alignment happy. A
			// stream-output buffer uses the same word as its transform feedback counter (the byte
			// count vkCmdEndTransformFeedbackEXT writes and vkCmdDrawIndirectByteCountEXT reads).
			VkBufferUsageFlags usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
				VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
			if (Context.HasTransformFeedback)
				usage |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
			if (!createVulkanBuffer(Context, 16, usage, HostMemoryFlags, CounterBuffer, CounterMemory))
				return VK_NULL_HANDLE;

			void* mapped = 0;
			if (vulkanFailed("CVulkanHardwareBuffer: vkMapMemory (append counter)",
				vk::MapMemory(Context.Device, CounterMemory, 0, VK_WHOLE_SIZE, 0, &mapped)))
			{
				releaseCounterBuffer();
				return VK_NULL_HANDLE;
			}
			memset(mapped, 0, 16);
			vk::UnmapMemory(Context.Device, CounterMemory);
			return CounterBuffer;
		}

		VkBufferView CVulkanHardwareBuffer::getTexelView(VkFormat declared, bool anyFormat, bool storage)
		{
			const VkFormat format = (anyFormat && ElementFormat != VK_FORMAT_UNDEFINED) ? ElementFormat : declared;
			std::lock_guard<std::mutex> lock(TexelViewMutex);
			for (size_t i = 0; i < TexelViews.size(); ++i)
				if (TexelViews[i].Format == format && TexelViews[i].Storage == storage)
					return TexelViews[i].View;
			const VkBufferView view = createVulkanTexelView(Context, Buffer, ArenaCapacity, format, storage);
			if (view != VK_NULL_HANDLE)
			{
				const STexelView entry = { format, storage, view };
				TexelViews.push_back(entry);
			}
			return view;
		}

		bool CVulkanHardwareBuffer::setCounterValue(u32 value)
		{
			const VkBuffer counter = getCounterBuffer(true);
			if (counter == VK_NULL_HANDLE || !vk::CmdFillBuffer)
				return false;

			VkCommandBuffer commandBuffer = Upload.beginCompute();
			if (commandBuffer == VK_NULL_HANDLE)
				return false;
			Upload.noteUse(commandBuffer, ComputeUse, true);
			recordBarrier(commandBuffer, counter,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			vk::CmdFillBuffer(commandBuffer, counter, 0, 4, value);
			recordBarrier(commandBuffer, counter,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
			Upload.endOrdered(commandBuffer);
			return true;
		}

		void CVulkanHardwareBuffer::releaseCounterBuffer()
		{
			if (Context.Device == VK_NULL_HANDLE)
				return;
			Upload.retireBuffer(CounterBuffer, CounterMemory);
			CounterBuffer = VK_NULL_HANDLE;
			CounterMemory = VK_NULL_HANDLE;
		}

		void CVulkanHardwareBuffer::releaseReadbackSlots()
		{
			if (Context.Device == VK_NULL_HANDLE)
				return;

			for (u32 i = 0; i < ReadbackSlotCount; ++i)
			{
				Upload.retireBuffer(Readback[i].Buffer, Readback[i].Memory);
				Readback[i] = SReadbackSlot();
			}
		}

		bool CVulkanHardwareBuffer::beginAsyncReadback(u32 slot)
		{
			if (slot >= ReadbackSlotCount || Buffer == VK_NULL_HANDLE || Size == 0)
				return false;

			SReadbackSlot& readback = Readback[slot];
			// A buffer grown by update() outgrows its slot copy; rebuild that one to match.
			if (readback.Buffer != VK_NULL_HANDLE && readback.Size < Size)
			{
				Upload.retireBuffer(readback.Buffer, readback.Memory);
				readback = SReadbackSlot();
			}
			if (readback.Buffer == VK_NULL_HANDLE)
			{
				if (!createVulkanBuffer(Context, Size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, HostMemoryFlags,
					readback.Buffer, readback.Memory))
					return false;
				readback.Size = Size;
			}

			VkCommandBuffer commandBuffer = Upload.beginCompute();
			if (commandBuffer == VK_NULL_HANDLE)
				return false;

			recordCopyToHost(commandBuffer, readback.Buffer);
			Upload.endOrdered(commandBuffer, nullptr, &readback.Ticket);

			readback.Ready = true;
			return true;
		}

		bool CVulkanHardwareBuffer::tryAsyncReadback(u32 slot, void* dst, u32 bytes, bool wait)
		{
			if (slot >= ReadbackSlotCount || !dst || bytes == 0)
				return false;

			SReadbackSlot& readback = Readback[slot];
			if (!readback.Ready || readback.Buffer == VK_NULL_HANDLE)
				return false;
			if (!Upload.isComplete(readback.Ticket, wait))
				return false;

			void* mapped = 0;
			if (vulkanFailed("CVulkanHardwareBuffer: vkMapMemory (readback)",
				vk::MapMemory(Context.Device, readback.Memory, 0, VK_WHOLE_SIZE, 0, &mapped)))
				return false;

			const VkDeviceSize count = (bytes < readback.Size) ? bytes : readback.Size;
			memcpy(dst, mapped, static_cast<size_t>(count));
			vk::UnmapMemory(Context.Device, readback.Memory);
			return true;
		}

		bool CVulkanHardwareBuffer::createInternalBuffer(const void* initialData)
		{
			destroyInternalBuffer();

			if (Context.Device == VK_NULL_HANDLE || Size == 0)
			{
				os::Printer::log("CVulkanHardwareBuffer: no device or zero size", ELL_ERROR);
				return false;
			}

			// The compute and indirect-argument users bind from offset 0, so they never rename.
			Renames = Access == EHBA_DYNAMIC && (Type == EHBT_VERTEX || Type == EHBT_INDEX) &&
				!(Flags & (EHBF_SHADER_ADDITIONAL_BIND | EHBF_DRAW_INDIRECT_ARGS));
			DeviceLocal = wantsDeviceLocal();

			VkBufferUsageFlags usage = bufferUsageFlags();
			VkMemoryPropertyFlags memoryFlags = HostMemoryFlags;
			if (DeviceLocal)
			{
				// TRANSFER_DST for the staging upload, TRANSFER_SRC so lock(true) can read back.
				usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
				memoryFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
			}

			if (!createVulkanBuffer(Context, Size, usage, memoryFlags, Buffer, Memory))
				return false;

			if (!DeviceLocal)
			{
				// Mapped once for the buffer's whole lifetime. HOST_COHERENT, so writes need no
				// vkFlushMappedMemoryRanges and the pointer stays valid until the destructor.
				VkResult result = vk::MapMemory(Context.Device, Memory, 0, VK_WHOLE_SIZE, 0, &MappedData);
				if (vulkanFailed("CVulkanHardwareBuffer: vkMapMemory", result))
				{
					MappedData = 0;
					destroyInternalBuffer();
					return false;
				}

				if (initialData)
					memcpy(MappedData, initialData, Size);
			}
			else if (initialData && !uploadThroughStaging(initialData, Size, true))
			{
				destroyInternalBuffer();
				return false;
			}

			ArenaCapacity = Size;
			RegionOffset = 0;
			if (Renames)
				useRegion(0, Size);
			if (ComputeUse.Indexed)
				Upload.replaceBindless();

			RequiredUpdate = false;
			return true;
		}

		void CVulkanHardwareBuffer::useRegion(VkDeviceSize begin, VkDeviceSize bytes)
		{
			RegionOffset = begin;
			RegionHold = std::make_shared<char>();
			Regions.push_back({ begin, begin + bytes, RegionHold });
		}

		bool CVulkanHardwareBuffer::renameOnUpdate(u32 size, const void* data)
		{
			const VkDeviceSize needed = (static_cast<VkDeviceSize>(size) + RegionAlignment - 1) & ~(RegionAlignment - 1);
			while (!Regions.empty() && Regions.front().InUse.expired())
				Regions.pop_front();

			// Behind the content up to the end of the arena, then from its start up to the oldest region in use.
			VkDeviceSize begin = 0, end = 0;
			if (!Regions.empty())
			{
				begin = (Regions.back().End + RegionAlignment - 1) & ~(RegionAlignment - 1);
				end = Regions.front().Begin;
				if (Regions.back().Begin >= end)
				{
					if (begin + needed <= ArenaCapacity)
						end = ArenaCapacity;
					else
						begin = 0;
				}
			}

			if (begin + needed <= end)
			{
				SVulkanRetired replaced;
				replaced.Held = std::move(RegionHold);
				Upload.retire(replaced);
			}
			else
			{
				const VkDeviceSize grown = core::min_(ArenaCapacity * 2, core::max_(needed * 16, GrownArenaSize));
				const VkDeviceSize capacity = core::max_(needed * 4, grown, MinArenaSize);

				VkBuffer buffer = VK_NULL_HANDLE;
				VkDeviceMemory memory = VK_NULL_HANDLE;
				if (!createVulkanBuffer(Context, capacity, bufferUsageFlags(), HostMemoryFlags, buffer, memory))
					return false;

				void* mapped = 0;
				if (vulkanFailed("CVulkanHardwareBuffer: vkMapMemory (arena)",
					vk::MapMemory(Context.Device, memory, 0, VK_WHOLE_SIZE, 0, &mapped)))
				{
					vk::DestroyBuffer(Context.Device, buffer, 0);
					vk::FreeMemory(Context.Device, memory, 0);
					return false;
				}

				// Recorded draws may still read the old arena, so it is handed to the frame's retire list.
				if (Buffer != VK_NULL_HANDLE)
				{
					vk::UnmapMemory(Context.Device, Memory);
					Upload.retireBuffer(Buffer, Memory);
				}
				Buffer = buffer;
				Memory = memory;
				MappedData = mapped;
				ArenaCapacity = capacity;
				Regions.clear();
				begin = 0;
			}

			useRegion(begin, needed);
			memcpy(static_cast<u8*>(MappedData) + RegionOffset, data, size);
			if (size > Size)
				Size = size;
			return true;
		}

		void CVulkanHardwareBuffer::destroyInternalBuffer()
		{
			if (Context.Device == VK_NULL_HANDLE)
				return;

			if (MappedData)
			{
				vk::UnmapMemory(Context.Device, Memory);
				MappedData = 0;
			}

			// Growing or dropping a buffer mid-frame leaves recorded commands pointing at this one.
			{
				std::lock_guard<std::mutex> lock(TexelViewMutex);
				for (size_t i = 0; i < TexelViews.size(); ++i)
				{
					SVulkanRetired retired;
					retired.TexelView = TexelViews[i].View;
					Upload.retire(retired);
				}
				TexelViews.clear();
			}
			Upload.retireBuffer(Buffer, Memory);
			Buffer = VK_NULL_HANDLE;
			Memory = VK_NULL_HANDLE;
			Regions.clear();
		}

		bool CVulkanHardwareBuffer::uploadThroughStaging(const void* data, u32 size, bool fresh, u32 offset)
		{
			if (Buffer == VK_NULL_HANDLE || !data || size == 0)
				return false;

			// Sized to the copy, not to the buffer: update() may push less than the allocation.
			SVulkanStaging staging;
			void* mapped = 0;
			if (!createVulkanStaging(Context, size, staging, mapped))
				return false;
			memcpy(mapped, data, size);
			vk::UnmapMemory(Context.Device, staging.Memory);

			// A buffer just created has no recorded user, so its content may jump ahead of the frame
			// and spare it a rendering-instance split. An existing one is overwritten in order.
			VkCommandBuffer commandBuffer = fresh ? Upload.beginUpload() :
				Type == EHBT_COMPUTE ? Upload.beginCompute(&ComputeUse) : Upload.beginOrdered(&ComputeUse);
			if (commandBuffer == VK_NULL_HANDLE)
			{
				Upload.retireBuffer(staging.Buffer, staging.Memory);
				return false;
			}

			recordCopyFromStaging(commandBuffer, staging.Buffer, size, offset);
			if (fresh)
				Upload.endUpload(commandBuffer, &staging);
			else
				Upload.endOrdered(commandBuffer, &staging);
			return true;
		}

		void CVulkanHardwareBuffer::recordCopyFromStaging(VkCommandBuffer commandBuffer, VkBuffer staging,
			VkDeviceSize size, VkDeviceSize offset)
		{
			Upload.noteUse(commandBuffer, ComputeUse, true);
			recordBarrier(commandBuffer, Buffer,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			VkBufferCopy region = {};
			region.dstOffset = offset;
			region.size = size;
			vk::CmdCopyBuffer(commandBuffer, staging, Buffer, 1, &region);
			recordBarrier(commandBuffer, Buffer,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
		}

		void CVulkanHardwareBuffer::recordCopyToHost(VkCommandBuffer commandBuffer, VkBuffer destination)
		{
			Upload.noteUse(commandBuffer, ComputeUse, false);
			recordBarrier(commandBuffer, Buffer,
				VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
				VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			VkBufferCopy region = {};
			region.size = Size;
			vk::CmdCopyBuffer(commandBuffer, Buffer, destination, 1, &region);
			recordBarrier(commandBuffer, destination,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
				VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_HOST_BIT);
		}

		void CVulkanHardwareBuffer::releaseStagingBuffer()
		{
			if (Context.Device == VK_NULL_HANDLE)
				return;

			if (MappedStagingData)
			{
				vk::UnmapMemory(Context.Device, StagingMemory);
				MappedStagingData = 0;
			}

			if (StagingBuffer != VK_NULL_HANDLE)
			{
				vk::DestroyBuffer(Context.Device, StagingBuffer, 0);
				StagingBuffer = VK_NULL_HANDLE;
			}

			if (StagingMemory != VK_NULL_HANDLE)
			{
				vk::FreeMemory(Context.Device, StagingMemory, 0);
				StagingMemory = VK_NULL_HANDLE;
			}
		}

		void CVulkanHardwareBuffer::recordBarrier(VkCommandBuffer commandBuffer, VkBuffer buffer,
			VkAccessFlags srcAccess, VkPipelineStageFlags srcStage,
			VkAccessFlags dstAccess, VkPipelineStageFlags dstStage)
		{
			VkBufferMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
			barrier.srcAccessMask = srcAccess;
			barrier.dstAccessMask = dstAccess;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.buffer = buffer;
			barrier.offset = 0;
			barrier.size = VK_WHOLE_SIZE;

			vk::CmdPipelineBarrier(commandBuffer, srcStage, dstStage, 0, 0, 0, 1, &barrier, 0, 0);
		}

		VkBufferUsageFlags CVulkanHardwareBuffer::bufferUsageFlags() const
		{
			VkBufferUsageFlags usage = 0;

			switch (Type)
			{
			case EHBT_VERTEX:
				usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
				break;
			case EHBT_INDEX:
				usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
				break;
			case EHBT_STREAM_OUTPUT:
				// The transform feedback target of a stream-output geometry material, then read back
				// as geometry; STORAGE too, for a shader writing it by hand.
				usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
				if (Context.HasTransformFeedback)
					usage |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT;
				break;
			case EHBT_COMPUTE:
			case EHBT_SHADER_RESOURCE:
				usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
				break;
			case EHBT_CONSTANTS:
				usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
				break;
			default:
				break; // EHBT_NONE/EHBT_SYSTEM: pure transfer buffer, handled below
			}

			// Extra bind points, same flag set CD3D11HardwareBuffer honours.
			if (Flags & EHBF_VERTEX_ADDITIONAL_BIND)
				usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
			if (Flags & EHBF_INDEX_ADDITIONAL_BIND)
				usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
			if (Flags & EHBF_SHADER_ADDITIONAL_BIND)
				usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
			if (Flags & EHBF_DRAW_INDIRECT_ARGS)
				usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;

			// What a shader reads as structures it may also declare as a typed Buffer<T>.
			if (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
				usage |= VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;

			// Any mesh may be asked to be traced later, and neither the usage nor the memory can change then.
			if (Context.HasRayQuery && Type != EHBT_CONSTANTS && usage)
				usage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;

			// vkCreateBuffer rejects an empty usage mask, so a type with no bind point of its own
			// still gets the transfer bits that make it useful as a copy source/target.
			if (usage == 0)
				usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

			return usage;
		}

		bool CVulkanHardwareBuffer::wantsDeviceLocal() const
		{
			// A compute or stream-output buffer is a GPU write target and must sit in VRAM
			// whatever the access hint says -- same override as the D3D12 default-heap path.
			if (Type == EHBT_COMPUTE || Type == EHBT_STREAM_OUTPUT)
				return true;

			// A dynamic buffer either renames, or is overwritten in place -- and a host write in place
			// would show through to draws already recorded, so that one takes the copy path instead.
			return Access != EHBA_SYSTEM_MEMORY && !Renames;
		}

		bool CVulkanHardwareBuffer::update(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data)
		{
			if (!data || size == 0)
				return false;

			// The hint is recorded even when the allocation is reused, as CD3D11HardwareBuffer does.
			Mapping = mapping;
			// CPU data replaces whatever transform feedback captured.
			StreamOutputCaptured = false;

			if (Renames)
			{
				if (!renameOnUpdate(size, data))
					return false;
				RequiredUpdate = false;
				return true;
			}

			// A VkBuffer has a fixed size: growing past the allocation means destroying it and
			// building a new one, with the new content as its initial data.
			if (size > Size || Buffer == VK_NULL_HANDLE)
			{
				Size = size;
				Access = accessFromMapping(mapping);
				return createInternalBuffer(data);
			}

			if (!DeviceLocal)
			{
				if (!MappedData)
					return false;
				memcpy(MappedData, data, size);
			}
			else if (!uploadThroughStaging(data, size, false))
			{
				return false;
			}

			RequiredUpdate = false;
			return true;
		}

		bool CVulkanHardwareBuffer::updateRange(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data)
		{
			const u32 begin = RangeBegin;
			const u32 end = core::min_(RangeEnd, size);
			if (!DeviceLocal || Type != EHBT_COMPUTE || !RangedUpdate || !data || size != Size || begin >= end ||
				!uploadThroughStaging(static_cast<const u8*>(data) + begin, end - begin, false, begin))
				return update(mapping, size, data);

			Mapping = mapping;
			RequiredUpdate = false;
			RangedUpdate = false;
			return true;
		}

		void* CVulkanHardwareBuffer::lock(bool readOnly)
		{
			if (!DeviceLocal)
				return MappedData ? static_cast<u8*>(MappedData) + RegionOffset : 0; // persistently mapped

			if (Buffer == VK_NULL_HANDLE || Size == 0 || StagingBuffer != VK_NULL_HANDLE)
				return 0;

			// One lock at a time: a second one would leak the first staging buffer.
			StagingIsReadback = readOnly;
			VkBufferUsageFlags usage = readOnly ? VK_BUFFER_USAGE_TRANSFER_DST_BIT
				: VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
			if (!createVulkanBuffer(Context, Size, usage, HostMemoryFlags, StagingBuffer, StagingMemory))
				return 0;

			if (readOnly)
			{
				// Pull the current content down first, and wait: the caller reads on return.
				if (Type == EHBT_COMPUTE || Type == EHBT_STREAM_OUTPUT)
					Upload.followScene(); // the GPU wrote it
				VkCommandBuffer commandBuffer = Upload.beginOrdered();
				if (commandBuffer == VK_NULL_HANDLE)
				{
					releaseStagingBuffer();
					return 0;
				}

				recordCopyToHost(commandBuffer, StagingBuffer);
				Upload.endOrderedAndWait(commandBuffer);
			}

			VkResult result = vk::MapMemory(Context.Device, StagingMemory, 0, VK_WHOLE_SIZE, 0, &MappedStagingData);
			if (vulkanFailed("CVulkanHardwareBuffer: vkMapMemory (lock)", result))
			{
				MappedStagingData = 0;
				releaseStagingBuffer();
				return 0;
			}

			return MappedStagingData;
		}

		void CVulkanHardwareBuffer::unlock()
		{
			if (!DeviceLocal || StagingBuffer == VK_NULL_HANDLE)
				return;

			if (MappedStagingData)
			{
				vk::UnmapMemory(Context.Device, StagingMemory);
				MappedStagingData = 0;
			}

			// A read lock had nothing to give back; a write lock still has to reach the GPU.
			if (!StagingIsReadback)
			{
				VkCommandBuffer commandBuffer = Upload.beginOrdered(&ComputeUse);
				if (commandBuffer != VK_NULL_HANDLE)
				{
					recordCopyFromStaging(commandBuffer, StagingBuffer, Size);

					// The copy may not have executed yet: the buffer goes with it.
					SVulkanStaging staging;
					staging.Buffer = StagingBuffer;
					staging.Memory = StagingMemory;
					staging.Size = Size;
					StagingBuffer = VK_NULL_HANDLE;
					StagingMemory = VK_NULL_HANDLE;
					Upload.endOrdered(commandBuffer, &staging);
				}
			}

			releaseStagingBuffer();
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
