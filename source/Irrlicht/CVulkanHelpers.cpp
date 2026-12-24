// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Vulkan entry point table and the small helpers shared by every CVulkan* file:
// result decoding, memory type lookup, buffer allocation and image layout transitions.

#include "CVulkanHelpers.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "os.h"
#include <map>
#include <stdio.h>

namespace irr
{
	namespace video
	{
		// One definition per extern in the header, all null until the matching load*() runs.
		namespace vk
		{
			// --- Global (no instance yet) ---
			PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
			PFN_vkCreateInstance CreateInstance = nullptr;
			PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;
			PFN_vkEnumerateInstanceLayerProperties EnumerateInstanceLayerProperties = nullptr;

			// --- Instance ---
			PFN_vkDestroyInstance DestroyInstance = nullptr;
			PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices = nullptr;
			PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
			PFN_vkGetPhysicalDeviceFeatures GetPhysicalDeviceFeatures = nullptr;
			PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
			PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties = nullptr;
			PFN_vkGetPhysicalDeviceFormatProperties GetPhysicalDeviceFormatProperties = nullptr;
			PFN_vkGetPhysicalDeviceImageFormatProperties GetPhysicalDeviceImageFormatProperties = nullptr;
			PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties = nullptr;
			PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2 = nullptr;
			PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2 = nullptr;
			PFN_vkGetPhysicalDeviceMemoryProperties2 GetPhysicalDeviceMemoryProperties2 = nullptr;
			PFN_vkGetPhysicalDeviceImageFormatProperties2 GetPhysicalDeviceImageFormatProperties2 = nullptr;
			PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR GetPhysicalDeviceFragmentShadingRatesKHR = nullptr;
			PFN_vkGetPhysicalDeviceSparseImageFormatProperties GetPhysicalDeviceSparseImageFormatProperties = nullptr;
			PFN_vkCreateDevice CreateDevice = nullptr;
			PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
			PFN_vkDestroySurfaceKHR DestroySurfaceKHR = nullptr;
			PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR = nullptr;
			PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
			PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR = nullptr;
			PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR = nullptr;
#ifdef VK_USE_PLATFORM_WIN32_KHR
			PFN_vkCreateWin32SurfaceKHR CreateWin32SurfaceKHR = nullptr;
#endif
			PFN_vkCreateDebugUtilsMessengerEXT CreateDebugUtilsMessengerEXT = nullptr;
			PFN_vkDestroyDebugUtilsMessengerEXT DestroyDebugUtilsMessengerEXT = nullptr;
			PFN_vkCmdBeginDebugUtilsLabelEXT CmdBeginDebugUtilsLabelEXT = nullptr;
			PFN_vkCmdEndDebugUtilsLabelEXT CmdEndDebugUtilsLabelEXT = nullptr;

			// --- Device: lifetime ---
			PFN_vkDestroyDevice DestroyDevice = nullptr;
			PFN_vkGetDeviceQueue GetDeviceQueue = nullptr;
			PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;
			PFN_vkQueueWaitIdle QueueWaitIdle = nullptr;
			PFN_vkQueueSubmit QueueSubmit = nullptr;
			PFN_vkQueuePresentKHR QueuePresentKHR = nullptr;

			// --- Device: swapchain ---
			PFN_vkCreateSwapchainKHR CreateSwapchainKHR = nullptr;
			PFN_vkDestroySwapchainKHR DestroySwapchainKHR = nullptr;
			PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR = nullptr;
			PFN_vkAcquireNextImageKHR AcquireNextImageKHR = nullptr;

			// --- Device: command recording ---
			PFN_vkCreateCommandPool CreateCommandPool = nullptr;
			PFN_vkDestroyCommandPool DestroyCommandPool = nullptr;
			PFN_vkResetCommandPool ResetCommandPool = nullptr;
			PFN_vkAllocateCommandBuffers AllocateCommandBuffers = nullptr;
			PFN_vkFreeCommandBuffers FreeCommandBuffers = nullptr;
			PFN_vkBeginCommandBuffer BeginCommandBuffer = nullptr;
			PFN_vkEndCommandBuffer EndCommandBuffer = nullptr;
			PFN_vkResetCommandBuffer ResetCommandBuffer = nullptr;

			// --- Device: synchronisation ---
			PFN_vkCreateFence CreateFence = nullptr;
			PFN_vkDestroyFence DestroyFence = nullptr;
			PFN_vkWaitForFences WaitForFences = nullptr;
			PFN_vkResetFences ResetFences = nullptr;
			PFN_vkGetFenceStatus GetFenceStatus = nullptr;
			PFN_vkCreateSemaphore CreateSemaphore = nullptr;
			PFN_vkDestroySemaphore DestroySemaphore = nullptr;
			PFN_vkGetSemaphoreCounterValue GetSemaphoreCounterValue = nullptr;
			PFN_vkWaitSemaphores WaitSemaphores = nullptr;

			// --- Device: memory and resources ---
			PFN_vkAllocateMemory AllocateMemory = nullptr;
			PFN_vkFreeMemory FreeMemory = nullptr;
			PFN_vkMapMemory MapMemory = nullptr;
			PFN_vkUnmapMemory UnmapMemory = nullptr;
			PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges = nullptr;
			PFN_vkCreateBuffer CreateBuffer = nullptr;
			PFN_vkDestroyBuffer DestroyBuffer = nullptr;
			PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements = nullptr;
			PFN_vkBindBufferMemory BindBufferMemory = nullptr;
			PFN_vkCreateImage CreateImage = nullptr;
			PFN_vkDestroyImage DestroyImage = nullptr;
			PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
			PFN_vkBindImageMemory BindImageMemory = nullptr;
			PFN_vkCreateImageView CreateImageView = nullptr;
			PFN_vkDestroyImageView DestroyImageView = nullptr;
			PFN_vkCreateBufferView CreateBufferView = nullptr;
			PFN_vkDestroyBufferView DestroyBufferView = nullptr;
			PFN_vkCreateSampler CreateSampler = nullptr;
			PFN_vkDestroySampler DestroySampler = nullptr;

			// --- Device: descriptors ---
			PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout = nullptr;
			PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout = nullptr;
			PFN_vkCreateDescriptorPool CreateDescriptorPool = nullptr;
			PFN_vkDestroyDescriptorPool DestroyDescriptorPool = nullptr;
			PFN_vkResetDescriptorPool ResetDescriptorPool = nullptr;
			PFN_vkAllocateDescriptorSets AllocateDescriptorSets = nullptr;
			PFN_vkUpdateDescriptorSets UpdateDescriptorSets = nullptr;

			// --- Device: pipelines ---
			PFN_vkCreateShaderModule CreateShaderModule = nullptr;
			PFN_vkDestroyShaderModule DestroyShaderModule = nullptr;
			PFN_vkCreatePipelineLayout CreatePipelineLayout = nullptr;
			PFN_vkDestroyPipelineLayout DestroyPipelineLayout = nullptr;
			PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines = nullptr;
			PFN_vkCreateComputePipelines CreateComputePipelines = nullptr;
			PFN_vkDestroyPipeline DestroyPipeline = nullptr;
			PFN_vkCreatePipelineCache CreatePipelineCache = nullptr;
			PFN_vkDestroyPipelineCache DestroyPipelineCache = nullptr;
			PFN_vkGetPipelineCacheData GetPipelineCacheData = nullptr;

			// --- Device: render passes ---
			PFN_vkCreateRenderPass CreateRenderPass = nullptr;
			PFN_vkDestroyRenderPass DestroyRenderPass = nullptr;
			PFN_vkCreateFramebuffer CreateFramebuffer = nullptr;
			PFN_vkDestroyFramebuffer DestroyFramebuffer = nullptr;

