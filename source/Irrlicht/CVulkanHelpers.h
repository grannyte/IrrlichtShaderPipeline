// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Dynamic Vulkan entry point loading, shared by every CVulkan* file.
//
// The vendored Khronos headers (source/Irrlicht/vulkan) are declared with VK_NO_PROTOTYPES, so
// nothing links against vulkan-1.lib: the loader is opened at runtime with LoadLibrary and every
// entry point resolved through vkGetInstanceProcAddr/vkGetDeviceProcAddr into the vk::* table
// below. That keeps the engine buildable and shippable on a machine with no Vulkan SDK installed,
// and lets createDeviceEx() fall back to another driver when the loader is simply absent.
//
// Load order, all done by CVulkanDriver::initDriver():
//   loadVulkanLibrary()          -> vkCreateInstance and the other global entry points
//   loadInstanceFunctions(inst)  -> physical device, surface and swapchain-creation entry points
//   loadDeviceFunctions(device)  -> everything recorded per frame (the hot path)

#ifndef __C_VULKAN_HELPERS_H_INCLUDED__
#define __C_VULKAN_HELPERS_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include <atomic>
#include <set>
#include <vector>
#include "irrTypes.h"

#define VK_NO_PROTOTYPES
#ifdef _IRR_WINDOWS_API_
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include <vulkan/vulkan.h>
#include "CLiveDeviceObjects.h"
#include "SSamplePositions.h"

namespace irr
{
	namespace video
	{
		//! Every Vulkan entry point the driver uses, resolved by the load*() functions below.
		//! Declared as plain globals in one namespace rather than passed around: the D3D12 driver
		//! reaches its API through a device object it already owns, whereas Vulkan's are free
		//! functions, and threading a dispatch table through every call site buys nothing here.
		namespace vk
		{
			// --- Global (no instance yet) ---
			extern PFN_vkGetInstanceProcAddr GetInstanceProcAddr;
			extern PFN_vkCreateInstance CreateInstance;
			extern PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
			extern PFN_vkEnumerateInstanceLayerProperties EnumerateInstanceLayerProperties;

			// --- Instance ---
			extern PFN_vkDestroyInstance DestroyInstance;
			extern PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices;
			extern PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties;
			extern PFN_vkGetPhysicalDeviceFeatures GetPhysicalDeviceFeatures;
			extern PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
			extern PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties;
			extern PFN_vkGetPhysicalDeviceFormatProperties GetPhysicalDeviceFormatProperties;
			extern PFN_vkGetPhysicalDeviceImageFormatProperties GetPhysicalDeviceImageFormatProperties;
			extern PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
			//! Core in 1.1 (KHR alias otherwise); may stay null on a 1.0 loader, callers check.
			extern PFN_vkGetPhysicalDeviceFeatures2 GetPhysicalDeviceFeatures2;
			extern PFN_vkGetPhysicalDeviceProperties2 GetPhysicalDeviceProperties2;
			extern PFN_vkGetPhysicalDeviceMemoryProperties2 GetPhysicalDeviceMemoryProperties2;
			extern PFN_vkGetPhysicalDeviceImageFormatProperties2 GetPhysicalDeviceImageFormatProperties2;
			extern PFN_vkGetPhysicalDeviceFragmentShadingRatesKHR GetPhysicalDeviceFragmentShadingRatesKHR;	// null without the extension
			extern PFN_vkGetPhysicalDeviceSparseImageFormatProperties GetPhysicalDeviceSparseImageFormatProperties;
			extern PFN_vkCreateDevice CreateDevice;
			extern PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
			extern PFN_vkDestroySurfaceKHR DestroySurfaceKHR;
			extern PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR;
			extern PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR;
			extern PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR;
			extern PFN_vkGetPhysicalDeviceSurfacePresentModesKHR GetPhysicalDeviceSurfacePresentModesKHR;
#ifdef VK_USE_PLATFORM_WIN32_KHR
			extern PFN_vkCreateWin32SurfaceKHR CreateWin32SurfaceKHR;
#endif

			// --- Instance: VK_EXT_debug_utils. Optional, and the only two entries in this table
			// allowed to stay null after a successful load: the extension is only asked for in a
			// debug build, and only when the loader actually offers it.
			extern PFN_vkCreateDebugUtilsMessengerEXT CreateDebugUtilsMessengerEXT;
			extern PFN_vkDestroyDebugUtilsMessengerEXT DestroyDebugUtilsMessengerEXT;
			extern PFN_vkCmdBeginDebugUtilsLabelEXT CmdBeginDebugUtilsLabelEXT; //!< null without the extension
			extern PFN_vkCmdEndDebugUtilsLabelEXT CmdEndDebugUtilsLabelEXT;

			// --- Device: lifetime ---
			extern PFN_vkDestroyDevice DestroyDevice;
			extern PFN_vkGetDeviceQueue GetDeviceQueue;
			extern PFN_vkDeviceWaitIdle DeviceWaitIdle;
			extern PFN_vkQueueWaitIdle QueueWaitIdle;
			extern PFN_vkQueueSubmit QueueSubmit;
			extern PFN_vkQueuePresentKHR QueuePresentKHR;

