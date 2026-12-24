// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanGpuTimer.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "os.h"

namespace irr
{
	namespace video
	{
		CVulkanGpuTimer::CVulkanGpuTimer(const SVulkanContext& context, u32 frameCount)
			: Context(context), FrameCount(frameCount)
		{
		}

		CVulkanGpuTimer::~CVulkanGpuTimer()
		{
			destroy();
		}

		SVulkanGpuTimer* CVulkanGpuTimer::find(const core::stringc& name)
		{
			for (size_t i = 0; i < Timers.size(); ++i)
			{
				if (Timers[i].Name == name)
					return &Timers[i];
			}
			return nullptr;
		}

		bool CVulkanGpuTimer::create()
		{
			if (QueryPool != VK_NULL_HANDLE)
				return true;
			if (Context.Device == VK_NULL_HANDLE || !vk::CreateQueryPool || !vk::CmdWriteTimestamp)
			{
				os::Printer::log("CVulkanGpuTimer: no Vulkan device to create the query pool on", ELL_ERROR);
				return false;
			}
			// timestampComputeAndGraphics guarantees every queue can timestamp; short of that, the
			// graphics queue family's own valid-bit count (cached at pickPhysicalDevice()) decides.
			if (Context.DeviceProperties.limits.timestampPeriod <= 0.f ||
				Context.GraphicsQueueTimestampValidBits == 0)
			{
				os::Printer::log("CVulkanGpuTimer: device/queue does not support timestamp queries", ELL_WARNING);
				return false;
			}

			VkQueryPoolCreateInfo poolInfo = {};
			poolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			poolInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
			poolInfo.queryCount = FrameCount * QueryCapacity * 2;

			VkResult result = vk::CreateQueryPool(Context.Device, &poolInfo, nullptr, &QueryPool);
			if (vulkanFailed("CVulkanGpuTimer: vkCreateQueryPool (timestamp)", result))
			{
				QueryPool = VK_NULL_HANDLE;
				return false;
			}

			TimestampPeriodNs = static_cast<double>(Context.DeviceProperties.limits.timestampPeriod);

			// Handed out from the back, so the first timer registered lands on slot 0.
			FreeSlots.clear();
			for (u32 i = 0; i < QueryCapacity; ++i)
				FreeSlots.push_back(QueryCapacity - 1 - i);

			return true;
		}

		void CVulkanGpuTimer::destroy()
		{
			Timers.clear();
			FreeSlots.clear();

			if (QueryPool != VK_NULL_HANDLE)
			{
				if (vk::DestroyQueryPool && Context.Device != VK_NULL_HANDLE)
					vk::DestroyQueryPool(Context.Device, QueryPool, nullptr);
				QueryPool = VK_NULL_HANDLE;
			}
		}

		void CVulkanGpuTimer::addTimer(const core::stringc& name)
		{
			if (find(name))
				return;
			if (FreeSlots.empty())
			{
				os::Printer::log("CVulkanGpuTimer::addTimer: timer capacity reached (see QueryCapacity)", ELL_WARNING);
				return;
			}

			SVulkanGpuTimer timer(name, FrameCount);
			timer.Slot = FreeSlots.back();
			FreeSlots.pop_back();
			Timers.push_back(timer);
		}

		void CVulkanGpuTimer::removeTimer(const core::stringc& name)
		{
			for (size_t i = 0; i < Timers.size(); ++i)
			{
				if (Timers[i].Name != name)
					continue;
				FreeSlots.push_back(Timers[i].Slot);
				Timers.erase(Timers.begin() + i);
				return;
			}
		}

		void CVulkanGpuTimer::removeAll()
		{
			for (size_t i = 0; i < Timers.size(); ++i)
				FreeSlots.push_back(Timers[i].Slot);
			Timers.clear();
		}

		void CVulkanGpuTimer::beginTimer(VkCommandBuffer commandBuffer, const core::stringc& name, u32 frameIndex)
		{
			if (QueryPool == VK_NULL_HANDLE || commandBuffer == VK_NULL_HANDLE)
				return;
			SVulkanGpuTimer* timer = find(name);
			if (!timer || frameIndex >= FrameCount)
				return;

			const u32 base = frameIndex * QueryCapacity * 2 + timer->Slot * 2;
			if (vk::CmdResetQueryPool)
				vk::CmdResetQueryPool(commandBuffer, QueryPool, base, 2);
			vk::CmdWriteTimestamp(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, QueryPool, base);
			timer->BeginIssued[frameIndex] = true;
			timer->EndIssued[frameIndex] = false;
		}

		void CVulkanGpuTimer::endTimer(VkCommandBuffer commandBuffer, const core::stringc& name, u32 frameIndex)
		{
			if (QueryPool == VK_NULL_HANDLE || commandBuffer == VK_NULL_HANDLE)
				return;
			SVulkanGpuTimer* timer = find(name);
			if (!timer || frameIndex >= FrameCount || !timer->BeginIssued[frameIndex])
				return; // no matching begin this frame -- drop the sample

			const u32 base = frameIndex * QueryCapacity * 2 + timer->Slot * 2;
			vk::CmdWriteTimestamp(commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, QueryPool, base + 1);
			timer->EndIssued[frameIndex] = true;
		}

		void CVulkanGpuTimer::harvestFrame(u32 frameIndex)
		{
			if (QueryPool == VK_NULL_HANDLE || frameIndex >= FrameCount || !vk::GetQueryPoolResults)
				return;
			for (size_t i = 0; i < Timers.size(); ++i)
			{
				SVulkanGpuTimer& timer = Timers[i];
				if (!timer.BeginIssued[frameIndex] || !timer.EndIssued[frameIndex])
					continue;
				// Never waiting: a frame whose submission failed has no result to wait for.
				u64 stamps[2] = { 0, 0 };
				const VkResult result = vk::GetQueryPoolResults(Context.Device, QueryPool,
					frameIndex * QueryCapacity * 2 + timer.Slot * 2, 2, sizeof(stamps), stamps, sizeof(u64), VK_QUERY_RESULT_64_BIT);
				if (result != VK_NOT_READY && !vulkanFailed("CVulkanGpuTimer: vkGetQueryPoolResults", result) && stamps[1] >= stamps[0])
					timer.Result = static_cast<f32>((stamps[1] - stamps[0]) * TimestampPeriodNs / 1000000.0);
				timer.BeginIssued[frameIndex] = false;
				timer.EndIssued[frameIndex] = false;
			}
		}

		f32 CVulkanGpuTimer::getResult(const core::stringc& name) const
		{
			for (size_t i = 0; i < Timers.size(); ++i)
			{
				if (Timers[i].Name == name)
					return Timers[i].Result;
			}
			return 0.f;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