			// --- Device: commands recorded per draw ---
			PFN_vkCmdBeginRenderPass CmdBeginRenderPass = nullptr;
			PFN_vkCmdEndRenderPass CmdEndRenderPass = nullptr;
			PFN_vkCmdBindPipeline CmdBindPipeline = nullptr;
			PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets = nullptr;
			PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers = nullptr;
			PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer = nullptr;
			PFN_vkCmdDraw CmdDraw = nullptr;
			PFN_vkCmdDrawIndexed CmdDrawIndexed = nullptr;
			PFN_vkCmdDrawIndirect CmdDrawIndirect = nullptr;
			PFN_vkCmdDrawIndexedIndirect CmdDrawIndexedIndirect = nullptr;
			PFN_vkCmdDrawIndirectCountKHR CmdDrawIndirectCountKHR = nullptr;
			PFN_vkCmdDrawIndexedIndirectCountKHR CmdDrawIndexedIndirectCountKHR = nullptr;
			PFN_vkGetBufferDeviceAddress GetBufferDeviceAddress = nullptr;
			PFN_vkCreateAccelerationStructureKHR CreateAccelerationStructureKHR = nullptr;
			PFN_vkDestroyAccelerationStructureKHR DestroyAccelerationStructureKHR = nullptr;
			PFN_vkGetAccelerationStructureBuildSizesKHR GetAccelerationStructureBuildSizesKHR = nullptr;
			PFN_vkGetAccelerationStructureDeviceAddressKHR GetAccelerationStructureDeviceAddressKHR = nullptr;
			PFN_vkCmdBuildAccelerationStructuresKHR CmdBuildAccelerationStructuresKHR = nullptr;
			PFN_vkCreateRayTracingPipelinesKHR CreateRayTracingPipelinesKHR = nullptr;
			PFN_vkGetRayTracingShaderGroupHandlesKHR GetRayTracingShaderGroupHandlesKHR = nullptr;
			PFN_vkCmdTraceRaysKHR CmdTraceRaysKHR = nullptr;
			PFN_vkCmdCopyAccelerationStructureKHR CmdCopyAccelerationStructureKHR = nullptr;
			PFN_vkCmdWriteAccelerationStructuresPropertiesKHR CmdWriteAccelerationStructuresPropertiesKHR = nullptr;
			PFN_vkCmdDrawMeshTasksEXT CmdDrawMeshTasksEXT = nullptr;
			PFN_vkCmdDrawMeshTasksIndirectEXT CmdDrawMeshTasksIndirectEXT = nullptr;
			PFN_vkCmdDrawMeshTasksIndirectCountEXT CmdDrawMeshTasksIndirectCountEXT = nullptr;
			PFN_vkCmdDispatch CmdDispatch = nullptr;
			PFN_vkCmdDispatchIndirect CmdDispatchIndirect = nullptr;
			PFN_vkCmdSetViewport CmdSetViewport = nullptr;
			PFN_vkCmdSetScissor CmdSetScissor = nullptr;
			PFN_vkCmdSetStencilReference CmdSetStencilReference = nullptr;
			PFN_vkCmdSetBlendConstants CmdSetBlendConstants = nullptr;
			PFN_vkCmdSetDepthBounds CmdSetDepthBounds = nullptr;
			PFN_vkCmdSetFragmentShadingRateKHR CmdSetFragmentShadingRateKHR = nullptr;
			PFN_vkCmdSetSampleLocationsEXT CmdSetSampleLocationsEXT = nullptr;
			PFN_vkCmdPushConstants CmdPushConstants = nullptr;
			PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
			PFN_vkCmdCopyBuffer CmdCopyBuffer = nullptr;
			PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage = nullptr;
			PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer = nullptr;
			PFN_vkCmdCopyImage CmdCopyImage = nullptr;
			PFN_vkCmdBlitImage CmdBlitImage = nullptr;
			PFN_vkCmdClearColorImage CmdClearColorImage = nullptr;
			PFN_vkCmdClearDepthStencilImage CmdClearDepthStencilImage = nullptr;
			PFN_vkCmdClearAttachments CmdClearAttachments = nullptr;

			PFN_vkCreateQueryPool CreateQueryPool = nullptr;
			PFN_vkDestroyQueryPool DestroyQueryPool = nullptr;
			PFN_vkCmdResetQueryPool CmdResetQueryPool = nullptr;
			PFN_vkCmdBeginQuery CmdBeginQuery = nullptr;
			PFN_vkCmdEndQuery CmdEndQuery = nullptr;
			PFN_vkGetQueryPoolResults GetQueryPoolResults = nullptr;
			PFN_vkCmdWriteTimestamp CmdWriteTimestamp = nullptr;
			PFN_vkCmdCopyQueryPoolResults CmdCopyQueryPoolResults = nullptr;
			PFN_vkQueueBindSparse QueueBindSparse = nullptr;
			PFN_vkGetImageSparseMemoryRequirements GetImageSparseMemoryRequirements = nullptr;
			PFN_vkCmdBeginConditionalRenderingEXT CmdBeginConditionalRenderingEXT = nullptr;
			PFN_vkCmdEndConditionalRenderingEXT CmdEndConditionalRenderingEXT = nullptr;
			PFN_vkSetHdrMetadataEXT SetHdrMetadataEXT = nullptr;
#ifdef VK_USE_PLATFORM_WIN32_KHR
			PFN_vkGetMemoryWin32HandleKHR GetMemoryWin32HandleKHR = nullptr;
			PFN_vkGetMemoryWin32HandlePropertiesKHR GetMemoryWin32HandlePropertiesKHR = nullptr;
			PFN_vkGetSemaphoreWin32HandleKHR GetSemaphoreWin32HandleKHR = nullptr;
			PFN_vkImportSemaphoreWin32HandleKHR ImportSemaphoreWin32HandleKHR = nullptr;
#endif

			// --- Device: dynamic rendering ---
			PFN_vkCmdBeginRendering CmdBeginRendering = nullptr;
			PFN_vkCmdEndRendering CmdEndRendering = nullptr;

			PFN_vkCmdFillBuffer CmdFillBuffer = nullptr;

			// --- Device: VK_EXT_transform_feedback (optional) ---
			PFN_vkCmdBindTransformFeedbackBuffersEXT CmdBindTransformFeedbackBuffersEXT = nullptr;
			PFN_vkCmdBeginTransformFeedbackEXT CmdBeginTransformFeedbackEXT = nullptr;
			PFN_vkCmdEndTransformFeedbackEXT CmdEndTransformFeedbackEXT = nullptr;
			PFN_vkCmdDrawIndirectByteCountEXT CmdDrawIndirectByteCountEXT = nullptr;
			PFN_vkCmdBeginQueryIndexedEXT CmdBeginQueryIndexedEXT = nullptr;
			PFN_vkCmdEndQueryIndexedEXT CmdEndQueryIndexedEXT = nullptr;
		}

		namespace
		{
			HMODULE VulkanLibrary = 0;
			//! Drivers between their load and their unload. Drivers are created on one thread.
			u32 VulkanUsers = 0;

			//! Returns false so the resolve macros can fold the report straight into their ok flag.
			bool logMissingEntryPoint(const c8* name)
			{
				os::Printer::log("Vulkan entry point not found", name, ELL_ERROR);
				return false;
			}
		}