			// --- Device: swapchain ---
			extern PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
			extern PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
			extern PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
			extern PFN_vkAcquireNextImageKHR AcquireNextImageKHR;

			// --- Device: command recording ---
			extern PFN_vkCreateCommandPool CreateCommandPool;
			extern PFN_vkDestroyCommandPool DestroyCommandPool;
			extern PFN_vkResetCommandPool ResetCommandPool;
			extern PFN_vkAllocateCommandBuffers AllocateCommandBuffers;
			extern PFN_vkFreeCommandBuffers FreeCommandBuffers;
			extern PFN_vkBeginCommandBuffer BeginCommandBuffer;
			extern PFN_vkEndCommandBuffer EndCommandBuffer;
			extern PFN_vkResetCommandBuffer ResetCommandBuffer;

			// --- Device: synchronisation ---
			extern PFN_vkCreateFence CreateFence;
			extern PFN_vkDestroyFence DestroyFence;
			extern PFN_vkWaitForFences WaitForFences;
			extern PFN_vkResetFences ResetFences;
			extern PFN_vkGetFenceStatus GetFenceStatus;
			extern PFN_vkCreateSemaphore CreateSemaphore;
			extern PFN_vkDestroySemaphore DestroySemaphore;
			extern PFN_vkGetSemaphoreCounterValue GetSemaphoreCounterValue; //!< null without timeline semaphores
			extern PFN_vkWaitSemaphores WaitSemaphores;

			// --- Device: memory and resources ---
			extern PFN_vkAllocateMemory AllocateMemory;
			extern PFN_vkFreeMemory FreeMemory;
			extern PFN_vkMapMemory MapMemory;
			extern PFN_vkUnmapMemory UnmapMemory;
			extern PFN_vkFlushMappedMemoryRanges FlushMappedMemoryRanges;
			extern PFN_vkCreateBuffer CreateBuffer;
			extern PFN_vkDestroyBuffer DestroyBuffer;
			extern PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
			extern PFN_vkBindBufferMemory BindBufferMemory;
			extern PFN_vkCreateImage CreateImage;
			extern PFN_vkDestroyImage DestroyImage;
			extern PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
			extern PFN_vkBindImageMemory BindImageMemory;
			extern PFN_vkCreateImageView CreateImageView;
			extern PFN_vkDestroyImageView DestroyImageView;
			extern PFN_vkCreateBufferView CreateBufferView;
			extern PFN_vkDestroyBufferView DestroyBufferView;
			extern PFN_vkCreateSampler CreateSampler;
			extern PFN_vkDestroySampler DestroySampler;

			// --- Device: descriptors ---
			extern PFN_vkCreateDescriptorSetLayout CreateDescriptorSetLayout;
			extern PFN_vkDestroyDescriptorSetLayout DestroyDescriptorSetLayout;
			extern PFN_vkCreateDescriptorPool CreateDescriptorPool;
			extern PFN_vkDestroyDescriptorPool DestroyDescriptorPool;
			extern PFN_vkResetDescriptorPool ResetDescriptorPool;
			extern PFN_vkAllocateDescriptorSets AllocateDescriptorSets;
			extern PFN_vkUpdateDescriptorSets UpdateDescriptorSets;

			// --- Device: pipelines ---
			extern PFN_vkCreateShaderModule CreateShaderModule;
			extern PFN_vkDestroyShaderModule DestroyShaderModule;
			extern PFN_vkCreatePipelineLayout CreatePipelineLayout;
			extern PFN_vkDestroyPipelineLayout DestroyPipelineLayout;
			extern PFN_vkCreateGraphicsPipelines CreateGraphicsPipelines;
			extern PFN_vkCreateComputePipelines CreateComputePipelines;
			extern PFN_vkDestroyPipeline DestroyPipeline;
			extern PFN_vkCreatePipelineCache CreatePipelineCache;
			extern PFN_vkDestroyPipelineCache DestroyPipelineCache;
			extern PFN_vkGetPipelineCacheData GetPipelineCacheData;

			// --- Device: render passes (fallback when dynamic rendering is unavailable) ---
			extern PFN_vkCreateRenderPass CreateRenderPass;
			extern PFN_vkDestroyRenderPass DestroyRenderPass;
			extern PFN_vkCreateFramebuffer CreateFramebuffer;
			extern PFN_vkDestroyFramebuffer DestroyFramebuffer;

