// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_VULKAN_HARDWARE_BUFFER_H_INCLUDED__
#define __C_VULKAN_HARDWARE_BUFFER_H_INCLUDED__

#include <deque>
#include <memory>
#include <mutex>
#include <vector>
#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "IHardwareBuffer.h"
#include "IVertexBuffer.h"
#include "IIndexBuffer.h"
#include "CVulkanHelpers.h"

namespace irr
{
	namespace video
	{

		//! One VkBuffer plus its VkDeviceMemory, the counterpart of CD3D12HardwareBuffer.
		//! Immutable/static content (and every compute or stream-output buffer) goes to
		//! DEVICE_LOCAL memory filled through a staging buffer on the upload context; everything
		//! else to HOST_VISIBLE|HOST_COHERENT memory mapped once for its whole lifetime.
		class CVulkanHardwareBuffer : public IHardwareBuffer, private IDeviceObject
		{
		public:
			//! EHBT_VERTEX, or EHBT_STREAM_OUTPUT for a scene::EBT_STREAM source.
			CVulkanHardwareBuffer(const SVulkanContext& context, IVulkanUploadContext& uploadContext,
				scene::IVertexBuffer* vertexBuffer);

			CVulkanHardwareBuffer(const SVulkanContext& context, IVulkanUploadContext& uploadContext,
				scene::IIndexBuffer* indexBuffer);

			//! Generic form. A null initialData allocates without filling.
			CVulkanHardwareBuffer(const SVulkanContext& context, IVulkanUploadContext& uploadContext,
				u32 size, E_HARDWARE_BUFFER_TYPE type, E_HARDWARE_BUFFER_ACCESS access,
				u32 flags = 0, u32 stride = 0, const void* initialData = 0);

			virtual ~CVulkanHardwareBuffer();

			//! Copies data in, growing (destroy + recreate) past the current allocation.
			bool update(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data) _IRR_OVERRIDE_;
			//! The pending range alone of a compute buffer, everything of any other.
			bool updateRange(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data) _IRR_OVERRIDE_;

			//! The persistent pointer, or a staging buffer (read back first when readOnly).
			void* lock(bool readOnly = false) _IRR_OVERRIDE_;

			void unlock() _IRR_OVERRIDE_;

			//! Readback slots behind IVideoDriver::beginComputeReadback()/tryReadComputeBuffer(). The
			//! copy is recorded behind everything issued so far and never waited on here.
			static const u32 ReadbackSlotCount = 4;
			bool beginAsyncReadback(u32 slot);
			//! Copies a completed readback into `dst` (at most `bytes`). False while nothing was
			//! queued in that slot, or, without `wait`, while the GPU has not executed the copy.
			bool tryAsyncReadback(u32 slot, void* dst, u32 bytes, bool wait);

			//! The hidden counter of an append/consume buffer: one uint in a host-visible buffer of its
			//! own, created on first request (D3D11 keeps it inside the UAV; SPIR-V has no such thing,
			//! DXC emits a separate one-uint buffer instead, see SVulkanComputeBinding::CounterOf).
			//! VK_NULL_HANDLE when `create` is false and none exists yet.
			VkBuffer getCounterBuffer(bool create);
			//! Records a write of the counter behind every dispatch and draw issued so far.
			bool setCounterValue(u32 value);

			//! True once setStreamOutputBuffer() captured into this buffer: its counter then holds the
			//! byte count transform feedback wrote, and a draw from it takes the byte-count form (the
			//! D3D11 DrawAuto) rather than the vertex count of the source IVertexBuffer. Cleared by
			//! update(): CPU data uploaded afterwards is drawn the ordinary way again.
			bool hasStreamOutputCount() const
			{
				return StreamOutputCaptured && Type == EHBT_STREAM_OUTPUT && CounterBuffer != VK_NULL_HANDLE;
			}
			void setStreamOutputCaptured(bool captured) { StreamOutputCaptured = captured; }

			VkBuffer getBuffer() const { return Buffer; }
			//! The buffer as an array of texels, for an HLSL Buffer<T>/RWBuffer<T>. Made on the first ask,
			//! null when it cannot be (see createVulkanTexelView()). In the format of setElementFormat() if
			//! there is one and the shader takes `anyFormat`, else in the one it declares.
			VkBufferView getTexelView(VkFormat declared, bool anyFormat, bool storage);
			//! IComputeBuffer::setElementFormat(), before the first view.
			void setElementFormat(VkFormat format) { ElementFormat = format; }
			//! Byte offset of the live content inside getBuffer(): 0 except for a renaming dynamic buffer.
			VkDeviceSize getOffset() const { return RegionOffset; }
			VkDeviceMemory getMemory() const { return Memory; }
			u32 getSize() const { return Size; }
			E_HARDWARE_BUFFER_ACCESS getAccess() const { return Access; }
			u32 getStride() const { return Stride; }
			video::E_INDEX_TYPE getIndexType() const { return IndexType; } // EHBT_INDEX only
			bool isDeviceLocal() const { return DeviceLocal; }