		// The three levels differ only in which resolver they call, so one macro per level keeps
		// the tables below a plain list of names.
#define IRR_VK_GLOBAL_PROC(name) \
	vk::name = (PFN_vk##name)vk::GetInstanceProcAddr(VK_NULL_HANDLE, "vk" #name); \
	if (!vk::name) ok = logMissingEntryPoint("vk" #name);

#define IRR_VK_INSTANCE_PROC(name) \
	vk::name = (PFN_vk##name)vk::GetInstanceProcAddr(instance, "vk" #name); \
	if (!vk::name) ok = logMissingEntryPoint("vk" #name);

#define IRR_VK_DEVICE_PROC(name) \
	vk::name = (PFN_vk##name)deviceProc("vk" #name); \
	if (!vk::name) ok = logMissingEntryPoint("vk" #name);

// Null where the extension is absent, but never taken from a driver that has it.
#define IRR_VK_OPTIONAL_DEVICE_PROC(name) \
	if (const auto proc = (PFN_vk##name)deviceProc("vk" #name)) vk::name = proc; \
	else if (!shared) vk::name = nullptr;

		bool loadVulkanLibrary()
		{
			// Shared by every live driver: the table goes when the last of them does.
			++VulkanUsers;
			if (VulkanLibrary)
				return vk::CreateInstance != nullptr;

			VulkanLibrary = LoadLibraryA("vulkan-1.dll");
			if (!VulkanLibrary)
			{
				// Warning, not error: no loader is a normal machine state, and the caller falls back.
				os::Printer::log("Could not load vulkan-1.dll, no Vulkan loader installed", ELL_WARNING);
				return false;
			}

			// The only place a Vulkan symbol is touched by name; everything else goes through vk::*.
			vk::GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)GetProcAddress(VulkanLibrary, "vkGetInstanceProcAddr");
			if (!vk::GetInstanceProcAddr)
			{
				os::Printer::log("vulkan-1.dll does not export vkGetInstanceProcAddr", ELL_ERROR);
				return false;
			}

			bool ok = true;
			IRR_VK_GLOBAL_PROC(CreateInstance)
			IRR_VK_GLOBAL_PROC(EnumerateInstanceExtensionProperties)
			IRR_VK_GLOBAL_PROC(EnumerateInstanceLayerProperties)

			// Nothing at all is reachable without these three; the caller still unloads.
			return ok;
		}

		void unloadVulkanLibrary()
		{
			if (VulkanUsers == 0 || --VulkanUsers > 0)
				return;
			if (VulkanLibrary)
			{
				FreeLibrary(VulkanLibrary);
				VulkanLibrary = 0;
			}

			// Wiping the whole table, not just the global part: the instance and device pointers
			// belong to objects that cannot outlive the loader either. Listed by hand rather than
			// cleared in bulk because the table is a set of globals, not one struct.
			vk::GetInstanceProcAddr = nullptr;
			vk::CreateInstance = nullptr;
			vk::EnumerateInstanceExtensionProperties = nullptr;
			vk::EnumerateInstanceLayerProperties = nullptr;

			vk::DestroyInstance = nullptr;
			vk::EnumeratePhysicalDevices = nullptr;
			vk::GetPhysicalDeviceProperties = nullptr;
			vk::GetPhysicalDeviceFeatures = nullptr;
			vk::GetPhysicalDeviceMemoryProperties = nullptr;
			vk::GetPhysicalDeviceQueueFamilyProperties = nullptr;
			vk::GetPhysicalDeviceFormatProperties = nullptr;
			vk::GetPhysicalDeviceImageFormatProperties = nullptr;
			vk::EnumerateDeviceExtensionProperties = nullptr;
			vk::GetPhysicalDeviceFeatures2 = nullptr;
			vk::GetPhysicalDeviceProperties2 = nullptr;
			vk::GetPhysicalDeviceMemoryProperties2 = nullptr;
			vk::GetPhysicalDeviceImageFormatProperties2 = nullptr;
			vk::GetPhysicalDeviceFragmentShadingRatesKHR = nullptr;
			vk::GetPhysicalDeviceSparseImageFormatProperties = nullptr;
			vk::CreateDevice = nullptr;
			vk::GetDeviceProcAddr = nullptr;
			vk::CreateDebugUtilsMessengerEXT = nullptr;
			vk::DestroyDebugUtilsMessengerEXT = nullptr;
			vk::CmdBeginDebugUtilsLabelEXT = nullptr;
			vk::CmdEndDebugUtilsLabelEXT = nullptr;
			vk::DestroySurfaceKHR = nullptr;
			vk::GetPhysicalDeviceSurfaceSupportKHR = nullptr;
			vk::GetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
			vk::GetPhysicalDeviceSurfaceFormatsKHR = nullptr;
			vk::GetPhysicalDeviceSurfacePresentModesKHR = nullptr;
#ifdef VK_USE_PLATFORM_WIN32_KHR
			vk::CreateWin32SurfaceKHR = nullptr;
#endif

			vk::DestroyDevice = nullptr;
			vk::GetDeviceQueue = nullptr;
			vk::DeviceWaitIdle = nullptr;
			vk::QueueWaitIdle = nullptr;
			vk::QueueSubmit = nullptr;
			vk::QueuePresentKHR = nullptr;

			vk::CreateSwapchainKHR = nullptr;
			vk::DestroySwapchainKHR = nullptr;
			vk::GetSwapchainImagesKHR = nullptr;
			vk::AcquireNextImageKHR = nullptr;

			vk::CreateCommandPool = nullptr;
			vk::DestroyCommandPool = nullptr;
			vk::ResetCommandPool = nullptr;
			vk::AllocateCommandBuffers = nullptr;
			vk::FreeCommandBuffers = nullptr;
			vk::BeginCommandBuffer = nullptr;
			vk::EndCommandBuffer = nullptr;
			vk::ResetCommandBuffer = nullptr;

			vk::CreateFence = nullptr;
			vk::DestroyFence = nullptr;
			vk::WaitForFences = nullptr;
			vk::ResetFences = nullptr;
			vk::GetFenceStatus = nullptr;
			vk::CreateSemaphore = nullptr;
			vk::DestroySemaphore = nullptr;
			vk::GetSemaphoreCounterValue = nullptr;
			vk::WaitSemaphores = nullptr;

			vk::AllocateMemory = nullptr;
			vk::FreeMemory = nullptr;
			vk::MapMemory = nullptr;
			vk::UnmapMemory = nullptr;
			vk::FlushMappedMemoryRanges = nullptr;
			vk::CreateBuffer = nullptr;
			vk::DestroyBuffer = nullptr;
			vk::GetBufferMemoryRequirements = nullptr;
			vk::BindBufferMemory = nullptr;
			vk::CreateImage = nullptr;
			vk::DestroyImage = nullptr;
			vk::GetImageMemoryRequirements = nullptr;
			vk::BindImageMemory = nullptr;
			vk::CreateImageView = nullptr;
			vk::DestroyImageView = nullptr;
			vk::CreateBufferView = nullptr;
			vk::DestroyBufferView = nullptr;
			vk::CreateSampler = nullptr;
			vk::DestroySampler = nullptr;

			vk::CreateDescriptorSetLayout = nullptr;
			vk::DestroyDescriptorSetLayout = nullptr;
			vk::CreateDescriptorPool = nullptr;
			vk::DestroyDescriptorPool = nullptr;
			vk::ResetDescriptorPool = nullptr;
			vk::AllocateDescriptorSets = nullptr;
			vk::UpdateDescriptorSets = nullptr;

			vk::CreateShaderModule = nullptr;
			vk::DestroyShaderModule = nullptr;
			vk::CreatePipelineLayout = nullptr;
			vk::DestroyPipelineLayout = nullptr;
			vk::CreateGraphicsPipelines = nullptr;
			vk::CreateComputePipelines = nullptr;
			vk::DestroyPipeline = nullptr;
			vk::CreatePipelineCache = nullptr;
			vk::DestroyPipelineCache = nullptr;
			vk::GetPipelineCacheData = nullptr;

			vk::CreateRenderPass = nullptr;
			vk::DestroyRenderPass = nullptr;
			vk::CreateFramebuffer = nullptr;
			vk::DestroyFramebuffer = nullptr;

			vk::CmdBeginRenderPass = nullptr;
			vk::CmdEndRenderPass = nullptr;
			vk::CmdBindPipeline = nullptr;
			vk::CmdBindDescriptorSets = nullptr;
			vk::CmdBindVertexBuffers = nullptr;
			vk::CmdBindIndexBuffer = nullptr;
			vk::CmdDraw = nullptr;
			vk::CmdDrawIndexed = nullptr;
			vk::CmdDrawIndirect = nullptr;
			vk::CmdDrawIndexedIndirect = nullptr;
			vk::CmdDrawIndirectCountKHR = nullptr;
			vk::CmdDrawIndexedIndirectCountKHR = nullptr;
			vk::GetBufferDeviceAddress = nullptr;
			vk::CreateAccelerationStructureKHR = nullptr;
			vk::DestroyAccelerationStructureKHR = nullptr;
			vk::GetAccelerationStructureBuildSizesKHR = nullptr;
			vk::GetAccelerationStructureDeviceAddressKHR = nullptr;
			vk::CmdBuildAccelerationStructuresKHR = nullptr;
			vk::CreateRayTracingPipelinesKHR = nullptr;
			vk::GetRayTracingShaderGroupHandlesKHR = nullptr;
			vk::CmdTraceRaysKHR = nullptr;
			vk::CmdCopyAccelerationStructureKHR = nullptr;
			vk::CmdWriteAccelerationStructuresPropertiesKHR = nullptr;
			vk::CmdDrawMeshTasksEXT = nullptr;
			vk::CmdDrawMeshTasksIndirectEXT = nullptr;
			vk::CmdDrawMeshTasksIndirectCountEXT = nullptr;
			vk::CmdDispatch = nullptr;
			vk::CmdDispatchIndirect = nullptr;
			vk::CmdSetViewport = nullptr;
			vk::CmdSetScissor = nullptr;
			vk::CmdSetStencilReference = nullptr;
			vk::CmdSetBlendConstants = nullptr;
			vk::CmdSetDepthBounds = nullptr;
			vk::CmdSetFragmentShadingRateKHR = nullptr;
			vk::CmdSetSampleLocationsEXT = nullptr;
			vk::CmdPushConstants = nullptr;
			vk::CmdPipelineBarrier = nullptr;
			vk::CmdCopyBuffer = nullptr;
			vk::CmdCopyBufferToImage = nullptr;
			vk::CmdCopyImageToBuffer = nullptr;
			vk::CmdCopyImage = nullptr;
			vk::CmdBlitImage = nullptr;
			vk::CmdClearColorImage = nullptr;
			vk::CmdClearDepthStencilImage = nullptr;
			vk::CmdClearAttachments = nullptr;
			vk::CreateQueryPool = nullptr;
			vk::DestroyQueryPool = nullptr;
			vk::CmdResetQueryPool = nullptr;
			vk::CmdBeginQuery = nullptr;
			vk::CmdEndQuery = nullptr;
			vk::GetQueryPoolResults = nullptr;
			vk::CmdWriteTimestamp = nullptr;
			vk::CmdCopyQueryPoolResults = nullptr;
			vk::QueueBindSparse = nullptr;
			vk::GetImageSparseMemoryRequirements = nullptr;
			vk::CmdBeginConditionalRenderingEXT = nullptr;
			vk::CmdEndConditionalRenderingEXT = nullptr;
			vk::SetHdrMetadataEXT = nullptr;
#ifdef VK_USE_PLATFORM_WIN32_KHR
			vk::GetMemoryWin32HandleKHR = nullptr;
			vk::GetMemoryWin32HandlePropertiesKHR = nullptr;
			vk::GetSemaphoreWin32HandleKHR = nullptr;
			vk::ImportSemaphoreWin32HandleKHR = nullptr;
#endif

			vk::CmdBeginRendering = nullptr;
			vk::CmdEndRendering = nullptr;
			vk::CmdFillBuffer = nullptr;
			vk::CmdBindTransformFeedbackBuffersEXT = nullptr;
			vk::CmdBeginTransformFeedbackEXT = nullptr;
			vk::CmdEndTransformFeedbackEXT = nullptr;
			vk::CmdDrawIndirectByteCountEXT = nullptr;
			vk::CmdBeginQueryIndexedEXT = nullptr;
			vk::CmdEndQueryIndexedEXT = nullptr;
		}

		bool loadInstanceFunctions(VkInstance instance)
		{
			if (!vk::GetInstanceProcAddr || instance == VK_NULL_HANDLE)
				return false;

			// The KHR surface entries only resolve if the matching extensions were enabled at
			// instance creation, so a failure here means the instance was built wrong.
			bool ok = true;
			IRR_VK_INSTANCE_PROC(DestroyInstance)
			IRR_VK_INSTANCE_PROC(EnumeratePhysicalDevices)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceProperties)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceFeatures)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceMemoryProperties)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceQueueFamilyProperties)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceFormatProperties)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceImageFormatProperties)
			IRR_VK_INSTANCE_PROC(EnumerateDeviceExtensionProperties)
			IRR_VK_INSTANCE_PROC(CreateDevice)
			// Instance-level itself, and the gateway to everything loadDeviceFunctions() resolves.
			IRR_VK_INSTANCE_PROC(GetDeviceProcAddr)
			IRR_VK_INSTANCE_PROC(DestroySurfaceKHR)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceSurfaceSupportKHR)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceSurfaceCapabilitiesKHR)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceSurfaceFormatsKHR)
			IRR_VK_INSTANCE_PROC(GetPhysicalDeviceSurfacePresentModesKHR)
#ifdef VK_USE_PLATFORM_WIN32_KHR
			IRR_VK_INSTANCE_PROC(CreateWin32SurfaceKHR)
#endif