			// --- Device: commands recorded per draw ---
			extern PFN_vkCmdBeginRenderPass CmdBeginRenderPass;
			extern PFN_vkCmdEndRenderPass CmdEndRenderPass;
			extern PFN_vkCmdBindPipeline CmdBindPipeline;
			extern PFN_vkCmdBindDescriptorSets CmdBindDescriptorSets;
			extern PFN_vkCmdBindVertexBuffers CmdBindVertexBuffers;
			extern PFN_vkCmdBindIndexBuffer CmdBindIndexBuffer;
			extern PFN_vkCmdDraw CmdDraw;
			extern PFN_vkCmdDrawIndexed CmdDrawIndexed;
			extern PFN_vkCmdDrawIndirect CmdDrawIndirect;
			extern PFN_vkCmdDrawIndexedIndirect CmdDrawIndexedIndirect;
			extern PFN_vkCmdDrawIndirectCountKHR CmdDrawIndirectCountKHR;	// null without VK_KHR_draw_indirect_count
			extern PFN_vkCmdDrawIndexedIndirectCountKHR CmdDrawIndexedIndirectCountKHR;
			extern PFN_vkGetBufferDeviceAddress GetBufferDeviceAddress;	// core in 1.2, null before
			extern PFN_vkCreateAccelerationStructureKHR CreateAccelerationStructureKHR;	// null without VK_KHR_acceleration_structure
			extern PFN_vkDestroyAccelerationStructureKHR DestroyAccelerationStructureKHR;
			extern PFN_vkGetAccelerationStructureBuildSizesKHR GetAccelerationStructureBuildSizesKHR;
			extern PFN_vkGetAccelerationStructureDeviceAddressKHR GetAccelerationStructureDeviceAddressKHR;
			extern PFN_vkCmdBuildAccelerationStructuresKHR CmdBuildAccelerationStructuresKHR;
			extern PFN_vkCmdCopyAccelerationStructureKHR CmdCopyAccelerationStructureKHR;
			extern PFN_vkCmdWriteAccelerationStructuresPropertiesKHR CmdWriteAccelerationStructuresPropertiesKHR;
			extern PFN_vkCreateRayTracingPipelinesKHR CreateRayTracingPipelinesKHR;	// null without VK_KHR_ray_tracing_pipeline
			extern PFN_vkGetRayTracingShaderGroupHandlesKHR GetRayTracingShaderGroupHandlesKHR;
			extern PFN_vkCmdTraceRaysKHR CmdTraceRaysKHR;
			extern PFN_vkCmdDrawMeshTasksEXT CmdDrawMeshTasksEXT;	// null without VK_EXT_mesh_shader
			extern PFN_vkCmdDrawMeshTasksIndirectEXT CmdDrawMeshTasksIndirectEXT;
			extern PFN_vkCmdDrawMeshTasksIndirectCountEXT CmdDrawMeshTasksIndirectCountEXT;	// needs VK_KHR_draw_indirect_count too
			extern PFN_vkCmdDispatch CmdDispatch;
			extern PFN_vkCmdDispatchIndirect CmdDispatchIndirect;
			extern PFN_vkCmdSetViewport CmdSetViewport;
			extern PFN_vkCmdSetScissor CmdSetScissor;
			extern PFN_vkCmdSetStencilReference CmdSetStencilReference;
			extern PFN_vkCmdSetBlendConstants CmdSetBlendConstants;
			extern PFN_vkCmdSetDepthBounds CmdSetDepthBounds;
			extern PFN_vkCmdSetFragmentShadingRateKHR CmdSetFragmentShadingRateKHR;	// null without VK_KHR_fragment_shading_rate
			extern PFN_vkCmdSetSampleLocationsEXT CmdSetSampleLocationsEXT;	// null without VK_EXT_sample_locations
			extern PFN_vkCmdPushConstants CmdPushConstants;
			extern PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
			extern PFN_vkCmdCopyBuffer CmdCopyBuffer;
			extern PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
			extern PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer;
			extern PFN_vkCmdCopyImage CmdCopyImage;
			extern PFN_vkCmdBlitImage CmdBlitImage;
			extern PFN_vkCmdClearColorImage CmdClearColorImage;
			extern PFN_vkCmdClearDepthStencilImage CmdClearDepthStencilImage;
			extern PFN_vkCmdClearAttachments CmdClearAttachments;

			// --- Device: queries. Unlike D3D12 a query must be reset before every use, and the
			// reset cannot be recorded inside a rendering instance -- see CVulkanOcclusionQuery.h.
			extern PFN_vkCreateQueryPool CreateQueryPool;
			extern PFN_vkDestroyQueryPool DestroyQueryPool;
			extern PFN_vkCmdResetQueryPool CmdResetQueryPool;
			extern PFN_vkCmdBeginQuery CmdBeginQuery;
			extern PFN_vkCmdEndQuery CmdEndQuery;
			extern PFN_vkGetQueryPoolResults GetQueryPoolResults;
			extern PFN_vkCmdWriteTimestamp CmdWriteTimestamp;
			extern PFN_vkCmdCopyQueryPoolResults CmdCopyQueryPoolResults;

			// --- Device: sparse (tiled) resources. Core 1.0 entry points, used only when the
			// sparse features are enabled (SVulkanContext::HasSparseResidency).
			extern PFN_vkQueueBindSparse QueueBindSparse;
			extern PFN_vkGetImageSparseMemoryRequirements GetImageSparseMemoryRequirements;

			// --- Device: VK_EXT_conditional_rendering (predication). Optional, null without it.
			extern PFN_vkCmdBeginConditionalRenderingEXT CmdBeginConditionalRenderingEXT;
			extern PFN_vkCmdEndConditionalRenderingEXT CmdEndConditionalRenderingEXT;

