// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanOcclusionQuery.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "os.h"

namespace irr
{
	namespace video
	{
		CVulkanOcclusionQuery::CVulkanOcclusionQuery(const SVulkanContext& context)
			: Context(context)
		{
		}

		CVulkanOcclusionQuery::~CVulkanOcclusionQuery()
		{
			destroy();
		}

		bool CVulkanOcclusionQuery::create()
		{
			return isValid() || addPool();
		}

		bool CVulkanOcclusionQuery::addPool()
		{
			if (Context.Device == VK_NULL_HANDLE || !vk::CreateQueryPool)
			{
				os::Printer::log("CVulkanOcclusionQuery: no Vulkan device to create the query pool on", ELL_ERROR);
				return false;
			}

			VkQueryPoolCreateInfo poolInfo = {};
			poolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			poolInfo.queryType = VK_QUERY_TYPE_OCCLUSION;
			poolInfo.queryCount = QueriesPerPool;

			VkQueryPool pool = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanOcclusionQuery: vkCreateQueryPool (occlusion)",
				vk::CreateQueryPool(Context.Device, &poolInfo, nullptr, &pool)))
				return false;

			// Handed out from the back, so the first node registered lands on the pool's first slot.
			const u32 firstSlot = static_cast<u32>(Pools.size()) * QueriesPerPool;
			Pools.push_back(pool);
			for (u32 i = QueriesPerPool; i-- > 0;)
				FreeSlots.push_back(firstSlot + i);
			return true;
		}

		void CVulkanOcclusionQuery::destroy()
		{
			Queries.clear();
			FreeSlots.clear();

			for (size_t i = 0; i < Pools.size(); ++i)
				if (vk::DestroyQueryPool && Context.Device != VK_NULL_HANDLE)
					vk::DestroyQueryPool(Context.Device, Pools[i], nullptr);
			Pools.clear();
		}

		// ================================ Registration ================================

		bool CVulkanOcclusionQuery::addQuery(std::shared_ptr<scene::ISceneNode> node)
		{
			if (!node)
				return false;
			if (Queries.find(node) != Queries.end())
				return true; // already registered
			if (FreeSlots.empty() && !addPool())
				return false;

			SVulkanOcclusionQuery query;
			query.Slot = FreeSlots.back();
			FreeSlots.pop_back();
			Queries[node] = query;
			return true;
		}

		void CVulkanOcclusionQuery::removeQuery(std::shared_ptr<scene::ISceneNode> node)
		{
			auto it = Queries.find(node);
			if (it == Queries.end())
				return;
			FreeSlots.push_back(it->second.Slot);
			Queries.erase(it);
		}

		bool CVulkanOcclusionQuery::hasQuery(const std::shared_ptr<scene::ISceneNode>& node) const
		{
			return Queries.find(node) != Queries.end();
		}

		u32 CVulkanOcclusionQuery::getSlot(const std::shared_ptr<scene::ISceneNode>& node) const
		{
			auto it = Queries.find(node);
			if (it == Queries.end())
				return ~0u;
			return it->second.Slot;
		}

		std::vector<std::shared_ptr<scene::ISceneNode>> CVulkanOcclusionQuery::getNodes() const
		{
			std::vector<std::shared_ptr<scene::ISceneNode>> nodes;
			nodes.reserve(Queries.size());
			for (const auto& kv : Queries)
				nodes.push_back(kv.first);
			return nodes;
		}

		// ================================ Recording ================================

		void CVulkanOcclusionQuery::resetQuery(VkCommandBuffer commandBuffer, u32 slot) const
		{
			const VkQueryPool pool = getPool(slot);
			if (pool != VK_NULL_HANDLE && commandBuffer != VK_NULL_HANDLE && vk::CmdResetQueryPool)
				vk::CmdResetQueryPool(commandBuffer, pool, getPoolIndex(slot), 1);
		}

		void CVulkanOcclusionQuery::beginQuery(VkCommandBuffer commandBuffer, u32 slot) const
		{
			const VkQueryPool pool = getPool(slot);
			if (pool == VK_NULL_HANDLE || commandBuffer == VK_NULL_HANDLE || !vk::CmdBeginQuery)
				return;
			// PRECISE only when the driver confirmed the feature is enabled, otherwise the result is
			// merely "non-zero if anything was visible" -- enough for a binary visibility test.
			const VkQueryControlFlags flags = PreciseCounts ? VK_QUERY_CONTROL_PRECISE_BIT : 0;
			vk::CmdBeginQuery(commandBuffer, pool, getPoolIndex(slot), flags);
		}

		void CVulkanOcclusionQuery::endQuery(VkCommandBuffer commandBuffer, u32 slot) const
		{
			const VkQueryPool pool = getPool(slot);
			if (pool != VK_NULL_HANDLE && commandBuffer != VK_NULL_HANDLE && vk::CmdEndQuery)
				vk::CmdEndQuery(commandBuffer, pool, getPoolIndex(slot));
		}

		void CVulkanOcclusionQuery::markPending(const std::shared_ptr<scene::ISceneNode>& node, u64 record)
		{
			auto it = Queries.find(node);
			if (it == Queries.end())
				return;
			it->second.PendingRecord = record;
			it->second.EverRecorded = true;
		}

		bool CVulkanOcclusionQuery::hasRun(const std::shared_ptr<scene::ISceneNode>& node) const
		{
			auto it = Queries.find(node);
			return it != Queries.end() && it->second.EverRecorded;
		}

		void CVulkanOcclusionQuery::cancelPending(u64 record)
		{
			for (auto& entry : Queries)
			{
				if (entry.second.PendingRecord != record)
					continue;
				entry.second.PendingRecord = 0;
				entry.second.EverRecorded = false;
			}
		}

		u64 CVulkanOcclusionQuery::getPendingRecord(const std::shared_ptr<scene::ISceneNode>& node) const
		{
			auto it = Queries.find(node);
			return (it == Queries.end()) ? 0 : it->second.PendingRecord;
		}

		// ================================ Readback ================================

		void CVulkanOcclusionQuery::updateResult(const std::shared_ptr<scene::ISceneNode>& node)
		{
			auto it = Queries.find(node);
			if (it == Queries.end() || !it->second.PendingRecord || !vk::GetQueryPoolResults)
				return;
			SVulkanOcclusionQuery& q = it->second;

			u64 samples = 0;
			const VkResult result = vk::GetQueryPoolResults(Context.Device, getPool(q.Slot), getPoolIndex(q.Slot), 1,
				sizeof(samples), &samples, sizeof(samples), VK_QUERY_RESULT_64_BIT);
			if (result == VK_NOT_READY || vulkanFailed("CVulkanOcclusionQuery: vkGetQueryPoolResults", result))
				return;

			q.LastResult = static_cast<u32>(samples);
			q.PendingRecord = 0;
		}

		u32 CVulkanOcclusionQuery::getResult(const std::shared_ptr<scene::ISceneNode>& node) const
		{
			auto it = Queries.find(node);
			if (it == Queries.end())
				return ~0u; // "no query for this node", NOT "zero pixels visible"
			return it->second.LastResult;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