			// Resolved directly, not through the macro: a null here is normal (the extension is
			// off in release builds) and must not fail the load.
			vk::CreateDebugUtilsMessengerEXT = (PFN_vkCreateDebugUtilsMessengerEXT)
				vk::GetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
			vk::DestroyDebugUtilsMessengerEXT = (PFN_vkDestroyDebugUtilsMessengerEXT)
				vk::GetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
			vk::CmdBeginDebugUtilsLabelEXT = (PFN_vkCmdBeginDebugUtilsLabelEXT)
				vk::GetInstanceProcAddr(instance, "vkCmdBeginDebugUtilsLabelEXT");
			vk::CmdEndDebugUtilsLabelEXT = (PFN_vkCmdEndDebugUtilsLabelEXT)
				vk::GetInstanceProcAddr(instance, "vkCmdEndDebugUtilsLabelEXT");

			// Core since 1.1, so the KHR alias only matters on a 1.0 instance; null is tolerated and
			// simply means the extension feature structs cannot be queried.
			vk::GetPhysicalDeviceFeatures2 = (PFN_vkGetPhysicalDeviceFeatures2)
				vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2");
			if (!vk::GetPhysicalDeviceFeatures2)
				vk::GetPhysicalDeviceFeatures2 = (PFN_vkGetPhysicalDeviceFeatures2)
					vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceFeatures2KHR");
			vk::GetPhysicalDeviceMemoryProperties2 = (PFN_vkGetPhysicalDeviceMemoryProperties2)
				vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceMemoryProperties2");
			vk::GetPhysicalDeviceImageFormatProperties2 = (PFN_vkGetPhysicalDeviceImageFormatProperties2)
				vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceImageFormatProperties2");
			vk::GetPhysicalDeviceProperties2 = (PFN_vkGetPhysicalDeviceProperties2)
				vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2");
			if (!vk::GetPhysicalDeviceProperties2)
				vk::GetPhysicalDeviceProperties2 = (PFN_vkGetPhysicalDeviceProperties2)
					vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties2KHR");
			vk::GetPhysicalDeviceFragmentShadingRatesKHR = (PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR)
				vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceFragmentShadingRatesKHR");
			// Core 1.0, but only the tiled-texture path needs it; tolerated null like the two above.
			vk::GetPhysicalDeviceSparseImageFormatProperties = (PFN_vkGetPhysicalDeviceSparseImageFormatProperties)
				vk::GetInstanceProcAddr(instance, "vkGetPhysicalDeviceSparseImageFormatProperties");