			// --- Device: VK_EXT_hdr_metadata. Optional, null without it.
			extern PFN_vkSetHdrMetadataEXT SetHdrMetadataEXT;

#ifdef VK_USE_PLATFORM_WIN32_KHR
			// --- Device: VK_KHR_external_memory_win32 and VK_KHR_external_semaphore_win32. Optional, null without them.
			extern PFN_vkGetMemoryWin32HandleKHR GetMemoryWin32HandleKHR;
			extern PFN_vkGetMemoryWin32HandlePropertiesKHR GetMemoryWin32HandlePropertiesKHR;
			extern PFN_vkGetSemaphoreWin32HandleKHR GetSemaphoreWin32HandleKHR;
			extern PFN_vkImportSemaphoreWin32HandleKHR ImportSemaphoreWin32HandleKHR;
#endif

			// --- Device: dynamic rendering (core in 1.3, else VK_KHR_dynamic_rendering) ---
			extern PFN_vkCmdBeginRendering CmdBeginRendering;
			extern PFN_vkCmdEndRendering CmdEndRendering;

			extern PFN_vkCmdFillBuffer CmdFillBuffer;

			// --- Device: VK_EXT_transform_feedback. Optional: null when the device lacks the
			// extension, in which case SVulkanContext::HasTransformFeedback stays false.
			extern PFN_vkCmdBindTransformFeedbackBuffersEXT CmdBindTransformFeedbackBuffersEXT;
			extern PFN_vkCmdBeginTransformFeedbackEXT CmdBeginTransformFeedbackEXT;
			extern PFN_vkCmdEndTransformFeedbackEXT CmdEndTransformFeedbackEXT;
			extern PFN_vkCmdDrawIndirectByteCountEXT CmdDrawIndirectByteCountEXT;
			extern PFN_vkCmdBeginQueryIndexedEXT CmdBeginQueryIndexedEXT;
			extern PFN_vkCmdEndQueryIndexedEXT CmdEndQueryIndexedEXT;
		}

		//! Opens the Vulkan loader and resolves the global entry points. Returns false (logged) if
		//! vulkan-1.dll is absent or too old, which is the signal for createDeviceEx() to fall back
		//! to another driver rather than fail outright. Counted: one unload per call, failed or not.
		bool loadVulkanLibrary();

		//! The last one releases the loader handle and clears the table. Safe without a prior load.
		void unloadVulkanLibrary();

		//! Resolves the instance-level entry points. Call once, right after vkCreateInstance.
		bool loadInstanceFunctions(VkInstance instance);

		//! Resolves the device-level entry points, including the dynamic-rendering aliases. Call
		//! once, right after vkCreateDevice. `hasDynamicRendering` reports whether CmdBeginRendering/
		//! CmdEndRendering actually resolved, so the caller can pick the render-pass fallback.
		bool loadDeviceFunctions(VkInstance instance, VkDevice device, bool& hasDynamicRendering);

		//! Human-readable VkResult, for logging.
		const c8* vulkanResultName(VkResult result);

		//! Logs `what` with the decoded result when `result` is not VK_SUCCESS, and returns true in
		//! that case, so call sites read as `if (vulkanFailed(...)) return false;`.
		bool vulkanFailed(const c8* what, VkResult result);

		//! Index of a memory type satisfying `typeBits` and every flag in `required`, or UINT32_MAX
		//! if the physical device exposes none. `memProps` comes from
		//! GetPhysicalDeviceMemoryProperties.
		u32 findMemoryTypeIndex(const VkPhysicalDeviceMemoryProperties& memProps,
			u32 typeBits, VkMemoryPropertyFlags required);

		class CShaderCache;
		class CVulkanPipelineStore;

		//! What HLSL user shaders are compiled for, see SIrrlichtCreationParameters::PreferShaderModel6.
		//! The default is what every Vulkan device takes.
		struct SVulkanHlslTarget
		{
			u32 Environment = 10;	//!< Vulkan version, 11 = 1.1
			u32 Model = 0;		//!< minor version of the shader model 6 profile
			bool Waves = false;	//!< wave intrinsics
			bool Native16Bit = false;	//!< float16_t and friends
			bool StageIO16 = false;	//!< and between two stages
			bool RayQuery = false;	//!< SVulkanContext::HasRayQuery
		};

