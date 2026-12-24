// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Vulkan occlusion queries: VK_QUERY_TYPE_OCCLUSION pools added as nodes are registered, a free-slot
// list and one record per scene node -- the bookkeeping the D3D12 backend keeps. This class records no
// draw: it owns the pools and the results, the driver draws between beginQuery() and endQuery().
//
// RESET BEFORE USE, the one real difference from D3D12: a Vulkan query must be reset before EVERY
// use, and vkCmdResetQueryPool is illegal inside a dynamic-rendering instance.

#ifndef __C_VULKAN_OCCLUSION_QUERY_H_INCLUDED__
#define __C_VULKAN_OCCLUSION_QUERY_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanHelpers.h"
#include <memory>
#include <unordered_map>
#include <vector>

namespace irr
{
	namespace scene
	{
		class ISceneNode;
	}

	namespace video
	{
		//! Everything kept per registered node, mirroring the D3D12 record.
		struct SVulkanOcclusionQuery
		{
			u32 Slot = 0;
			//! RecordSerial of the recording that last ran this slot, 0 = no result to fetch.
			u64 PendingRecord = 0;
			//! Whether the slot was ever recorded: a copy of its result may wait on it only then.
			bool EverRecorded = false;
			u32 LastResult = ~0u; //!< visible samples; ~0u before the first result, which keeps the node drawn
		};

		//! Takes the shared device context by const reference, like every other CVulkan* resource
		//! class, so it never has to see the driver itself.
		class CVulkanOcclusionQuery
		{
		public:
			//! Touches no device state; call create() once the context holds a live VkDevice.
			explicit CVulkanOcclusionQuery(const SVulkanContext& context);
			~CVulkanOcclusionQuery();

			CVulkanOcclusionQuery(const CVulkanOcclusionQuery&) = delete;
			CVulkanOcclusionQuery& operator=(const CVulkanOcclusionQuery&) = delete;

			//! Creates the first pool and fills the free list. False (logged) leaves every call below a no-op.
			bool create();

			//! Drops the pools and every record; the caller waits for GPU idle first.
			void destroy();

			bool isValid() const { return !Pools.empty(); }

			static const u32 QueriesPerPool = 256;

			//! Where a slot lives: query getPoolIndex(slot) of getPool(slot).
			static u32 getPoolIndex(u32 slot) { return slot % QueriesPerPool; }
			VkQueryPool getPool(u32 slot) const
			{
				return slot / QueriesPerPool < Pools.size() ? Pools[slot / QueriesPerPool] : VK_NULL_HANDLE;
			}

			// --- Registration ---

			//! Takes a slot, adding a pool when none is left. True for a node already registered.
			bool addQuery(std::shared_ptr<scene::ISceneNode> node);

			void removeQuery(std::shared_ptr<scene::ISceneNode> node);
			bool hasQuery(const std::shared_ptr<scene::ISceneNode>& node) const;

			//! Slot to hand the recording helpers, or ~0u when the node has no query.
			u32 getSlot(const std::shared_ptr<scene::ISceneNode>& node) const;

			//! Whether the node's slot was recorded at least once, i.e. holds or will hold a result.
			bool hasRun(const std::shared_ptr<scene::ISceneNode>& node) const;

			//! Copied out, so the caller can walk the set while it mutates.
			std::vector<std::shared_ptr<scene::ISceneNode>> getNodes() const;

			// --- Recording. No-ops on an unknown slot. ---

			//! vkCmdResetQueryPool for one slot. MUST be recorded OUTSIDE dynamic rendering and
			//! before the matching beginQuery() -- see the file header.
			void resetQuery(VkCommandBuffer commandBuffer, u32 slot) const;

			void beginQuery(VkCommandBuffer commandBuffer, u32 slot) const;
			void endQuery(VkCommandBuffer commandBuffer, u32 slot) const;

			//! Called right after endQuery(), with the driver's serial of the current recording.
			void markPending(const std::shared_ptr<scene::ISceneNode>& node, u64 record);

			//! Forgets what was recorded under that serial, in a command buffer that is never submitted.
			void cancelPending(u64 record);

			//! The serial markPending() stored, 0 when there is no result to fetch or the node is unknown.
			u64 getPendingRecord(const std::shared_ptr<scene::ISceneNode>& node) const;

			// --- Readback ---

			//! Reads the result of a slot. The caller makes sure its recording has completed on the GPU.
			void updateResult(const std::shared_ptr<scene::ISceneNode>& node);

			//! Last visible-sample count, or ~0u for a node with no query -- "no query", NOT "zero
			//! pixels visible", the convention the D3D12 backend uses.
			u32 getResult(const std::shared_ptr<scene::ISceneNode>& node) const;

			//! VK_QUERY_CONTROL_PRECISE_BIT on every beginQuery(): an exact sample count instead of the
			//! zero/non-zero a plain query guarantees. Off by default, legal only on a device created
			//! with the occlusionQueryPrecise feature, which this class cannot check on its own.
			void setPreciseCounts(bool precise) { PreciseCounts = precise; }

		private:
			bool addPool();

			const SVulkanContext& Context;
			std::vector<VkQueryPool> Pools;
			std::vector<u32> FreeSlots; //!< popped from the back, so a fresh pool hands out 0, 1, 2...
			//! Keyed on the shared_ptr itself, as the D3D12 map is: the node is identified by pointer
			//! and kept alive for as long as its query exists.
			std::unordered_map<std::shared_ptr<scene::ISceneNode>, SVulkanOcclusionQuery> Queries;
			bool PreciseCounts = false;
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