			return ok;
		}

		bool loadDeviceFunctions(VkInstance instance, VkDevice device, bool& hasDynamicRendering)
		{
			// Cleared up front so a bail-out never leaves the caller with a stale true.
			hasDynamicRendering = false;

			if (!vk::GetDeviceProcAddr || device == VK_NULL_HANDLE)
				return false;

			// Resolved per device rather than per instance: these bypass the loader's dispatch
			// trampoline, which matters for the entries recorded once per draw. With another driver
			// alive the table has to serve both devices, which only the trampolines do.
			const bool shared = VulkanUsers > 1;
			const auto deviceProc = [&](const c8* name)
			{
				// A trampoline exists for every name the loader knows, supported by the device or not.
				const PFN_vkVoidFunction direct = vk::GetDeviceProcAddr(device, name);
				return (shared && direct) ? vk::GetInstanceProcAddr(instance, name) : direct;
			};
			bool ok = true;
			IRR_VK_DEVICE_PROC(DestroyDevice)
			IRR_VK_DEVICE_PROC(GetDeviceQueue)
			IRR_VK_DEVICE_PROC(DeviceWaitIdle)
			IRR_VK_DEVICE_PROC(QueueWaitIdle)
			IRR_VK_DEVICE_PROC(QueueSubmit)
			IRR_VK_DEVICE_PROC(QueuePresentKHR)

			// Needs VK_KHR_swapchain in the device extension list.
			IRR_VK_DEVICE_PROC(CreateSwapchainKHR)
			IRR_VK_DEVICE_PROC(DestroySwapchainKHR)
			IRR_VK_DEVICE_PROC(GetSwapchainImagesKHR)
			IRR_VK_DEVICE_PROC(AcquireNextImageKHR)

			IRR_VK_DEVICE_PROC(CreateCommandPool)
			IRR_VK_DEVICE_PROC(DestroyCommandPool)
			IRR_VK_DEVICE_PROC(ResetCommandPool)
			IRR_VK_DEVICE_PROC(AllocateCommandBuffers)
			IRR_VK_DEVICE_PROC(FreeCommandBuffers)
			IRR_VK_DEVICE_PROC(BeginCommandBuffer)
			IRR_VK_DEVICE_PROC(EndCommandBuffer)
			IRR_VK_DEVICE_PROC(ResetCommandBuffer)

			IRR_VK_DEVICE_PROC(CreateFence)
			IRR_VK_DEVICE_PROC(DestroyFence)
			IRR_VK_DEVICE_PROC(WaitForFences)
			IRR_VK_DEVICE_PROC(ResetFences)
			IRR_VK_DEVICE_PROC(GetFenceStatus)
			IRR_VK_DEVICE_PROC(CreateSemaphore)
			IRR_VK_DEVICE_PROC(DestroySemaphore)

			IRR_VK_DEVICE_PROC(AllocateMemory)
			IRR_VK_DEVICE_PROC(FreeMemory)
			IRR_VK_DEVICE_PROC(MapMemory)
			IRR_VK_DEVICE_PROC(UnmapMemory)
			IRR_VK_DEVICE_PROC(FlushMappedMemoryRanges)
			IRR_VK_DEVICE_PROC(CreateBuffer)
			IRR_VK_DEVICE_PROC(DestroyBuffer)
			IRR_VK_DEVICE_PROC(GetBufferMemoryRequirements)
			IRR_VK_DEVICE_PROC(BindBufferMemory)
			IRR_VK_DEVICE_PROC(CreateImage)
			IRR_VK_DEVICE_PROC(DestroyImage)
			IRR_VK_DEVICE_PROC(GetImageMemoryRequirements)
			IRR_VK_DEVICE_PROC(BindImageMemory)
			IRR_VK_DEVICE_PROC(CreateImageView)
			IRR_VK_DEVICE_PROC(DestroyImageView)
			IRR_VK_DEVICE_PROC(CreateBufferView)
			IRR_VK_DEVICE_PROC(DestroyBufferView)
			IRR_VK_DEVICE_PROC(CreateSampler)
			IRR_VK_DEVICE_PROC(DestroySampler)

			IRR_VK_DEVICE_PROC(CreateDescriptorSetLayout)
			IRR_VK_DEVICE_PROC(DestroyDescriptorSetLayout)
			IRR_VK_DEVICE_PROC(CreateDescriptorPool)
			IRR_VK_DEVICE_PROC(DestroyDescriptorPool)
			IRR_VK_DEVICE_PROC(ResetDescriptorPool)
			IRR_VK_DEVICE_PROC(AllocateDescriptorSets)
			IRR_VK_DEVICE_PROC(UpdateDescriptorSets)

			IRR_VK_DEVICE_PROC(CreateShaderModule)
			IRR_VK_DEVICE_PROC(DestroyShaderModule)
			IRR_VK_DEVICE_PROC(CreatePipelineLayout)
			IRR_VK_DEVICE_PROC(DestroyPipelineLayout)
			IRR_VK_DEVICE_PROC(CreateGraphicsPipelines)
			IRR_VK_DEVICE_PROC(CreateComputePipelines)
			IRR_VK_DEVICE_PROC(DestroyPipeline)
			IRR_VK_DEVICE_PROC(CreatePipelineCache)
			IRR_VK_DEVICE_PROC(DestroyPipelineCache)
			IRR_VK_DEVICE_PROC(GetPipelineCacheData)

			IRR_VK_DEVICE_PROC(CreateRenderPass)
			IRR_VK_DEVICE_PROC(DestroyRenderPass)
			IRR_VK_DEVICE_PROC(CreateFramebuffer)
			IRR_VK_DEVICE_PROC(DestroyFramebuffer)

			IRR_VK_DEVICE_PROC(CmdBeginRenderPass)
			IRR_VK_DEVICE_PROC(CmdEndRenderPass)
			IRR_VK_DEVICE_PROC(CmdBindPipeline)
			IRR_VK_DEVICE_PROC(CmdBindDescriptorSets)
			IRR_VK_DEVICE_PROC(CmdBindVertexBuffers)
			IRR_VK_DEVICE_PROC(CmdBindIndexBuffer)
			IRR_VK_DEVICE_PROC(CmdDraw)
			IRR_VK_DEVICE_PROC(CmdDrawIndexed)
			IRR_VK_DEVICE_PROC(CmdDrawIndirect)
			IRR_VK_DEVICE_PROC(CmdDrawIndexedIndirect)
			IRR_VK_DEVICE_PROC(CmdDispatch)
			IRR_VK_DEVICE_PROC(CmdDispatchIndirect)
			IRR_VK_DEVICE_PROC(CmdSetViewport)
			IRR_VK_DEVICE_PROC(CmdSetScissor)
			IRR_VK_DEVICE_PROC(CmdSetStencilReference)
			IRR_VK_DEVICE_PROC(CmdSetBlendConstants)
			IRR_VK_DEVICE_PROC(CmdSetDepthBounds)
			IRR_VK_DEVICE_PROC(CmdPushConstants)
			IRR_VK_DEVICE_PROC(CmdPipelineBarrier)
			IRR_VK_DEVICE_PROC(CmdCopyBuffer)
			IRR_VK_DEVICE_PROC(CmdCopyBufferToImage)
			IRR_VK_DEVICE_PROC(CmdCopyImageToBuffer)
			IRR_VK_DEVICE_PROC(CmdCopyImage)
			IRR_VK_DEVICE_PROC(CmdBlitImage)
			IRR_VK_DEVICE_PROC(CmdClearColorImage)
			IRR_VK_DEVICE_PROC(CmdClearDepthStencilImage)
			IRR_VK_DEVICE_PROC(CmdClearAttachments)
			IRR_VK_DEVICE_PROC(CreateQueryPool)
			IRR_VK_DEVICE_PROC(DestroyQueryPool)
			IRR_VK_DEVICE_PROC(CmdResetQueryPool)
			IRR_VK_DEVICE_PROC(CmdBeginQuery)
			IRR_VK_DEVICE_PROC(CmdEndQuery)
			IRR_VK_DEVICE_PROC(GetQueryPoolResults)
			IRR_VK_DEVICE_PROC(CmdWriteTimestamp)
			IRR_VK_DEVICE_PROC(CmdCopyQueryPoolResults)
			IRR_VK_DEVICE_PROC(QueueBindSparse)
			IRR_VK_DEVICE_PROC(GetImageSparseMemoryRequirements)

			// VK_EXT_conditional_rendering: null without the extension, reported through SVulkanContext.
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdBeginConditionalRenderingEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdEndConditionalRenderingEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(SetHdrMetadataEXT)
#ifdef VK_USE_PLATFORM_WIN32_KHR
			IRR_VK_OPTIONAL_DEVICE_PROC(GetMemoryWin32HandleKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(GetMemoryWin32HandlePropertiesKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(GetSemaphoreWin32HandleKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(ImportSemaphoreWin32HandleKHR)
#endif

			// Optional, so resolved by hand: core name first, then the extension alias a 1.1/1.2
			// driver with VK_KHR_dynamic_rendering exposes. Absence is not a load failure.
			vk::CmdBeginRendering = (PFN_vkCmdBeginRendering)deviceProc("vkCmdBeginRendering");
			if (!vk::CmdBeginRendering)
				vk::CmdBeginRendering = (PFN_vkCmdBeginRendering)deviceProc("vkCmdBeginRenderingKHR");

			vk::CmdEndRendering = (PFN_vkCmdEndRendering)deviceProc("vkCmdEndRendering");
			if (!vk::CmdEndRendering)
				vk::CmdEndRendering = (PFN_vkCmdEndRendering)deviceProc("vkCmdEndRenderingKHR");

			hasDynamicRendering = (vk::CmdBeginRendering != nullptr && vk::CmdEndRendering != nullptr);

			// Likewise: core in 1.2, before that from VK_KHR_timeline_semaphore.
			vk::GetSemaphoreCounterValue = (PFN_vkGetSemaphoreCounterValue)deviceProc("vkGetSemaphoreCounterValue");
			if (!vk::GetSemaphoreCounterValue)
				vk::GetSemaphoreCounterValue = (PFN_vkGetSemaphoreCounterValue)deviceProc("vkGetSemaphoreCounterValueKHR");
			vk::WaitSemaphores = (PFN_vkWaitSemaphores)deviceProc("vkWaitSemaphores");
			if (!vk::WaitSemaphores)
				vk::WaitSemaphores = (PFN_vkWaitSemaphores)deviceProc("vkWaitSemaphoresKHR");

			IRR_VK_DEVICE_PROC(CmdFillBuffer)

			// VK_EXT_transform_feedback: only resolves when the extension was enabled on the device.
			// Null is the normal outcome elsewhere and is reported through SVulkanContext, not here.
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdBindTransformFeedbackBuffersEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdBeginTransformFeedbackEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdEndTransformFeedbackEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdDrawIndirectByteCountEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdBeginQueryIndexedEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdEndQueryIndexedEXT)

			// VK_KHR_draw_indirect_count: null without the extension.
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdDrawIndirectCountKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdDrawIndexedIndirectCountKHR)

			// VK_EXT_mesh_shader: null without the extension.
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdDrawMeshTasksEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdDrawMeshTasksIndirectEXT)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdDrawMeshTasksIndirectCountEXT)

			// VK_KHR_acceleration_structure and what it needs: null without.
			IRR_VK_OPTIONAL_DEVICE_PROC(GetBufferDeviceAddress)
			IRR_VK_OPTIONAL_DEVICE_PROC(CreateAccelerationStructureKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(DestroyAccelerationStructureKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(GetAccelerationStructureBuildSizesKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(GetAccelerationStructureDeviceAddressKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdBuildAccelerationStructuresKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdCopyAccelerationStructureKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdWriteAccelerationStructuresPropertiesKHR)
			// VK_KHR_ray_tracing_pipeline: the same.
			IRR_VK_OPTIONAL_DEVICE_PROC(CreateRayTracingPipelinesKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(GetRayTracingShaderGroupHandlesKHR)
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdTraceRaysKHR)

			// VK_KHR_fragment_shading_rate: null without the extension.
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdSetFragmentShadingRateKHR)
			// VK_EXT_sample_locations: the same.
			IRR_VK_OPTIONAL_DEVICE_PROC(CmdSetSampleLocationsEXT)

			return ok;
		}

#undef IRR_VK_GLOBAL_PROC
#undef IRR_VK_INSTANCE_PROC
#undef IRR_VK_DEVICE_PROC
#undef IRR_VK_OPTIONAL_DEVICE_PROC

		const c8* vulkanResultName(VkResult result)
		{
			// Only the results this driver can actually observe are spelled out.
			switch (result)
			{
			case VK_SUCCESS: return "VK_SUCCESS";
			case VK_NOT_READY: return "VK_NOT_READY";
			case VK_TIMEOUT: return "VK_TIMEOUT";
			case VK_EVENT_SET: return "VK_EVENT_SET";
			case VK_EVENT_RESET: return "VK_EVENT_RESET";
			case VK_INCOMPLETE: return "VK_INCOMPLETE";
			case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
			case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
			case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
			case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
			case VK_ERROR_MEMORY_MAP_FAILED: return "VK_ERROR_MEMORY_MAP_FAILED";
			case VK_ERROR_LAYER_NOT_PRESENT: return "VK_ERROR_LAYER_NOT_PRESENT";
			case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
			case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
			case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
			case VK_ERROR_TOO_MANY_OBJECTS: return "VK_ERROR_TOO_MANY_OBJECTS";
			case VK_ERROR_FORMAT_NOT_SUPPORTED: return "VK_ERROR_FORMAT_NOT_SUPPORTED";
			case VK_ERROR_FRAGMENTED_POOL: return "VK_ERROR_FRAGMENTED_POOL";
			case VK_ERROR_UNKNOWN: return "VK_ERROR_UNKNOWN";
			case VK_ERROR_OUT_OF_POOL_MEMORY: return "VK_ERROR_OUT_OF_POOL_MEMORY";
			case VK_ERROR_INVALID_EXTERNAL_HANDLE: return "VK_ERROR_INVALID_EXTERNAL_HANDLE";
			case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
			case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
			case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
			case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
			case VK_ERROR_INCOMPATIBLE_DISPLAY_KHR: return "VK_ERROR_INCOMPATIBLE_DISPLAY_KHR";
			case VK_ERROR_VALIDATION_FAILED_EXT: return "VK_ERROR_VALIDATION_FAILED_EXT";
			case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT: return "VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT";
			default:
				break;
			}

			// Extension results the driver never asks for still have to print something stable.
			// The shared buffer is not thread safe, but only an error log ever reaches it.
			static c8 buffer[32];
			sprintf_s(buffer, sizeof(buffer), "VK_ERROR_%d", (s32)result);
			return buffer;
		}

		bool vulkanFailed(const c8* what, VkResult result)
		{
			// Strictly VK_SUCCESS: VK_SUBOPTIMAL_KHR and friends are the call site's to interpret.
			if (result == VK_SUCCESS)
				return false;

			os::Printer::log(what, vulkanResultName(result), ELL_ERROR);
			return true;
		}

		u32 findMemoryTypeIndex(const VkPhysicalDeviceMemoryProperties& memProps,
			u32 typeBits, VkMemoryPropertyFlags required)
		{
			for (u32 i = 0; i < memProps.memoryTypeCount; ++i)
			{
				// typeBits is a mask of permitted indices, taken from the memory requirements.
				if ((typeBits & (1u << i)) == 0)
					continue;

				// First match wins: Vulkan lists memory types cheapest-first for a given heap.

				if ((memProps.memoryTypes[i].propertyFlags & required) == required)
					return i;
			}

			// Every caller treats this as a hard failure, so no separate error out-parameter.
			return 0xFFFFFFFFu;
		}

		namespace
		{
			//! SPIR-V ImageFormat, in order, and the bytes of a texel.
			struct SSpirvImageFormat
			{
				VkFormat Format;
				u32 Bytes;
			};
			const SSpirvImageFormat SpirvImageFormats[] =
			{
				{ VK_FORMAT_UNDEFINED, 0 },
				{ VK_FORMAT_R32G32B32A32_SFLOAT, 16 }, { VK_FORMAT_R16G16B16A16_SFLOAT, 8 },
				{ VK_FORMAT_R32_SFLOAT, 4 }, { VK_FORMAT_R8G8B8A8_UNORM, 4 },
				{ VK_FORMAT_R8G8B8A8_SNORM, 4 }, { VK_FORMAT_R32G32_SFLOAT, 8 },
				{ VK_FORMAT_R16G16_SFLOAT, 4 }, { VK_FORMAT_B10G11R11_UFLOAT_PACK32, 4 },
				{ VK_FORMAT_R16_SFLOAT, 2 }, { VK_FORMAT_R16G16B16A16_UNORM, 8 },
				{ VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4 }, { VK_FORMAT_R16G16_UNORM, 4 },
				{ VK_FORMAT_R8G8_UNORM, 2 }, { VK_FORMAT_R16_UNORM, 2 }, { VK_FORMAT_R8_UNORM, 1 },
				{ VK_FORMAT_R16G16B16A16_SNORM, 8 }, { VK_FORMAT_R16G16_SNORM, 4 },
				{ VK_FORMAT_R8G8_SNORM, 2 }, { VK_FORMAT_R16_SNORM, 2 }, { VK_FORMAT_R8_SNORM, 1 },
				{ VK_FORMAT_R32G32B32A32_SINT, 16 }, { VK_FORMAT_R16G16B16A16_SINT, 8 },
				{ VK_FORMAT_R8G8B8A8_SINT, 4 }, { VK_FORMAT_R32_SINT, 4 }, { VK_FORMAT_R32G32_SINT, 8 },
				{ VK_FORMAT_R16G16_SINT, 4 }, { VK_FORMAT_R8G8_SINT, 2 }, { VK_FORMAT_R16_SINT, 2 },
				{ VK_FORMAT_R8_SINT, 1 },
				{ VK_FORMAT_R32G32B32A32_UINT, 16 }, { VK_FORMAT_R16G16B16A16_UINT, 8 },
				{ VK_FORMAT_R8G8B8A8_UINT, 4 }, { VK_FORMAT_R32_UINT, 4 },
				{ VK_FORMAT_A2B10G10R10_UINT_PACK32, 4 }, { VK_FORMAT_R32G32_UINT, 8 },
				{ VK_FORMAT_R16G16_UINT, 4 }, { VK_FORMAT_R8G8_UINT, 2 }, { VK_FORMAT_R16_UINT, 2 },
				{ VK_FORMAT_R8_UINT, 1 }, { VK_FORMAT_R64_UINT, 8 }, { VK_FORMAT_R64_SINT, 8 },
			};
			const u32 SpirvImageFormatCount = sizeof(SpirvImageFormats) / sizeof(SpirvImageFormats[0]);
		}

		VkDescriptorType SVulkanSpirvImage::getDescriptorType() const
		{
			if (isTexelBuffer())
				return (Sampled == SampledStorage) ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER :
					VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
			return (Sampled == SampledStorage) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
		}

		VkImageViewType SVulkanSpirvImage::getViewType() const
		{
			if (Multisampled)
				return VulkanMultisampledView;
			switch (Dim)
			{
			case 0: return Arrayed ? VK_IMAGE_VIEW_TYPE_1D_ARRAY : VK_IMAGE_VIEW_TYPE_1D;
			case 2: return VK_IMAGE_VIEW_TYPE_3D;
			case 3: return Arrayed ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE;
			default: return Arrayed ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
			}
		}

		VkFormat SVulkanSpirvImage::getFormat(VkFormat fallback) const
		{
			return (Format != FormatUnknown && Format < SpirvImageFormatCount) ?
				SpirvImageFormats[Format].Format : fallback;
		}

		bool hasFormatlessTexelBuffer(const std::vector<u32>& spirv)
		{
			const u32 opTypeImage = 25;
			for (size_t offset = 5; offset < spirv.size();)
			{
				const u32 wordCount = spirv[offset] >> 16;
				if (wordCount == 0 || offset + wordCount > spirv.size())
					return false;
				if ((spirv[offset] & 0xFFFFu) == opTypeImage && wordCount >= 9)
				{
					SVulkanSpirvImage image;
					image.read(&spirv[offset]);
					if (image.isTexelBuffer() && image.Format == SVulkanSpirvImage::FormatUnknown)
						return true;
				}
				offset += wordCount;
			}
			return false;
		}

		std::vector<u32> relaxTexelBufferFormats(const std::vector<u32>& spirv, bool storage, std::set<u32>& outTypes)
		{
			enum { HeaderWords = 5, OpName = 5, OpCapability = 17, OpTypeVoid = 19, OpTypeImage = 25, OpTypeSampledImage = 27,
				OpTypeArray = 28, OpTypeRuntimeArray = 29, OpTypePointer = 32, OpTypeFunction = 33,
				OpImageTexelPointer = 60, OpDecorate = 71, CapabilityReadWithoutFormat = 55, CapabilityWriteWithoutFormat = 56 };
			outTypes.clear();

			bool atomics = false, canRead = false, canWrite = false, relaxedStorage = false;
			for (size_t offset = HeaderWords; offset < spirv.size(); offset += spirv[offset] >> 16)
			{
				const u32 op = spirv[offset] & 0xFFFFu, wordCount = spirv[offset] >> 16;
				if (wordCount == 0 || offset + wordCount > spirv.size())
					return spirv; // the reflection reports it
				atomics = atomics || op == OpImageTexelPointer;
				canRead = canRead || (op == OpCapability && spirv[offset + 1] == CapabilityReadWithoutFormat);
				canWrite = canWrite || (op == OpCapability && spirv[offset + 1] == CapabilityWriteWithoutFormat);
			}

			// Two types that differed by their format only are one now, a module must not declare it twice.
			std::map<std::vector<u32>, u32> declared;
			std::map<u32, u32> replaced;
			for (size_t offset = HeaderWords; offset < spirv.size(); offset += spirv[offset] >> 16)
			{
				const u32* const words = &spirv[offset];
				const u32 wordCount = words[0] >> 16;
				if ((words[0] & 0xFFFFu) != OpTypeImage || wordCount < 9)
					continue;
				SVulkanSpirvImage image;
				image.read(words);
				if (!image.isTexelBuffer())
					continue;
				const bool writable = image.Sampled == SVulkanSpirvImage::SampledStorage;
				const VkFormat format = image.getFormat(VK_FORMAT_UNDEFINED);
				const bool maybeAtomic = atomics && (format == VK_FORMAT_R32_SINT || format == VK_FORMAT_R32_UINT ||
					format == VK_FORMAT_R64_SINT || format == VK_FORMAT_R64_UINT);
				if (format != VK_FORMAT_UNDEFINED && writable && (!storage || maybeAtomic))
					continue;
				outTypes.insert(words[1]);
				relaxedStorage = relaxedStorage || (writable && format != VK_FORMAT_UNDEFINED);
				std::vector<u32> key(words + 2, words + wordCount);
				key[8 - 2] = SVulkanSpirvImage::FormatUnknown;
				const auto known = declared.insert(std::make_pair(key, words[1]));
				if (!known.second)
					replaced[words[1]] = known.first->second;
			}
			if (outTypes.empty())
				return spirv;

			std::vector<u32> out(spirv.begin(), spirv.begin() + HeaderWords);
			out.reserve(spirv.size() + 4);
			const u32 capability = (2u << 16) | OpCapability;
			if (relaxedStorage && !canRead)
			{
				out.push_back(capability);
				out.push_back(CapabilityReadWithoutFormat);
			}
			if (relaxedStorage && !canWrite)
			{
				out.push_back(capability);
				out.push_back(CapabilityWriteWithoutFormat);
			}
			bool types = false; // word 1 is an id from the first type on, a result type if it names one
			for (size_t offset = HeaderWords; offset < spirv.size(); offset += spirv[offset] >> 16)
			{
				const u32* const words = &spirv[offset];
				const u32 op = words[0] & 0xFFFFu, wordCount = words[0] >> 16;
				types = types || (op >= OpTypeVoid && op <= OpTypeFunction);
				if ((op == OpName || op == OpDecorate || op == OpTypeImage) && replaced.count(words[1]))
					continue;
				const size_t start = out.size();
				out.insert(out.end(), words, words + wordCount);
				if (op == OpTypeImage && outTypes.count(words[1]))
					out[start + 8] = SVulkanSpirvImage::FormatUnknown;
				if (!types || replaced.empty())
					continue;
				u32 first = 1, last = 1;
				if (op == OpTypePointer)
					first = last = 3;
				else if (op == OpTypeSampledImage || op == OpTypeArray || op == OpTypeRuntimeArray)
					first = last = 2;
				else if (op == OpTypeFunction)
					last = wordCount - 1;
				for (u32 w = first; w <= last && w < wordCount; ++w)
				{
					const auto other = replaced.find(out[start + w]);
					if (other != replaced.end())
						out[start + w] = other->second;
				}
			}
			return out;
		}

		VkBufferView createVulkanTexelView(const SVulkanContext& context, VkBuffer buffer,
			VkDeviceSize bufferSize, VkFormat format, bool storage)
		{
			u32 bytes = 0;
			for (u32 i = 0; i < SpirvImageFormatCount; ++i)
				if (SpirvImageFormats[i].Format == format)
					bytes = SpirvImageFormats[i].Bytes;

			VkFormatProperties properties = {};
			if (bytes)
				vk::GetPhysicalDeviceFormatProperties(context.PhysicalDevice, format, &properties);
			if (!(properties.bufferFeatures & (storage ? VK_FORMAT_FEATURE_STORAGE_TEXEL_BUFFER_BIT :
				VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT)))
			{
				os::Printer::log("Vulkan: the device cannot use this VkFormat for a texel buffer",
					core::stringc((u32)format).c_str(), ELL_ERROR);
				return VK_NULL_HANDLE;
			}

			VkDeviceSize texels = bufferSize / bytes;
			if (texels > context.DeviceProperties.limits.maxTexelBufferElements)
				texels = context.DeviceProperties.limits.maxTexelBufferElements;
			if (buffer == VK_NULL_HANDLE || texels == 0)
				return VK_NULL_HANDLE;

			VkBufferViewCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO;
			info.buffer = buffer;
			info.format = format;
			info.range = texels * bytes;
			VkBufferView view = VK_NULL_HANDLE;
			if (vulkanFailed("vkCreateBufferView", vk::CreateBufferView(context.Device, &info, nullptr, &view)))
				return VK_NULL_HANDLE;
			return view;
		}

		bool createVulkanBuffer(const SVulkanContext& context, VkDeviceSize size,
			VkBufferUsageFlags usage, VkMemoryPropertyFlags memoryFlags,
			VkBuffer& outBuffer, VkDeviceMemory& outMemory)
		{
			VkBufferCreateInfo bufferInfo = {};
			bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
			bufferInfo.size = size;
			bufferInfo.usage = usage;
			bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			context.shareBetweenQueues(bufferInfo);

			// Built into locals so the caller's handles stay untouched if any step fails. No
			// allocation callbacks anywhere in the driver, the host allocator is fine.
			VkBuffer buffer = VK_NULL_HANDLE;
			if (vulkanFailed("Could not create Vulkan buffer", vk::CreateBuffer(context.Device, &bufferInfo, 0, &buffer)))
				return false;

			VkMemoryRequirements requirements = {};
			vk::GetBufferMemoryRequirements(context.Device, buffer, &requirements);

			const u32 typeIndex = findMemoryTypeIndex(context.MemoryProperties, requirements.memoryTypeBits, memoryFlags);
			if (typeIndex == 0xFFFFFFFFu)
			{
				os::Printer::log("No Vulkan memory type matches the requested buffer properties", ELL_ERROR);
				vk::DestroyBuffer(context.Device, buffer, 0);
				return false;
			}

			VkMemoryAllocateInfo allocInfo = {};
			allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			// requirements.size, not size: alignment padding can push the real cost higher.
			allocInfo.allocationSize = requirements.size;
			allocInfo.memoryTypeIndex = typeIndex;
			VkMemoryAllocateFlagsInfo addressable = {};
			addressable.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
			addressable.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
			if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT)
				allocInfo.pNext = &addressable;

			VkDeviceMemory memory = VK_NULL_HANDLE;
			if (vulkanFailed("Could not allocate Vulkan buffer memory", vk::AllocateMemory(context.Device, &allocInfo, 0, &memory)))
			{
				vk::DestroyBuffer(context.Device, buffer, 0);
				return false;
			}

			if (vulkanFailed("Could not bind Vulkan buffer memory", vk::BindBufferMemory(context.Device, buffer, memory, 0)))
			{
				vk::FreeMemory(context.Device, memory, 0);
				vk::DestroyBuffer(context.Device, buffer, 0);
				return false;
			}

			outBuffer = buffer;
			outMemory = memory;
			return true;
		}

		bool createVulkanStaging(const SVulkanContext& context, VkDeviceSize size,
			SVulkanStaging& outStaging, void*& outMapped)
		{
			SVulkanStaging staging;
			staging.Size = size;
			if (!createVulkanBuffer(context, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				staging.Buffer, staging.Memory))
				return false;

			outMapped = 0;
			if (vulkanFailed("Could not map a Vulkan staging buffer",
				vk::MapMemory(context.Device, staging.Memory, 0, VK_WHOLE_SIZE, 0, &outMapped)))
			{
				outMapped = 0;
				vk::DestroyBuffer(context.Device, staging.Buffer, 0);
				vk::FreeMemory(context.Device, staging.Memory, 0);
				return false;
			}
			outStaging = staging;
			return true;
		}

		void destroyVulkanRetired(VkDevice device, const SVulkanRetired& retired)
		{
			if (!device)
				return;
			if (retired.Sampler != VK_NULL_HANDLE)
				vk::DestroySampler(device, retired.Sampler, 0);
			if (retired.View != VK_NULL_HANDLE)
				vk::DestroyImageView(device, retired.View, 0);
			if (retired.TexelView != VK_NULL_HANDLE)
				vk::DestroyBufferView(device, retired.TexelView, 0);
			if (retired.Image != VK_NULL_HANDLE)
				vk::DestroyImage(device, retired.Image, 0);
			if (retired.Structure != VK_NULL_HANDLE)
				vk::DestroyAccelerationStructureKHR(device, retired.Structure, 0);
			if (retired.Buffer != VK_NULL_HANDLE)
				vk::DestroyBuffer(device, retired.Buffer, 0);
			if (retired.Memory != VK_NULL_HANDLE)
				vk::FreeMemory(device, retired.Memory, 0);
			if (retired.Semaphore != VK_NULL_HANDLE)
				vk::DestroySemaphore(device, retired.Semaphore, 0);
			if (retired.DescriptorPool != VK_NULL_HANDLE)
				vk::DestroyDescriptorPool(device, retired.DescriptorPool, 0);
		}

		namespace
		{
			//! Every stage that can sample an image. Not a list: the bits of geometry, tessellation and ray tracing
			//! are only legal with their features enabled.
			const VkPipelineStageFlags ShaderReadStages = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
		}

		SVulkanSampleLocations::SVulkanSampleLocations(const SSamplePositions& positions, VkSampleCountFlagBits samples)
		{
			// VkPhysicalDeviceLimits::standardSampleLocations, in the units of SSamplePositions.
			static const s8 two[][2] = { { 4, 4 }, { -4, -4 } };
			static const s8 four[][2] = { { -2, -6 }, { 6, -2 }, { -6, 2 }, { 2, 6 } };
			static const s8 eight[][2] = { { 1, -3 }, { -1, 3 }, { 5, 1 }, { -3, -5 }, { -5, 5 }, { -7, -1 }, { 3, 7 }, { 7, -7 } };
			static const s8 sixteen[][2] = { { 1, 1 }, { -1, -3 }, { -3, 2 }, { 4, -1 }, { -5, -2 }, { 2, 5 }, { 5, 3 }, { 3, -5 },
				{ -2, 6 }, { 0, -7 }, { -4, -6 }, { -6, 4 }, { -8, 0 }, { 7, -4 }, { 6, 7 }, { -7, -8 } };
			const u32 count = core::min_((u32)samples, 16u);
			const s8 (*const at)[2] = positions.Count == count ? positions.At :
				count == 2 ? two : count == 4 ? four : count == 8 ? eight : sixteen;
			for (u32 i = 0; i < count; ++i)
			{
				At[i].x = at[i][0] / 16.f + .5f;
				At[i].y = at[i][1] / 16.f + .5f;
			}
			Info.sType = VK_STRUCTURE_TYPE_SAMPLE_LOCATIONS_INFO_EXT;
			Info.sampleLocationsPerPixel = samples;
			Info.sampleLocationGridSize = { 1, 1 };
			Info.sampleLocationsCount = count;
			Info.pSampleLocations = At;
		}

		void transitionImageLayout(VkCommandBuffer commandBuffer, VkImage image,
			VkImageLayout oldLayout, VkImageLayout newLayout,
			VkImageAspectFlags aspect, u32 mipLevels, u32 layerCount, u32 firstMip, u32 firstLayer, const void* next)
		{
			// A same-layout barrier is legal but still costs a stall, and callers hit this often.
			if (oldLayout == newLayout)
				return;

			VkImageMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.pNext = next;
			barrier.oldLayout = oldLayout;
			barrier.newLayout = newLayout;
			barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			barrier.image = image;
			// The caller's, because depth/stencil needs both bits.
			barrier.subresourceRange.aspectMask = aspect;
			barrier.subresourceRange.baseMipLevel = firstMip;
			barrier.subresourceRange.levelCount = mipLevels;
			barrier.subresourceRange.baseArrayLayer = firstLayer;
			barrier.subresourceRange.layerCount = layerCount;

			// Seeded with the widest stages, so only the default access-mask case below is left
			// to fall through untouched.
			VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
			VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

			// UNDEFINED discards the old contents, which is exactly what a fresh upload wants.
			if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
			{
				barrier.srcAccessMask = 0;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
				dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
			{
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
				dstStage = ShaderReadStages;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
			{
				barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				srcStage = ShaderReadStages;
				dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
			{
				barrier.srcAccessMask = 0;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
				dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			}
			// The transfer-to-transfer pairs are what mip generation walks the chain with.
			else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
			{
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
				dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
			{
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
				dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
			{
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
				barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
				dstStage = ShaderReadStages;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			{
				barrier.srcAccessMask = 0;
				barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				// Not TOP_OF_PIPE: an acquired swapchain image is only ours once its semaphore was
				// waited on, and the submission waits for it at this stage.
				srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
			{
				// No dst access mask: the present engine is synchronised by the semaphore instead.
				barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				barrier.dstAccessMask = 0;
				srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				dstStage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR && newLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
			{
				// Re-acquired swapchain image: nothing of ours wrote it, so no source access.
				barrier.srcAccessMask = 0;
				barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				dstStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			}
			// A render target being sampled back, the usual second pass of a post effect.
			else if (oldLayout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
			{
				barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
				srcStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
				dstStage = ShaderReadStages;
			}
			else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
			{
				barrier.srcAccessMask = 0;
				barrier.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
				srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
				// Both test stages: the layout covers depth reads and writes alike.
				dstStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			}
			else
			{
				// Correct for any pair, just needlessly wide; the listed pairs are the hot ones.
				barrier.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
			}

			// One image barrier; the memory and buffer barrier slots stay empty.
			vk::CmdPipelineBarrier(commandBuffer, srcStage, dstStage, 0, 0, 0, 0, 0, 1, &barrier);
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