		//! The device-level state every CVulkan* class needs. Passed by const reference instead of
		//! a CVulkanDriver back-pointer so textures, buffers and the pipeline cache do not have to
		//! see the driver's full definition -- the same reason CD3D12Texture only keeps what it
		//! actually uses. Owned by CVulkanDriver, valid for as long as the driver is.
		struct SVulkanContext
		{
			VkDevice Device = VK_NULL_HANDLE;
			VkPhysicalDevice PhysicalDevice = VK_NULL_HANDLE;
			VkPhysicalDeviceMemoryProperties MemoryProperties = {};
			VkPhysicalDeviceProperties DeviceProperties = {};
			VkQueue GraphicsQueue = VK_NULL_HANDLE;
			u32 GraphicsQueueFamily = 0;
			enum { NoQueueFamily = 0xffffffff };
			u32 ComputeQueueFamily = NoQueueFamily;	//!< One without graphics.
			u32 CopyQueueFamily = NoQueueFamily;	//!< One without graphics and compute.
			//! Those of them there are, the graphics queue's first.
			u32 QueueFamilies[3] = {};
			u32 QueueFamilyCount = 1;
			//! For what several queues may use: a buffer, or an image nothing is rendered to.
			template <class T> void shareBetweenQueues(T& createInfo) const
			{
				if (QueueFamilyCount < 2)
					return;
				createInfo.sharingMode = VK_SHARING_MODE_CONCURRENT;
				createInfo.queueFamilyIndexCount = QueueFamilyCount;
				createInfo.pQueueFamilyIndices = QueueFamilies;
			}
			//! What the implementation compiled so far, shared by every pipeline of the device and kept
			//! between two runs, see CVulkanPipelineStore. Null is a valid value.
			VkPipelineCache PipelineCache = VK_NULL_HANDLE;
			//! VkQueueFamilyProperties::timestampValidBits for GraphicsQueueFamily; 0 means the
			//! queue cannot timestamp at all, gating EVDF_GPU_TIMER.
			u32 GraphicsQueueTimestampValidBits = 0;
			//! VK_KHR_dynamic_rendering (core in 1.3). When false the driver falls back to explicit
			//! VkRenderPass/VkFramebuffer objects.
			bool HasDynamicRendering = false;
			//! The independentBlend device feature: per-attachment blend state on an MRT draw. Without
			//! it every attachment has to carry the same state and the IRenderTarget overrides are
			//! ignored.
			bool HasIndependentBlend = false;
			//! VK_EXT_transform_feedback with its transformFeedback feature enabled: what
			//! setStreamOutputBuffer() and the stream-output geometry materials run on.
			bool HasTransformFeedback = false;
			//! Transform feedback with 4 buffers, 4 streams and queries that count: setStreamOutputBuffers()
			bool HasStreamOutputBuffers = false;
			bool HasDrawParameters = false;		//!< shaderDrawParameters: SV_VertexID and SV_InstanceID without the first values
			bool HasInstanceDivisor = false;	//!< vertexAttributeInstanceRateDivisor: instance step rates above 1
			bool HasTessellation = false;		//!< tessellationShader feature
			bool HasIndirectFirstInstance = false;	//!< drawIndirectFirstInstance feature
			bool HasMultiDrawIndirect = false;	//!< multiDrawIndirect feature; without it the driver loops

			// The D3D11.x additions (doc/d3d11-feature-api.md), each a device feature or extension
			// enabled by createLogicalDevice(); the pipeline cache and queryFeature() read them.
			bool HasLogicOp = false;			//!< logicOp feature: SMaterial::LogicOp
			bool HasDualSrcBlend = false;		//!< dualSrcBlend feature: EBF_SRC1_*
			bool HasConservativeRaster = false;	//!< VK_EXT_conservative_rasterization
			bool HasFragmentShaderInterlock = false;	//!< VK_EXT_fragment_shader_interlock (ROV capability)
			bool HasMeshShader = false;			//!< VK_EXT_mesh_shader with meshShader and taskShader
			//! VK_KHR_ray_query, VK_KHR_acceleration_structure and buffer addresses. Buffers with vertices, indices or
			//! compute data then all have the usage a build wants, see CVulkanHardwareBuffer::bufferUsageFlags().
			bool HasRayQuery = false;
			VkDeviceSize RayScratchAlignment = 1;	//!< of the scratch memory for a build
			//! VK_KHR_ray_tracing_pipeline, next to HasRayQuery: how deep its shaders may trace, 0 without it.
			u32 MaxRayRecursion = 0;
			bool HasStencilExport = false;		//!< VK_EXT_shader_stencil_export (SV_StencilRef capability)
			bool HasLayerFromVertexShader = false;	//!< VK_EXT_shader_viewport_index_layer
			bool HasMultiViewport = false;		//!< multiViewport feature: setViewPorts()
			bool HasDepthClamp = false;			//!< depthClamp feature: SMaterial::DepthClamp
			bool HasDepthBounds = false;		//!< depthBounds feature: SMaterial::DepthBoundsMin
			//! VK_KHR_fragment_shading_rate. Bit n: SMaterial::ShadingRate may be E_SHADING_RATE n.
			u32 ShadingRates = 0;
			bool HasShadingRateImages = false;	//!< of its attachments: SRenderPassDesc::ShadingRateImage
			//! VK_EXT_sample_locations: the sample counts that take other positions than the standard ones.
			VkSampleCountFlags SampleLocationCounts = 0;
			bool HasDepthBiasClamp = false;		//!< depthBiasClamp feature: SMaterial::PolygonOffsetClamp
			bool HasSamplerFilterMinmax = false;	//!< VK_EXT_sampler_filter_minmax, see CVulkanTexture::supportsMinMaxFilter()
			bool HasConditionalRendering = false;	//!< VK_EXT_conditional_rendering: predication
			bool HasMemoryBudget = false;		//!< VK_EXT_memory_budget: getVideoMemoryInfo()
			bool HasCreationFeedback = false;	//!< VK_EXT_pipeline_creation_feedback, see SVulkanCreationFeedback
			bool HasHdrMetadata = false;		//!< VK_EXT_hdr_metadata: setHDRMetadata()
			bool HasSharedTextures = false;		//!< memory and timeline semaphores as NT handles: addSharedTexture()
			bool HasPipelineStatistics = false;	//!< pipelineStatisticsQuery feature
			bool HasFragmentStores = false;		//!< fragmentStoresAndAtomics feature: pixel-stage UAVs
			bool HasFormatlessStorage = false;	//!< storage images read and written without a format in the shader
			bool HasScalarBlockLayout = false;	//!< scalarBlockLayout: buffers may be packed as D3D packs them
			SVulkanHlslTarget HlslTarget;
			CShaderCache* ShaderCache = nullptr;	//!< of the immediate driver
			CVulkanPipelineStore* PipelineStore = nullptr;	//!< of the immediate driver
			bool HasMirrorClamp = false;		//!< VK_KHR_sampler_mirror_clamp_to_edge: ETC_MIRROR_CLAMP*
			//! VK_EXT_custom_border_color: samplers that may still use a SMaterialLayer::BorderColor of
			//! their own, 0 without it.
			u32 MaxCustomBorderSamplers = 0;
			bool HasCubeArrays = false;		//!< imageCubeArray
			bool HasSparseResidency = false;	//!< sparse 2D images with aliasing, on the graphics queue: tiled textures
			bool HasSparseResidencyStrict = false;	//!< residencyNonResidentStrict: unmapped tiles read zero
			bool HasShaderResourceResidency = false;	//!< shaderResourceResidency: sparse feedback in the shader
			bool HasBindless = false;		//!< descriptor indexing with the limits of CVulkanBindless.cpp
			//! With HasBindless: a set without bindings, the one of the textures and the one of the buffers.
			VkDescriptorSetLayout BindlessLayouts[3] = {};
		};