			SVulkanComputeUse ComputeUse; //!< Of the content and of the counter.
			u32 BindlessIndex = ~0u; //!< See CVulkanDriver::getBindlessIndex().

		private:
			void releaseDeviceObjects() _IRR_OVERRIDE_;
			bool createInternalBuffer(const void* initialData);
			void destroyInternalBuffer();

			//! Device-local path: pushes size bytes through a throwaway staging buffer. `fresh`: the
			//! buffer was just created, nothing recorded can use it yet.
			bool uploadThroughStaging(const void* data, u32 size, bool fresh, u32 offset = 0);
			void releaseStagingBuffer();

			void recordBarrier(VkCommandBuffer commandBuffer, VkBuffer buffer,
				VkAccessFlags srcAccess, VkPipelineStageFlags srcStage,
				VkAccessFlags dstAccess, VkPipelineStageFlags dstStage);
			//! Both copies come with the barriers against whatever used Buffer before and uses it next.
			void recordCopyFromStaging(VkCommandBuffer commandBuffer, VkBuffer staging, VkDeviceSize size, VkDeviceSize offset = 0);
			void recordCopyToHost(VkCommandBuffer commandBuffer, VkBuffer destination);

			//! Bind points implied by Type plus the extras asked for through Flags. The transfer
			//! bits are added by the caller, which knows which memory the buffer lands in.
			VkBufferUsageFlags bufferUsageFlags() const;
			bool wantsDeviceLocal() const;

			const SVulkanContext& Context;
			IVulkanUploadContext& Upload;
			CLiveDeviceObjects::CLink Link{ Upload.getLiveObjects(), *this };
			E_HARDWARE_BUFFER_ACCESS Access;

			VkBuffer Buffer = VK_NULL_HANDLE;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			void* MappedData = 0;
			bool DeviceLocal = false;

			//! Dynamic vertex/index buffers rename on update() like D3D11 WRITE_DISCARD: each call takes another
			//! region of the mapped arena, a ring. The region it replaces goes through retire() and is free
			//! again once the GPU is past it; an arena without room is retired for a larger one.
			struct SRegion
			{
				VkDeviceSize Begin, End;
				std::weak_ptr<void> InUse;
			};
			bool Renames = false;
			VkDeviceSize ArenaCapacity = 0;
			std::deque<SRegion> Regions;		//!< Oldest first, the last one is the content.
			std::shared_ptr<void> RegionHold;	//!< InUse of the last region.
			VkDeviceSize RegionOffset = 0;
			void useRegion(VkDeviceSize begin, VkDeviceSize bytes);
			bool renameOnUpdate(u32 size, const void* data);

			//! Scratch for lock()/unlock() on the device-local path, rebuilt on each lock.
			VkBuffer StagingBuffer = VK_NULL_HANDLE;
			VkDeviceMemory StagingMemory = VK_NULL_HANDLE;
			void* MappedStagingData = 0;
			bool StagingIsReadback = false;

			//! One host-visible copy per readback slot, sized to the buffer on first use.
			struct SReadbackSlot
			{
				VkBuffer Buffer = VK_NULL_HANDLE;
				VkDeviceMemory Memory = VK_NULL_HANDLE;
				VkDeviceSize Size = 0;
				SVulkanTicket Ticket; //!< Of the last copy recorded into Buffer.
				bool Ready = false;
			};
			SReadbackSlot Readback[ReadbackSlotCount];
			void releaseReadbackSlots();

			//! See getTexelView(). Two contexts may ask for the same buffer at once.
			struct STexelView
			{
				VkFormat Format;
				bool Storage;
				VkBufferView View;
			};
			std::vector<STexelView> TexelViews;
			std::mutex TexelViewMutex;
			VkFormat ElementFormat = VK_FORMAT_UNDEFINED;

			//! See hasStreamOutputCount().
			bool StreamOutputCaptured = false;

			//! See getCounterBuffer().
			VkBuffer CounterBuffer = VK_NULL_HANDLE;
			VkDeviceMemory CounterMemory = VK_NULL_HANDLE;
			void releaseCounterBuffer();

			video::E_INDEX_TYPE IndexType = video::EIT_16BIT;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