		//! Handles whose destruction has to wait for the GPU, see IVulkanUploadContext::retire().
		//! Whatever is set is destroyed, views and samplers first and the memory last.
		struct SVulkanRetired
		{
			VkBuffer Buffer = VK_NULL_HANDLE;
			VkImage Image = VK_NULL_HANDLE;
			VkImageView View = VK_NULL_HANDLE;
			VkBufferView TexelView = VK_NULL_HANDLE;
			VkSampler Sampler = VK_NULL_HANDLE;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			VkSemaphore Semaphore = VK_NULL_HANDLE;
			VkDescriptorPool DescriptorPool = VK_NULL_HANDLE;
			//! A bindless index of a texture or a buffer, for CVulkanDriver::destroyRetired().
			u32 BindlessTexture = ~0u, BindlessBuffer = ~0u;
			VkAccelerationStructureKHR Structure = VK_NULL_HANDLE;
			std::shared_ptr<void> Held; //!< Let go with the rest: a weak_ptr to it expires once the GPU is done.
		};

		//! Destroys what `retired` holds; the caller has proved the GPU is done with it.
		void destroyVulkanRetired(VkDevice device, const SVulkanRetired& retired);

		//! A host-visible copy source, filled once and handed to endUpload()/endOrdered().
		struct SVulkanStaging
		{
			VkBuffer Buffer = VK_NULL_HANDLE;
			VkDeviceMemory Memory = VK_NULL_HANDLE;
			VkDeviceSize Size = 0;
		};

		//! Where a recorded command stands on the GPU timeline, see IVulkanUploadContext::isComplete().
		struct SVulkanTicket
		{
			u64 Upload = 0; //!< Serial of a one-shot submission, 0 if it went into a frame.
			u64 Record = 0; //!< Serial of the frame recording it went into, 0 if it did not.
			u32 Slice = 0;  //!< Which of the frame's command buffers.
			u64 Compute = 0; //!< Serial of a batch of the compute queue, 0 if it went to the graphics queue.
		};

		//! The last batches of the compute queue that used and that wrote a resource, and the last frame
		//! that did, see IVulkanUploadContext::noteUse(). Contexts on other threads read it.
		struct SVulkanComputeUse
		{
			static const u64 AnyFrame = ~0ull;
			std::atomic<u64> Frame{ 0 }; //!< Serial of the frame recording, AnyFrame once a deferred context used it.
			std::atomic<u64> Used{ 0 };
			std::atomic<u64> Written{ 0 };
			//! It has a bindless index, or a view of it: shaders may read it unknown to the driver.
			std::atomic<bool> Indexed{ false };
		};

		class CVulkanTexture;
		class CVulkanHardwareBuffer;

		//! Command recording for the resource classes. Two kinds of scope:
		//!  - beginUpload() is a one-shot buffer submitted at once, so it executes BEFORE whatever the
		//!    open frame has recorded. Right for a resource no command references yet.
		//!  - beginOrdered() records after everything the caller issued so far, which is what the D3D11
		//!    immediate context guarantees: into the open frame, or a one-shot buffer outside of one.
		//!    Required for any resource a recorded draw or dispatch may already use.
		//! Neither waits for the GPU unless the ...AndWait() form ends it.
		//! Implemented by CVulkanDriver; declared here so the resource classes need not include it.
		class IVulkanUploadContext
		{
		public:
			virtual ~IVulkanUploadContext() {}
			//! VK_NULL_HANDLE if no command buffer could be obtained (already logged).
			virtual VkCommandBuffer beginUpload() = 0;
			//! Submits and returns. `staging` is taken over and freed once the copy has executed.
			virtual void endUpload(VkCommandBuffer commandBuffer, const SVulkanStaging* staging = nullptr,
				SVulkanTicket* ticket = nullptr) = 0;
			//! Submits and blocks until this submission (not the whole queue) has completed.
			virtual void endUploadAndWait(VkCommandBuffer commandBuffer) = 0;

			//! For filling a new image of `bytes` from a staging buffer without delaying the frames: a command
			//! buffer of the copy queue. VK_NULL_HANDLE where beginUpload() is to be used, because there is no
			//! such queue, the caller is the rendering thread (which would wait for it), or it is not worth it.
			//! Holds a lock until endCopyAndWait().
			virtual VkCommandBuffer beginCopy(VkDeviceSize bytes) = 0;
			//! Returns when the copy is done, so that what follows on the other queues has nothing to wait for.
			virtual bool endCopyAndWait(VkCommandBuffer commandBuffer) = 0;

			//! The calling thread records into the open frame from now on, as any thread may in its turn. For
			//! whatever draws, sets a target, clears, dispatches or copies out of a target, not for what only
			//! creates or fills a resource: that may run on another thread at the same time.
			virtual void followScene() = 0;

			//! Outside any rendering instance; VK_NULL_HANDLE on failure (already logged).
			/** \param filled Of a resource that is only written, from the CPU. Once the frame has gone over to
			another thread than that of beginScene(), such a write goes ahead of the frame if the frame has not
			used the resource: the caller may be a loader that drew before, while others draw now. */
			virtual VkCommandBuffer beginOrdered(const SVulkanComputeUse* filled = nullptr) = 0;
			virtual void endOrdered(VkCommandBuffer commandBuffer, const SVulkanStaging* staging = nullptr,
				SVulkanTicket* ticket = nullptr) = 0;
			//! For a CPU readback: submits everything recorded so far and waits for it.
			virtual void endOrderedAndWait(VkCommandBuffer commandBuffer) = 0;

			//! beginOrdered(), on the compute queue between beginQueue() and endQueue(). Closed by endOrdered().
			virtual VkCommandBuffer beginCompute(const SVulkanComputeUse* filled = nullptr) = 0;
			//! Orders `commandBuffer` with the compute queue and marks the resource as used by the open frame.
			virtual void noteUse(VkCommandBuffer commandBuffer, SVulkanComputeUse& use, bool writes) = 0;

			//! Whether the commands behind `ticket` have executed; `wait` blocks (and submits the open
			//! frame's commands when they are still in it) until they have.
			virtual bool isComplete(const SVulkanTicket& ticket, bool wait) = 0;

			//! Takes ownership of handles a recorded or executing command may still use, and destroys
			//! them once the GPU is past every command recorded so far.
			virtual void retire(const SVulkanRetired& retired) = 0;

			//! Changes the memory behind sparse images, after everything the caller issued so far and
			//! ahead of what follows. Waits for the GPU. False (logged) if nothing was changed.
			virtual bool bindSparse(const VkBindSparseInfo& bindInfo) = 0;

			//! For what is SVulkanComputeUse::Indexed. The layouts of a texture, which is no view, have changed;
			//! `ready` when all of it is in the sampled one.
			virtual void noteBindlessLayout(VkCommandBuffer commandBuffer, CVulkanTexture* texture, bool ready) = 0;
			//! A buffer has another VkBuffer than before.
			virtual void replaceBindless() = 0;
			//! One of the two is being destroyed. Its index, if any, comes back when the GPU is past every
			//! command recorded so far.
			virtual void forgetBindless(CVulkanTexture* texture, CVulkanHardwareBuffer* buffer, u32& index) = 0;
			void retireBuffer(VkBuffer buffer, VkDeviceMemory memory)
			{
				SVulkanRetired retired;
				retired.Buffer = buffer;
				retired.Memory = memory;
				retire(retired);
			}

			//! Textures and buffers register here, see CLiveDeviceObjects.
			const std::shared_ptr<CLiveDeviceObjects>& getLiveObjects() const { return LiveObjects; }

		private:
			std::shared_ptr<CLiveDeviceObjects> LiveObjects = std::make_shared<CLiveDeviceObjects>();
		};

		//! What Texture2DMS declares and a multisampled texture says it has: Vulkan has no view type of its own for it.
		const VkImageViewType VulkanMultisampledView = static_cast<VkImageViewType>(VK_IMAGE_VIEW_TYPE_CUBE_ARRAY + 1);

		//! What a SPIR-V OpTypeImage declares: its operands by the numbers of the SPIR-V specification.
		struct SVulkanSpirvImage
		{
			enum { DimBuffer = 5, SampledStorage = 2, FormatUnknown = 0 };
			//! What a texel is to the shader. The format of a view has to be of the same kind.
			enum E_TEXEL_KIND { ETK_FLOAT, ETK_UINT, ETK_SINT, ETK_COUNT };
			E_TEXEL_KIND Kind = ETK_FLOAT; //!< Not by read(): that takes the type that the instruction refers to.
			u32 Dim = 1;
			u32 Arrayed = 0;
			u32 Multisampled = 0;
			u32 Sampled = 1;
			u32 Format = FormatUnknown;

			void read(const u32* instruction) //!< `instruction` has at least 9 words.
			{
				Dim = instruction[3];
				Arrayed = instruction[5];
				Multisampled = instruction[6];
				Sampled = instruction[7];
				Format = instruction[8];
			}
			bool isTexelBuffer() const { return Dim == DimBuffer; }
			//! Sampled or storage image, uniform or storage texel buffer.
			VkDescriptorType getDescriptorType() const;
			//! The view a descriptor of this declaration needs, or VulkanMultisampledView.
			VkImageViewType getViewType() const;
			//! The declared texel format, `fallback` when it names none.
			VkFormat getFormat(VkFormat fallback) const;
		};

		//! Whether the module declares a texel buffer without a format: its view could not be chosen.
		bool hasFormatlessTexelBuffer(const std::vector<u32>& spirv);

		//! Takes the declared format out of the Buffer<T> types of a module, so that a view of any format
		//! may be bound: the one of IComputeBuffer::setElementFormat() instead of a guess from T.
		/** \param storage Also out of RWBuffer<T> (SVulkanContext::HasFormatlessStorage), but for the ones
		an atomic may use, which must have one. (AMD's driver enables the feature but does not list
		VK_FORMAT_FEATURE_2_STORAGE_*_WITHOUT_FORMAT_BIT for buffers, which the validation layer reports: it works.)
		\param outTypes The ids of the image types in `spirv` that take any format.
		\return The changed module. `spirv` is still the one to reflect. */
		std::vector<u32> relaxTexelBufferFormats(const std::vector<u32>& spirv, bool storage, std::set<u32>& outTypes);

		//! A view of the whole buffer for a texel buffer descriptor, clamped to what the device can
		//! address. Null (logged) when the format cannot be used that way or not one texel fits.
		VkBufferView createVulkanTexelView(const SVulkanContext& context, VkBuffer buffer,
			VkDeviceSize bufferSize, VkFormat format, bool storage);

		//! Allocates a VkBuffer plus its backing memory in one step, the pattern every caller here
		//! needs. Returns false (logged) and leaves both handles untouched on failure.
		bool createVulkanBuffer(const SVulkanContext& context, VkDeviceSize size,
			VkBufferUsageFlags usage, VkMemoryPropertyFlags memoryFlags,
			VkBuffer& outBuffer, VkDeviceMemory& outMemory);

		//! A staging buffer of `size` bytes, mapped at `outMapped` for the caller to fill and then
		//! vkUnmapMemory(). False (logged) with nothing allocated on failure.
		bool createVulkanStaging(const SVulkanContext& context, VkDeviceSize size,
			SVulkanStaging& outStaging, void*& outMapped);

		//! SSamplePositions the way Vulkan takes them; the standard pattern is written out.
		struct SVulkanSampleLocations
		{
			SVulkanSampleLocations(const SSamplePositions& positions, VkSampleCountFlagBits samples);
			SVulkanSampleLocations(const SVulkanSampleLocations&) = delete;
			SVulkanSampleLocations& operator=(const SVulkanSampleLocations&) = delete;

			VkSampleLocationsInfoEXT Info = {};
			VkSampleLocationEXT At[16] = {};
		};

		//! The creation flag of a depth image that may be drawn with sample positions of its own. Such an
		//! image needs them again in every layout transition that keeps its contents.
		inline VkImageCreateFlags getSampleLocationFlag(const SVulkanContext& context, VkSampleCountFlagBits samples)
		{
			return (samples > VK_SAMPLE_COUNT_1_BIT && (context.SampleLocationCounts & samples)) ?
				VK_IMAGE_CREATE_SAMPLE_LOCATIONS_COMPATIBLE_DEPTH_BIT_EXT : 0;
		}

		//! Records an image layout transition of a range of mips and array layers, picking
		//! conservative stage masks from the two layouts.
		//! \param next For the pNext of the barrier.
		void transitionImageLayout(VkCommandBuffer commandBuffer, VkImage image,
			VkImageLayout oldLayout, VkImageLayout newLayout,
			VkImageAspectFlags aspect, u32 mipLevels = 1, u32 layerCount = 1, u32 firstMip = 0, u32 firstLayer = 0,
			const void* next = nullptr);

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
