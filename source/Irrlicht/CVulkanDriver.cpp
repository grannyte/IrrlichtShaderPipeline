// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CVulkanDriver.h"
#include "C2DPrimitiveList.h"
#include "CVulkanDeferredContext.h"
#include "BindlessShaderInclude.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanTexture.h"
#include "CVulkanHardwareBuffer.h"
#include "CVulkanAccelerationStructure.h"
#include "CVulkanShaderCompiler.h"
#include "IComputebuffer.h"
#include "CImage.h"
#include "IMeshBuffer.h"
#include "IVertexBuffer.h"
#include "IReadFile.h"
#include "IFileSystem.h"
#include "os.h"
#include "HDROutput.h"
#include <vector>
#include <string.h>
#include <math.h>

namespace irr
{
	namespace video
	{
		namespace
		{
			//! Instance extensions the driver cannot work without: a surface plus its Win32 flavour.
			const c8* const kRequiredInstanceExtensions[] =
			{
				VK_KHR_SURFACE_EXTENSION_NAME,
#ifdef VK_USE_PLATFORM_WIN32_KHR
				VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#endif
			};

			//! Device extensions. Dynamic rendering is required rather than optional -- see the
			//! header comment; the render-pass fallback is not implemented.
			const c8* const kRequiredDeviceExtensions[] =
			{
				VK_KHR_SWAPCHAIN_EXTENSION_NAME,
				VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME,
			};

			bool hasExtension(const std::vector<VkExtensionProperties>& available, const c8* name)
			{
				for (size_t i = 0; i < available.size(); ++i)
					if (strcmp(available[i].extensionName, name) == 0)
						return true;
				return false;
			}

#ifdef _IRR_VULKAN_DEBUG_LAYER_
			const c8* const kValidationLayerName = "VK_LAYER_KHRONOS_validation";

			bool hasLayer(const std::vector<VkLayerProperties>& available, const c8* name)
			{
				for (size_t i = 0; i < available.size(); ++i)
					if (strcmp(available[i].layerName, name) == 0)
						return true;
				return false;
			}

			//! Routes every message the layer or the loader emits into the engine log. Severity maps
			//! onto Irrlicht's levels; the message id name is prefixed so a VUID is greppable.
			VKAPI_ATTR VkBool32 VKAPI_CALL vulkanDebugCallback(
				VkDebugUtilsMessageSeverityFlagBitsEXT severity,
				VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
			{
				if (!data || !data->pMessage)
					return VK_FALSE;

				ELOG_LEVEL level = ELL_INFORMATION;
				if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
					level = ELL_ERROR;
				else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
					level = ELL_WARNING;

				core::stringc text("Vulkan: ");
				if (data->pMessageIdName)
				{
					text += data->pMessageIdName;
					text += ": ";
				}
				text += data->pMessage;
				os::Printer::log(text.c_str(), level);
				return VK_FALSE; // never abort the offending call
			}

			//! Shared by the pNext of vkCreateInstance (so instance creation itself is covered) and
			//! by the standalone messenger created right after.
			void fillDebugMessengerInfo(VkDebugUtilsMessengerCreateInfoEXT& info)
			{
				info = {};
				info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
				info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
					VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
				info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
					VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
					VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
				info.pfnUserCallback = vulkanDebugCallback;
			}
#endif

			//! Size of each frame's uniform ring. Per-draw World/View/Proj/lighting/fog blocks only,
			//! never mesh data; one draw costs about a kilobyte, so this covers ~4000 of them.
			const VkDeviceSize kUniformRingSize = 4 * 1024 * 1024;

			//! Descriptor sets a frame may hand out. Two per draw (set 0 textures, set 4 uniforms),
			//! so this is the same draw budget as the ring above.
			const u32 kDescriptorSetsPerFrame = 8192;

			//! One-shot submissions, and the staging memory they hold, that may be in flight at once.
			const size_t kMaxPendingUploads = 256;
			const VkDeviceSize kMaxPendingStagingBytes = 128 * 1024 * 1024;

			//! Vertex streams one drawMeshBuffer() will bind; the device limit is checked too.
			const u32 kMaxVertexStreams = 16;

			// ---- Uniform block mirrors. Byte-for-byte images of the std140 blocks in
			// vulkan/shaders/common.glsl and ps_common.glsl, which were themselves written against
			// the D3D12 constant buffers: nothing is reflected here, so a change on one side has to
			// be mirrored on the other by hand.

			//! set 4 binding 1. View/Proj transposed on upload (see bindDriverUniforms()).
			struct SVulkanPerFrame
			{
				core::matrix4 View;
				core::matrix4 Proj;
				f32 CameraPosWorld[4];
			};

			//! set 4 binding 2. A disabled plane is (0,0,0,1): dot(p,1) == 1 > 0, never clipped.
			struct SVulkanClipPlanes
			{
				f32 Planes[3][4];
			};

			//! SLightGPU, 5 * vec4 = 80 bytes.
			struct SVulkanShaderLight
			{
				f32 Position[4];	//!< xyz world position, w unused
				f32 Diffuse[4];
				f32 Specular[4];
				f32 Ambient[4];
				f32 Atten[4];		//!< constant, linear, quadratic, unused
			};

			//! SLightMaterialGPU, 4 * vec4 = 64 bytes.
			struct SVulkanShaderLightMaterial
			{
				f32 Ambient[4];
				f32 Diffuse[4];
				f32 Specular[4];
				f32 Emissive[4];
			};

			//! set 4 binding 3, LightingCB: 640 + 64 + 16 = 720 bytes.
			struct SVulkanLightingConstants
			{
				SVulkanShaderLight Lights[8];
				SVulkanShaderLightMaterial Material;
				s32 LightCount;
				s32 EnableLighting;
				s32 ColorMaterialMode;
				s32 NormalizeNormalsFlag;
			};

			//! set 4 binding 4, FogCB: vec4 + 4 words + 2 words, padded to 48 bytes.
			struct SVulkanFogConstants
			{
				f32 Color[4];
				s32 Mode;
				f32 Start;
				f32 End;
				f32 Density;
				s32 EnableFog;
				f32 ParallaxHeightScale;
				f32 Pad[2];
			};

			void writeShaderColor(f32* dst, const video::SColorf& c)
			{
				dst[0] = c.r; dst[1] = c.g; dst[2] = c.b; dst[3] = c.a;
			}

			//! Strict parity with the D3D11/D3D12 mapping, fans included: D3D10+ has no fan either,
			//! and both of those drivers render one as a strip rather than dropping the mesh.
			VkPrimitiveTopology mapPrimitiveType(scene::E_PRIMITIVE_TYPE primitiveType)
			{
				switch (primitiveType)
				{
				case scene::EPT_POINT_SPRITES:
				case scene::EPT_POINTS:			return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
				case scene::EPT_LINE_STRIP:		return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
				case scene::EPT_LINE_LOOP:
				case scene::EPT_LINES:			return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
				case scene::EPT_TRIANGLE_STRIP:	return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
				case scene::EPT_TRIANGLES:		return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
				case scene::EPT_TRIANGLE_FAN:	return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
				case scene::EPT_LINES_ADJACENCY:		return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;
				case scene::EPT_LINE_STRIP_ADJACENCY:	return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
				case scene::EPT_TRIANGLES_ADJACENCY:	return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;
				case scene::EPT_TRIANGLE_STRIP_ADJACENCY: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
				default:
					return scene::getPatchControlPoints(primitiveType) ? VK_PRIMITIVE_TOPOLOGY_PATCH_LIST : VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
				}
			}

			//! `forAlphaChannel` picks the alpha counterpart of the *_COLOR factors, which Vulkan
			//! refuses on the alpha slot - same substitution the D3D12 driver makes.
			VkBlendFactor getVulkanBlendFactor(E_BLEND_FACTOR factor, bool forAlphaChannel)
			{
				switch (factor)
				{
				case EBF_ZERO: return VK_BLEND_FACTOR_ZERO;
				case EBF_ONE: return VK_BLEND_FACTOR_ONE;
				case EBF_DST_COLOR: return forAlphaChannel ? VK_BLEND_FACTOR_DST_ALPHA : VK_BLEND_FACTOR_DST_COLOR;
				case EBF_ONE_MINUS_DST_COLOR: return forAlphaChannel ?
					VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
				case EBF_SRC_COLOR: return forAlphaChannel ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR;
				case EBF_ONE_MINUS_SRC_COLOR: return forAlphaChannel ?
					VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
				case EBF_SRC_ALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
				case EBF_ONE_MINUS_SRC_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
				case EBF_DST_ALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
				case EBF_ONE_MINUS_DST_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
				case EBF_SRC_ALPHA_SATURATE: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
				// Dual-source (dualSrcBlend feature): the fragment shader's Index 1 output, i.e. the
				// HLSL SV_Target1 with [[vk::location(0), vk::index(1)]]. Attachment 0 only.
				case EBF_SRC1_COLOR: return forAlphaChannel ? VK_BLEND_FACTOR_SRC1_ALPHA : VK_BLEND_FACTOR_SRC1_COLOR;
				case EBF_ONE_MINUS_SRC1_COLOR: return forAlphaChannel ?
					VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;
				case EBF_SRC1_ALPHA: return VK_BLEND_FACTOR_SRC1_ALPHA;
				case EBF_ONE_MINUS_SRC1_ALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
				case EBF_CONSTANT: return forAlphaChannel ? VK_BLEND_FACTOR_CONSTANT_ALPHA : VK_BLEND_FACTOR_CONSTANT_COLOR;
				case EBF_ONE_MINUS_CONSTANT: return forAlphaChannel ?
					VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
				default: return VK_BLEND_FACTOR_ONE;
				}
			}

			//! E_LOGIC_OP -> VkLogicOp; the two enumerations are ordered differently.
			VkLogicOp getVulkanLogicOp(u32 op)
			{
				switch (op)
				{
				case ELO_CLEAR: return VK_LOGIC_OP_CLEAR;
				case ELO_SET: return VK_LOGIC_OP_SET;
				case ELO_COPY: return VK_LOGIC_OP_COPY;
				case ELO_COPY_INVERTED: return VK_LOGIC_OP_COPY_INVERTED;
				case ELO_NOOP: return VK_LOGIC_OP_NO_OP;
				case ELO_INVERT: return VK_LOGIC_OP_INVERT;
				case ELO_AND: return VK_LOGIC_OP_AND;
				case ELO_NAND: return VK_LOGIC_OP_NAND;
				case ELO_OR: return VK_LOGIC_OP_OR;
				case ELO_NOR: return VK_LOGIC_OP_NOR;
				case ELO_XOR: return VK_LOGIC_OP_XOR;
				case ELO_EQUIV: return VK_LOGIC_OP_EQUIVALENT;
				case ELO_AND_REVERSE: return VK_LOGIC_OP_AND_REVERSE;
				case ELO_AND_INVERTED: return VK_LOGIC_OP_AND_INVERTED;
				case ELO_OR_REVERSE: return VK_LOGIC_OP_OR_REVERSE;
				case ELO_OR_INVERTED: return VK_LOGIC_OP_OR_INVERTED;
				default: return VK_LOGIC_OP_NO_OP;
				}
			}

			//! EBO_MIN_FACTOR..EBO_MAX_ALPHA have no Vulkan equivalent and are approximated as
			//! MIN/MAX, exactly as the D3D12 driver approximates them.
			VkBlendOp getVulkanBlendOp(E_BLEND_OPERATION op)
			{
				static const VkBlendOp map[] =
				{
					VK_BLEND_OP_ADD,			// EBO_NONE, never reached
					VK_BLEND_OP_ADD,			// EBO_ADD
					VK_BLEND_OP_SUBTRACT,		// EBO_SUBTRACT
					VK_BLEND_OP_REVERSE_SUBTRACT,	// EBO_REVSUBTRACT
					VK_BLEND_OP_MIN,			// EBO_MIN
					VK_BLEND_OP_MAX,			// EBO_MAX
					VK_BLEND_OP_MIN,			// EBO_MIN_FACTOR
					VK_BLEND_OP_MAX,			// EBO_MAX_FACTOR
					VK_BLEND_OP_MIN,			// EBO_MIN_ALPHA
					VK_BLEND_OP_MAX,			// EBO_MAX_ALPHA
				};
				const s32 index = static_cast<s32>(op);
				return (index >= 0 && index < static_cast<s32>(sizeof(map) / sizeof(map[0]))) ?
					map[index] : VK_BLEND_OP_ADD;
			}

			//! The combined formats are the only ones a stencil pass can run against.
			bool depthFormatHasStencil(VkFormat format)
			{
				return format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT ||
					format == VK_FORMAT_D16_UNORM_S8_UINT;
			}

			//! The aspect mask a barrier or a view over a depth image has to name.
			VkImageAspectFlags depthAspectOf(VkFormat format)
			{
				return depthFormatHasStencil(format) ?
					(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VK_IMAGE_ASPECT_DEPTH_BIT;
			}
		}

		CVulkanDriver::CVulkanDriver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window)
			: CNullDriver(io, params.WindowSize), Name(L"Vulkan"), Params(params), Window(window)
		{
#ifdef _DEBUG
			setDebugName("CVulkanDriver");
#endif
			resetViewPorts(params.WindowSize);
			CurrentRenderTargetSize = params.WindowSize;
			ResourceOwner = this;
			for (u32 i = 0; i < ETS_COUNT; ++i)
				Matrices[i].makeIdentity();
			// EVT_STANDARD, the layout every 2D/immediate draw uses; never changes afterwards.
			getS3DVertexInputState(S3DVertexInput);
		}

		CVulkanDriver::~CVulkanDriver()
		{
			if (Context.Device)
			{
				// Waiting for the device counts as a use of its queues: a loader thread may submit.
				std::lock_guard<std::mutex> queueLock(ResourceOwner->QueueMutex);
				vk::DeviceWaitIdle(Context.Device);
			}
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				setPixelUAV(i, nullptr, nullptr, "");
			CVulkanDriver::unbindComputeResources();
			unbindGraphicsBuffers();

			// A deferred context shares the device, the loader and the compiler state with the
			// immediate driver: it tears down what it created (frames, caches, its own pools) and
			// nothing of the owner's.
			if (!OwnsDevice)
			{
				// Borrowed from the owner, see CVulkanDeferredContext.
				NullTexture = nullptr;
				NullViews = SVulkanNullTextures();
				deleteAllTextures();   // empty by construction, kept for the CNullDriver invariant
				deleteMaterialRenders();
				NativeRenderers.clear();
				UserRenderers.clear();
				UserLayouts.clear();
				ComputeRenderers.clear();
				Compute = nullptr; // the owner's
				delete Occlusion;
				Occlusion = nullptr;
				destroyQueryResources();
				delete RenderTarget;
				RenderTarget = nullptr;
				delete DepthPool;
				DepthPool = nullptr;
				PipelineCache.clear();
				LayoutCache.clear();
				Samplers.clear(Context);
				destroyFrameContexts();
				closeRecording(this);
				Context.Device = VK_NULL_HANDLE; // nothing below may touch the owner's device
				return;
			}

			clearRayQuery();
			// The texture cache belongs to CNullDriver, whose destructor runs after this body -- by
			// which point vkDestroyDevice below has already been called and every CVulkanTexture
			// would free its image against a dead device. Emptied here instead, and so is the
			// material registry: a CVulkanUserMaterial owns its VkShaderModules.
			deleteAllTextures();
			deleteMaterialRenders();
			NativeRenderers.clear();
			UserRenderers.clear();
			UserLayouts.clear();
			ComputeRenderers.clear();
			// After the compute materials (they own the pipelines built against Compute's cache) and
			// before the device. The query pool likewise.
			delete Compute;
			Compute = nullptr;
			delete Occlusion;
			Occlusion = nullptr;
			delete GpuTimer;
			GpuTimer = nullptr;
			// Releases glslang's per-process pools and the DXC library handle; a later driver
			// re-acquires both on its first compile.
			CVulkanShaderCompiler::shutdown();

			// Order matters: pipelines before the layouts they embed, layouts before the modules.
			delete RenderTarget;
			RenderTarget = nullptr;
			delete DepthPool;
			DepthPool = nullptr;
			if (NullTexture)
				NullTexture->drop();
			NullTexture = nullptr;
			for (u32 kind = 0; kind < SVulkanSpirvImage::ETK_COUNT; ++kind)
				for (u32 i = 0; i < SVulkanNullTextures::Count; ++i)
				{
					if (NullViews.Sampled[kind][i])
						NullViews.Sampled[kind][i]->drop();
					if (NullViews.Storage[kind][i])
						NullViews.Storage[kind][i]->drop();
				}
			NullViews = SVulkanNullTextures();
			destroyQueryResources();
			// What the application still holds: it may well be dropped after this driver.
			getLiveObjects()->releaseAll();

			PipelineCache.clear();
			savePipelineCache();
			LayoutCache.clear();
			ShaderModules.clear();
			Samplers.clear(Context);
			destroyFrameContexts();
			destroySwapchain();
			// Last: everything destroyed above may have retired something.
			destroyUploads();
			destroyBindless();

			destroyComputeQueue();
			destroyCopyQueue();

			if (UploadPool)
				vk::DestroyCommandPool(Context.Device, UploadPool, nullptr);
			if (Context.Device)
				vk::DestroyDevice(Context.Device, nullptr);
			if (Surface)
				vk::DestroySurfaceKHR(Instance, Surface, nullptr);
			// After every other object: it is the only thing that can still report on their
			// destruction.
			if (DebugMessenger && vk::DestroyDebugUtilsMessengerEXT)
				vk::DestroyDebugUtilsMessengerEXT(Instance, DebugMessenger, nullptr);
			if (Instance)
				vk::DestroyInstance(Instance, nullptr);

			unloadVulkanLibrary();
		}

		bool CVulkanDriver::initDriver(HWND hwnd)
		{
			if (!loadVulkanLibrary())
				return false;
			if (!createInstance())
				return false;
			if (!loadInstanceFunctions(Instance))
				return false;
			createDebugMessenger();
			if (!createSurface(hwnd))
				return false;
			if (!pickPhysicalDevice())
				return false;
			if (!createLogicalDevice())
				return false;

			bool dynamicRendering = false;
			if (!loadDeviceFunctions(Instance, Context.Device, dynamicRendering))
				return false;
			Context.HasDynamicRendering = dynamicRendering;
			// The extension was enabled AND its entry points resolved; either alone is useless.
			Context.HasTransformFeedback = TransformFeedbackEnabled &&
				vk::CmdBindTransformFeedbackBuffersEXT && vk::CmdBeginTransformFeedbackEXT &&
				vk::CmdEndTransformFeedbackEXT && vk::CmdDrawIndirectByteCountEXT && vk::CmdFillBuffer;
			Context.HasStreamOutputBuffers = Context.HasStreamOutputBuffers && Context.HasTransformFeedback &&
				vk::CmdBeginQueryIndexedEXT && vk::CmdEndQueryIndexedEXT;
			if (!dynamicRendering)
			{
				os::Printer::log("CVulkanDriver: VK_KHR_dynamic_rendering unavailable, "
					"this driver requires it", ELL_ERROR);
				return false;
			}

			vk::GetDeviceQueue(Context.Device, Context.GraphicsQueueFamily, 0, &Context.GraphicsQueue);
			createComputeQueue();
			createCopyQueue();
			loadPipelineCache();
			ShaderCache.init(Params.PipelineCacheDirectory, Params.VerifyShaderCache);
			Context.ShaderCache = &ShaderCache;

			VkCommandPoolCreateInfo poolInfo = {};
			poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
			poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			poolInfo.queueFamilyIndex = Context.GraphicsQueueFamily;
			if (vulkanFailed("CVulkanDriver: upload command pool",
				vk::CreateCommandPool(Context.Device, &poolInfo, nullptr, &UploadPool)))
				return false;

			// A stencil aspect only when asked for, as on the D3D drivers: the shadow volume passes
			// need it, everything else pays its bandwidth for nothing. D24S8 first (the D3D default),
			// D32S8 where the device lacks it; one of the two is guaranteed by the spec.
			if (Params.Stencilbuffer)
			{
				const VkFormat candidates[] = { VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT };
				bool found = false;
				for (u32 i = 0; i < 2 && !found; ++i)
				{
					VkFormatProperties properties = {};
					vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, candidates[i], &properties);
					if (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
					{
						DepthFormat = candidates[i];
						found = true;
					}
				}
				if (!found)
					os::Printer::log("CVulkanDriver: no depth/stencil format is supported, stencil "
						"shadows will be unavailable", ELL_WARNING);
			}

			// The largest supported count not above the one asked for.
			for (u32 samples = 2; samples <= 64 && samples <= Params.AntiAlias; samples *= 2)
				if (queryMultisampleLevels(ECF_A8R8G8B8, samples))
					SwapchainSamples = static_cast<VkSampleCountFlagBits>(samples);
			DriverAttributes->setAttribute("AntiAlias", (s32)SwapchainSamples > 1 ? (s32)SwapchainSamples : 0);
			if (!createSwapchain(Params.WindowSize, Params.ColorSpace))
				return false;
			if (!createFrameContexts())
				return false;

			// Compute and occlusion queries are optional halves: a failure only disables the
			// corresponding IVideoDriver entry points (queryFeature() says so), as on D3D12.
			Compute = new CVulkanCompute(Context);
			if (!Compute->init())
				os::Printer::log("CVulkanDriver: compute unavailable, dispatchComputeShader() will do "
					"nothing", ELL_WARNING);
			Occlusion = new CVulkanOcclusionQuery(Context);
			if (!Occlusion->create())
				os::Printer::log("CVulkanDriver: occlusion queries unavailable", ELL_WARNING);
			else
				Occlusion->setPreciseCounts(HasPreciseOcclusionQuery);

			GpuTimer = new CVulkanGpuTimer(Context, FrameCount);
			if (!GpuTimer->create())
				os::Printer::log("CVulkanDriver: GPU timers unavailable", ELL_WARNING);
			else
				addGpuTimer(GPU_TIMER_WHOLE_FRAME);

			CurrentRenderTargetSize = core::dimension2d<u32>(SwapchainExtent.width, SwapchainExtent.height);
			resetViewPorts(core::dimension2d<u32>(SwapchainExtent.width, SwapchainExtent.height));

			// The D3D11.x additions, see doc/d3d11-feature-api.md. Vulkan applies a logic op to any
			// integer or normalized attachment, so UNORM qualifies wherever the feature exists.
			DriverAttributes->setAttribute("LogicOpOnUnorm", Context.HasLogicOp);
			DriverAttributes->setAttribute("TiledResourcesTier", Context.HasSparseResidency ?
				(Context.HasSparseResidencyStrict && Context.HasShaderResourceResidency ? 2 : 1) : 0);
			DriverAttributes->setAttribute("ConservativeRasterizationTier", Context.HasConservativeRaster ? 1 : 0);
			DriverAttributes->setAttribute("ShadingRates", (s32)Context.ShadingRates);
			DriverAttributes->setAttribute("ShadingRateTileSize", (s32)ShadingRateTileSize);

			// Depth images for render targets created without one of their own; the swapchain keeps
			// the dedicated DepthImage above instead.
			DepthPool = new CVulkanDepthBufferPool(Context, DepthFormat);
			// One target object reused by every setRenderTarget(): it owns nothing, so rebinding it
			// is just re-describing attachments.
			RenderTarget = new CVulkanRenderTarget;

			// The built-in vertex layouts every CMeshBuffer looks up by index. Without these
			// getVertexDescriptor(0) hands back null and the geometry creator dereferences it.
			createVertexDescriptors();

			if (!createNullTexture())
				return false;
			if (!createDescriptorLayouts())
				return false;
			if (!createBuiltInMaterialRenderers())
				return false;

			// Every game material is HLSL: a missing or SPIR-V-less dxcompiler.dll is said once, at start-up.
			core::stringc dxcError;
			if (!CVulkanShaderCompiler::probeHlsl(dxcError))
			{
				os::Printer::log("CVulkanDriver: HLSL materials will not work, DXC cannot compile HLSL to SPIR-V",
					dxcError.c_str(), ELL_ERROR);
				Context.HlslTarget = SVulkanHlslTarget();
				DriverAttributes->setAttribute("ShaderModel", 50);
			}
			if (Context.HlslTarget.RayQuery && !initRayQuery())
				Context.HlslTarget.RayQuery = false;
			if (!Context.HlslTarget.RayQuery)
				Context.MaxRayRecursion = 0;
			DriverAttributes->setAttribute("MaxRayRecursion", (s32)Context.MaxRayRecursion);

			VendorInfo = "Vulkan (native) - ";
			VendorInfo += Context.DeviceProperties.deviceName;

			os::Printer::log("Vulkan device", core::stringc(Context.DeviceProperties.deviceName).c_str(), ELL_INFORMATION);
			return true;
		}

		void CVulkanDriver::loadPipelineCache()
		{
			const VkPhysicalDeviceProperties& properties = Context.DeviceProperties;
			// Another target environment gives other SPIR-V, and none of the pipelines saved would serve.
			PipelineCacheFile.init(Params.PipelineCacheDirectory, "vulkan", properties.vendorID,
				properties.deviceID, Context.HlslTarget.Environment);
			std::vector<u8> data;
			if (PipelineCacheFile.read(data))
			{
				// An implementation ignores what another one wrote, or is supposed to.
				VkPipelineCacheHeaderVersionOne header = {};
				if (data.size() >= sizeof(header))
					memcpy(&header, data.data(), sizeof(header));
				if (header.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE ||
					header.vendorID != properties.vendorID || header.deviceID != properties.deviceID ||
					memcmp(header.pipelineCacheUUID, properties.pipelineCacheUUID, VK_UUID_SIZE))
					data.clear();
			}
			LoadedPipelineCacheHash = data.empty() ? 0 : hashPipelineBytes(data.data(), data.size());

			VkPipelineCacheCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
			info.initialDataSize = data.size();
			info.pInitialData = data.empty() ? nullptr : data.data();
			// Not fatal: pipelines are created without it as well.
			if (vulkanFailed("CVulkanDriver: vkCreatePipelineCache",
				vk::CreatePipelineCache(Context.Device, &info, nullptr, &Context.PipelineCache)))
				Context.PipelineCache = VK_NULL_HANDLE;
			if (PipelineCacheFile.isEnabled())
				os::Printer::log("CVulkanDriver: pipeline cache, bytes loaded",
					core::stringc((u32)data.size()).c_str(), ELL_INFORMATION);
		}

		void CVulkanDriver::savePipelineCache()
		{
			if (Context.PipelineCache == VK_NULL_HANDLE)
				return;
			size_t size = 0;
			std::vector<u8> data;
			if (PipelineCacheFile.isEnabled() &&
				vk::GetPipelineCacheData(Context.Device, Context.PipelineCache, &size, nullptr) == VK_SUCCESS && size)
			{
				data.resize(size);
				if (vk::GetPipelineCacheData(Context.Device, Context.PipelineCache, &size, data.data()) == VK_SUCCESS &&
					hashPipelineBytes(data.data(), size) != LoadedPipelineCacheHash &&
					!PipelineCacheFile.write(data.data(), size))
					os::Printer::log("CVulkanDriver: the pipeline cache file could not be written", ELL_WARNING);
			}
			vk::DestroyPipelineCache(Context.Device, Context.PipelineCache, nullptr);
			Context.PipelineCache = VK_NULL_HANDLE;
		}

		void CVulkanDriver::beginDebugEvent(const core::stringc& name)
		{
			if (!SceneOpen || !vk::CmdBeginDebugUtilsLabelEXT)
				return;
			VkDebugUtilsLabelEXT label = {};
			label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
			label.pLabelName = name.c_str();
			vk::CmdBeginDebugUtilsLabelEXT(Frames[CurrentFrameIndex].CommandBuffer, &label);
			++OpenDebugEvents;
		}

		void CVulkanDriver::endDebugEvent()
		{
			// An end without a begin is invalid here, where the D3D drivers let it pass.
			if (!SceneOpen || !OpenDebugEvents || !vk::CmdEndDebugUtilsLabelEXT)
				return;
			vk::CmdEndDebugUtilsLabelEXT(Frames[CurrentFrameIndex].CommandBuffer);
			--OpenDebugEvents;
		}

		void CVulkanDriver::endDebugEvents()
		{
			while (SceneOpen && OpenDebugEvents)
				endDebugEvent();
			OpenDebugEvents = 0;
		}

		bool CVulkanDriver::areDebugEventsActive() const
		{
			// Every build of the capture tool, and the validation messages that quote the labels.
			return vk::CmdBeginDebugUtilsLabelEXT && (DebugMessenger != VK_NULL_HANDLE
#ifdef _IRR_WINDOWS_API_
				|| GetModuleHandleW(L"renderdoc.dll") != nullptr
#endif
				);
		}

		bool CVulkanDriver::createNullTexture()
		{
			// Built from a real IImage so it goes through CVulkanTexture's upload path and ends in
			// SHADER_READ_ONLY_OPTIMAL; an "empty" texture would still be in UNDEFINED.
			CImage* image = new CImage(ECF_A8R8G8B8, core::dimension2d<u32>(1, 1));
			image->fill(SColor(255, 255, 255, 255));

			NullTexture = new CVulkanTexture(Context, *this, image, 0, "irr_vulkan_null");
			image->drop();
			if (!NullTexture->hasDeviceResource())
			{
				os::Printer::log("CVulkanDriver: could not create the default 1x1 texture", ELL_ERROR);
				NullTexture->drop();
				NullTexture = nullptr;
				return false;
			}

			// One texel of zeros per kind of view: a new texture starts out cleared.
			const core::dimension2d<u32> texel(1, 1);
			const core::vector3d<u32> volume(1, 1, 1);
			const io::path zero("irr_vulkan_zero"), discard("irr_vulkan_null_uav");
			VkCommandBuffer cmd = VK_NULL_HANDLE;
			for (u32 kind = 0; kind < SVulkanSpirvImage::ETK_COUNT; ++kind)
			{
				static const ECOLOR_FORMAT sampledFormats[] = { ECF_A8R8G8B8, ECF_R8G8B8A8_UINT, ECF_R8G8B8A8_SINT };
				const ECOLOR_FORMAT read = sampledFormats[kind];
				CVulkanTexture** const sampled = NullViews.Sampled[kind];
				sampled[VK_IMAGE_VIEW_TYPE_2D] = new CVulkanTexture(Context, *this, texel, read, false, zero);
				sampled[VK_IMAGE_VIEW_TYPE_2D_ARRAY] = new CVulkanTexture(Context, *this, texel, read, false, zero, 2);
				sampled[VK_IMAGE_VIEW_TYPE_CUBE] = new CVulkanTexture(Context, *this, texel, read, false, zero, 6, false, 1, ETT_CUBE);
				if (Context.HasCubeArrays)
					sampled[VK_IMAGE_VIEW_TYPE_CUBE_ARRAY] = new CVulkanTexture(Context, *this, texel, read,
						false, zero, 6, false, 1, ETT_CUBE_ARRAY);
				sampled[VK_IMAGE_VIEW_TYPE_3D] = new CVulkanTexture(Context, *this, volume, read, zero, 1);
				// Devices need not have multisampled integers; those read the one of floats.
				if (kind == SVulkanSpirvImage::ETK_FLOAT)
					sampled[VulkanMultisampledView] = new CVulkanTexture(Context, *this, texel, read, true, zero, 1, false, 4, ETT_2D, 1, true);
				for (u32 i = 0; i < SVulkanNullTextures::Count; ++i)
					if (sampled[i] && (!sampled[i]->hasDeviceResource() || sampled[i]->getImageView() == VK_NULL_HANDLE))
					{
						sampled[i]->drop();
						sampled[i] = nullptr;
					}

				// Only a shader declaring a UAV texture nobody bound needs these, hence no failure. The integers
				// have a format that atomics work on.
				static const ECOLOR_FORMAT storageFormats[] = { ECF_A32B32G32R32F, ECF_R32_UINT, ECF_R32_SINT };
				const ECOLOR_FORMAT written = storageFormats[kind];
				CVulkanTexture** const storage = NullViews.Storage[kind];
				storage[VK_IMAGE_VIEW_TYPE_2D] = new CVulkanTexture(Context, *this, texel, written, false, discard, 1, true);
				storage[VK_IMAGE_VIEW_TYPE_2D_ARRAY] = new CVulkanTexture(Context, *this, texel, written, false, discard, 2, true);
				storage[VK_IMAGE_VIEW_TYPE_3D] = new CVulkanTexture(Context, *this, volume, written, discard, 1);
				if (!cmd)
					cmd = beginUpload();
				for (u32 i = 0; i < SVulkanNullTextures::Count; ++i)
				{
					if (!storage[i])
						continue;
					if (cmd && storage[i]->hasDeviceResource() && storage[i]->isUnorderedAccess())
					{
						// Where it stays: contexts on other threads only read the layout.
						storage[i]->transitionTo(cmd, VK_IMAGE_LAYOUT_GENERAL);
					}
					else
					{
						storage[i]->drop();
						storage[i] = nullptr;
					}
				}
			}
			if (cmd)
				endUploadAndWait(cmd);
			if (!NullViews.getSampled(VK_IMAGE_VIEW_TYPE_2D, SVulkanSpirvImage::ETK_FLOAT))
				return false;
			if (Compute)
				Compute->setNullTextures(&NullViews);
			return true;
		}

		// One pipeline layout for all 24 built-in materials: they declare the same two sets, so
		// nothing is gained by giving each its own, and a shared one keeps the pipeline key's
		// PipelineLayoutHash constant across every draw.
		bool CVulkanDriver::createDescriptorLayouts()
		{
			// Both binding tables are fixed and hand-written; see CVulkanMaterialRenderer.h for why
			// they are not reflected out of the SPIR-V.
			u32 textureBindingCount = 0;
			const VkDescriptorSetLayoutBinding* textureBindings =
				getVulkanMaterialTextureBindings(textureBindingCount);
			MaterialTextureSetLayout = LayoutCache.getOrCreateDescriptorSetLayout(Context,
				textureBindings, textureBindingCount);

			u32 uniformBindingCount = 0;
			const VkDescriptorSetLayoutBinding* uniformBindings =
				getVulkanDriverUniformBindings(uniformBindingCount);
			DriverUniformSetLayout = LayoutCache.getOrCreateDescriptorSetLayout(Context,
				uniformBindings, uniformBindingCount);

			// Sets 1..3 are declared but empty: a VkPipelineLayout is indexed by set number and
			// cannot skip one, and those three are only used by layouts of user shaders.
			EmptySetLayout = LayoutCache.getOrCreateDescriptorSetLayout(Context, nullptr, 0);

			if (!MaterialTextureSetLayout || !DriverUniformSetLayout || !EmptySetLayout ||
				(Context.HasBindless && !createBindlessLayouts()))
				return false;

			VkDescriptorSetLayout setLayouts[DriverDescriptorSet + 1];
			setLayouts[VulkanMaterialTextureSet] = MaterialTextureSetLayout;
			for (u32 i = 1; i < DriverDescriptorSet; ++i)
				setLayouts[i] = EmptySetLayout;
			setLayouts[DriverDescriptorSet] = DriverUniformSetLayout;

			BuiltInPipelineLayout = LayoutCache.getOrCreatePipelineLayout(Context, setLayouts,
				DriverDescriptorSet + 1);
			return BuiltInPipelineLayout != VK_NULL_HANDLE;
		}

		bool CVulkanDriver::createBuiltInMaterialRenderers()
		{
			// The factory hands back one reference per renderer, in E_MATERIAL_TYPE order, with the
			// SPIR-V modules borrowed from ShaderModules -- which therefore has to outlive them.
			std::vector<CVulkanMaterialRenderer*> renderers;
			if (!createVulkanBuiltInMaterialRenderers(Context, ShaderModules, renderers))
				return false;

			// Registration order is E_MATERIAL_TYPE order, so the index a renderer lands at must be
			// its own type -- SMaterial::MaterialType is used directly as the registry index.
			for (size_t i = 0; i < renderers.size(); ++i)
			{
				const s32 index = addMaterialRenderer(renderers[i], nullptr);
				renderers[i]->drop(); // addMaterialRenderer() grabbed it

				if (index != static_cast<s32>(i))
				{
					os::Printer::log("CVulkanDriver: built-in material renderer index out of step "
						"with E_MATERIAL_TYPE", ELL_ERROR);
					// Whatever is left in the vector was never registered; drop it here.
					for (size_t r = i + 1; r < renderers.size(); ++r)
						renderers[r]->drop();
					return false;
				}
			}
			return true;
		}

		s32 CVulkanDriver::addMaterialRenderer(IMaterialRenderer* renderer, const c8* name)
		{
			const s32 index = CNullDriver::addMaterialRenderer(renderer, name);
			if (index < 0)
				return index;

			// A renderer this driver did not build leaves a null hole in both tables: still reachable
			// through getMaterialRenderer(), but bindDrawState() can get no shader modules out of it.
			// Same lock as MaterialRenderers, as on D3D12: ShaderManager registers from several threads.
			std::lock_guard<std::shared_mutex> lock(shaderArrayLock);
			NativeRenderers.resize(MaterialRenderers.size(), nullptr);
			UserRenderers.resize(MaterialRenderers.size(), nullptr);
			ComputeRenderers.resize(MaterialRenderers.size(), nullptr);
			UserLayouts.resize(MaterialRenderers.size());
			NativeRenderers[index] = dynamic_cast<CVulkanMaterialRenderer*>(renderer);
			UserRenderers[index] = dynamic_cast<CVulkanUserMaterial*>(renderer);
			ComputeRenderers[index] = dynamic_cast<CVulkanComputeMaterial*>(renderer);
			return index;
		}

		// The three lookups read the ResourceOwner's tables: on a deferred context they are the
		// immediate driver's, always up to date, including a material registered after the context
		// was created.
		CVulkanComputeMaterial* CVulkanDriver::getComputeMaterial(s32 index) const
		{
			std::shared_lock<std::shared_mutex> lock(ResourceOwner->shaderArrayLock);
			const std::vector<CVulkanComputeMaterial*>& table = ResourceOwner->ComputeRenderers;
			if (index < 0 || static_cast<size_t>(index) >= table.size())
				return nullptr;
			return table[index];
		}

		CVulkanComputeMaterial* CVulkanDriver::getDispatchMaterial() const
		{
			CVulkanComputeMaterial* const material = getComputeMaterial(Material.MaterialType);
			return material && !material->Rays ? material : nullptr;
		}

		CVulkanMaterialRenderer* CVulkanDriver::getNativeRenderer(s32 index) const
		{
			std::shared_lock<std::shared_mutex> lock(ResourceOwner->shaderArrayLock);
			const std::vector<CVulkanMaterialRenderer*>& table = ResourceOwner->NativeRenderers;
			if (index < 0 || static_cast<size_t>(index) >= table.size())
				return nullptr;
			return table[index];
		}

		CVulkanUserMaterial* CVulkanDriver::getUserMaterial(s32 index) const
		{
			std::shared_lock<std::shared_mutex> lock(ResourceOwner->shaderArrayLock);
			const std::vector<CVulkanUserMaterial*>& table = ResourceOwner->UserRenderers;
			if (index < 0 || static_cast<size_t>(index) >= table.size())
				return nullptr;
			return table[index];
		}

		CVulkanDriver::SVulkanUserLayout CVulkanDriver::getUserLayout(s32 index) const
		{
			std::shared_lock<std::shared_mutex> lock(ResourceOwner->shaderArrayLock);
			const std::vector<SVulkanUserLayout>& table = ResourceOwner->UserLayouts;
			if (index < 0 || static_cast<size_t>(index) >= table.size())
				return SVulkanUserLayout();
			return table[index];
		}

		bool CVulkanDriver::createInstance()
		{
			u32 count = 0;
			vk::EnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
			std::vector<VkExtensionProperties> available(count);
			if (count)
				vk::EnumerateInstanceExtensionProperties(nullptr, &count, available.data());

			std::vector<const c8*> extensions;
			for (size_t i = 0; i < sizeof(kRequiredInstanceExtensions) / sizeof(kRequiredInstanceExtensions[0]); ++i)
			{
				if (!hasExtension(available, kRequiredInstanceExtensions[i]))
				{
					os::Printer::log("CVulkanDriver: missing instance extension",
						kRequiredInstanceExtensions[i], ELL_ERROR);
					return false;
				}
				extensions.push_back(kRequiredInstanceExtensions[i]);
			}
			HasSwapchainColorSpaceExtension = hasExtension(available, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
			if (HasSwapchainColorSpaceExtension)
				extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);

			std::vector<const c8*> layers;
#ifdef _IRR_VULKAN_DEBUG_LAYER_
			u32 layerCount = 0;
			vk::EnumerateInstanceLayerProperties(&layerCount, nullptr);
			std::vector<VkLayerProperties> availableLayers(layerCount);
			if (layerCount)
				vk::EnumerateInstanceLayerProperties(&layerCount, availableLayers.data());

			if (hasLayer(availableLayers, kValidationLayerName))
				layers.push_back(kValidationLayerName);
			else
				os::Printer::log("CVulkanDriver: VK_LAYER_KHRONOS_validation not installed, "
					"running without validation", ELL_INFORMATION);

#endif
			// The loader implements it even when no layer is present. In every build: the labels of
			// beginDebugEvent() are for capture tools, which rarely look at a debug one.
			DebugUtilsEnabled = hasExtension(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
			if (DebugUtilsEnabled)
				extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

			VkApplicationInfo appInfo = {};
			appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
			appInfo.pApplicationName = "Irrlicht";
			appInfo.pEngineName = "Irrlicht Engine";
			// 1.2 rather than 1.3: dynamic rendering is taken as an extension so the driver also
			// runs on 1.2 implementations that expose it.
			appInfo.apiVersion = VK_API_VERSION_1_2;

			VkInstanceCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
			info.pApplicationInfo = &appInfo;
			info.enabledExtensionCount = static_cast<u32>(extensions.size());
			info.ppEnabledExtensionNames = extensions.data();
			info.enabledLayerCount = static_cast<u32>(layers.size());
			info.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

#ifdef _IRR_VULKAN_DEBUG_LAYER_
			// Chained here as well as created standalone below: a messenger made after the fact
			// cannot report anything vkCreateInstance itself complained about.
			VkDebugUtilsMessengerCreateInfoEXT messengerInfo = {};
			if (DebugUtilsEnabled)
			{
				fillDebugMessengerInfo(messengerInfo);
				info.pNext = &messengerInfo;
			}
#endif

			return !vulkanFailed("CVulkanDriver: vkCreateInstance",
				vk::CreateInstance(&info, nullptr, &Instance));
		}

		void CVulkanDriver::createDebugMessenger()
		{
#ifdef _IRR_VULKAN_DEBUG_LAYER_
			if (!DebugUtilsEnabled || !vk::CreateDebugUtilsMessengerEXT)
				return;

			VkDebugUtilsMessengerCreateInfoEXT info = {};
			fillDebugMessengerInfo(info);
			// Not fatal: losing the messenger costs diagnostics, not correctness.
			vulkanFailed("CVulkanDriver: vkCreateDebugUtilsMessengerEXT",
				vk::CreateDebugUtilsMessengerEXT(Instance, &info, nullptr, &DebugMessenger));
#endif
		}

		bool CVulkanDriver::createSurface(HWND hwnd)
		{
#ifdef VK_USE_PLATFORM_WIN32_KHR
			VkWin32SurfaceCreateInfoKHR info = {};
			info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
			info.hinstance = (HINSTANCE)GetModuleHandle(nullptr);
			info.hwnd = hwnd;
			return !vulkanFailed("CVulkanDriver: vkCreateWin32SurfaceKHR",
				vk::CreateWin32SurfaceKHR(Instance, &info, nullptr, &Surface));
#else
			os::Printer::log("CVulkanDriver: no surface backend for this platform", ELL_ERROR);
			return false;
#endif
		}

		bool CVulkanDriver::pickPhysicalDevice()
		{
			u32 count = 0;
			vk::EnumeratePhysicalDevices(Instance, &count, nullptr);
			if (!count)
			{
				os::Printer::log("CVulkanDriver: no Vulkan physical device", ELL_ERROR);
				return false;
			}
			std::vector<VkPhysicalDevice> devices(count);
			vk::EnumeratePhysicalDevices(Instance, &count, devices.data());

			VkPhysicalDevice fallback = VK_NULL_HANDLE;
			u32 fallbackFamily = 0;
			u32 fallbackTimestampValidBits = 0;

			for (size_t i = 0; i < devices.size(); ++i)
			{
				u32 extCount = 0;
				vk::EnumerateDeviceExtensionProperties(devices[i], nullptr, &extCount, nullptr);
				std::vector<VkExtensionProperties> available(extCount);
				if (extCount)
					vk::EnumerateDeviceExtensionProperties(devices[i], nullptr, &extCount, available.data());

				bool ok = true;
				for (size_t e = 0; e < sizeof(kRequiredDeviceExtensions) / sizeof(kRequiredDeviceExtensions[0]); ++e)
					ok = ok && hasExtension(available, kRequiredDeviceExtensions[e]);
				if (!ok)
					continue;

				u32 familyCount = 0;
				vk::GetPhysicalDeviceQueueFamilyProperties(devices[i], &familyCount, nullptr);
				std::vector<VkQueueFamilyProperties> families(familyCount);
				vk::GetPhysicalDeviceQueueFamilyProperties(devices[i], &familyCount, families.data());

				for (u32 f = 0; f < familyCount; ++f)
				{
					if (!(families[f].queueFlags & VK_QUEUE_GRAPHICS_BIT))
						continue;
					VkBool32 present = VK_FALSE;
					vk::GetPhysicalDeviceSurfaceSupportKHR(devices[i], f, Surface, &present);
					if (!present)
						continue;

					VkPhysicalDeviceProperties props = {};
					vk::GetPhysicalDeviceProperties(devices[i], &props);
					// Prefer a discrete GPU, but keep the first workable device so an integrated
					// or software implementation is still used rather than failing outright.
					if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
					{
						Context.PhysicalDevice = devices[i];
						Context.GraphicsQueueFamily = f;
						Context.GraphicsQueueTimestampValidBits = families[f].timestampValidBits;
						Context.DeviceProperties = props;
						vk::GetPhysicalDeviceMemoryProperties(devices[i], &Context.MemoryProperties);
						return true;
					}
					if (fallback == VK_NULL_HANDLE)
					{
						fallback = devices[i];
						fallbackFamily = f;
						fallbackTimestampValidBits = families[f].timestampValidBits;
					}
					break;
				}
			}

			if (fallback == VK_NULL_HANDLE)
			{
				os::Printer::log("CVulkanDriver: no device with graphics+present and the "
					"required extensions", ELL_ERROR);
				return false;
			}

			Context.PhysicalDevice = fallback;
			Context.GraphicsQueueFamily = fallbackFamily;
			Context.GraphicsQueueTimestampValidBits = fallbackTimestampValidBits;
			vk::GetPhysicalDeviceProperties(fallback, &Context.DeviceProperties);
			vk::GetPhysicalDeviceMemoryProperties(fallback, &Context.MemoryProperties);
			return true;
		}

		bool CVulkanDriver::createLogicalDevice()
		{
			VkPhysicalDeviceFeatures features = {};
			VkPhysicalDeviceFeatures supported = {};
			vk::GetPhysicalDeviceFeatures(Context.PhysicalDevice, &supported);
			features.samplerAnisotropy = supported.samplerAnisotropy;
			features.imageCubeArray = supported.imageCubeArray;
			Context.HasCubeArrays = supported.imageCubeArray == VK_TRUE;
			// What HLSL takes for granted or D3D11 offers as an option: 64 bit types, clip and cull
			// distances, per-sample shading, indexed resource arrays, Gather with offsets.
			features.shaderFloat64 = supported.shaderFloat64;
			features.shaderInt64 = supported.shaderInt64;
			features.shaderInt16 = supported.shaderInt16;
			features.shaderClipDistance = supported.shaderClipDistance;
			features.shaderCullDistance = supported.shaderCullDistance;
			features.sampleRateShading = supported.sampleRateShading;
			features.shaderImageGatherExtended = supported.shaderImageGatherExtended;
			features.shaderUniformBufferArrayDynamicIndexing = supported.shaderUniformBufferArrayDynamicIndexing;
			features.shaderSampledImageArrayDynamicIndexing = supported.shaderSampledImageArrayDynamicIndexing;
			features.shaderStorageBufferArrayDynamicIndexing = supported.shaderStorageBufferArrayDynamicIndexing;
			features.shaderStorageImageArrayDynamicIndexing = supported.shaderStorageImageArrayDynamicIndexing;
			features.shaderTessellationAndGeometryPointSize = supported.shaderTessellationAndGeometryPointSize;
			features.fullDrawIndexUint32 = supported.fullDrawIndexUint32;
			features.wideLines = supported.wideLines;
			// An RWTexture2D<float4> names no format: the texture bound decides, as on D3D.
			features.shaderStorageImageExtendedFormats = supported.shaderStorageImageExtendedFormats;
			features.shaderStorageImageReadWithoutFormat = supported.shaderStorageImageReadWithoutFormat;
			features.shaderStorageImageWriteWithoutFormat = supported.shaderStorageImageWriteWithoutFormat;
			Context.HasFormatlessStorage = supported.shaderStorageImageReadWithoutFormat == VK_TRUE &&
				supported.shaderStorageImageWriteWithoutFormat == VK_TRUE;
			DriverAttributes->setAttribute("ShaderFloat64", supported.shaderFloat64 == VK_TRUE);
			DriverAttributes->setAttribute("ShaderInt64", supported.shaderInt64 == VK_TRUE);
			DriverAttributes->setAttribute("ShaderInt16", supported.shaderInt16 == VK_TRUE);
			features.fillModeNonSolid = supported.fillModeNonSolid;   // SMaterial::Wireframe
			// Block-compressed textures (.dds DXT1-5 / BC6 / BC7): optional in Vulkan, and without it
			// sampling a BC image is undefined. Every desktop driver offers it.
			features.textureCompressionBC = supported.textureCompressionBC;
			if (!supported.textureCompressionBC)
				os::Printer::log("CVulkanDriver: the device has no BC texture compression, compressed "
					".dds textures will not load", ELL_WARNING);
			features.depthBiasClamp = supported.depthBiasClamp;
			Context.HasDepthBiasClamp = supported.depthBiasClamp == VK_TRUE;
			features.depthClamp = supported.depthClamp;
			Context.HasDepthClamp = supported.depthClamp == VK_TRUE;
			features.depthBounds = supported.depthBounds;
			Context.HasDepthBounds = supported.depthBounds == VK_TRUE;
			// Both are user-shader territory: no built-in material declares either stage.
			features.geometryShader = supported.geometryShader;
			features.tessellationShader = supported.tessellationShader;
			Context.HasTessellation = supported.tessellationShader == VK_TRUE;
			HasGeometryShader = supported.geometryShader == VK_TRUE;
			// Exact sample counts for getOcclusionQueryResult(), which callers scale intensities by.
			features.occlusionQueryPrecise = supported.occlusionQueryPrecise;
			HasPreciseOcclusionQuery = supported.occlusionQueryPrecise == VK_TRUE;
			// Indirect draws/dispatches read their arguments from a buffer a compute shader wrote.
			features.drawIndirectFirstInstance = supported.drawIndirectFirstInstance;
			Context.HasIndirectFirstInstance = supported.drawIndirectFirstInstance == VK_TRUE;
			features.multiDrawIndirect = supported.multiDrawIndirect;
			Context.HasMultiDrawIndirect = supported.multiDrawIndirect == VK_TRUE;
			// D3D bounds-checks every buffer access: an append past capacity is dropped while the
			// counter still advances, which callers use to detect overflow. robustBufferAccess is
			// the Vulkan feature that gives the same guarantee (core, always supported).
			features.robustBufferAccess = supported.robustBufferAccess;
			// Per-attachment blend state on an MRT draw, what the IRenderTarget blend fields of
			// setRenderTarget(array) describe. Every desktop device has it; without it the pipeline
			// cache keeps one state for every attachment and the overrides are ignored.
			features.independentBlend = supported.independentBlend;
			Context.HasIndependentBlend = supported.independentBlend == VK_TRUE;
			// The D3D11.x material state (doc/d3d11-feature-api.md): every one optional per the spec,
			// present on every desktop device, reported through queryFeature() when absent.
			features.logicOp = supported.logicOp;
			Context.HasLogicOp = supported.logicOp == VK_TRUE;
			features.dualSrcBlend = supported.dualSrcBlend;
			Context.HasDualSrcBlend = supported.dualSrcBlend == VK_TRUE;
			features.multiViewport = supported.multiViewport;
			Context.HasMultiViewport = supported.multiViewport == VK_TRUE;
			features.pipelineStatisticsQuery = supported.pipelineStatisticsQuery;
			Context.HasPipelineStatistics = supported.pipelineStatisticsQuery == VK_TRUE;
			// Storage buffers and images a graphics stage writes: the pixel stage for
			// bindPixelShaderBuffer()/bindPixelShaderTexture(), the others as D3D11.1 allows.
			features.fragmentStoresAndAtomics = supported.fragmentStoresAndAtomics;
			features.vertexPipelineStoresAndAtomics = supported.vertexPipelineStoresAndAtomics;
			Context.HasFragmentStores = supported.fragmentStoresAndAtomics == VK_TRUE;
			// Tiled textures: sparse binding plus 2D residency, and the two flags that make a
			// non-resident read defined (D3D tier 2) and visible to the shader.
			features.sparseBinding = supported.sparseBinding;
			features.sparseResidencyImage2D = supported.sparseResidencyImage2D;
			features.sparseResidencyAliased = supported.sparseResidencyAliased;
			features.shaderResourceResidency = supported.shaderResourceResidency;
			// The mappings change on the graphics queue, which has to be able to.
			u32 familyCount = 0;
			vk::GetPhysicalDeviceQueueFamilyProperties(Context.PhysicalDevice, &familyCount, nullptr);
			std::vector<VkQueueFamilyProperties> families(familyCount);
			vk::GetPhysicalDeviceQueueFamilyProperties(Context.PhysicalDevice, &familyCount, families.data());
			Context.HasSparseResidency = supported.sparseBinding == VK_TRUE && supported.sparseResidencyImage2D == VK_TRUE &&
				supported.sparseResidencyAliased == VK_TRUE &&
				(families[Context.GraphicsQueueFamily].queueFlags & VK_QUEUE_SPARSE_BINDING_BIT) != 0;
			Context.HasShaderResourceResidency = supported.shaderResourceResidency == VK_TRUE;
			Context.HasSparseResidencyStrict = Context.DeviceProperties.sparseProperties.residencyNonResidentStrict == VK_TRUE;

			// Must be enabled explicitly even when the extension is present, or CmdBeginRendering
			// is undefined behaviour.
			VkPhysicalDeviceDynamicRenderingFeatures dynamicRendering = {};
			dynamicRendering.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
			dynamicRendering.dynamicRendering = VK_TRUE;

			// The optional extensions on top of the required list.
			const u32 requiredCount = sizeof(kRequiredDeviceExtensions) / sizeof(kRequiredDeviceExtensions[0]);
			std::vector<const c8*> extensions(kRequiredDeviceExtensions, kRequiredDeviceExtensions + requiredCount);
			u32 availableCount = 0;
			vk::EnumerateDeviceExtensionProperties(Context.PhysicalDevice, nullptr, &availableCount, nullptr);
			std::vector<VkExtensionProperties> available(availableCount);
			if (availableCount)
				vk::EnumerateDeviceExtensionProperties(Context.PhysicalDevice, nullptr, &availableCount, available.data());

			// VK_EXT_transform_feedback carries the stream-output path (setStreamOutputBuffer() and the
			// vertexTypeOut of a geometry material). Asked for when the device offers both the
			// extension and its feature; desktop drivers do, a mobile one may not.
			VkPhysicalDeviceTransformFeedbackFeaturesEXT transformFeedback = {};
			transformFeedback.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT;
			TransformFeedbackEnabled = false;
			if (hasExtension(available, VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME) && vk::GetPhysicalDeviceFeatures2)
			{
				VkPhysicalDeviceTransformFeedbackFeaturesEXT query = {};
				query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_FEATURES_EXT;
				VkPhysicalDeviceFeatures2 features2 = {};
				features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
				features2.pNext = &query;
				vk::GetPhysicalDeviceFeatures2(Context.PhysicalDevice, &features2);
				if (query.transformFeedback)
				{
					transformFeedback.transformFeedback = VK_TRUE;
					transformFeedback.geometryStreams = query.geometryStreams;
					VkPhysicalDeviceTransformFeedbackPropertiesEXT limits = {};
					limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TRANSFORM_FEEDBACK_PROPERTIES_EXT;
					VkPhysicalDeviceProperties2 properties2 = {};
					properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
					properties2.pNext = &limits;
					if (vk::GetPhysicalDeviceProperties2)
						vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
					Context.HasStreamOutputBuffers = query.geometryStreams && limits.transformFeedbackQueries &&
						limits.maxTransformFeedbackBuffers >= 4 && limits.maxTransformFeedbackStreams >= 4;
					extensions.push_back(VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME);
					TransformFeedbackEnabled = true;
				}
			}
			if (TransformFeedbackEnabled)
				dynamicRendering.pNext = &transformFeedback;
			else
				os::Printer::log("CVulkanDriver: VK_EXT_transform_feedback unavailable, stream output "
					"(setStreamOutputBuffer) is disabled on this device", ELL_INFORMATION);

			// The pNext chain grows from here; `tail` is the last structure appended.
			void** tail = TransformFeedbackEnabled ? &transformFeedback.pNext : &dynamicRendering.pNext;
			auto chain = [&tail](void* next, void** nextsPNext)
			{
				*tail = next;
				tail = nextsPNext;
			};

			// Extension-only features: present means usable.
			if (hasExtension(available, VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME))
			{
				extensions.push_back(VK_EXT_CONSERVATIVE_RASTERIZATION_EXTENSION_NAME);
				Context.HasConservativeRaster = true;
			}
			if (hasExtension(available, VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME) && vk::GetPhysicalDeviceProperties2 &&
				Context.DeviceProperties.limits.standardSampleLocations)
			{
				extensions.push_back(VK_EXT_SAMPLE_LOCATIONS_EXTENSION_NAME);
				VkPhysicalDeviceSampleLocationsPropertiesEXT locations = {};
				locations.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLE_LOCATIONS_PROPERTIES_EXT;
				VkPhysicalDeviceProperties2 properties2 = {};
				properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
				properties2.pNext = &locations;
				vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
				Context.SampleLocationCounts = locations.sampleLocationSampleCounts &
					(VK_SAMPLE_COUNT_2_BIT | VK_SAMPLE_COUNT_4_BIT | VK_SAMPLE_COUNT_8_BIT | VK_SAMPLE_COUNT_16_BIT);
				SamplePositionCounts = Context.SampleLocationCounts;
			}
			if (hasExtension(available, VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME))
			{
				extensions.push_back(VK_EXT_SHADER_STENCIL_EXPORT_EXTENSION_NAME);
				Context.HasStencilExport = true;
			}

			if (hasExtension(available, VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME))
			{
				extensions.push_back(VK_EXT_SHADER_VIEWPORT_INDEX_LAYER_EXTENSION_NAME);
				Context.HasLayerFromVertexShader = true;
			}

			if (hasExtension(available, VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME))
			{
				extensions.push_back(VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME);
				Context.HasMirrorClamp = true;
			}
			if (hasExtension(available, VK_EXT_HDR_METADATA_EXTENSION_NAME))
			{
				extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
				Context.HasHdrMetadata = true;
			}
			if (hasExtension(available, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) && vk::GetPhysicalDeviceMemoryProperties2)
			{
				extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
				Context.HasMemoryBudget = true;
			}

			if (hasExtension(available, VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME))
				extensions.push_back(VK_KHR_DRAW_INDIRECT_COUNT_EXTENSION_NAME);

			// Extensions with a feature structure that has to be queried and then enabled.
			VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT divisor = {};
			divisor.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT;
			VkPhysicalDeviceShaderDrawParametersFeatures drawParameters = {};
			drawParameters.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
			VkPhysicalDeviceCustomBorderColorFeaturesEXT customBorder = {};
			customBorder.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT;
			VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlock = {};
			interlock.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
			VkPhysicalDeviceConditionalRenderingFeaturesEXT conditional = {};
			conditional.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT;
			VkPhysicalDeviceScalarBlockLayoutFeatures scalarLayout = {};
			scalarLayout.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES;
			VkPhysicalDeviceFragmentShadingRateFeaturesKHR shadingRate = {};
			shadingRate.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
			VkPhysicalDeviceSamplerFilterMinmaxProperties minmaxProperties = {};
			minmaxProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_FILTER_MINMAX_PROPERTIES;
			if (vk::GetPhysicalDeviceFeatures2)
			{
				VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlockQuery = {};
				interlockQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
				VkPhysicalDeviceConditionalRenderingFeaturesEXT conditionalQuery = {};
				conditionalQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CONDITIONAL_RENDERING_FEATURES_EXT;
				VkPhysicalDeviceCustomBorderColorFeaturesEXT borderQuery = {};
				borderQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT;
				interlockQuery.pNext = &conditionalQuery;
				conditionalQuery.pNext = &borderQuery;
				VkPhysicalDeviceScalarBlockLayoutFeatures scalarQuery = {};
				scalarQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES;
				borderQuery.pNext = &scalarQuery;
				VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT divisorQuery = {};
				divisorQuery.sType = divisor.sType;
				scalarQuery.pNext = &divisorQuery;
				VkPhysicalDeviceShaderDrawParametersFeatures drawParametersQuery = {};
				drawParametersQuery.sType = drawParameters.sType;
				divisorQuery.pNext = &drawParametersQuery;
				VkPhysicalDeviceFragmentShadingRateFeaturesKHR shadingRateQuery = {};
				shadingRateQuery.sType = shadingRate.sType;
				drawParametersQuery.pNext = &shadingRateQuery;
				VkPhysicalDeviceFeatures2 features2 = {};
				features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
				features2.pNext = &interlockQuery;
				vk::GetPhysicalDeviceFeatures2(Context.PhysicalDevice, &features2);

				if (hasExtension(available, VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME) &&
					divisorQuery.vertexAttributeInstanceRateDivisor)
				{
					divisor.vertexAttributeInstanceRateDivisor = VK_TRUE;
					extensions.push_back(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME);
					chain(&divisor, &divisor.pNext);
					Context.HasInstanceDivisor = true;
				}
				if (Context.DeviceProperties.apiVersion >= VK_API_VERSION_1_1 && drawParametersQuery.shaderDrawParameters)
				{
					drawParameters.shaderDrawParameters = VK_TRUE;
					chain(&drawParameters, &drawParameters.pNext);
					Context.HasDrawParameters = true;
				}
				// On a 1.1 device it would need VK_KHR_create_renderpass2 as well.
				if (hasExtension(available, VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME) && Context.DeviceProperties.apiVersion >= VK_API_VERSION_1_2 &&
					shadingRateQuery.pipelineFragmentShadingRate && vk::GetPhysicalDeviceFragmentShadingRatesKHR && vk::GetPhysicalDeviceProperties2)
				{
					shadingRate.pipelineFragmentShadingRate = VK_TRUE;
					extensions.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
					chain(&shadingRate, &shadingRate.pNext);
					readShadingRates(shadingRateQuery.attachmentFragmentShadingRate == VK_TRUE);
					shadingRate.attachmentFragmentShadingRate = Context.HasShadingRateImages ? VK_TRUE : VK_FALSE;
				}
				// ROVs: pixel interlock is what RasterizerOrdered* compile to.
				if (hasExtension(available, VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME) &&
					interlockQuery.fragmentShaderPixelInterlock)
				{
					interlock.fragmentShaderPixelInterlock = VK_TRUE;
					extensions.push_back(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME);
					chain(&interlock, &interlock.pNext);
					Context.HasFragmentShaderInterlock = true;
				}
				// Predication.
				if (hasExtension(available, VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME) &&
					conditionalQuery.conditionalRendering)
				{
					conditional.conditionalRendering = VK_TRUE;
					extensions.push_back(VK_EXT_CONDITIONAL_RENDERING_EXTENSION_NAME);
					chain(&conditional, &conditional.pNext);
					Context.HasConditionalRendering = true;
				}
				// The offsets D3D packing gives (a float3 across a register in a structured buffer, a member
				// behind the last array element) are only valid with it. A 1.2 feature, or the extension.
				const bool scalarCore = Context.DeviceProperties.apiVersion >= VK_API_VERSION_1_2;
				if (scalarQuery.scalarBlockLayout && (scalarCore || hasExtension(available, VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME)))
				{
					scalarLayout.scalarBlockLayout = VK_TRUE;
					if (!scalarCore)
						extensions.push_back(VK_EXT_SCALAR_BLOCK_LAYOUT_EXTENSION_NAME);
					chain(&scalarLayout, &scalarLayout.pNext);
					Context.HasScalarBlockLayout = true;
				}
				// SMaterialLayer::BorderColor. Without a format in the sampler, since one serves any texture.
				if (hasExtension(available, VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME) && vk::GetPhysicalDeviceProperties2 &&
					borderQuery.customBorderColors && borderQuery.customBorderColorWithoutFormat)
				{
					customBorder.customBorderColors = VK_TRUE;
					customBorder.customBorderColorWithoutFormat = VK_TRUE;
					extensions.push_back(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME);
					chain(&customBorder, &customBorder.pNext);
					VkPhysicalDeviceCustomBorderColorPropertiesEXT border = {};
					border.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_PROPERTIES_EXT;
					VkPhysicalDeviceProperties2 properties2 = {};
					properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
					properties2.pNext = &border;
					vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
					Context.MaxCustomBorderSamplers = border.maxCustomBorderColorSamplers;
				}
			}
			// 16 bit types, wave intrinsics on them and on 64 bit ones, packed dot products: whatever there is
			// of it, for precompiled SPIR-V as well.
			const u32 apiVersion = core::min_(Context.DeviceProperties.apiVersion, (u32)VK_API_VERSION_1_2);
			VkPhysicalDevice16BitStorageFeatures storage16 = {};
			storage16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
			VkPhysicalDeviceShaderFloat16Int8Features float16 = {};
			float16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;
			VkPhysicalDeviceShaderSubgroupExtendedTypesFeatures subgroupTypes = {};
			subgroupTypes.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES;
			VkPhysicalDeviceShaderIntegerDotProductFeatures dotProduct = {};
			dotProduct.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_INTEGER_DOT_PRODUCT_FEATURES;
			// What orders the graphics and the compute queue, and the devices that share a texture.
			VkPhysicalDeviceTimelineSemaphoreFeatures timeline = {};
			timeline.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
			VkPhysicalDeviceMeshShaderFeaturesEXT meshShader = {};
			meshShader.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
			VkPhysicalDeviceMultiviewFeatures multiview = {};
			multiview.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES;
			SViewSupport views;
			VkPhysicalDeviceDescriptorIndexingFeatures indexing = {};
			indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
			VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationStructure = {};
			accelerationStructure.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
			VkPhysicalDeviceRayQueryFeaturesKHR rayQuery = {};
			rayQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
			VkPhysicalDeviceRayTracingPipelineFeaturesKHR rayPipeline = {};
			rayPipeline.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
			VkPhysicalDeviceMaintenance5FeaturesKHR maintenance5 = {};
			maintenance5.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR;
			VkPhysicalDeviceBufferDeviceAddressFeatures bufferAddress = {};
			bufferAddress.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
			if (apiVersion >= VK_API_VERSION_1_1 && vk::GetPhysicalDeviceFeatures2 && vk::GetPhysicalDeviceProperties2)
			{
				// A structure is only known to the device with the extension that brought it.
				auto offered = [&](const c8* extension, u32 coreVersion)
				{
					if (apiVersion >= coreVersion)
						return true;
					if (!hasExtension(available, extension))
						return false;
					extensions.push_back(extension);
					return true;
				};
				VkPhysicalDeviceFeatures2 features2 = {};
				features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
				features2.pNext = &storage16;
				chain(&storage16, &storage16.pNext);
				chain(&multiview, &multiview.pNext);
				if (offered(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME, VK_API_VERSION_1_2))
					chain(&float16, &float16.pNext);
				if (offered(VK_KHR_SHADER_SUBGROUP_EXTENDED_TYPES_EXTENSION_NAME, VK_API_VERSION_1_2))
					chain(&subgroupTypes, &subgroupTypes.pNext);
				if (offered(VK_KHR_SHADER_INTEGER_DOT_PRODUCT_EXTENSION_NAME, VK_API_VERSION_1_3))
					chain(&dotProduct, &dotProduct.pNext);
				if (offered(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, VK_API_VERSION_1_2))
					chain(&timeline, &timeline.pNext);
				if (offered(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME, VK_API_VERSION_1_2))
					chain(&indexing, &indexing.pNext);
				// HLSL has no output for the size of a point. Only with this one is that a size of 1.
				if (hasExtension(available, VK_KHR_MAINTENANCE_5_EXTENSION_NAME))
				{
					extensions.push_back(VK_KHR_MAINTENANCE_5_EXTENSION_NAME);
					chain(&maintenance5, &maintenance5.pNext);
				}
				// Fills in what is supported, and that is what gets enabled.
				vk::GetPhysicalDeviceFeatures2(Context.PhysicalDevice, &features2);
#ifdef VK_USE_PLATFORM_WIN32_KHR
				if (timeline.timelineSemaphore && apiVersion >= VK_API_VERSION_1_2 && vk::GetPhysicalDeviceImageFormatProperties2 &&
					hasExtension(available, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME) &&
					hasExtension(available, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME))
				{
					extensions.push_back(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
					extensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME);
					Context.HasSharedTextures = true;
				}
#endif

				VkPhysicalDeviceSubgroupProperties subgroup = {};
				subgroup.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
				VkPhysicalDeviceMultiviewProperties viewLimits = {};
				viewLimits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_PROPERTIES;
				subgroup.pNext = &viewLimits;
				VkPhysicalDeviceDescriptorIndexingProperties indexingLimits = {};
				indexingLimits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES;
				if (indexing.runtimeDescriptorArray)
					viewLimits.pNext = &indexingLimits;
				VkPhysicalDeviceProperties2 properties2 = {};
				properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
				properties2.pNext = &subgroup;
				vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
				Context.HasBindless = hasBindlessLimits(indexing, indexingLimits, Context.DeviceProperties.limits.maxBoundDescriptorSets);
				const VkSubgroupFeatureFlags operations = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT |
					VK_SUBGROUP_FEATURE_ARITHMETIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT |
					VK_SUBGROUP_FEATURE_QUAD_BIT;
				const VkShaderStageFlags stages = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
				SVulkanHlslTarget& target = Context.HlslTarget;
				target.Waves = Params.PreferShaderModel6 && (subgroup.supportedOperations & operations) == operations &&
					(subgroup.supportedStages & stages) == stages;
				if (target.Waves)
				{
					target.Environment = apiVersion >= VK_API_VERSION_1_2 ? 12 : 11;
					// 6.4 brought the dot products of packed bytes, 6.5 wants operations few devices have.
					target.Model = dotProduct.shaderIntegerDotProduct ? 4 : 2;
					target.Native16Bit = supported.shaderInt16 && float16.shaderFloat16 &&
						storage16.storageBuffer16BitAccess && storage16.uniformAndStorageBuffer16BitAccess;
					target.StageIO16 = storage16.storageInputOutput16 == VK_TRUE;
					os::Printer::log("CVulkanDriver: user shaders compile as shader model 6", core::stringc(target.Model).c_str(), ELL_INFORMATION);
					// SV_ViewID came with shader model 6.1.
					if (multiview.multiview)
						views = { core::min_(viewLimits.maxMultiviewViewCount, 32u), multiview.multiviewGeometryShader == VK_TRUE,
							multiview.multiviewTessellationShader == VK_TRUE };
				}
				// Mesh shaders are HLSL of model 6.5: that asks for SPIR-V 1.4, the packed dot products and the
				// wave intrinsics in these stages too.
				const VkShaderStageFlags meshStages = VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_TASK_BIT_EXT;
				if (target.Environment == 12 && target.Model == 4 && (subgroup.supportedStages & meshStages) == meshStages &&
					hasExtension(available, VK_EXT_MESH_SHADER_EXTENSION_NAME) &&
					!strcmp(CVulkanShaderCompiler::getLanguageName(EGSL_DEFAULT), "HLSL"))
				{
					VkPhysicalDeviceMeshShaderFeaturesEXT query = {};
					query.sType = meshShader.sType;
					features2.pNext = &query;
					vk::GetPhysicalDeviceFeatures2(Context.PhysicalDevice, &features2);
					if (query.meshShader && query.taskShader)
					{
						meshShader.meshShader = VK_TRUE;
						meshShader.taskShader = VK_TRUE;
						extensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);
						chain(&meshShader, &meshShader.pNext);
						Context.HasMeshShader = true;
					}
				}
				// Ray queries want shader model 6.5 as well, but in any stage: user shaders then all compile for it.
				if (target.Environment == 12 && target.Model == 4 &&
					hasExtension(available, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME) && hasExtension(available, VK_KHR_RAY_QUERY_EXTENSION_NAME) &&
					hasExtension(available, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME) &&
					!strcmp(CVulkanShaderCompiler::getLanguageName(EGSL_DEFAULT), "HLSL"))
				{
					VkPhysicalDeviceAccelerationStructureFeaturesKHR structureQuery = {};
					structureQuery.sType = accelerationStructure.sType;
					VkPhysicalDeviceRayQueryFeaturesKHR rayQueryQuery = {};
					rayQueryQuery.sType = rayQuery.sType;
					rayQueryQuery.pNext = &structureQuery;
					VkPhysicalDeviceBufferDeviceAddressFeatures addressQuery = {};
					addressQuery.sType = bufferAddress.sType;
					addressQuery.pNext = &rayQueryQuery;
					features2.pNext = &addressQuery;
					vk::GetPhysicalDeviceFeatures2(Context.PhysicalDevice, &features2);
					if (structureQuery.accelerationStructure && rayQueryQuery.rayQuery && addressQuery.bufferDeviceAddress)
					{
						accelerationStructure.accelerationStructure = VK_TRUE;
						rayQuery.rayQuery = VK_TRUE;
						bufferAddress.bufferDeviceAddress = VK_TRUE;
						extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
						extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
						extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
						chain(&accelerationStructure, &accelerationStructure.pNext);
						chain(&rayQuery, &rayQuery.pNext);
						chain(&bufferAddress, &bufferAddress.pNext);
						VkPhysicalDeviceAccelerationStructurePropertiesKHR limits = {};
						limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
						properties2.pNext = &limits;
						vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
						Context.RayScratchAlignment = limits.minAccelerationStructureScratchOffsetAlignment;
						Context.HasRayQuery = target.RayQuery = true;
						target.Model = 5;
						if (hasExtension(available, VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME))
						{
							VkPhysicalDeviceRayTracingPipelineFeaturesKHR query = {};
							query.sType = rayPipeline.sType;
							features2.pNext = &query;
							vk::GetPhysicalDeviceFeatures2(Context.PhysicalDevice, &features2);
							VkPhysicalDeviceRayTracingPipelinePropertiesKHR pipelineLimits = {};
							pipelineLimits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
							properties2.pNext = &pipelineLimits;
							vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
							// SRayTables counts on what the specification promises of these two.
							if (query.rayTracingPipeline && pipelineLimits.shaderGroupHandleSize == SRayTables::RecordSize &&
								pipelineLimits.shaderGroupBaseAlignment <= SRayTables::Alignment)
							{
								rayPipeline.rayTracingPipeline = VK_TRUE;
								rayPipeline.rayTraversalPrimitiveCulling = query.rayTraversalPrimitiveCulling;
								extensions.push_back(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
								chain(&rayPipeline, &rayPipeline.pNext);
								Context.MaxRayRecursion = pipelineLimits.maxRayRecursionDepth;
							}
						}
					}
				}
			}
			setViewSupport(views);
			if (Params.PreferShaderModel6 && !Context.HlslTarget.Waves)
				os::Printer::log("CVulkanDriver: PreferShaderModel6 has no effect, the device has no wave intrinsics", ELL_WARNING);
			DriverAttributes->setAttribute("ShaderModel", Context.HlslTarget.Waves ? (s32)(60 + Context.HlslTarget.Model) : 50);

			// Min/max sampler reduction.
			if (vk::GetPhysicalDeviceProperties2)
			{
				VkPhysicalDeviceProperties2 properties2 = {};
				properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
				properties2.pNext = &minmaxProperties;
				vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
				// Without the extension, 1.2 wants a feature that only VkPhysicalDeviceVulkan12Features holds, and
				// that one excludes the structures above.
				if (minmaxProperties.filterMinmaxSingleComponentFormats &&
					hasExtension(available, VK_EXT_SAMPLER_FILTER_MINMAX_EXTENSION_NAME))
				{
					extensions.push_back(VK_EXT_SAMPLER_FILTER_MINMAX_EXTENSION_NAME);
					Context.HasSamplerFilterMinmax = true;
				}
			}

			if (!Context.HasScalarBlockLayout)
				os::Printer::log("CVulkanDriver: no scalarBlockLayout, HLSL buffers keep Vulkan's packing: "
					"structs with float3 members or arrays may not match the C++ side", ELL_WARNING);

			// The compute queue comes from a family without graphics. A second queue of the graphics
			// family, where that is all there is, does not run beside the first (lavapipe).
			const float priority = 1.0f;
			for (u32 i = familyCount; i-- > 0;)
			{
				const VkQueueFlags kind = families[i].queueFlags &
					(VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT);
				if (timeline.timelineSemaphore && (kind & ~VK_QUEUE_TRANSFER_BIT) == VK_QUEUE_COMPUTE_BIT)
					Context.ComputeQueueFamily = i;
				else if (kind == VK_QUEUE_TRANSFER_BIT)
					Context.CopyQueueFamily = i;
			}
			Context.QueueFamilies[0] = Context.GraphicsQueueFamily;
			if (Context.ComputeQueueFamily != SVulkanContext::NoQueueFamily)
				Context.QueueFamilies[Context.QueueFamilyCount++] = Context.ComputeQueueFamily;
			if (Context.CopyQueueFamily != SVulkanContext::NoQueueFamily)
				Context.QueueFamilies[Context.QueueFamilyCount++] = Context.CopyQueueFamily;
			VkDeviceQueueCreateInfo queueInfos[3] = {};
			for (u32 i = 0; i < Context.QueueFamilyCount; ++i)
			{
				queueInfos[i].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
				queueInfos[i].queueFamilyIndex = Context.QueueFamilies[i];
				queueInfos[i].queueCount = 1;
				queueInfos[i].pQueuePriorities = &priority;
			}

			VkDeviceCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
			info.pNext = &dynamicRendering;
			info.queueCreateInfoCount = Context.QueueFamilyCount;
			info.pQueueCreateInfos = queueInfos;
			info.pEnabledFeatures = &features;
			info.enabledExtensionCount = static_cast<u32>(extensions.size());
			info.ppEnabledExtensionNames = extensions.data();

			return !vulkanFailed("CVulkanDriver: vkCreateDevice",
				vk::CreateDevice(Context.PhysicalDevice, &info, nullptr, &Context.Device));
		}

		void CVulkanDriver::readShadingRates(bool attachments)
		{
			u32 count = 0;
			vk::GetPhysicalDeviceFragmentShadingRatesKHR(Context.PhysicalDevice, &count, nullptr);
			VkPhysicalDeviceFragmentShadingRateKHR empty = {};
			empty.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_KHR;
			std::vector<VkPhysicalDeviceFragmentShadingRateKHR> rates(count, empty);
			vk::GetPhysicalDeviceFragmentShadingRatesKHR(Context.PhysicalDevice, &count, rates.data());
			for (u32 i = 0; i < count; ++i)
				for (u8 rate = ESR_1X1; rate <= ESR_4X4; ++rate)
				{
					const core::dimension2d<u32> size = getShadingRateSize(rate);
					if (rates[i].fragmentSize.width == size.Width && rates[i].fragmentSize.height == size.Height &&
						(rates[i].sampleCounts & VK_SAMPLE_COUNT_1_BIT))
						Context.ShadingRates |= 1u << rate;
				}

			VkPhysicalDeviceFragmentShadingRatePropertiesKHR properties = {};
			properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR;
			VkPhysicalDeviceProperties2 properties2 = {};
			properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
			properties2.pNext = &properties;
			vk::GetPhysicalDeviceProperties2(Context.PhysicalDevice, &properties2);
			VkFormatProperties format = {};
			vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, VK_FORMAT_R8_UINT, &format);
			// The smallest square tile. Taking the coarser of two rates is not a trivial combiner.
			const VkExtent2D least = properties.minFragmentShadingRateAttachmentTexelSize, most = properties.maxFragmentShadingRateAttachmentTexelSize;
			const u32 tile = core::max_(least.width, least.height);
			Context.HasShadingRateImages = attachments && properties.fragmentShadingRateNonTrivialCombinerOps && tile &&
				tile <= most.width && tile <= most.height &&
				(format.optimalTilingFeatures & VK_FORMAT_FEATURE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR);
			if (Context.HasShadingRateImages)
				ShadingRateTileSize = tile;
		}

		bool CVulkanDriver::pickSurfaceFormat(E_SWAPCHAIN_COLOR_SPACE space, VkSurfaceFormatKHR& out) const
		{
			u32 count = 0;
			vk::GetPhysicalDeviceSurfaceFormatsKHR(Context.PhysicalDevice, Surface, &count, nullptr);
			std::vector<VkSurfaceFormatKHR> formats(count);
			if (count)
				vk::GetPhysicalDeviceSurfaceFormatsKHR(Context.PhysicalDevice, Surface, &count, formats.data());

			// In order of preference. B8G8R8A8 is the byte order of ECF_A8R8G8B8.
			VkSurfaceFormatKHR wanted[2] = {};
			switch (space)
			{
			case ESCS_SRGB_LINEAR:
				wanted[0] = { VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
				wanted[1] = { VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
				break;
			case ESCS_SCRGB_LINEAR:
				wanted[0] = { VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT };
				wanted[1] = wanted[0];
				break;
			case ESCS_HDR10_ST2084:
				wanted[0] = { VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT };
				wanted[1] = { VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT };
				break;
			default:
				wanted[0] = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
				wanted[1] = { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
				break;
			}
			for (u32 w = 0; w < 2; ++w)
				for (u32 i = 0; i < count; ++i)
					if (formats[i].format == wanted[w].format && formats[i].colorSpace == wanted[w].colorSpace)
					{
						out = formats[i];
						return true;
					}
			return false;
		}

		VkPresentModeKHR CVulkanDriver::pickPresentMode() const
		{
			// FIFO is vsync, and the only mode every surface has.
			if (Params.Vsync)
				return VK_PRESENT_MODE_FIFO_KHR;
			VkPresentModeKHR modes[16];
			u32 count = sizeof(modes) / sizeof(modes[0]);
			const VkResult result = vk::GetPhysicalDeviceSurfacePresentModesKHR(Context.PhysicalDevice, Surface, &count, modes);
			if (result != VK_SUCCESS && result != VK_INCOMPLETE)
				count = 0;
			// Mailbox never blocks either, it just does not tear.
			VkPresentModeKHR best = VK_PRESENT_MODE_FIFO_KHR;
			for (u32 i = 0; i < count; ++i)
			{
				if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
					return modes[i];
				if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
					best = modes[i];
			}
			return best;
		}

		bool CVulkanDriver::createSwapchainSizedImage(VkFormat format, VkSampleCountFlagBits samples,
			VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage& image, VkDeviceMemory& memory, VkImageView* view)
		{
			VkImageCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			info.imageType = VK_IMAGE_TYPE_2D;
			info.format = format;
			info.extent.width = SwapchainExtent.width;
			info.extent.height = SwapchainExtent.height;
			info.extent.depth = 1;
			info.mipLevels = 1;
			info.arrayLayers = 1;
			info.samples = samples;
			info.flags = (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? getSampleLocationFlag(Context, samples) : 0;
			info.tiling = VK_IMAGE_TILING_OPTIMAL;
			info.usage = usage;
			info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			if (vulkanFailed("CVulkanDriver: swapchain companion image",
				vk::CreateImage(Context.Device, &info, nullptr, &image)))
				return false;

			VkMemoryRequirements req = {};
			vk::GetImageMemoryRequirements(Context.Device, image, &req);
			VkMemoryAllocateInfo alloc = {};
			alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			alloc.allocationSize = req.size;
			alloc.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties, req.memoryTypeBits,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (alloc.memoryTypeIndex == 0xFFFFFFFFu ||
				vulkanFailed("CVulkanDriver: swapchain companion memory",
					vk::AllocateMemory(Context.Device, &alloc, nullptr, &memory)) ||
				vulkanFailed("CVulkanDriver: swapchain companion binding",
					vk::BindImageMemory(Context.Device, image, memory, 0)))
				return false;
			if (!view)
				return true;

			VkImageViewCreateInfo viewInfo = {};
			viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			viewInfo.image = image;
			viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
			viewInfo.format = format;
			viewInfo.subresourceRange.aspectMask = aspect;
			viewInfo.subresourceRange.levelCount = 1;
			viewInfo.subresourceRange.layerCount = 1;
			return !vulkanFailed("CVulkanDriver: swapchain companion view",
				vk::CreateImageView(Context.Device, &viewInfo, nullptr, view));
		}

		bool CVulkanDriver::createSwapchain(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space)
		{
			VkSurfaceCapabilitiesKHR caps = {};
			if (vulkanFailed("CVulkanDriver: surface capabilities",
				vk::GetPhysicalDeviceSurfaceCapabilitiesKHR(Context.PhysicalDevice, Surface, &caps)))
				return false;

			SwapchainExtent.width = caps.currentExtent.width != 0xFFFFFFFFu ? caps.currentExtent.width : size.Width;
			SwapchainExtent.height = caps.currentExtent.height != 0xFFFFFFFFu ? caps.currentExtent.height : size.Height;
			if (!SwapchainExtent.width || !SwapchainExtent.height)
			{
				// A minimised window reports a 0x0 surface, and a swapchain cannot be that size.
				os::Printer::log("CVulkanDriver: the window surface has no area (minimised?), "
					"no swapchain can be created", ELL_ERROR);
				return false;
			}

			u32 imageCount = caps.minImageCount + 1;
			if (caps.maxImageCount && imageCount > caps.maxImageCount)
				imageCount = caps.maxImageCount;

			VkSwapchainCreateInfoKHR info = {};
			info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
			info.surface = Surface;
			info.minImageCount = imageCount;
			info.imageExtent = SwapchainExtent;
			info.imageArrayLayers = 1;
			// TRANSFER_SRC is what a screenshot is copied out of; it is optional per the spec, so
			// it is only asked for when the surface actually offers it.
			info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
			if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
				info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
			info.imageUsage &= caps.supportedUsageFlags;
			SwapchainCanReadBack = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
			info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
			info.preTransform = caps.currentTransform;
			info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
			info.presentMode = pickPresentMode();
			info.clipped = VK_TRUE;

			const E_SWAPCHAIN_COLOR_SPACE candidates[3] = { space, SwapchainColorSpace, ESCS_SRGB_NONLINEAR };
			for (u32 i = 0; i < 3 && !Swapchain; ++i)
			{
				VkSurfaceFormatKHR format = {};
				if ((i && candidates[i] == candidates[i - 1]) || !pickSurfaceFormat(candidates[i], format))
					continue;
				info.imageFormat = format.format;
				info.imageColorSpace = format.colorSpace;
				if (vulkanFailed("CVulkanDriver: vkCreateSwapchainKHR",
					vk::CreateSwapchainKHR(Context.Device, &info, nullptr, &Swapchain)))
				{
					Swapchain = VK_NULL_HANDLE;
					continue;
				}
				SwapchainFormat = format.format;
				SwapchainColorSpace = candidates[i];
			}
			if (!Swapchain)
			{
				os::Printer::log("CVulkanDriver: the surface offers no usable 8-bit format", ELL_ERROR);
				return false;
			}
			if (SwapchainColorSpace != space)
				os::Printer::log("Swapchain colour space refused, E_SWAPCHAIN_COLOR_SPACE in use",
					core::stringc((s32)SwapchainColorSpace).c_str(), ELL_WARNING);
			applyHDRMetadata();
			DriverAttributes->setAttribute("SwapchainColorSpace", (s32)SwapchainColorSpace);

			u32 count = 0;
			vk::GetSwapchainImagesKHR(Context.Device, Swapchain, &count, nullptr);
			SwapchainImages.resize(count);
			vk::GetSwapchainImagesKHR(Context.Device, Swapchain, &count, SwapchainImages.data());

			SwapchainImageViews.resize(count);
			RenderFinished.resize(count);
			for (u32 i = 0; i < count; ++i)
			{
				VkImageViewCreateInfo viewInfo = {};
				viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
				viewInfo.image = SwapchainImages[i];
				viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
				viewInfo.format = SwapchainFormat;
				viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				viewInfo.subresourceRange.levelCount = 1;
				viewInfo.subresourceRange.layerCount = 1;
				if (vulkanFailed("CVulkanDriver: swapchain image view",
					vk::CreateImageView(Context.Device, &viewInfo, nullptr, &SwapchainImageViews[i])))
					return false;
				VkSemaphoreCreateInfo semInfo = {};
				semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
				if (vulkanFailed("CVulkanDriver: render semaphore",
					vk::CreateSemaphore(Context.Device, &semInfo, nullptr, &RenderFinished[i])))
					return false;
			}

			if (!createSwapchainSizedImage(DepthFormat, SwapchainSamples, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
				depthAspectOf(DepthFormat), DepthImage, DepthMemory, &DepthImageView))
				return false;
			DepthSamplePositions = SSamplePositions();
			if (SwapchainSamples > VK_SAMPLE_COUNT_1_BIT && !createSwapchainSizedImage(SwapchainFormat, SwapchainSamples,
				VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, SwapchainMsaaImage, SwapchainMsaaMemory,
				&SwapchainMsaaView))
				return false;
			const u32 vendorAMD = 0x1002;
			if (SwapchainMsaaView && Context.DeviceProperties.vendorID == vendorAMD &&
				(SwapchainFormat == VK_FORMAT_B8G8R8A8_SRGB || SwapchainFormat == VK_FORMAT_R8G8B8A8_SRGB) &&
				(info.imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) &&
				!createSwapchainSizedImage(SwapchainFormat, VK_SAMPLE_COUNT_1_BIT,
					VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
					SwapchainResolveImage, SwapchainResolveMemory, &SwapchainResolveView))
				return false;
			// Not fatal: only screenshots need it.
			LastFrameLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			if (SwapchainCanReadBack && !createSwapchainSizedImage(SwapchainFormat, VK_SAMPLE_COUNT_1_BIT,
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
				LastFrameImage, LastFrameMemory, nullptr))
				SwapchainCanReadBack = false;

			// Out of UNDEFINED once, here: beginRendering() names these images as attachments on
			// every frame, and CmdBeginRendering requires an image to actually be in the layout the
			// attachment declares. Unlike the swapchain images, nothing else ever transitions them.
			VkCommandBuffer transition = beginUpload();
			if (transition == VK_NULL_HANDLE)
				return false;
			transitionImageLayout(transition, DepthImage, VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, depthAspectOf(DepthFormat));
			if (SwapchainMsaaImage)
				transitionImageLayout(transition, SwapchainMsaaImage, VK_IMAGE_LAYOUT_UNDEFINED,
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
			if (SwapchainResolveImage)
				transitionImageLayout(transition, SwapchainResolveImage, VK_IMAGE_LAYOUT_UNDEFINED,
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
			endUploadAndWait(transition);
			return true;
		}

		void CVulkanDriver::destroySwapchain()
		{
			if (!Context.Device)
				return;

			if (DepthImageView)
				vk::DestroyImageView(Context.Device, DepthImageView, nullptr);
			if (DepthImage)
				vk::DestroyImage(Context.Device, DepthImage, nullptr);
			if (DepthMemory)
				vk::FreeMemory(Context.Device, DepthMemory, nullptr);
			DepthImageView = VK_NULL_HANDLE;
			DepthImage = VK_NULL_HANDLE;
			DepthMemory = VK_NULL_HANDLE;

			SVulkanRetired companion;
			companion.View = SwapchainMsaaView;
			companion.Image = SwapchainMsaaImage;
			companion.Memory = SwapchainMsaaMemory;
			destroyVulkanRetired(Context.Device, companion);
			companion = SVulkanRetired();
			companion.View = SwapchainResolveView;
			companion.Image = SwapchainResolveImage;
			companion.Memory = SwapchainResolveMemory;
			destroyVulkanRetired(Context.Device, companion);
			companion = SVulkanRetired();
			companion.Image = LastFrameImage;
			companion.Memory = LastFrameMemory;
			destroyVulkanRetired(Context.Device, companion);
			SwapchainMsaaView = SwapchainResolveView = VK_NULL_HANDLE;
			SwapchainMsaaImage = SwapchainResolveImage = LastFrameImage = VK_NULL_HANDLE;
			SwapchainMsaaMemory = SwapchainResolveMemory = LastFrameMemory = VK_NULL_HANDLE;
			HasLastFrame = false;

			for (size_t i = 0; i < SwapchainImageViews.size(); ++i)
				if (SwapchainImageViews[i])
					vk::DestroyImageView(Context.Device, SwapchainImageViews[i], nullptr);
			SwapchainImageViews.clear();
			SwapchainImages.clear();

			if (Swapchain)
				vk::DestroySwapchainKHR(Context.Device, Swapchain, nullptr);
			Swapchain = VK_NULL_HANDLE;
			for (size_t i = 0; i < RenderFinished.size(); ++i)
				if (RenderFinished[i])
					vk::DestroySemaphore(Context.Device, RenderFinished[i], nullptr);
			RenderFinished.clear();
		}

		bool CVulkanDriver::setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space)
		{
			if (!Context.Device || space > ESCS_HDR10_ST2084)
				return false;
			if (SceneOpen)
			{
				PendingColorSpace = space;
				ColorSpacePending = true;
				return true;
			}
			if (space == SwapchainColorSpace)
				return true;
			// Asked first, so a refusal leaves the swapchain alone.
			VkSurfaceFormatKHR format = {};
			if (!pickSurfaceFormat(space, format))
			{
				os::Printer::log("Swapchain colour space refused, E_SWAPCHAIN_COLOR_SPACE in use",
					core::stringc((s32)SwapchainColorSpace).c_str(), ELL_WARNING);
				return false;
			}
			return recreateSwapchain(ScreenSize, space) && SwapchainColorSpace == space;
		}

		bool CVulkanDriver::setHDRMetadata(const SHDRMetadata& metadata)
		{
			const bool hdr = SwapchainColorSpace == ESCS_SCRGB_LINEAR || SwapchainColorSpace == ESCS_HDR10_ST2084;
			if (!Swapchain || !Context.HasHdrMetadata || !hdr || !metadata.isValid())
			{
				os::Printer::log("setHDRMetadata: needs a HDR swapchain, VK_EXT_hdr_metadata and values in range", ELL_ERROR);
				return false;
			}
			HDRMetadata = std::make_unique<SHDRMetadata>(metadata);
			applyHDRMetadata();
			return true;
		}

		void CVulkanDriver::applyHDRMetadata()
		{
			if (!HDRMetadata || (SwapchainColorSpace != ESCS_SCRGB_LINEAR && SwapchainColorSpace != ESCS_HDR10_ST2084))
				return;
			VkHdrMetadataEXT info = {};
			info.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
			info.displayPrimaryRed = { HDRMetadata->RedPrimary.X, HDRMetadata->RedPrimary.Y };
			info.displayPrimaryGreen = { HDRMetadata->GreenPrimary.X, HDRMetadata->GreenPrimary.Y };
			info.displayPrimaryBlue = { HDRMetadata->BluePrimary.X, HDRMetadata->BluePrimary.Y };
			info.whitePoint = { HDRMetadata->WhitePoint.X, HDRMetadata->WhitePoint.Y };
			info.maxLuminance = HDRMetadata->MaxLuminance;
			info.minLuminance = HDRMetadata->MinLuminance;
			info.maxContentLightLevel = HDRMetadata->MaxContentLight;
			info.maxFrameAverageLightLevel = HDRMetadata->MaxFrameAverageLight;
			vk::SetHdrMetadataEXT(Context.Device, 1, &Swapchain, &info);
		}

		bool CVulkanDriver::getVideoMemoryInfo(SVideoMemoryInfo& out) const
		{
			if (!Context.HasMemoryBudget)
				return false;
			VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {};
			budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
			VkPhysicalDeviceMemoryProperties2 properties = {};
			properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
			properties.pNext = &budget;
			vk::GetPhysicalDeviceMemoryProperties2(Context.PhysicalDevice, &properties);
			out = SVideoMemoryInfo();
			for (u32 i = 0; i < properties.memoryProperties.memoryHeapCount; ++i)
				if (properties.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
				{
					out.Budget += budget.heapBudget[i];
					out.Usage += budget.heapUsage[i];
				}
			return true;
		}

		bool CVulkanDriver::getDisplayColorInfo(SDisplayColorInfo& out) const
		{
			return DisplayHDRInfo.get(Window, out);
		}

		bool CVulkanDriver::setVsync(bool enabled)
		{
			if (!Context.Device)
				return false;
			if (enabled == Params.Vsync)
				return true;
			Params.Vsync = enabled;
			// The present mode is part of the swapchain.
			if (SceneOpen)
				PresentModePending = true;
			else
				recreateSwapchain(ScreenSize);
			return true;
		}

		bool CVulkanDriver::setMaxFrameLatency(u32 frames)
		{
			if (!Context.Device || frames > 16) // as many as D3D takes
				return false;
			MaxFrameLatency = frames;
			return true;
		}

		void CVulkanDriver::waitForNextFrame()
		{
			if (!MaxFrameLatency || SceneOpen)
				return;
			const u32 back = core::min_(MaxFrameLatency, (u32)FrameCount);
			vk::WaitForFences(Context.Device, 1, &Frames[(CurrentFrameIndex + FrameCount - back) % FrameCount].Fence, VK_TRUE, UINT64_MAX);
		}

		bool CVulkanDriver::recreateSwapchain(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space)
		{
			{
				// Waiting for the device counts as a use of its queue.
				std::lock_guard<std::mutex> queueLock(ResourceOwner->QueueMutex);
				vk::DeviceWaitIdle(Context.Device);
			}
			destroySwapchain();
			PresentModePending = false;
			if (!createSwapchain(size, space))
				return false;
			// The surface's currentExtent wins over size; keep getScreenSize() on what was built.
			const core::dimension2d<u32> built(SwapchainExtent.width, SwapchainExtent.height);
			CNullDriver::OnResize(built);
			if (!RenderTargetActive)
				CurrentRenderTargetSize = built;
			return true;
		}

		bool CVulkanDriver::createFrameContexts()
		{
			for (u32 i = 0; i < FrameCount; ++i)
			{
				SVulkanFrameContext& frame = Frames[i];

				VkCommandPoolCreateInfo poolInfo = {};
				poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
				poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
				poolInfo.queueFamilyIndex = Context.GraphicsQueueFamily;
				if (vulkanFailed("CVulkanDriver: frame command pool",
					vk::CreateCommandPool(Context.Device, &poolInfo, nullptr, &frame.CommandPool)))
					return false;

				if (!addFrameCommandBuffer(frame))
					return false;
				frame.CommandBuffer = frame.CommandBuffers[0];

				// Created signalled so the first beginScene() does not block on a frame that was
				// never submitted.
				VkFenceCreateInfo fenceInfo = {};
				fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
				fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
				if (vulkanFailed("CVulkanDriver: frame fence",
					vk::CreateFence(Context.Device, &fenceInfo, nullptr, &frame.Fence)))
					return false;

				VkSemaphoreCreateInfo semInfo = {};
				semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
				if (vulkanFailed("CVulkanDriver: image semaphore",
					vk::CreateSemaphore(Context.Device, &semInfo, nullptr, &frame.ImageAvailable)))
					return false;

				if (!addDescriptorPool(frame))
					return false;

				if (!createVulkanBuffer(Context, kUniformRingSize, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
					frame.UniformRing, frame.UniformRingMemory))
					return false;
				frame.UniformRingCapacity = kUniformRingSize;
				if (vulkanFailed("CVulkanDriver: uniform ring map",
					vk::MapMemory(Context.Device, frame.UniformRingMemory, 0, kUniformRingSize, 0,
						reinterpret_cast<void**>(&frame.UniformRingMapped))))
					return false;

				frame.Immediate = new CVulkanImmediateRing(Context);
				if (!frame.Immediate->init())
					return false;
			}
			return true;
		}

		void CVulkanDriver::destroyFrameContexts()
		{
			if (!Context.Device)
				return;

			for (u32 i = 0; i < FrameCount; ++i)
			{
				SVulkanFrameContext& frame = Frames[i];
				delete frame.Immediate; // destroys its buffers; the caller already waited for idle
				frame.Immediate = nullptr;
				if (frame.UniformRingMapped)
					vk::UnmapMemory(Context.Device, frame.UniformRingMemory);
				if (frame.UniformRing)
					vk::DestroyBuffer(Context.Device, frame.UniformRing, nullptr);
				if (frame.UniformRingMemory)
					vk::FreeMemory(Context.Device, frame.UniformRingMemory, nullptr);
				for (size_t r = 0; r < frame.Retired.size(); ++r)
					destroyRetired(frame.Retired[r]);
				delete frame.ComputeArena;
				for (size_t p = 0; p < frame.DescriptorPools.size(); ++p)
					vk::DestroyDescriptorPool(Context.Device, frame.DescriptorPools[p], nullptr);
				if (frame.ImageAvailable)
					vk::DestroySemaphore(Context.Device, frame.ImageAvailable, nullptr);
				if (frame.Fence)
					vk::DestroyFence(Context.Device, frame.Fence, nullptr);
				if (frame.CommandPool)
					vk::DestroyCommandPool(Context.Device, frame.CommandPool, nullptr);
				frame = SVulkanFrameContext();
			}
			if (FlushFence)
				vk::DestroyFence(Context.Device, FlushFence, nullptr);
			FlushFence = VK_NULL_HANDLE;
		}

		bool CVulkanDriver::addFrameCommandBuffer(SVulkanFrameContext& frame)
		{
			VkCommandBufferAllocateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			info.commandPool = frame.CommandPool;
			info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			info.commandBufferCount = 1;

			VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanDriver: frame command buffer",
				vk::AllocateCommandBuffers(Context.Device, &info, &commandBuffer)))
				return false;
			frame.CommandBuffers.push_back(commandBuffer);
			return true;
		}

		void CVulkanDriver::resetFrameContext(SVulkanFrameContext& frame)
		{
			vk::ResetCommandPool(Context.Device, frame.CommandPool, 0);
			frame.CurrentCommandBuffer = 0;
			frame.CommandBuffer = frame.CommandBuffers[0];
			for (size_t p = 0; p < frame.DescriptorPools.size(); ++p)
				vk::ResetDescriptorPool(Context.Device, frame.DescriptorPools[p], 0);
			frame.CurrentDescriptorPool = 0;
			frame.UniformRingNext = 0;
			for (size_t r = 0; r < frame.Retired.size(); ++r)
				destroyRetired(frame.Retired[r]);
			frame.Retired.clear();
			if (frame.ComputeArena)
				frame.ComputeArena->reset();
			// true: the GPU is done with everything this slot recorded, so buffers a previous frame
			// retired on growth can go now.
			frame.Immediate->reset(true);
			if (CompletedRecordSerial < frame.RecordSerial)
				CompletedRecordSerial = frame.RecordSerial;
		}

		bool CVulkanDriver::addDescriptorPool(SVulkanFrameContext& frame)
		{
			// Plain UNIFORM_BUFFER, not the _DYNAMIC flavour: getVulkanDriverUniformBindings()
			// declares set 4 with that type, and a pool has to carry the types its sets ask for.
			// One draw takes one set of each kind, hence the two multipliers.
			// HLSL user materials add separate images and samplers, t# and s# each a binding of its own.
			VkDescriptorPoolSize sizes[9] = {};
			sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			sizes[0].descriptorCount = kDescriptorSetsPerFrame * EVDU_COUNT;
			sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			sizes[1].descriptorCount = kDescriptorSetsPerFrame * VulkanMaterialTextureBindingCount;
			sizes[2].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
			sizes[2].descriptorCount = kDescriptorSetsPerFrame * 4;
			sizes[3].type = VK_DESCRIPTOR_TYPE_SAMPLER;
			sizes[3].descriptorCount = kDescriptorSetsPerFrame * 4;
			sizes[4].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
			sizes[4].descriptorCount = kDescriptorSetsPerFrame / 8;
			sizes[5].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			sizes[5].descriptorCount = kDescriptorSetsPerFrame;
			sizes[6].type = VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
			sizes[6].descriptorCount = kDescriptorSetsPerFrame / 4;
			sizes[7].type = VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
			sizes[7].descriptorCount = kDescriptorSetsPerFrame / 8;
			sizes[8].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
			sizes[8].descriptorCount = kDescriptorSetsPerFrame / 8;

			VkDescriptorPoolCreateInfo dpInfo = {};
			dpInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			dpInfo.maxSets = kDescriptorSetsPerFrame;
			dpInfo.poolSizeCount = Context.HasRayQuery ? 9 : 8;
			dpInfo.pPoolSizes = sizes;

			VkDescriptorPool pool = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanDriver: descriptor pool",
				vk::CreateDescriptorPool(Context.Device, &dpInfo, nullptr, &pool)))
				return false;

			frame.DescriptorPools.push_back(pool);
			return true;
		}

		bool CVulkanDriver::growUniformRing(VkDeviceSize needed)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			VkDeviceSize capacity = frame.UniformRingCapacity ? frame.UniformRingCapacity * 2 : kUniformRingSize;
			while (capacity < needed)
				capacity *= 2;

			VkBuffer buffer = VK_NULL_HANDLE;
			VkDeviceMemory memory = VK_NULL_HANDLE;
			if (!createVulkanBuffer(Context, capacity, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				buffer, memory))
				return false;

			u8* mapped = nullptr;
			if (vulkanFailed("CVulkanDriver: uniform ring map",
				vk::MapMemory(Context.Device, memory, 0, capacity, 0, reinterpret_cast<void**>(&mapped))))
			{
				vk::DestroyBuffer(Context.Device, buffer, nullptr);
				vk::FreeMemory(Context.Device, memory, nullptr);
				return false;
			}

			// The old ring is still referenced by descriptor sets this frame already wrote, so it
			// only goes back at the next reset of this slot, once its fence has been waited on.
			if (frame.UniformRing)
			{
				vk::UnmapMemory(Context.Device, frame.UniformRingMemory);
				SVulkanRetired retired;
				retired.Buffer = frame.UniformRing;
				retired.Memory = frame.UniformRingMemory;
				frame.Retired.push_back(retired);
			}

			frame.UniformRing = buffer;
			frame.UniformRingMemory = memory;
			frame.UniformRingMapped = mapped;
			frame.UniformRingCapacity = capacity;
			frame.UniformRingNext = 0;
			return true;
		}

		bool CVulkanDriver::reserveUniforms(VkDeviceSize bytes)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			const VkDeviceSize alignment = Context.DeviceProperties.limits.minUniformBufferOffsetAlignment;
			const VkDeviceSize start = (frame.UniformRingNext + alignment - 1) & ~(alignment - 1);
			if (start + bytes <= frame.UniformRingCapacity)
				return true;
			return growUniformRing(bytes);
		}

		VkDeviceSize CVulkanDriver::allocateUniform(const void* data, size_t sizeBytes)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			const VkDeviceSize alignment = Context.DeviceProperties.limits.minUniformBufferOffsetAlignment;
			VkDeviceSize offset = (frame.UniformRingNext + alignment - 1) & ~(alignment - 1);
			if (offset + sizeBytes > frame.UniformRingCapacity)
			{
				// Only reached when the caller did not reserve; growing here would move the ring out
				// from under descriptors written earlier in the same set.
				if (!growUniformRing(sizeBytes))
					return VK_WHOLE_SIZE;
				offset = 0;
			}
			memcpy(frame.UniformRingMapped + offset, data, sizeBytes);
			frame.UniformRingNext = offset + sizeBytes;
			return offset;
		}

		VkDescriptorSet CVulkanDriver::allocateDescriptorSet(VkDescriptorSetLayout layout)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			VkDescriptorSetAllocateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			info.descriptorSetCount = 1;
			info.pSetLayouts = &layout;

			// Walk the pools this frame already has, then add one. A pool that reports FRAGMENTED or
			// OUT_OF_POOL_MEMORY is spent for this frame but still valid, so it is simply skipped.
			for (;;)
			{
				bool freshPool = false;
				if (frame.CurrentDescriptorPool >= frame.DescriptorPools.size())
				{
					if (!addDescriptorPool(frame))
						return VK_NULL_HANDLE;
					freshPool = true;
				}

				info.descriptorPool = frame.DescriptorPools[frame.CurrentDescriptorPool];

				VkDescriptorSet set = VK_NULL_HANDLE;
				const VkResult result = vk::AllocateDescriptorSets(Context.Device, &info, &set);
				if (result == VK_SUCCESS)
					return set;
				// An empty pool that cannot hold the set never will: stop instead of adding pools forever.
				if ((result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL) || freshPool)
				{
					vulkanFailed("CVulkanDriver: vkAllocateDescriptorSets", result);
					return VK_NULL_HANDLE;
				}
				++frame.CurrentDescriptorPool;
			}
		}

		bool CVulkanDriver::beginScene(bool backBuffer, bool zBuffer, SColor color,
			const SExposedVideoData& videoData, core::rect<s32>* sourceRect)
		{
			waitForNextFrame();
			CNullDriver::beginScene(backBuffer, zBuffer, color, videoData, sourceRect);

			// A recreate refused for a 0x0 (minimised) surface leaves none; retry until it has an area.
			if (!Swapchain && !recreateSwapchain(ScreenSize))
				return false;

			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			vk::WaitForFences(Context.Device, 1, &frame.Fence, VK_TRUE, UINT64_MAX);
			// Every query this frame index's range holds from its last use is now guaranteed
			// complete -- harvest before anything below resets/rewrites that range.
			if (GpuTimer && GpuTimer->isValid())
				GpuTimer->harvestFrame(CurrentFrameIndex);
			harvestQueryFrame(CurrentFrameIndex);
			if (StatsArmed && !QueryResourcesCreated)
				createQueryResources();

			VkResult acquired = vk::AcquireNextImageKHR(Context.Device, Swapchain, UINT64_MAX,
				frame.ImageAvailable, VK_NULL_HANDLE, &CurrentImageIndex);
			if (acquired == VK_ERROR_OUT_OF_DATE_KHR)
			{
				if (!recreateSwapchain(ScreenSize))
					return false;
				acquired = vk::AcquireNextImageKHR(Context.Device, Swapchain, UINT64_MAX,
					frame.ImageAvailable, VK_NULL_HANDLE, &CurrentImageIndex);
			}
			if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR)
			{
				vulkanFailed("CVulkanDriver: vkAcquireNextImageKHR", acquired);
				return false;
			}

			vk::ResetFences(Context.Device, 1, &frame.Fence);
			resetFrameContext(frame);
			// Staging memory of finished uploads goes back once a frame. Skipped while another thread
			// is uploading, which does the same thing.
			if (UploadMutex.try_lock())
			{
				reclaimUploads(0);
				UploadMutex.unlock();
			}
			reclaimCompute();

			// A render target from the previous frame does not survive it; the swapchain image is
			// what beginScene() clears and presents.
			RenderTargetActive = false;
			RenderTarget->reset();
			CurrentRenderTargetSize = core::dimension2d<u32>(SwapchainExtent.width, SwapchainExtent.height);

			VkCommandBufferBeginInfo begin = {};
			begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if (vulkanFailed("CVulkanDriver: vkBeginCommandBuffer",
				vk::BeginCommandBuffer(frame.CommandBuffer, &begin)))
				return false;

			transitionImageLayout(frame.CommandBuffer, SwapchainImages[CurrentImageIndex],
				VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_IMAGE_ASPECT_COLOR_BIT);

			// Outside any render pass instance here (beginRendering() below hasn't run yet), so the
			// reset inside beginTimer() needs no suspend/resume.
			if (GpuTimer && GpuTimer->isValid())
				GpuTimer->beginTimer(frame.CommandBuffer, GPU_TIMER_WHOLE_FRAME, CurrentFrameIndex);
			if (TimestampPool)
				vk::CmdResetQueryPool(frame.CommandBuffer, TimestampPool,
					CurrentFrameIndex * 2 * EMCS_MAX_TIMER_QUERIES, 2 * EMCS_MAX_TIMER_QUERIES);
			if (StatsPool)
				vk::CmdResetQueryPool(frame.CommandBuffer, StatsPool,
					CurrentFrameIndex * MaxStatisticsPieces, MaxStatisticsPieces);
			beginStatistics();
			beginStreamPiece();

			SceneThread = std::this_thread::get_id();
			RecordThread = std::this_thread::get_id();
			openRecording(this);
			SceneOpen = true;
			FrameImageWaited = false;
			beginRendering(backBuffer, zBuffer, color);
			return true;
		}

		void CVulkanDriver::beginRendering(bool clearColor, bool clearDepth, SColor color, bool resume)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			RenderingSuspended = false;
			FrameTouched = true;
			if (!resume)
				CurrentSamplePositions = RenderTargetActive ?
					pickSamplePositions(RenderTarget->getPass().Samples, RenderTarget->getDepthSamplePositions(), RenderTarget->getPass().clearsDepth()) :
					pickSamplePositions(SwapchainSamples, &DepthSamplePositions, clearDepth);

			// A query begun before a pass with views may not go on inside.
			if (ViewMask)
			{
				endStatistics();
				endStreamPiece();
			}
			else
				beginStreamPiece();
			const bool clearsApart = !resume && RenderTargetActive && RenderTarget->getPass().hasViewGap();
			if (clearsApart)
				clearViewRuns();
			recordAttachmentBarrier();

			// A bound render target describes its own attachments; the swapchain path below is only
			// for the default target. Both end with the same viewport/scissor setup.
			if (RenderTargetActive)
			{
				if (CVulkanTexture* const rates = RenderTarget->getPass().RateImage)
				{
					noteUse(frame.CommandBuffer, rates->getComputeUse(), true); // the change of the layout
					RenderTarget->beginRateImage(frame.CommandBuffer);
				}
				const VkRenderingInfo& targetInfo = RenderTarget->getRenderingInfo(!resume && !clearsApart);
				vk::CmdBeginRendering(frame.CommandBuffer, &targetInfo);
				RenderingActive = true;
				if (ViewMask)
					beginStatistics();

				if (!resume)
					resetViewPorts(RenderTarget->getSize());
				recordViewPorts();
				beginConditionalBlock();
				return;
			}

			VkRenderingAttachmentInfo colorAttachment = {};
			colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
			colorAttachment.imageView = SwapchainImageViews[CurrentImageIndex];
			colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			if (SwapchainMsaaView)
			{
				// Resolved each time the pass ends; the samples are kept, so it can resume.
				colorAttachment.imageView = SwapchainMsaaView;
				colorAttachment.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
				colorAttachment.resolveImageView = SwapchainResolveView ? SwapchainResolveView :
					SwapchainImageViews[CurrentImageIndex];
				colorAttachment.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
			}
			colorAttachment.loadOp = clearColor ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
			colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			colorAttachment.clearValue.color.float32[0] = color.getRed() / 255.f;
			colorAttachment.clearValue.color.float32[1] = color.getGreen() / 255.f;
			colorAttachment.clearValue.color.float32[2] = color.getBlue() / 255.f;
			colorAttachment.clearValue.color.float32[3] = color.getAlpha() / 255.f;

			VkRenderingAttachmentInfo depthAttachment = {};
			depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
			depthAttachment.imageView = DepthImageView;
			depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
			depthAttachment.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
			depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
			// 0.0f, not 1.0f: this fork uses a reversed-Z convention, see the default
			// SMaterial::ZBuffer of ECFN_GREATER.
			depthAttachment.clearValue.depthStencil.depth = 0.0f;
			depthAttachment.clearValue.depthStencil.stencil = 0;

			VkRenderingInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
			info.renderArea.extent = SwapchainExtent;
			info.layerCount = 1;
			info.colorAttachmentCount = 1;
			info.pColorAttachments = &colorAttachment;
			info.pDepthAttachment = &depthAttachment;
			// Named as the stencil attachment too when the format carries one, or the shadow volume
			// pipelines (which declare a stencil format) would not match this instance.
			info.pStencilAttachment = depthFormatHasStencil(DepthFormat) ? &depthAttachment : nullptr;

			vk::CmdBeginRendering(frame.CommandBuffer, &info);
			RenderingActive = true;

			if (!resume)
				resetViewPorts(core::dimension2d<u32>(SwapchainExtent.width, SwapchainExtent.height));
			recordViewPorts();
			beginConditionalBlock();
		}

		void CVulkanDriver::recordAttachmentBarrier()
		{
			// Two instances on the same attachments are not ordered by themselves: this one may load
			// what an earlier one wrote, and the depth buffers are shared by the frames in flight.
			VkMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
			barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			barrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
				VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			const VkPipelineStageFlags attachmentStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
				VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			vk::CmdPipelineBarrier(Frames[CurrentFrameIndex].CommandBuffer, attachmentStages, attachmentStages, 0, 1, &barrier,
				0, nullptr, 0, nullptr);
		}

		void CVulkanDriver::endRendering()
		{
			RenderingSuspended = false;
			if (!RenderingActive)
				return;
			endConditionalBlock();
			if (ViewMask)
				endStatistics();
			vk::CmdEndRendering(Frames[CurrentFrameIndex].CommandBuffer);
			RenderTarget->endRateImage(Frames[CurrentFrameIndex].CommandBuffer);
			RenderingActive = false;
			if (ViewMask)
				beginStatistics();

			if (PixelUavWritten)
			{
				// Whatever comes next, a draw, a dispatch, a copy or a readback, sees the writes.
				VkMemoryBarrier barrier = {};
				barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
				vk::CmdPipelineBarrier(Frames[CurrentFrameIndex].CommandBuffer, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
					VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier,
					0, nullptr, 0, nullptr);
				PixelUavWritten = false;
			}
		}

		bool CVulkanDriver::endScene()
		{
			followScene();
			// Before the base call below, which is what polls updateAllGpuTimers(false) -- matches
			// the D3D11 driver's own ordering for GPU_TIMER_WHOLE_FRAME.
			if (SceneOpen && GpuTimer && GpuTimer->isValid())
			{
				leaveViews();
				GpuTimer->endTimer(Frames[CurrentFrameIndex].CommandBuffer, GPU_TIMER_WHOLE_FRAME, CurrentFrameIndex);
			}

			CNullDriver::endScene();
			if (!SceneOpen)
				return false;

			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			endPredicatedDraws();
			endRendering();
			endStatistics();
			endStreamPiece();

			// A target still bound at endScene() has to be released before the present transition,
			// or its colour textures stay in the attachment layout and cannot be sampled next frame.
			unbindRenderTarget();

			endDebugEvents();

			if (SwapchainResolveImage)
				recordResolveCopy(frame.CommandBuffer);
			if (LastFrameImage)
				recordFrameCopy(frame.CommandBuffer);
			else
				transitionImageLayout(frame.CommandBuffer, SwapchainImages[CurrentImageIndex],
					VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
					VK_IMAGE_ASPECT_COLOR_BIT);

			if (vulkanFailed("CVulkanDriver: vkEndCommandBuffer",
				vk::EndCommandBuffer(frame.CommandBuffer)))
				return false;

			VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			VkSubmitInfo submit = {};
			submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			submit.waitSemaphoreCount = FrameImageWaited ? 0 : 1;
			submit.pWaitSemaphores = &frame.ImageAvailable;
			submit.pWaitDstStageMask = &waitStage;
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &frame.CommandBuffer;
			submit.signalSemaphoreCount = 1;
			submit.pSignalSemaphores = &RenderFinished[CurrentImageIndex];
			VkPresentInfoKHR present = {};
			present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
			present.waitSemaphoreCount = 1;
			present.pWaitSemaphores = &RenderFinished[CurrentImageIndex];
			present.swapchainCount = 1;
			present.pSwapchains = &Swapchain;
			present.pImageIndices = &CurrentImageIndex;

			// This submission's fence is what everything retired so far waits for.
			drainRetired(this, frame.Retired);
			frame.RecordSerial = RecordSerial++;

			// The queue is shared with deferred contexts and uploads on other threads; a VkQueue
			// is externally synchronized.
			VkResult presented = VK_SUCCESS;
			{
				std::lock_guard<std::mutex> queueLock(ResourceOwner->QueueMutex);
				if (vulkanFailed("CVulkanDriver: vkQueueSubmit", submitGraphics(submit, FrameComputeWait, frame.Fence)))
					return false;
				presented = vk::QueuePresentKHR(Context.GraphicsQueue, &present);
			}
			FrameTouched = false;
			FrameComputeWait = 0;
			closeRecording(this);
			HasLastFrame = LastFrameImage != VK_NULL_HANDLE;
			if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR)
				recreateSwapchain(ScreenSize);
			else if (presented != VK_SUCCESS)
				vulkanFailed("CVulkanDriver: vkQueuePresentKHR", presented);

			CurrentFrameIndex = (CurrentFrameIndex + 1) % FrameCount;
			SceneOpen = false;
			if (ResizePending)
			{
				ResizePending = false;
				OnResize(PendingResize);
			}
			if (ColorSpacePending)
			{
				ColorSpacePending = false;
				setSwapchainColorSpace(PendingColorSpace);
			}
			if (PresentModePending)
				recreateSwapchain(ScreenSize);
			return true;
		}

		void CVulkanDriver::recordResolveCopy(VkCommandBuffer commandBuffer)
		{
			VkImage target = SwapchainImages[CurrentImageIndex];
			transitionImageLayout(commandBuffer, SwapchainResolveImage, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
			transitionImageLayout(commandBuffer, target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);

			VkImageCopy region = {};
			region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			region.srcSubresource.layerCount = 1;
			region.dstSubresource = region.srcSubresource;
			region.extent.width = SwapchainExtent.width;
			region.extent.height = SwapchainExtent.height;
			region.extent.depth = 1;
			vk::CmdCopyImage(commandBuffer, SwapchainResolveImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			transitionImageLayout(commandBuffer, SwapchainResolveImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
			transitionImageLayout(commandBuffer, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
		}

		void CVulkanDriver::recordFrameCopy(VkCommandBuffer commandBuffer)
		{
			VkImage source = SwapchainImages[CurrentImageIndex];
			transitionImageLayout(commandBuffer, source, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
			transitionImageLayout(commandBuffer, LastFrameImage, LastFrameLayout,
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);

			VkImageCopy region = {};
			region.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			region.srcSubresource.layerCount = 1;
			region.dstSubresource = region.srcSubresource;
			region.extent.width = SwapchainExtent.width;
			region.extent.height = SwapchainExtent.height;
			region.extent.depth = 1;
			vk::CmdCopyImage(commandBuffer, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				LastFrameImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

			transitionImageLayout(commandBuffer, LastFrameImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
			LastFrameLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			transitionImageLayout(commandBuffer, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT);
		}

		// An upload scope is begin -> record -> end on one thread. The scope holds the owner's
		// UploadMutex for its whole length: the pool is not thread-safe, and loader threads and
		// deferred contexts all come through the owner (see ResourceOwner). Recursive, so a scope
		// opened inside another on the same thread does not deadlock.
		VkCommandBuffer CVulkanDriver::beginUpload()
		{
			if (ResourceOwner != this)
				return ResourceOwner->beginUpload();

			UploadMutex.lock();

			// A long run of uploads must not pile up staging memory without bound: past either limit
			// the oldest submission is waited for.
			reclaimUploads(0);
			while (!PendingUploads.empty() && (PendingUploads.size() >= kMaxPendingUploads ||
				PendingStagingBytes > kMaxPendingStagingBytes))
				reclaimUploads(PendingUploads.front().Serial);

			SVulkanUpload upload;
			if (!FreeUploads.empty())
			{
				upload = std::move(FreeUploads.back());
				FreeUploads.pop_back();
			}
			else
			{
				VkCommandBufferAllocateInfo info = {};
				info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
				info.commandPool = UploadPool;
				info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				info.commandBufferCount = 1;
				if (vulkanFailed("CVulkanDriver: upload command buffer",
					vk::AllocateCommandBuffers(Context.Device, &info, &upload.CommandBuffer)))
				{
					UploadMutex.unlock();
					return VK_NULL_HANDLE;
				}

				VkFenceCreateInfo fenceInfo = {};
				fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
				if (vulkanFailed("CVulkanDriver: upload fence",
					vk::CreateFence(Context.Device, &fenceInfo, nullptr, &upload.Fence)))
				{
					vk::FreeCommandBuffers(Context.Device, UploadPool, 1, &upload.CommandBuffer);
					UploadMutex.unlock();
					return VK_NULL_HANDLE;
				}
			}

			// Resets a recycled buffer as well, the pool allowing that per buffer.
			VkCommandBufferBeginInfo begin = {};
			begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			const VkCommandBuffer commandBuffer = upload.CommandBuffer;
			if (vulkanFailed("CVulkanDriver: begin upload buffer", vk::BeginCommandBuffer(commandBuffer, &begin)))
			{
				FreeUploads.push_back(std::move(upload));
				UploadMutex.unlock();
				return VK_NULL_HANDLE;
			}
			OpenUploads.push_back(std::move(upload));
			openRecording(commandBuffer);
			return commandBuffer;
		}

		void CVulkanDriver::endUpload(VkCommandBuffer commandBuffer, const SVulkanStaging* staging,
			SVulkanTicket* ticket)
		{
			if (ResourceOwner != this)
			{
				ResourceOwner->endUpload(commandBuffer, staging, ticket);
				return;
			}

			if (ticket)
				*ticket = SVulkanTicket();
			// Scopes nest, so the one to close is the innermost.
			if (!commandBuffer || OpenUploads.empty() || OpenUploads.back().CommandBuffer != commandBuffer)
			{
				os::Printer::log("CVulkanDriver::endUpload: not the open upload scope", ELL_ERROR);
				if (staging)
					retireBuffer(staging->Buffer, staging->Memory);
				return;
			}
			SVulkanUpload upload = std::move(OpenUploads.back());
			OpenUploads.pop_back();

			if (staging)
			{
				SVulkanRetired retired;
				retired.Buffer = staging->Buffer;
				retired.Memory = staging->Memory;
				upload.Retired.push_back(retired);
				upload.StagingBytes = staging->Size;
			}

			bool submitted = false;
			if (!vulkanFailed("CVulkanDriver: end upload buffer", vk::EndCommandBuffer(commandBuffer)))
			{
				// A fence covers everything submitted before it too, so whatever no open recording can
				// still use may leave with this submission.
				drainRetired(commandBuffer, upload.Retired);

				VkSubmitInfo submit = {};
				submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
				submit.commandBufferCount = 1;
				submit.pCommandBuffers = &commandBuffer;
				VkTimelineSemaphoreSubmitInfo timeline = {};
				const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
				if (upload.Timeline)
				{
					timeline.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
					timeline.waitSemaphoreValueCount = submit.waitSemaphoreCount = upload.WaitFor ? 1 : 0;
					timeline.pWaitSemaphoreValues = &upload.WaitFor;
					timeline.signalSemaphoreValueCount = submit.signalSemaphoreCount = 1;
					timeline.pSignalSemaphoreValues = &upload.SignalAs;
					submit.pNext = &timeline;
					submit.pWaitSemaphores = submit.pSignalSemaphores = &upload.Timeline;
					submit.pWaitDstStageMask = &waitStage;
				}
				std::lock_guard<std::mutex> queueLock(QueueMutex);
				submitted = !vulkanFailed("CVulkanDriver: submit upload",
					submitGraphics(submit, upload.ComputeWait, upload.Fence));
			}
			upload.Timeline = VK_NULL_HANDLE;
			closeRecording(commandBuffer);
			upload.ComputeWait = 0;

			if (submitted)
			{
				upload.Serial = ++UploadSerial;
				if (ticket)
					ticket->Upload = upload.Serial;
				PendingStagingBytes += upload.StagingBytes;
				PendingUploads.push_back(std::move(upload));
			}
			else
			{
				// No fence will ever signal for these: leave them to a later submission.
				for (size_t i = 0; i < upload.Retired.size(); ++i)
					retire(upload.Retired[i]);
				upload.Retired.clear();
				upload.StagingBytes = 0;
				if (upload.ComputeArena)
					upload.ComputeArena->reset();
				FreeUploads.push_back(std::move(upload));
			}
			UploadMutex.unlock();
		}

		void CVulkanDriver::endUploadAndWait(VkCommandBuffer commandBuffer)
		{
			SVulkanTicket ticket;
			endUpload(commandBuffer, nullptr, &ticket);
			isComplete(ticket, true);
		}

		void CVulkanDriver::reclaimUploads(u64 waitSerial)
		{
			std::lock_guard<std::recursive_mutex> lock(UploadMutex);
			while (!PendingUploads.empty())
			{
				SVulkanUpload& oldest = PendingUploads.front();
				if (oldest.Serial <= waitSerial)
					vulkanFailed("CVulkanDriver: wait for upload",
						vk::WaitForFences(Context.Device, 1, &oldest.Fence, VK_TRUE, UINT64_MAX));
				else if (vk::GetFenceStatus(Context.Device, oldest.Fence) == VK_NOT_READY)
					break;

				// Also reached on a lost device, whose fences never signal: nothing executes any more.
				for (size_t i = 0; i < oldest.Retired.size(); ++i)
					destroyRetired(oldest.Retired[i]);
				oldest.Retired.clear();
				if (oldest.ComputeArena)
					oldest.ComputeArena->reset();
				vk::ResetFences(Context.Device, 1, &oldest.Fence);
				PendingStagingBytes -= oldest.StagingBytes;
				oldest.StagingBytes = 0;
				CompletedUploadSerial = oldest.Serial;
				FreeUploads.push_back(std::move(oldest));
				PendingUploads.pop_front();
			}
		}

		void CVulkanDriver::destroyUploads()
		{
			if (!Context.Device)
				return;
			reclaimUploads(UploadSerial);
			for (size_t i = 0; i < FreeUploads.size(); ++i)
			{
				delete FreeUploads[i].ComputeArena;
				vk::DestroyFence(Context.Device, FreeUploads[i].Fence, nullptr);
			}
			FreeUploads.clear(); // the command buffers go with UploadPool

			std::lock_guard<std::mutex> lock(RetireMutex);
			for (size_t i = 0; i < RetiredLoose.size(); ++i)
				destroyRetired(RetiredLoose[i].Handles);
			RetiredLoose.clear();
			OpenRecordings.clear();
		}

		VkCommandBuffer CVulkanDriver::beginOrdered(const SVulkanComputeUse* filled)
		{
			// A thread that only loads has no position in the frame's command stream: its commands go ahead.
			if (!canFillInFrame(filled))
				return beginUpload();
			openRecording(this);
			suspendRendering();
			return Frames[CurrentFrameIndex].CommandBuffer;
		}

		void CVulkanDriver::endOrdered(VkCommandBuffer commandBuffer, const SVulkanStaging* staging,
			SVulkanTicket* ticket)
		{
			const bool batch = onComputeQueue() && commandBuffer == OpenBatch.CommandBuffer;
			if (!batch && (!canRecordIntoFrame() || commandBuffer != Frames[CurrentFrameIndex].CommandBuffer))
			{
				endUpload(commandBuffer, staging, ticket);
				return;
			}
			if (staging)
				retireBuffer(staging->Buffer, staging->Memory);
			if (ticket)
			{
				*ticket = SVulkanTicket();
				if (batch)
					ticket->Compute = ComputeSerial + 1;
				else
				{
					ticket->Record = RecordSerial;
					ticket->Slice = Frames[CurrentFrameIndex].CurrentCommandBuffer;
				}
			}
		}

		void CVulkanDriver::endOrderedAndWait(VkCommandBuffer commandBuffer)
		{
			SVulkanTicket ticket;
			endOrdered(commandBuffer, nullptr, &ticket);
			isComplete(ticket, true);
		}

		// ============================ the copy queue ============================

		void CVulkanDriver::createCopyQueue()
		{
			if (Context.CopyQueueFamily == SVulkanContext::NoQueueFamily)
				return;
			VkCommandPoolCreateInfo pool = {};
			pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
			pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			pool.queueFamilyIndex = Context.CopyQueueFamily;
			VkCommandBufferAllocateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			info.commandBufferCount = 1;
			VkFenceCreateInfo fence = {};
			fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
			if (vulkanFailed("CVulkanDriver: copy command pool", vk::CreateCommandPool(Context.Device, &pool, nullptr, &CopyPool)))
				return;
			info.commandPool = CopyPool;
			if (vulkanFailed("CVulkanDriver: copy command buffer", vk::AllocateCommandBuffers(Context.Device, &info, &CopyCommands)) ||
				vulkanFailed("CVulkanDriver: copy fence", vk::CreateFence(Context.Device, &fence, nullptr, &CopyFence)))
				return;
			vk::GetDeviceQueue(Context.Device, Context.CopyQueueFamily, 0, &CopyQueue);
		}

		void CVulkanDriver::destroyCopyQueue()
		{
			if (CopyFence)
				vk::DestroyFence(Context.Device, CopyFence, nullptr);
			if (CopyPool)
				vk::DestroyCommandPool(Context.Device, CopyPool, nullptr);
		}

		VkCommandBuffer CVulkanDriver::beginCopy(VkDeviceSize bytes)
		{
			const VkDeviceSize worthIt = 1024 * 1024; // less is through the graphics queue in a tenth of a millisecond
			const std::thread::id rendering = RecordThread.load();
			if (!CopyQueue || bytes < worthIt || rendering == std::thread::id() || rendering == std::this_thread::get_id())
				return VK_NULL_HANDLE;
			CopyMutex.lock();
			VkCommandBufferBeginInfo begin = {};
			begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if (!vulkanFailed("CVulkanDriver: begin copy", vk::BeginCommandBuffer(CopyCommands, &begin)))
				return CopyCommands;
			CopyMutex.unlock();
			return VK_NULL_HANDLE;
		}

		bool CVulkanDriver::endCopyAndWait(VkCommandBuffer commandBuffer)
		{
			std::lock_guard<std::mutex> copy(CopyMutex, std::adopt_lock);
			if (vulkanFailed("CVulkanDriver: end copy", vk::EndCommandBuffer(commandBuffer)))
				return false;
			VkSubmitInfo submit = {};
			submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &commandBuffer;
			{
				std::lock_guard<std::mutex> queueLock(QueueMutex); // for those who wait for the whole device
				if (vulkanFailed("CVulkanDriver: submit copy", vk::QueueSubmit(CopyQueue, 1, &submit, CopyFence)))
					return false;
			}
			const bool done = !vulkanFailed("CVulkanDriver: wait for copy",
				vk::WaitForFences(Context.Device, 1, &CopyFence, VK_TRUE, UINT64_MAX));
			vk::ResetFences(Context.Device, 1, &CopyFence);
			return done;
		}

		// ============================ the compute queue ============================

		void CVulkanDriver::createComputeQueue()
		{
			if (Context.ComputeQueueFamily == SVulkanContext::NoQueueFamily || !vk::GetSemaphoreCounterValue || !vk::WaitSemaphores)
				return;
			VkCommandPoolCreateInfo pool = {};
			pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
			pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			pool.queueFamilyIndex = Context.ComputeQueueFamily;
			VkSemaphoreTypeCreateInfo type = {};
			type.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
			type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
			VkSemaphoreCreateInfo semaphore = {};
			semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
			semaphore.pNext = &type;
			if (vulkanFailed("CVulkanDriver: compute command pool", vk::CreateCommandPool(Context.Device, &pool, nullptr, &ComputePool)) ||
				vulkanFailed("CVulkanDriver: compute semaphore", vk::CreateSemaphore(Context.Device, &semaphore, nullptr, &ComputeTimeline)) ||
				vulkanFailed("CVulkanDriver: compute semaphore", vk::CreateSemaphore(Context.Device, &semaphore, nullptr, &OrderTimeline)))
				return;
			vk::GetDeviceQueue(Context.Device, Context.ComputeQueueFamily, 0, &ComputeQueue);
		}

		void CVulkanDriver::destroyComputeQueue()
		{
			if (!Context.Device)
				return;
			FreeBatches.push_back(OpenBatch);
			FreeBatches.insert(FreeBatches.end(), PendingBatches.begin(), PendingBatches.end());
			for (size_t i = 0; i < FreeBatches.size(); ++i)
				delete FreeBatches[i].Arena;
			FreeBatches.clear();
			PendingBatches.clear();
			if (ComputeTimeline)
				vk::DestroySemaphore(Context.Device, ComputeTimeline, nullptr);
			if (OrderTimeline)
				vk::DestroySemaphore(Context.Device, OrderTimeline, nullptr);
			if (ComputePool)
				vk::DestroyCommandPool(Context.Device, ComputePool, nullptr);
		}

		bool CVulkanDriver::beginQueue(E_GPU_QUEUE queue)
		{
			followScene();
			if (!openQueue(true))
				return false;
			if (queue == EGQ_COMPUTE && queryFeature(EVDF_ASYNC_COMPUTE))
				ComputeThread = std::this_thread::get_id();
			return true;
		}

		u64 CVulkanDriver::endQueue()
		{
			followScene();
			if (!openQueue(false))
				return 0;
			if (!onComputeQueue())
				return insertFence();
			// Also without a dispatch, or with one that had to go to the graphics queue: the batch runs
			// behind that one, so its ticket stands for both.
			const bool submitted = openBatch() && submitCompute();
			ComputeThread = std::thread::id();
			return submitted ? ComputeSerial << 1 | 1 : insertFence();
		}

		VkCommandBuffer CVulkanDriver::beginCompute(const SVulkanComputeUse* filled)
		{
			return onComputeQueue() && openBatch() ? OpenBatch.CommandBuffer : beginOrdered(filled);
		}

		bool CVulkanDriver::openBatch()
		{
			if (FrameTouched)
			{
				submitCompute();
				if (canRecordIntoFrame() && !submitOpenFrame(VK_NULL_HANDLE))
					return false;
				FrameTouched = false;
			}
			if (OpenBatch.CommandBuffer)
				return true;

			if (PendingBatches.size() >= kMaxPendingUploads)
				reachCompute(PendingBatches.front().Serial, true);
			reclaimCompute();
			SVulkanComputeBatch batch;
			if (!FreeBatches.empty())
			{
				batch = FreeBatches.back();
				FreeBatches.pop_back();
			}
			else
			{
				VkCommandBufferAllocateInfo info = {};
				info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
				info.commandPool = ComputePool;
				info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				info.commandBufferCount = 1;
				if (vulkanFailed("CVulkanDriver: compute command buffer",
					vk::AllocateCommandBuffers(Context.Device, &info, &batch.CommandBuffer)))
					return false;
			}
			VkCommandBufferBeginInfo begin = {};
			begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if (vulkanFailed("CVulkanDriver: begin compute buffer", vk::BeginCommandBuffer(batch.CommandBuffer, &begin)))
			{
				FreeBatches.push_back(batch);
				return false;
			}
			OpenBatch = batch;
			// Until it has executed, so nothing it uses is destroyed behind the graphics queue's fences.
			openRecording(batch.CommandBuffer);
			return true;
		}

		bool CVulkanDriver::submitCompute()
		{
			if (!OpenBatch.CommandBuffer)
				return true;
			SVulkanComputeBatch batch = OpenBatch;
			OpenBatch = SVulkanComputeBatch();

			batch.Serial = ComputeSerial + 1;
			bool submitted = !vulkanFailed("CVulkanDriver: end compute buffer", vk::EndCommandBuffer(batch.CommandBuffer));
			if (submitted)
			{
				const u64 order = OrderSerial + 1;
				VkTimelineSemaphoreSubmitInfo values = {};
				values.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
				values.signalSemaphoreValueCount = 1;
				values.pSignalSemaphoreValues = &order;
				VkSubmitInfo submit = {};
				submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
				submit.pNext = &values;
				submit.signalSemaphoreCount = 1;
				submit.pSignalSemaphores = &OrderTimeline;

				std::lock_guard<std::mutex> queueLock(QueueMutex);
				submitted = !vulkanFailed("CVulkanDriver: order the compute queue",
					vk::QueueSubmit(Context.GraphicsQueue, 1, &submit, VK_NULL_HANDLE));
				if (submitted)
				{
					OrderSerial = order;
					const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
					values.waitSemaphoreValueCount = 1;
					values.pWaitSemaphoreValues = &order;
					values.pSignalSemaphoreValues = &batch.Serial;
					submit.waitSemaphoreCount = 1;
					submit.pWaitSemaphores = &OrderTimeline;
					submit.pWaitDstStageMask = &stage;
					submit.pSignalSemaphores = &ComputeTimeline;
					submit.commandBufferCount = 1;
					submit.pCommandBuffers = &batch.CommandBuffer;
					submitted = !vulkanFailed("CVulkanDriver: submit to the compute queue",
						vk::QueueSubmit(ComputeQueue, 1, &submit, VK_NULL_HANDLE));
				}
			}
			if (submitted)
			{
				ComputeSerial = batch.Serial;
				PendingBatches.push_back(batch);
				return true;
			}
			closeRecording(batch.CommandBuffer);
			if (batch.Arena)
				batch.Arena->reset();
			FreeBatches.push_back(batch);
			return false;
		}

		bool CVulkanDriver::reachCompute(u64 serial, bool wait)
		{
			if (serial <= CompletedCompute)
				return true;
			if (serial > ComputeSerial && !(wait && onComputeQueue() && submitCompute() && serial <= ComputeSerial))
				return false;
			u64 value = serial;
			VkResult result = VK_SUCCESS;
			if (wait)
			{
				VkSemaphoreWaitInfo info = {};
				info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
				info.semaphoreCount = 1;
				info.pSemaphores = &ComputeTimeline;
				info.pValues = &value;
				result = vk::WaitSemaphores(Context.Device, &info, UINT64_MAX);
			}
			else
				result = vk::GetSemaphoreCounterValue(Context.Device, ComputeTimeline, &value);
			// A lost device executes nothing any more.
			if (vulkanFailed("CVulkanDriver: compute semaphore", result))
				value = ComputeSerial;
			u64 completed = CompletedCompute;
			while (completed < value && !CompletedCompute.compare_exchange_weak(completed, value));
			return serial <= value;
		}

		void CVulkanDriver::reclaimCompute()
		{
			while (!PendingBatches.empty() && reachCompute(PendingBatches.front().Serial, false))
			{
				SVulkanComputeBatch& batch = PendingBatches.front();
				closeRecording(batch.CommandBuffer);
				if (batch.Arena)
					batch.Arena->reset();
				FreeBatches.push_back(batch);
				PendingBatches.pop_front();
			}
		}

		void CVulkanDriver::noteUse(VkCommandBuffer commandBuffer, SVulkanComputeUse& use, bool writes)
		{
			// Read first: this is per texture and draw, and only the first one of a frame has to write.
			const u64 frame = OwnsDevice ? RecordSerial : SVulkanComputeUse::AnyFrame, marked = use.Frame;
			if (marked != frame && marked != SVulkanComputeUse::AnyFrame && canRecordIntoFrame() &&
				commandBuffer == Frames[CurrentFrameIndex].CommandBuffer)
				use.Frame = frame;
			// A deferred context waits for all of the compute queue when it is executed.
			if (!ComputeQueue || ResourceOwner != this)
				return;
			if (onComputeQueue() && commandBuffer == OpenBatch.CommandBuffer)
			{
				use.Used = ComputeSerial + 1;
				if (writes)
					use.Written = ComputeSerial + 1;
				if (writes && use.Indexed)
					BindlessUse.Written = ComputeSerial + 1;
				return;
			}

			// A bindless dispatch may have read it.
			const u64 value = !writes ? use.Written.load() :
				core::max_(use.Used.load(), use.Indexed ? BindlessUse.Used.load() : 0);
			if (reachCompute(value, false))
				return;
			// What is not submitted yet can not be waited for on the GPU.
			if (value > ComputeSerial && onComputeQueue())
				submitCompute();
			const u64 wait = core::min_(value, ComputeSerial.load());
			if (canRecordIntoFrame() && commandBuffer == Frames[CurrentFrameIndex].CommandBuffer)
			{
				FrameComputeWait = core::max_(FrameComputeWait, wait);
				return;
			}
			std::lock_guard<std::recursive_mutex> lock(UploadMutex);
			for (size_t i = 0; i < OpenUploads.size(); ++i)
				if (OpenUploads[i].CommandBuffer == commandBuffer)
					OpenUploads[i].ComputeWait = core::max_(OpenUploads[i].ComputeWait, wait);
		}

		VkResult CVulkanDriver::submitGraphics(VkSubmitInfo submit, u64 computeWait, VkFence fence)
		{
			if (computeWait <= ResourceOwner->CompletedCompute)
				return vk::QueueSubmit(Context.GraphicsQueue, 1, &submit, fence);

			VkSemaphore semaphores[2] = {};
			VkPipelineStageFlags stages[2] = {};
			u64 waits[2] = {};
			const u64 noValue[1] = {}; // for a binary semaphore
			const VkTimelineSemaphoreSubmitInfo* const given = static_cast<const VkTimelineSemaphoreSubmitInfo*>(submit.pNext);
			u32 count = 0;
			if (submit.waitSemaphoreCount)
			{
				semaphores[count] = submit.pWaitSemaphores[0];
				waits[count] = given ? given->pWaitSemaphoreValues[0] : 0;
				stages[count++] = submit.pWaitDstStageMask[0];
			}
			semaphores[count] = ResourceOwner->ComputeTimeline;
			stages[count] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
			waits[count++] = computeWait;

			VkTimelineSemaphoreSubmitInfo values = {};
			values.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
			values.waitSemaphoreValueCount = count;
			values.pWaitSemaphoreValues = waits;
			values.signalSemaphoreValueCount = submit.signalSemaphoreCount;
			values.pSignalSemaphoreValues = given ? given->pSignalSemaphoreValues : noValue;
			submit.pNext = &values;
			submit.waitSemaphoreCount = count;
			submit.pWaitSemaphores = semaphores;
			submit.pWaitDstStageMask = stages;
			return vk::QueueSubmit(Context.GraphicsQueue, 1, &submit, fence);
		}

		bool CVulkanDriver::isComplete(const SVulkanTicket& ticket, bool wait)
		{
			if (ticket.Compute)
				return ResourceOwner->reachCompute(ticket.Compute, wait);
			if (ticket.Upload)
			{
				CVulkanDriver& owner = *ResourceOwner;
				std::lock_guard<std::recursive_mutex> lock(owner.UploadMutex);
				owner.reclaimUploads(wait ? ticket.Upload : 0);
				return owner.CompletedUploadSerial >= ticket.Upload;
			}
			if (ticket.Record <= CompletedRecordSerial)
				return true;
			if (ticket.Record == SliceMark.Record && ticket.Slice < SliceMark.Slice)
			{
				SVulkanTicket slice;
				slice.Upload = SliceMark.Upload;
				return isComplete(slice, wait);
			}
			if (ticket.Record == RecordSerial)
				return wait && flushOpenFrame();

			// Submitted with a frame: its slot still carries the serial, or the fence was waited on
			// when the slot was reused and CompletedRecordSerial says so.
			for (u32 i = 0; i < FrameCount; ++i)
			{
				if (Frames[i].RecordSerial != ticket.Record)
					continue;
				if (wait)
					vk::WaitForFences(Context.Device, 1, &Frames[i].Fence, VK_TRUE, UINT64_MAX);
				else if (vk::GetFenceStatus(Context.Device, Frames[i].Fence) == VK_NOT_READY)
					return false;
				CompletedRecordSerial = ticket.Record;
				return true;
			}
			return false;
		}

		u64 CVulkanDriver::markSubmitted()
		{
			SVulkanTicket ticket;
			VkCommandBuffer commandBuffer = beginUpload();
			if (commandBuffer != VK_NULL_HANDLE)
				endUpload(commandBuffer, nullptr, &ticket);
			return ticket.Upload;
		}

		u64 CVulkanDriver::insertFence()
		{
			followScene();
			// The ones nobody asks about.
			while (!Tickets.empty() && isComplete(Tickets.front(), false))
				Tickets.pop_front();
			SVulkanTicket ticket;
			if (canRecordIntoFrame())
			{
				ticket.Record = RecordSerial;
				ticket.Slice = Frames[CurrentFrameIndex].CurrentCommandBuffer;
			}
			else if (!(ticket.Upload = markSubmitted()))
				return 0;
			Tickets.push_back(ticket);
			return ++LastTicket << 1;
		}

		// The lowest bit of a ticket tells the queues apart.
		bool CVulkanDriver::reachTicket(u64 ticket, bool wait)
		{
			const bool compute = ticket & 1;
			ticket >>= 1;
			if (compute)
				return reachCompute(ticket, wait);
			if (ticket > LastTicket)
				return false;
			if (wait)
				followScene();
			while (LastTicket - Tickets.size() < ticket)
			{
				const SVulkanTicket& oldest = Tickets.front();
				if (!oldest.Upload && oldest.Record == RecordSerial && canRecordIntoFrame() &&
					oldest.Slice == Frames[CurrentFrameIndex].CurrentCommandBuffer && submitOpenFrame(VK_NULL_HANDLE))
				{
					// The frame's fence comes with its last slice, so what is submitted by now gets one of its own.
					SliceMark.Upload = markSubmitted();
					SliceMark.Record = SliceMark.Upload ? RecordSerial : 0;
					SliceMark.Slice = Frames[CurrentFrameIndex].CurrentCommandBuffer;
				}
				if (!isComplete(oldest, wait))
					return false;
				Tickets.pop_front();
			}
			return true;
		}

		void CVulkanDriver::retire(const SVulkanRetired& retired)
		{
			if (!retired.Buffer && !retired.Image && !retired.View && !retired.TexelView && !retired.Sampler &&
				!retired.Memory && !retired.Semaphore && !retired.DescriptorPool && !retired.Structure &&
				retired.BindlessTexture == ~0u && retired.BindlessBuffer == ~0u && !retired.Held)
				return;
			CVulkanDriver& owner = *ResourceOwner;
			std::lock_guard<std::mutex> lock(owner.RetireMutex);
			SVulkanRetiredEntry entry = { retired, ++owner.RetireClock };
			owner.RetiredLoose.push_back(entry);
		}

		bool CVulkanDriver::bindSparse(const VkBindSparseInfo& bindInfo)
		{
			// The queue does not order a binding with the command buffers around it, and none of them
			// may be using the memory: the GPU is waited for on both sides.
			if (canRecordIntoFrame() && !flushOpenFrame())
				return false;
			if (onComputeQueue())
				submitCompute();
			reachCompute(ComputeSerial, true);
			{
				std::lock_guard<std::mutex> queueLock(ResourceOwner->QueueMutex);
				vk::QueueWaitIdle(Context.GraphicsQueue);
				if (vulkanFailed("CVulkanDriver: vkQueueBindSparse",
					vk::QueueBindSparse(Context.GraphicsQueue, 1, &bindInfo, VK_NULL_HANDLE)))
					return false;
				vk::QueueWaitIdle(Context.GraphicsQueue);
			}

			// The memory may have been written through another image.
			VkCommandBuffer commandBuffer = beginOrdered();
			if (commandBuffer != VK_NULL_HANDLE)
			{
				VkMemoryBarrier barrier = {};
				barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
				barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
				vk::CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
					VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
				endOrdered(commandBuffer);
			}
			return true;
		}

		void CVulkanDriver::openRecording(const void* key)
		{
			CVulkanDriver& owner = *ResourceOwner;
			std::lock_guard<std::mutex> lock(owner.RetireMutex);
			for (size_t i = 0; i < owner.OpenRecordings.size(); ++i)
				if (owner.OpenRecordings[i].Key == key)
					return;
			SVulkanOpenRecording recording = { key, ++owner.RetireClock };
			owner.OpenRecordings.push_back(recording);
		}

		void CVulkanDriver::closeRecording(const void* key)
		{
			CVulkanDriver& owner = *ResourceOwner;
			std::lock_guard<std::mutex> lock(owner.RetireMutex);
			for (size_t i = 0; i < owner.OpenRecordings.size(); ++i)
			{
				if (owner.OpenRecordings[i].Key != key)
					continue;
				owner.OpenRecordings.erase(owner.OpenRecordings.begin() + i);
				return;
			}
		}

		void CVulkanDriver::drainRetired(const void* key, std::vector<SVulkanRetired>& out)
		{
			CVulkanDriver& owner = *ResourceOwner;
			std::lock_guard<std::mutex> lock(owner.RetireMutex);
			// Retired before a recording opened, a handle cannot be in it.
			u64 oldestOther = ~0ull;
			for (size_t i = 0; i < owner.OpenRecordings.size(); ++i)
				if (owner.OpenRecordings[i].Key != key && owner.OpenRecordings[i].Stamp < oldestOther)
					oldestOther = owner.OpenRecordings[i].Stamp;
			while (!owner.RetiredLoose.empty() && owner.RetiredLoose.front().Stamp < oldestOther)
			{
				out.push_back(owner.RetiredLoose.front().Handles);
				owner.RetiredLoose.pop_front();
			}
		}

		CVulkanComputeArena& CVulkanDriver::getComputeArena(VkCommandBuffer commandBuffer)
		{
			CVulkanComputeArena** arena = &Frames[CurrentFrameIndex].ComputeArena;
			if (onComputeQueue() && commandBuffer == OpenBatch.CommandBuffer)
				arena = &OpenBatch.Arena;
			else if (!canRecordIntoFrame() || commandBuffer != Frames[CurrentFrameIndex].CommandBuffer)
				arena = &ResourceOwner->OpenUploads.back().ComputeArena;
			if (!*arena)
				*arena = new CVulkanComputeArena(ResourceOwner->Context);
			return **arena;
		}

		bool CVulkanDriver::flushOpenFrame()
		{
			if (!canRecordIntoFrame())
				return false;

			if (!FlushFence)
			{
				VkFenceCreateInfo fenceInfo = {};
				fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
				if (vulkanFailed("CVulkanDriver: flush fence",
					vk::CreateFence(Context.Device, &fenceInfo, nullptr, &FlushFence)))
					return false;
			}
			if (!submitOpenFrame(FlushFence))
				return false;
			vulkanFailed("CVulkanDriver: wait for flush",
				vk::WaitForFences(Context.Device, 1, &FlushFence, VK_TRUE, UINT64_MAX));
			vk::ResetFences(Context.Device, 1, &FlushFence);
			CompletedRecordSerial = RecordSerial++;
			return true;
		}

		bool CVulkanDriver::submitOpenFrame(VkFence fence)
		{
			if (!canRecordIntoFrame())
				return false;

			// The slice goes on executing while the next one is recorded, hence a buffer of its own.
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			if (frame.CurrentCommandBuffer + 1 >= frame.CommandBuffers.size() && !addFrameCommandBuffer(frame))
				return false;

			suspendRendering();
			endStatistics();
			endStreamPiece();
			if (vulkanFailed("CVulkanDriver::submitOpenFrame: vkEndCommandBuffer", vk::EndCommandBuffer(frame.CommandBuffer)))
				return false;

			VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			VkSubmitInfo submit = {};
			submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			if (!FrameImageWaited)
			{
				submit.waitSemaphoreCount = 1;
				submit.pWaitSemaphores = &frame.ImageAvailable;
				submit.pWaitDstStageMask = &waitStage;
			}
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &frame.CommandBuffer;
			bool submitted = false;
			{
				std::lock_guard<std::mutex> queueLock(ResourceOwner->QueueMutex);
				submitted = !vulkanFailed("CVulkanDriver::submitOpenFrame: vkQueueSubmit",
					submitGraphics(submit, FrameComputeWait, fence));
			}
			FrameImageWaited = FrameImageWaited || submitted;
			FrameTouched = false;
			FrameComputeWait = 0;

			// Rings, descriptor pools and the frame's fence stay as they are.
			frame.CommandBuffer = frame.CommandBuffers[++frame.CurrentCommandBuffer];
			VkCommandBufferBeginInfo begin = {};
			begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			vulkanFailed("CVulkanDriver::submitOpenFrame: vkBeginCommandBuffer",
				vk::BeginCommandBuffer(frame.CommandBuffer, &begin));
			beginStatistics();
			beginStreamPiece();
			return submitted;
		}

		void CVulkanDriver::OnResize(const core::dimension2d<u32>& size)
		{
			if (!Context.Device)
				return;
			// The recording frame references the acquired swapchain image and its view.
			if (SceneOpen)
			{
				PendingResize = size;
				ResizePending = true;
				return;
			}
			if (Swapchain && size.Width == SwapchainExtent.width && size.Height == SwapchainExtent.height)
			{
				// The first swapchain already had the size of the window, which need not be the one asked for.
				CNullDriver::OnResize(size);
				return;
			}
			if (recreateSwapchain(size))
				resetViewPorts(core::dimension2d<u32>(SwapchainExtent.width, SwapchainExtent.height));
		}

		core::dimension2du CVulkanDriver::getMaxTextureSize() const
		{
			const u32 limit = Context.DeviceProperties.limits.maxImageDimension2D;
			return core::dimension2du(limit ? limit : 2048, limit ? limit : 2048);
		}

		bool CVulkanDriver::queryTextureFormat(ECOLOR_FORMAT format, u32 usage) const
		{
			if (format >= ECF_UNKNOWN || Context.PhysicalDevice == VK_NULL_HANDLE)
				return false;
			const VkFormat vkFormat = CVulkanTexture::getCreatedFormat(Context, format,
				(usage & (EFU_RENDER_TARGET | EFU_BLEND | EFU_UNORDERED_ACCESS)) != 0);
			VkFormatProperties properties = {};
			vk::GetPhysicalDeviceFormatProperties(Context.PhysicalDevice, vkFormat, &properties);

			const VkFormatFeatureFlags target = CVulkanTexture::isDepthFormat(vkFormat) ?
				VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
			VkFormatFeatureFlags needed = 0;
			if (usage & (EFU_SAMPLE | EFU_FILTER))
				needed |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
			if (usage & EFU_FILTER)
				needed |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
			if (usage & EFU_RENDER_TARGET)
				needed |= target;
			if (usage & EFU_BLEND)
				needed |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
			if (usage & EFU_UNORDERED_ACCESS)
				needed |= VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
			return (properties.optimalTilingFeatures & needed) == needed;
		}

		u32 CVulkanDriver::queryMultisampleLevels(ECOLOR_FORMAT format, u32 numSamples) const
		{
			if (numSamples <= 1)
				return 1;
			// Power of two only, and it has to be in both attachment masks: a draw writes colour
			// and depth at the same sample count.
			if (numSamples > 64 || (numSamples & (numSamples - 1)) != 0)
				return 0;

			const VkSampleCountFlags supported =
				Context.DeviceProperties.limits.framebufferColorSampleCounts &
				Context.DeviceProperties.limits.framebufferDepthSampleCounts;
			if (!(supported & numSamples))
				return 0;
			// What an integer format has, for example, is less than the limits say.
			const VkFormat created = CVulkanTexture::getCreatedFormat(Context, format, true);
			VkImageFormatProperties properties = {};
			return created != VK_FORMAT_UNDEFINED && vk::GetPhysicalDeviceImageFormatProperties(Context.PhysicalDevice, created,
				VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT |
				(CVulkanTexture::isDepthFormat(created) ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT),
				0, &properties) == VK_SUCCESS && (properties.sampleCounts & numSamples);
		}

		bool CVulkanDriver::setClipPlane(u32 index, const core::plane3df& plane, bool enable)
		{
			if (index > 2)
				return false;
			ClipPlanes[index] = plane;
			enableClipPlane(index, enable);
			return true;
		}

		void CVulkanDriver::enableClipPlane(u32 index, bool enable)
		{
			if (index > 2)
				return;
			ClipPlaneEnabled[index] = enable;
		}

		bool CVulkanDriver::queryFeature(E_VIDEO_DRIVER_FEATURE feature) const
		{
			// The disableFeature() mask, as CD3D11Driver honours it. NOT CNullDriver::queryFeature():
			// that one is an unconditional "false" which used to hide the whole table below.
			if (feature < 0 || feature >= EVDF_COUNT || !FeatureEnabled[feature])
				return false;

			switch (feature)
			{
			case EVDF_OCCLUSION_QUERY:
				return Occlusion && Occlusion->isValid();
			case EVDF_GPU_TIMER:
				return GpuTimer && GpuTimer->isValid();
			case EVDF_COMPUTING_SHADER_4_0:
			case EVDF_COMPUTING_SHADER_4_1:
			case EVDF_COMPUTING_SHADER_5_0:
			case EVDF_BOUND_COMPUTE_PIPELINE:
				return Compute && Compute->isReady();
			case EVDF_ASYNC_COMPUTE:
				return ResourceOwner->ComputeQueue && Compute && Compute->isReady();
			// Only when the swapchain depth buffer actually got a stencil aspect (asked for through
			// SIrrlichtCreationParameters::Stencilbuffer and offered by the device).
			case EVDF_STENCIL_BUFFER:
				return depthFormatHasStencil(DepthFormat);
			case EVDF_RENDER_TO_TARGET:
			case EVDF_HARDWARE_TL:
			case EVDF_MULTITEXTURE:
			case EVDF_BILINEAR_FILTER:
			case EVDF_MIP_MAP:
			case EVDF_MIP_MAP_AUTO_UPDATE:
			case EVDF_TEXTURE_NPOT:
			case EVDF_TEXTURE_NSQUARE:
			case EVDF_TEXTURE_ARRAY:
			case EVDF_COLOR_MASK:
			case EVDF_BLEND_OPERATIONS:
			case EVDF_BLEND_SEPARATE:
				return true;
			case EVDF_TEXTURE_COMPRESSED_DXT:
			case EVDF_VERTEX_BUFFER_OBJECT:
			case EVDF_FRAMEBUFFER_OBJECT:
			case EVDF_MULTIPLE_RENDER_TARGETS:
			case EVDF_POLYGON_OFFSET:
			case EVDF_STENCIL_STATE:
			case EVDF_SCISSOR:
			case EVDF_GRAPHICS_BUFFERS:
			case EVDF_TEXTURE_REGIONS:
			case EVDF_FENCES:
			case EVDF_RENDER_PASS:
			case EVDF_READ_ONLY_DEPTH:
			case EVDF_TEXTURE_VIEWS:
			case EVDF_MULTISAMPLE_TEXTURES:
			case EVDF_TRANSIENT_TARGETS:
			// alphaToCoverageEnable is core pipeline state; multisampled render targets resolve
			// into their sampled image at the end of the pass (see CVulkanTexture).
			case EVDF_ALPHA_TO_COVERAGE:
			case EVDF_TEXTURE_MULTISAMPLING:
				return true;
			// Else an RWBuffer<T> has the format that the shader declares, whatever the buffer holds.
			case EVDF_TYPED_BUFFERS:
				return Context.HasFormatlessStorage;
			// The per-target IRenderTarget blend/mask of setRenderTarget(array) needs independentBlend.
			case EVDF_MRT_BLEND:
			case EVDF_MRT_COLOR_MASK:
			case EVDF_MRT_BLEND_FUNC:
				return Context.HasIndependentBlend;
			// Only a user material reaches this stage, and only if the device offered it. Vulkan has
			// no shader models, so the three "GS 4.0/4.1/5.0" flags say exactly the same thing.
			// E_VIDEO_DRIVER_FEATURE has no tessellation entry, hence none here either -- the pair is
			// enabled on the device all the same, see createLogicalDevice().
			case EVDF_GEOMETRY_SHADER:
			case EVDF_GEOMETRY_SHADER_4_0:
			case EVDF_GEOMETRY_SHADER_4_1:
			case EVDF_GEOMETRY_SHADER_5_0:
			case EVDF_LAYERED_RENDERING:
				return HasGeometryShader;
			// Which source language a user material may be written in is a build-time question: the
			// two front ends are optional, and a build with neither takes pre-compiled SPIR-V only.
			// The compile target of an HLSL shader is ignored, so every model up to 5.0 is as good as HLSL itself.
			case EVDF_HLSL:
			case EVDF_VERTEX_SHADER_1_1:
			case EVDF_VERTEX_SHADER_2_0:
			case EVDF_VERTEX_SHADER_3_0:
			case EVDF_VERTEX_SHADER_4_0:
			case EVDF_VERTEX_SHADER_4_1:
			case EVDF_VERTEX_SHADER_5_0:
			case EVDF_PIXEL_SHADER_1_1:
			case EVDF_PIXEL_SHADER_1_2:
			case EVDF_PIXEL_SHADER_1_3:
			case EVDF_PIXEL_SHADER_1_4:
			case EVDF_PIXEL_SHADER_2_0:
			case EVDF_PIXEL_SHADER_3_0:
			case EVDF_PIXEL_SHADER_4_0:
			case EVDF_PIXEL_SHADER_4_1:
			case EVDF_PIXEL_SHADER_5_0:
#ifdef _IRR_COMPILE_WITH_VULKAN_DXC_
				return true;
#else
				return false;
#endif
			case EVDF_ARB_GLSL:
#ifdef _IRR_COMPILE_WITH_VULKAN_GLSLANG_
				return true;
#else
				return false;
#endif
			// --- The D3D11.x additions, see doc/d3d11-feature-api.md ---
			case EVDF_DUAL_SOURCE_BLEND:
				return Context.HasDualSrcBlend;
			case EVDF_LOGIC_OP:
				return Context.HasLogicOp;
			case EVDF_LAYER_FROM_VERTEX_SHADER:
				return Context.HasLayerFromVertexShader;
			case EVDF_CONSERVATIVE_RASTERIZATION:
				return Context.HasConservativeRaster;
			case EVDF_PIXEL_SHADER_STENCIL_REF:
				return Context.HasStencilExport;
			case EVDF_SHADER_MODEL_6:
				return Context.HlslTarget.Waves;
			case EVDF_MESH_SHADER:
				return Context.HasMeshShader && Context.HlslTarget.Waves && vk::CmdDrawMeshTasksEXT && vk::CmdDrawMeshTasksIndirectEXT;
			case EVDF_RAY_QUERY:
				return ResourceOwner->Context.HlslTarget.RayQuery && Compute && Compute->isReady();
			case EVDF_RAY_TRACING_PIPELINE:
				return ResourceOwner->Context.MaxRayRecursion && Compute && Compute->isReady() && vk::CreateRayTracingPipelinesKHR &&
					vk::GetRayTracingShaderGroupHandlesKHR && vk::CmdTraceRaysKHR;
			case EVDF_SHADER_16BIT_TYPES:
				return Context.HlslTarget.Native16Bit;
			case EVDF_MULTIVIEW:
				return ViewSupport.MaxViews != 0;
			case EVDF_SHADING_RATE_IMAGE:
				return ShadingRateTileSize != 0;
			case EVDF_PIXEL_SHADER_UAV:
				return Context.HasFragmentStores;
			case EVDF_RASTERIZER_ORDERED_VIEWS:
				return Context.HasFragmentShaderInterlock && queryFeature(EVDF_PIXEL_SHADER_UAV);
			case EVDF_DEPTH_CLAMP:
				return Context.HasDepthClamp;
			case EVDF_SAMPLE_POSITIONS:
				return SamplePositionCounts != 0;
			case EVDF_VARIABLE_RATE_SHADING:
				return Context.ShadingRates != 0;
			case EVDF_DEPTH_BOUNDS:
				return Context.HasDepthBounds;
			case EVDF_MULTIPLE_VIEWPORTS:
				return Context.HasMultiViewport;
			case EVDF_MINMAX_FILTER:
				return Context.HasSamplerFilterMinmax;
			case EVDF_DRAW_RANGE:
				return Context.HasDrawParameters;
			case EVDF_INSTANCE_STEP_RATE:
				return Context.HasInstanceDivisor;
			case EVDF_TESSELLATION:
				return Context.HasTessellation;
			case EVDF_STREAM_OUTPUT_BUFFERS:
				return Context.HasStreamOutputBuffers;
			case EVDF_MULTI_DRAW_INDIRECT:
				return Context.HasIndirectFirstInstance && Context.HasDrawParameters;
			case EVDF_INDIRECT_COUNT:
				return queryFeature(EVDF_MULTI_DRAW_INDIRECT) && vk::CmdDrawIndirectCountKHR && vk::CmdDrawIndexedIndirectCountKHR;
			case EVDF_PREDICATION:
				return Context.HasConditionalRendering && Occlusion && Occlusion->isValid();
			case EVDF_FRAME_LATENCY:
				return OwnsDevice;
			case EVDF_VIDEO_MEMORY_INFO:
				return Context.HasMemoryBudget;
			case EVDF_HDR_METADATA:
				return OwnsDevice && Context.HasHdrMetadata;
			case EVDF_SHARED_TEXTURES:
				return OwnsDevice && Context.HasSharedTextures;
			case EVDF_TIMER_QUERY:
				return OwnsDevice && Context.DeviceProperties.limits.timestampComputeAndGraphics == VK_TRUE;
			case EVDF_TILED_RESOURCES:
				return Context.HasSparseResidency;
			case EVDF_BINDLESS:
				return Context.HasBindless;
			case EVDF_NATIVE_DEFERRED_CONTEXT:
				return true;
			default:
				return false;
			}
		}

		void CVulkanDriver::setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat)
		{
			Matrices[state] = mat;
		}

		void CVulkanDriver::setMaterial(const SMaterial& material)
		{
			Material = material;
			OverrideMaterial.apply(Material);
		}

		void CVulkanDriver::setViewPort(const core::rect<s32>& area)
		{
			SViewport viewport;
			viewport.Area = area;
			applyViewPorts(&viewport, 1);
		}

		void CVulkanDriver::setViewPorts(const core::array<core::rect<s32> >& areas)
		{
			core::array<SViewport> viewports;
			for (u32 i = 0; i < areas.size(); ++i)
			{
				viewports.push_back(SViewport());
				viewports[i].Area = areas[i];
			}
			applyViewPorts(viewports.const_pointer(), viewports.size());
		}

		bool CVulkanDriver::setViewPortRanges(const core::array<SViewport>& viewports)
		{
			return areViewPortRangesValid(viewports) && applyViewPorts(viewports.const_pointer(), viewports.size());
		}

		bool CVulkanDriver::setScissorRects(const core::array<core::rect<s32> >& rects)
		{
			if (rects.size() > 16)
				return false;
			ScissorRects = rects;
			setScissorFromClip(nullptr);
			return true;
		}

		bool CVulkanDriver::applyViewPorts(const SViewport* viewports, u32 count)
		{
			const u32 limit = Context.HasMultiViewport ? core::min_(16u, Context.DeviceProperties.limits.maxViewports) : 1u;
			const core::rect<s32> bounds(0, 0, (s32)CurrentRenderTargetSize.Width, (s32)CurrentRenderTargetSize.Height);
			u32 used = 0;
			for (u32 i = 0; i < count && used < limit; ++i)
			{
				core::rect<s32> vp = viewports[i].Area;
				vp.clipAgainst(bounds);
				// getViewPort() feeding back an empty rect makes GUI hit-testing collapse.
				if (vp.getWidth() <= 0 || vp.getHeight() <= 0)
					continue;
				ViewportAreas[used] = vp;
				// Positive height: the y flip is done in the vertex shaders (see the GLSL sources under
				// vulkan/shaders), so flipping the viewport too would cancel it out.
				Viewports[used++] = { (float)vp.UpperLeftCorner.X, (float)vp.UpperLeftCorner.Y,
					(float)vp.getWidth(), (float)vp.getHeight(), viewports[i].MinDepth, viewports[i].MaxDepth };
			}
			if (!used)
				return false;
			ViewPort = ViewportAreas[0];
			ViewportCount = used;
			ScissorRects.clear();
			if (SceneOpen)
				recordViewPorts();
			return true;
		}

		void CVulkanDriver::resetViewPorts(const core::dimension2d<u32>& size)
		{
			ViewPort = ViewportAreas[0] = core::rect<s32>(0, 0, (s32)size.Width, (s32)size.Height);
			Viewports[0] = { 0.0f, 0.0f, (float)size.Width, (float)size.Height, 0.0f, 1.0f };
			ViewportCount = 1;
			ScissorRects.clear();
		}

		void CVulkanDriver::recordViewPorts()
		{
			vk::CmdSetViewport(Frames[CurrentFrameIndex].CommandBuffer, 0, ViewportCount, Viewports);
			recordScissors(nullptr);
		}

		void CVulkanDriver::setScissorFromClip(const core::rect<s32>* clip)
		{
			if (SceneOpen)
				recordScissors(clip);
		}

		void CVulkanDriver::recordScissors(const core::rect<s32>* clip)
		{
			VkRect2D scissors[16];
			for (u32 i = 0; i < ViewportCount; ++i)
			{
				// Always bounded by the viewport: D3D clips to it on its own, Vulkan clips to the scissor.
				core::rect<s32> area = getScissor(ScissorRects, i, ViewportAreas[i]);
				if (clip)
					area.clipAgainst(*clip);
				// Vulkan rejects a negative offset or extent.
				scissors[i].offset = { core::max_(area.UpperLeftCorner.X, 0), core::max_(area.UpperLeftCorner.Y, 0) };
				scissors[i].extent = { (u32)core::max_(area.getWidth(), 0), (u32)core::max_(area.getHeight(), 0) };
			}
			vk::CmdSetScissor(Frames[CurrentFrameIndex].CommandBuffer, 0, ViewportCount, scissors);
		}

		void CVulkanDriver::clearZBuffer()
		{
			if (!ensureRendering() || (RenderTargetActive && RenderTarget->getDepthFormat() == VK_FORMAT_UNDEFINED))
				return;

			VkImageAspectFlags aspects = writesReadOnly(true, false) ? 0 : VK_IMAGE_ASPECT_DEPTH_BIT;
			// Stencil goes with it, as the D3D12 driver's ClearDepthStencilView() clears both.
			if (currentTargetHasStencil() && !writesReadOnly(false, true))
				aspects |= VK_IMAGE_ASPECT_STENCIL_BIT;
			if (aspects)
				clearDepthStencil(aspects);
		}

		void CVulkanDriver::clearDepthStencil(VkImageAspectFlags aspects)
		{
			VkClearAttachment clear = {}; // to 0: reversed-Z, see beginRendering()
			clear.aspectMask = aspects;
			if (RenderTargetActive && RenderTarget->getPass().hasViewGap())
			{
				suspendRendering();
				clearViewRuns(&clear, 1);
				ensureRendering();
			}
			else
				recordClears(&clear, 1);
		}

		void CVulkanDriver::recordClears(const VkClearAttachment* clears, u32 count)
		{
			VkClearRect rect = {};
			rect.rect.extent.width = CurrentRenderTargetSize.Width;
			rect.rect.extent.height = CurrentRenderTargetSize.Height;
			rect.layerCount = RenderTargetActive ? RenderTarget->getPass().getClearLayers() : 1;
			vk::CmdClearAttachments(Frames[CurrentFrameIndex].CommandBuffer, count, clears, 1, &rect);
		}

		void CVulkanDriver::clearViewRuns()
		{
			VkClearAttachment clears[SVulkanPass::MaxColorAttachments + 1];
			u32 count = 0;
			const SVulkanPass& pass = RenderTarget->getPass();
			const VkRenderingInfo& info = RenderTarget->getRenderingInfo(true);
			for (u32 i = 0; i < pass.ColorCount; ++i)
				if (pass.Color[i].Clear)
					clears[count++] = { VK_IMAGE_ASPECT_COLOR_BIT, i, info.pColorAttachments[i].clearValue };
			if (pass.Depth.Clear || pass.ClearStencil)
				clears[count++] = { (pass.Depth.Clear ? VK_IMAGE_ASPECT_DEPTH_BIT : 0u) |
					(pass.ClearStencil && pass.hasStencil() ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u), 0, {} };
			if (count)
				clearViewRuns(clears, count);
		}

		void CVulkanDriver::clearViewRuns(const VkClearAttachment* clears, u32 count)
		{
			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			endStatistics();
			VkRenderingInfo info = RenderTarget->getRenderingInfo(false);
			for (u32 rest = ViewMask; rest; rest &= ~info.viewMask)
			{
				info.viewMask = rest & ~(rest + (rest & (~rest + 1))); // up to the next bit that is not set
				recordAttachmentBarrier();
				vk::CmdBeginRendering(commandBuffer, &info);
				beginConditionalBlock();
				recordClears(clears, count);
				endConditionalBlock();
				vk::CmdEndRendering(commandBuffer);
			}
		}

		void CVulkanDriver::resolveDrawProgram(const SMaterial& material,
			IVertexDescriptor* descriptor, SVulkanDrawProgram& out) const
		{
			// A user shader answers first: it owns every stage it declares plus its own pipeline
			// layout, built from its reflection at registration time.
			if (const CVulkanUserMaterial* user = getUserMaterial(material.MaterialType))
			{
				out.Vertex = user->getModule(EVUS_VERTEX);
				out.Fragment = user->getModule(EVUS_FRAGMENT);
				out.Geometry = user->getModule(EVUS_GEOMETRY);
				out.TessControl = user->getModule(EVUS_HULL);
				out.TessEval = user->getModule(EVUS_DOMAIN);
				out.Layout = getUserLayout(material.MaterialType).PipelineLayout;
				out.EntryPoints.Vertex = user->getEntryPoint(EVUS_VERTEX);
				out.EntryPoints.Fragment = user->getEntryPoint(EVUS_FRAGMENT);
				out.EntryPoints.Geometry = user->getEntryPoint(EVUS_GEOMETRY);
				out.EntryPoints.TessControl = user->getEntryPoint(EVUS_HULL);
				out.EntryPoints.TessEval = user->getEntryPoint(EVUS_DOMAIN);
				return;
			}

			// EVT_2TCOORDS meshes take the second-UV variant of the 12 multi-texture materials;
			// getVertexModule()/getFragmentModule() fall back on their own when there is none.
			const bool use2TCoords = descriptor && descriptor->getID() == EVT_2TCOORDS;
			const CVulkanMaterialRenderer* renderer = getNativeRenderer(material.MaterialType);

			out.Vertex = renderer ? renderer->getVertexModule(use2TCoords) : VK_NULL_HANDLE;
			out.Fragment = renderer ? renderer->getFragmentModule(use2TCoords) : VK_NULL_HANDLE;
			out.Layout = BuiltInPipelineLayout;

			// Unregistered or foreign MaterialType: draw it opaque with the solid shaders rather
			// than hand a null module to the pipeline cache.
			const CVulkanMaterialRenderer* solid = getNativeRenderer(EMT_SOLID);
			if (out.Vertex == VK_NULL_HANDLE && solid)
				out.Vertex = solid->getVertexModule(false);
			if (out.Fragment == VK_NULL_HANDLE && solid)
				out.Fragment = solid->getFragmentModule(false);
		}

		void CVulkanDriver::warnSecondSource() const
		{
			if (!WarnedSrc1OnMrtSlot)
				os::Printer::log("CVulkanDriver: EBF_SRC1_* is only valid on render target 0, using EBF_ONE on the "
					"other targets", ELL_WARNING);
			WarnedSrc1OnMrtSlot = true;
		}

		void CVulkanDriver::warnNoIndependentBlend() const
		{
			if (!WarnedNoIndependentBlend)
				os::Printer::log("CVulkanDriver: the device has no independentBlend, every render target blends "
					"like the first", ELL_WARNING);
			WarnedNoIndependentBlend = true;
		}

		SVulkanPipelineKey CVulkanDriver::buildPipelineKeyFromMaterial(const SMaterial& material,
			const SVulkanDrawProgram& program, const SVulkanVertexInputState& vertexInput,
			VkPrimitiveTopology topology, const SVulkanStencilOverride* stencil) const
		{
			SVulkanPipelineKey key;

			// Baked at registration, whichever kind of renderer owns the type -- a user shader has
			// no blend state of its own and inherits its base material's. Only EMT_ONETEXTURE_BLEND
			// overrides it, just below.
			const CVulkanMaterialRenderer* renderer = getNativeRenderer(material.MaterialType);
			const CVulkanUserMaterial* user = getUserMaterial(material.MaterialType);
			E_MATERIAL_TYPE baseType = material.MaterialType;
			if (renderer)
			{
				key.BlendMode = renderer->BlendMode;
				key.CustomSrcColorFactor = renderer->CustomSrcColorFactor;
				key.CustomDstColorFactor = renderer->CustomDstColorFactor;
				key.CustomSrcAlphaFactor = renderer->CustomSrcAlphaFactor;
				key.CustomDstAlphaFactor = renderer->CustomDstAlphaFactor;
				key.CustomBlendOp = key.CustomAlphaBlendOp = renderer->CustomBlendOp;
				baseType = renderer->BaseMaterialType;
			}
			else if (user)
			{
				key.BlendMode = user->BlendMode;
				key.CustomSrcColorFactor = user->CustomSrcColorFactor;
				key.CustomDstColorFactor = user->CustomDstColorFactor;
				key.CustomSrcAlphaFactor = user->CustomSrcAlphaFactor;
				key.CustomDstAlphaFactor = user->CustomDstAlphaFactor;
				key.CustomBlendOp = key.CustomAlphaBlendOp = user->CustomBlendOp;
				baseType = user->BaseMaterialType;
			}

			key.VSHash = vulkanHandleHash(program.Vertex);
			key.PSHash = vulkanHandleHash(program.Fragment);
			key.GSHash = vulkanHandleHash(program.Geometry);
			key.HSHash = vulkanHandleHash(program.TessControl);
			key.DSHash = vulkanHandleHash(program.TessEval);
			key.PipelineLayoutHash = vulkanHandleHash(program.Layout);
			key.VertexLayoutHash = vertexInput.hash();
			key.Mesh = user && user->Mesh;

			// EMT_ONETEXTURE_BLEND encodes its factors per instance in MaterialTypeParam, so they
			// cannot be baked into the renderer and are decoded on every draw.
			if (material.MaterialType == EMT_ONETEXTURE_BLEND || baseType == EMT_ONETEXTURE_BLEND)
			{
				E_BLEND_FACTOR srcFact, dstFact;
				E_MODULATE_FUNC modulate;
				u32 alphaSource;
				unpack_textureBlendFunc(srcFact, dstFact, modulate, alphaSource, material.MaterialTypeParam);
				key.BlendMode = SVulkanPipelineKey::EBlendMode::Custom;
				key.CustomSrcColorFactor = getVulkanBlendFactor(srcFact, false);
				key.CustomDstColorFactor = getVulkanBlendFactor(dstFact, false);
				key.CustomSrcAlphaFactor = getVulkanBlendFactor(srcFact, true);
				key.CustomDstAlphaFactor = getVulkanBlendFactor(dstFact, true);
				// modulate and alphaSource are not applied, same limitation as the D3D12 backend.
			}

			// SMaterial::BlendOperation/BlendFactor, independent of MaterialType. BlendFactor == 0
			// is not "no factors packed but blending on": unpacking it yields ZERO everywhere, which
			// renders black, so the base blend above is kept in that case.
			SMaterialBlend blend;
			if (blend.read(material, 0))
			{
				key.BlendMode = SVulkanPipelineKey::EBlendMode::Custom;
				key.CustomBlendOp = getVulkanBlendOp(blend.ColorOp);
				key.CustomAlphaBlendOp = getVulkanBlendOp(blend.AlphaOp);
				key.CustomSrcColorFactor = getVulkanBlendFactor(blend.SrcColor, false);
				key.CustomDstColorFactor = getVulkanBlendFactor(blend.DstColor, false);
				key.CustomSrcAlphaFactor = getVulkanBlendFactor(blend.SrcAlpha, true);
				key.CustomDstAlphaFactor = getVulkanBlendFactor(blend.DstAlpha, true);
			}

			// Attachment formats of what is bound right now: a pipeline whose formats disagree with
			// the running VkRenderingInfo is invalid, exactly as a D3D12 PSO's RTV formats are.
			if (RenderTargetActive)
			{
				const SVulkanPass& pass = RenderTarget->getPass();
				key.ColorAttachmentCount = pass.ColorCount;
				for (u32 i = 0; i < 8; ++i)
					key.ColorFormats[i] = pass.Color[i].Format;
				key.DepthFormat = pass.Depth.Format;
				key.SampleCount = pass.Samples;
				key.PassColorMask = pass.ColorMask;
				key.ViewMask = pass.ViewMask;
			}
			else
			{
				key.ColorAttachmentCount = 1;
				key.ColorFormats[0] = SwapchainFormat;
				for (u32 i = 1; i < 8; ++i)
					key.ColorFormats[i] = VK_FORMAT_UNDEFINED;
				key.DepthFormat = DepthFormat;
				key.SampleCount = SwapchainSamples;
			}
			key.PassColorMask = combineColorMasks(key.PassColorMask, material.TargetColorMask, key.ColorAttachmentCount);
			if (!Context.HasIndependentBlend && !sameColorMasks(key.PassColorMask))
				warnNoIndependentBlend();

			// No depth attachment means no depth test at all, not just a missing format.
			const bool hasDepth = key.DepthFormat != VK_FORMAT_UNDEFINED;
			key.DepthTestEnable = hasDepth && material.ZBuffer != ECFN_DISABLED;
			// Same gate as CD3D11Driver::setBasicRenderStates(); a foreign renderer counts as opaque.
			key.DepthWriteEnable = material.ZWriteEnable && key.DepthTestEnable &&
				(AllowZWriteOnTransparent || (!material.isTransparent() &&
				!(renderer && renderer->isTransparent()) && !(user && user->isTransparent())));
			key.DepthCompareOp = getVulkanCompareOp(material.ZBuffer);

			// Both flags set: front wins, exactly as CD3D11Driver::setBasicRenderStates().
			key.CullMode = material.FrontfaceCulling ? VK_CULL_MODE_FRONT_BIT :
				(material.BackfaceCulling ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE);
			key.FrontFace = VK_FRONT_FACE_CLOCKWISE; // Irrlicht winds front faces clockwise

			key.PolygonMode = material.Wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
			key.Topology = topology;
			// SMaterial::PointCloud has no fill mode of its own here either: rasterizing the
			// vertices as points is the same approximation the D3D12 driver makes.
			if (material.PointCloud)
				key.Topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;

			// A bound HS+DS pair needs a patch topology whatever the mesh declares, as D3D11's 3-point patch list.
			if (program.TessControl != VK_NULL_HANDLE && program.TessEval != VK_NULL_HANDLE)
				key.Topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
			key.PatchControlPoints = 3;

			// The ECP_* bits do not line up numerically with VK_COLOR_COMPONENT_*.
			key.ColorWriteMask =
				((material.ColorMask & ECP_RED) ? VK_COLOR_COMPONENT_R_BIT : 0) |
				((material.ColorMask & ECP_GREEN) ? VK_COLOR_COMPONENT_G_BIT : 0) |
				((material.ColorMask & ECP_BLUE) ? VK_COLOR_COMPONENT_B_BIT : 0) |
				((material.ColorMask & ECP_ALPHA) ? VK_COLOR_COMPONENT_A_BIT : 0);

			// SMaterial::AntiAliasing & EAAM_ALPHA_TO_COVERAGE, as CD3D11Driver::setBasicRenderStates().
			key.AlphaToCoverage = (material.AntiAliasing & EAAM_ALPHA_TO_COVERAGE) != 0;

			// A stream-output geometry material never rasterizes (D3D11_SO_NO_RASTERIZED_STREAM).
			key.RasterizerDiscard = user && user->StreamOutput;

			// The D3D11.x material state, each behind its device feature (doc/d3d11-feature-api.md).
			key.SampleMask = material.SampleMask;
			if (material.LogicOp != ELO_NONE)
			{
				if (Context.HasLogicOp)
				{
					key.LogicOpEnable = true;
					key.LogicOp = getVulkanLogicOp(material.LogicOp);
				}
				else if (!WarnedNoLogicOp)
				{
					os::Printer::log("CVulkanDriver: SMaterial::LogicOp needs EVDF_LOGIC_OP, ignored", ELL_WARNING);
					WarnedNoLogicOp = true;
				}
			}
			if (material.ConservativeRaster)
			{
				if (Context.HasConservativeRaster)
					key.ConservativeRaster = true;
				else if (!WarnedNoConservativeRaster)
				{
					os::Printer::log("CVulkanDriver: SMaterial::ConservativeRaster needs EVDF_CONSERVATIVE_RASTERIZATION, ignored", ELL_WARNING);
					WarnedNoConservativeRaster = true;
				}
			}
			key.ViewportCount = ViewportCount;

			// The IRenderTarget overrides of the bound MRT set, slots 1 and up (slot 0 follows the
			// material, as on D3D11 where setBasicRenderStates() rewrites RenderTarget[0]).
			if (RenderTargetActive && MrtBlend.Mask && Context.HasIndependentBlend)
			{
				key.TargetOverrideMask = MrtBlend.Mask & 0xFEu;
				for (u32 i = 1; i < 8; ++i)
				{
					if (!(key.TargetOverrideMask & (1u << i)))
						continue;
					key.TargetBlendEnable[i] = MrtBlend.Enable[i];
					key.TargetSrcFactor[i] = MrtBlend.Src[i];
					key.TargetDstFactor[i] = MrtBlend.Dst[i];
					key.TargetSrcAlphaFactor[i] = MrtBlend.SrcAlpha[i];
					key.TargetDstAlphaFactor[i] = MrtBlend.DstAlpha[i];
					key.TargetBlendOp[i] = key.TargetAlphaBlendOp[i] = VK_BLEND_OP_ADD;
					key.TargetWriteMask[i] = MrtBlend.Write[i];
				}
			}

			// The targets the material blends into in its own way. The logic operation and a second fragment
			// output don't go with blending per target.
			if (material.TargetBlendOperation && RenderTargetActive && key.ColorAttachmentCount > 1 && !key.LogicOpEnable &&
				!(blend.read(material, 0) && blend.usesSecondSource()))
			{
				if (!Context.HasIndependentBlend)
					warnNoIndependentBlend();
				for (u32 i = 1; Context.HasIndependentBlend && i < key.ColorAttachmentCount && i < 8; ++i)
				{
					if (!blend.read(material, i))
						continue;
					if (blend.BadSource)
						warnSecondSource();
					if (!(key.TargetOverrideMask & (1u << i)))
						key.TargetWriteMask[i] = key.ColorWriteMask;
					key.TargetOverrideMask |= static_cast<u8>(1u << i);
					key.TargetBlendEnable[i] = true;
					key.TargetBlendOp[i] = getVulkanBlendOp(blend.ColorOp);
					key.TargetAlphaBlendOp[i] = getVulkanBlendOp(blend.AlphaOp);
					key.TargetSrcFactor[i] = getVulkanBlendFactor(blend.SrcColor, false);
					key.TargetDstFactor[i] = getVulkanBlendFactor(blend.DstColor, false);
					key.TargetSrcAlphaFactor[i] = getVulkanBlendFactor(blend.SrcAlpha, true);
					key.TargetDstAlphaFactor[i] = getVulkanBlendFactor(blend.DstAlpha, true);
				}
			}

			// Baked into the pipeline -- depth bias is not among the dynamic states.
			const SPolygonOffset offset = getPolygonOffset(material);
			key.DepthBiasConstant = offset.Bias;
			key.DepthBiasSlope = offset.Slope;
			key.DepthBiasClamp = Context.HasDepthBiasClamp ? offset.Clamp : 0.0f;
			key.DepthClamp = material.DepthClamp && Context.HasDepthClamp;
			key.DepthBounds = hasDepth && usesDepthBounds(material);
			key.RateImage = RenderTargetActive && RenderTarget->getPass().RateImage;
			key.ShadingRate = key.RateImage || getShadingRate(material, Context.ShadingRates) != ESR_1X1;
			key.SampleLocations = CurrentSamplePositions.Count != 0;

			// A stencil state against a depth-only attachment is refused by the pipeline, so it is
			// dropped rather than baked when the target carries none.
			if (hasDepth && depthFormatHasStencil(key.DepthFormat))
			{
				// The shadow passes bring their own.
				if (stencil)
				{
					key.StencilTestEnable = true;
					key.StencilCompareOp = key.StencilBackCompareOp = stencil->CompareOp;
					key.StencilFailOp = key.StencilBackFailOp = stencil->FailOp;
					key.StencilDepthFailOp = key.StencilBackDepthFailOp = stencil->DepthFailOp;
					key.StencilPassOp = key.StencilBackPassOp = stencil->PassOp;
				}
				else if (material.Stencil.Enable)
				{
					const SStencilState& state = material.Stencil;
					static_assert(ESO_DECR == (u32)VK_STENCIL_OP_DECREMENT_AND_WRAP && ESO_REPLACE == (u32)VK_STENCIL_OP_REPLACE,
						"E_STENCIL_OP has the values of VkStencilOp");
					key.StencilTestEnable = true;
					key.StencilReadMask = state.ReadMask;
					key.StencilWriteMask = state.WriteMask;
					key.StencilCompareOp = getVulkanCompareOp(state.Front.Func);
					key.StencilFailOp = (VkStencilOp)state.Front.FailOp;
					key.StencilDepthFailOp = (VkStencilOp)state.Front.DepthFailOp;
					key.StencilPassOp = (VkStencilOp)state.Front.PassOp;
					key.StencilBackCompareOp = getVulkanCompareOp(state.Back.Func);
					key.StencilBackFailOp = (VkStencilOp)state.Back.FailOp;
					key.StencilBackDepthFailOp = (VkStencilOp)state.Back.DepthFailOp;
					key.StencilBackPassOp = (VkStencilOp)state.Back.PassOp;
				}
			}

			return key;
		}

		bool CVulkanDriver::bindDriverUniforms(const SMaterial& material, const core::matrix4& world,
			const core::matrix4& view, const core::matrix4& proj, VkPipelineLayout layout)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			// All five blocks up front, in one ring: the descriptor writes below name a single
			// VkBuffer, so a growth partway through would leave the earlier bindings in a buffer
			// this set no longer points at. Worst-case padding is one alignment per block.
			const VkDeviceSize alignment = Context.DeviceProperties.limits.minUniformBufferOffsetAlignment;
			if (!reserveUniforms(sizeof(f32) * 16 + sizeof(SVulkanPerFrame) + sizeof(SVulkanClipPlanes) +
				sizeof(SVulkanLightingConstants) + sizeof(SVulkanFogConstants) + EVDU_COUNT * alignment))
				return false;

			// Transposed on upload: core::matrix4 is row-major with a row-vector convention, while
			// std140 packs a mat4 column-major, so the transpose is what makes the shaders' "v * M"
			// reproduce v * M here. Identical bytes to what the D3D12 backend uploads.
			const core::matrix4 worldT = world.getTransposed();
			const VkDeviceSize worldOffset = allocateUniform(worldT.pointer(), sizeof(f32) * 16);

			SVulkanPerFrame perFrame;
			perFrame.View = view.getTransposed();
			perFrame.Proj = proj.getTransposed();
			{
				// World-space camera position: the origin of view space through the inverse view.
				core::matrix4 viewInv = view;
				viewInv.makeInverse();
				f32 origin[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				viewInv.multiplyWith1x4Matrix(origin);
				perFrame.CameraPosWorld[0] = origin[0];
				perFrame.CameraPosWorld[1] = origin[1];
				perFrame.CameraPosWorld[2] = origin[2];
				perFrame.CameraPosWorld[3] = 0.0f;
			}
			const VkDeviceSize frameOffset = allocateUniform(&perFrame, sizeof(perFrame));

			SVulkanClipPlanes clipPlanes;
			for (u32 i = 0; i < 3; ++i)
			{
				if (ClipPlaneEnabled[i])
				{
					clipPlanes.Planes[i][0] = ClipPlanes[i].Normal.X;
					clipPlanes.Planes[i][1] = ClipPlanes[i].Normal.Y;
					clipPlanes.Planes[i][2] = ClipPlanes[i].Normal.Z;
					clipPlanes.Planes[i][3] = ClipPlanes[i].D;
				}
				else
				{
					// dot(worldPos1, (0,0,0,1)) == 1 > 0 for every point: nothing is discarded.
					clipPlanes.Planes[i][0] = 0.0f;
					clipPlanes.Planes[i][1] = 0.0f;
					clipPlanes.Planes[i][2] = 0.0f;
					clipPlanes.Planes[i][3] = 1.0f;
				}
			}
			const VkDeviceSize clipOffset = allocateUniform(&clipPlanes, sizeof(clipPlanes));

			// The lighting block carries data only: calcLighting() in common.glsl does the work, on
			// the vertex stage for the standard shaders and per pixel for the normal-map ones.
			SVulkanLightingConstants lighting;
			memset(&lighting, 0, sizeof(lighting));
			lighting.EnableLighting = material.Lighting ? 1 : 0;
			lighting.ColorMaterialMode = static_cast<s32>(material.ColorMaterial);
			lighting.NormalizeNormalsFlag = material.NormalizeNormals ? 1 : 0;
			// Filled even when lighting is off: the shader only reads it in the enabled branch.
			writeShaderColor(lighting.Material.Ambient, material.AmbientColor);
			writeShaderColor(lighting.Material.Diffuse, material.DiffuseColor);
			writeShaderColor(lighting.Material.Specular, material.SpecularColor);
			writeShaderColor(lighting.Material.Emissive, material.EmissiveColor);
			if (material.Lighting)
			{
				u32 count = getDynamicLightCount();
				if (count > 8)
					count = 8; // MAX_LIGHTS in common.glsl
				lighting.LightCount = static_cast<s32>(count);
				for (u32 i = 0; i < count; ++i)
				{
					const SLight& dl = getDynamicLight(i);
					SVulkanShaderLight& l = lighting.Lights[i];
					l.Position[0] = dl.Position.X;
					l.Position[1] = dl.Position.Y;
					l.Position[2] = dl.Position.Z;
					writeShaderColor(l.Diffuse, dl.DiffuseColor);
					writeShaderColor(l.Specular, dl.SpecularColor);
					writeShaderColor(l.Ambient, dl.AmbientColor);
					l.Atten[0] = dl.Attenuation.X;
					l.Atten[1] = dl.Attenuation.Y;
					l.Atten[2] = dl.Attenuation.Z;
				}
			}
			const VkDeviceSize lightingOffset = allocateUniform(&lighting, sizeof(lighting));

			SVulkanFogConstants fog;
			memset(&fog, 0, sizeof(fog));
			fog.EnableFog = material.FogEnable ? 1 : 0;
			writeShaderColor(fog.Color, video::SColorf(FogColor));
			// E_FOG_TYPE is assigned straight to FogMode, which does not line up with the FOGMODE_*
			// constants the shader switches on. Reproduced as-is for parity with D3D11/D3D12.
			fog.Mode = static_cast<s32>(FogType);
			fog.Start = FogStart;
			fog.End = FogEnd;
			fog.Density = FogDensity;
			// EMT_PARALLAX_MAP_*: MaterialTypeParam of zero means the documented 0.02 default.
			fog.ParallaxHeightScale = (material.MaterialTypeParam != 0.0f) ? material.MaterialTypeParam : 0.02f;
			const VkDeviceSize fogOffset = allocateUniform(&fog, sizeof(fog));

			// All five are tested together, after the fact: a partially written set would leave some
			// bindings pointing at the previous draw's data, which is worse than skipping the draw.
			if (worldOffset == VK_WHOLE_SIZE || frameOffset == VK_WHOLE_SIZE ||
				clipOffset == VK_WHOLE_SIZE || lightingOffset == VK_WHOLE_SIZE ||
				fogOffset == VK_WHOLE_SIZE)
				return false;

			VkDescriptorSet set = allocateDescriptorSet(DriverUniformSetLayout);
			if (set == VK_NULL_HANDLE)
				return false;

			// One VkWriteDescriptorSet per binding, all pointing into the frame's single ring buffer
			// at the offsets just allocated -- the Vulkan shape of five root CBVs.
			VkDescriptorBufferInfo buffers[EVDU_COUNT] = {};
			const VkDeviceSize offsets[EVDU_COUNT] =
				{ worldOffset, frameOffset, clipOffset, lightingOffset, fogOffset };
			const VkDeviceSize ranges[EVDU_COUNT] =
				{ sizeof(f32) * 16, sizeof(perFrame), sizeof(clipPlanes), sizeof(lighting), sizeof(fog) };

			VkWriteDescriptorSet writes[EVDU_COUNT] = {};
			for (u32 i = 0; i < EVDU_COUNT; ++i)
			{
				buffers[i].buffer = frame.UniformRing;
				buffers[i].offset = offsets[i];
				buffers[i].range = ranges[i];

				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstSet = set;
				writes[i].dstBinding = i;
				writes[i].descriptorCount = 1;
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
				writes[i].pBufferInfo = &buffers[i];
			}
			vk::UpdateDescriptorSets(Context.Device, EVDU_COUNT, writes, 0, nullptr);

			vk::CmdBindDescriptorSets(frame.CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				layout, DriverDescriptorSet, 1, &set, 0, nullptr);
			return true;
		}

		VkSampler CVulkanDriver::getLayerSampler(const SMaterial& material, u32 i, const CVulkanTexture* texture)
		{
			const SMaterialLayer& layer = material.TextureLayer[i];
			const bool reduces = layer.MinMaxFilter != ETMINF_AVERAGE && Context.HasSamplerFilterMinmax && !layer.CompareFunc;
			const bool averages = reduces && texture && !texture->supportsMinMaxFilter();
			if (averages && !WarnedMinMaxFormat)
			{
				os::Printer::log("CVulkanDriver: this device has no minimum/maximum filter for the format of a texture, "
					"it is averaged", texture->getName().getPath(), ELL_WARNING);
				WarnedMinMaxFormat = true;
			}
			const bool unfiltered = !layer.BilinearFilter && !layer.TrilinearFilter && !layer.AnisotropicFilter;
			if (!unfiltered && !averages)
				return Samplers.getOrCreate(Context, layer, material.UseMipMaps, getAnisotropyLimit());
			SMaterialLayer filtered(layer);
			if (unfiltered)
				filtered.AnisotropicFilter = 16; // the D3D11 driver's default for a layer that asks for no filter
			if (averages)
				filtered.MinMaxFilter = ETMINF_AVERAGE;
			return Samplers.getOrCreate(Context, filtered, material.UseMipMaps, getAnisotropyLimit());
		}

		bool CVulkanDriver::bindMaterialTextures(const SMaterial& material, VkPipelineLayout layout)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			VkDescriptorSet set = allocateDescriptorSet(MaterialTextureSetLayout);
			if (set == VK_NULL_HANDLE)
				return false;

			VkDescriptorImageInfo images[VulkanMaterialTextureBindingCount] = {};
			VkWriteDescriptorSet writes[VulkanMaterialTextureBindingCount] = {};

			for (u32 i = 0; i < VulkanMaterialTextureBindingCount; ++i)
			{
				CVulkanTexture* texture = getSampledTexture(material.getTexture(i), VK_IMAGE_VIEW_TYPE_2D);

				images[i].imageLayout = getSampledLayout(texture);
				images[i].imageView = texture->getImageView();
				// The layer's own settings (filter, wrap, bias, min/max, min LOD), as on the D3D drivers.
				images[i].sampler = getLayerSampler(material, i, texture);
				if (images[i].sampler == VK_NULL_HANDLE)
					images[i].sampler = texture->getSampler();

				writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
				writes[i].dstSet = set;
				writes[i].dstBinding = i;
				writes[i].descriptorCount = 1;
				writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
				writes[i].pImageInfo = &images[i];
			}
			vk::UpdateDescriptorSets(Context.Device, VulkanMaterialTextureBindingCount, writes, 0, nullptr);

			vk::CmdBindDescriptorSets(frame.CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
				layout, VulkanMaterialTextureSet, 1, &set, 0, nullptr);
			return true;
		}

		bool CVulkanDriver::isBoundForOutput(const CVulkanTexture* texture, const SSubresourceRange& range) const
		{
			if (RenderTargetActive && RenderTarget->uses(texture, range))
				return true;
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				if (PixelUAV[i].Texture && static_cast<CVulkanTexture*>(PixelUAV[i].Texture)->overlaps(texture, range))
					return true;
			return false;
		}

		VkImageLayout CVulkanDriver::getSampledLayout(const CVulkanTexture* texture) const
		{
			return RenderTargetActive ? RenderTarget->getSampledLayout(texture) : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}

		CVulkanTexture* CVulkanDriver::getSampledTexture(ITexture* texture, VkImageViewType declared,
			SVulkanSpirvImage::E_TEXEL_KIND kind)
		{
			CVulkanTexture* zero = NullViews.getSampled(declared, kind);
			if (!zero)
				zero = NullViews.getSampled(VK_IMAGE_VIEW_TYPE_2D, SVulkanSpirvImage::ETK_FLOAT);
			CVulkanTexture* const missing = kind == SVulkanSpirvImage::ETK_FLOAT &&
				(declared == VK_IMAGE_VIEW_TYPE_2D || declared == VK_IMAGE_VIEW_TYPE_MAX_ENUM) ? NullTexture : zero;
			if (!texture || texture->getDriverType() != EDT_VULKAN)
				return missing;
			CVulkanTexture* native = static_cast<CVulkanTexture*>(texture);
			if (native->getImageView() == VK_NULL_HANDLE)
				return missing;
			if (declared != VK_IMAGE_VIEW_TYPE_MAX_ENUM && native->getViewType() != declared)
			{
				if (!WarnedViewType)
					os::Printer::log("CVulkanDriver: a shader declares another kind of texture (2D, array, cube, "
						"volume, multisampled) than its layer holds, it reads zero", texture->getName().getPath(), ELL_WARNING);
				WarnedViewType = true;
				return zero;
			}
			return isBoundForOutput(native) ? zero : native;
		}

		static CVulkanHardwareBuffer* getNativeBuffer(scene::IComputeBuffer* buffer)
		{
			const std::shared_ptr<IHardwareBuffer> hardware = buffer ? buffer->getHardwareBuffer() : nullptr;
			return (hardware && hardware->getDriverType() == EDT_VULKAN) ?
				static_cast<CVulkanHardwareBuffer*>(hardware.get()) : nullptr;
		}

		CVulkanHardwareBuffer* CVulkanDriver::getGraphicsBuffer(u32 slot) const
		{
			if (slot >= EMCS_MAX_COMPUTE_SRV_SLOTS)
				return nullptr;
			scene::IComputeBuffer* const buffer = GraphicsBuffers[slot];
			if (!buffer)
				return getNativeBuffer(ComputeSRV[slot].Buffer);
			// As on Direct3D, which has no buffer read and written by one draw.
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				if (PixelUAV[i].Buffer == buffer)
					return nullptr;
			return buffer->getStructureCount() ? getNativeBuffer(buffer) : nullptr;
		}

		bool CVulkanDriver::prepareDrawResources(const SMaterial& material, const CVulkanUserMaterial* shader)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			// Buffers first: bringing one up to date may move on to another command buffer.
			if (shader && shader->ReadsStorageBuffers)
				for (u32 i = 0; i < EMCS_MAX_COMPUTE_SRV_SLOTS; ++i)
					if (CVulkanHardwareBuffer* buffer = prepareComputeBuffer(GraphicsBuffers[i] ? GraphicsBuffers[i] : ComputeSRV[i].Buffer))
						noteUse(frame.CommandBuffer, buffer->ComputeUse, false);
			if (shader && shader->UsesUnorderedAccess)
				for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				{
					if (CVulkanHardwareBuffer* buffer = prepareComputeBuffer(PixelUAV[i].Buffer))
						noteUse(frame.CommandBuffer, buffer->ComputeUse, true);
					CVulkanTexture* texture = static_cast<CVulkanTexture*>(PixelUAV[i].Texture);
					if (!texture)
						continue;
					noteUse(frame.CommandBuffer, texture->getComputeUse(), true);
					if (texture->isInLayout(VK_IMAGE_LAYOUT_GENERAL))
						continue;
					suspendRendering();
					texture->transitionTo(frame.CommandBuffer, VK_IMAGE_LAYOUT_GENERAL);
				}

			if (shader && shader->ReadsAccelerationStructures)
				noteUse(frame.CommandBuffer, ResourceOwner->RayUse, false);

			// Left by a dispatch or a pixel-stage UAV in GENERAL, by a copy in a transfer layout, or
			// never written at all.
			const u32 layers = shader ? (u32)MATERIAL_MAX_TEXTURES : (u32)VulkanMaterialTextureBindingCount;
			for (u32 i = 0; i < layers; ++i)
			{
				ITexture* layer = material.getTexture(i);
				if (!layer || layer->getDriverType() != EDT_VULKAN)
					continue;
				CVulkanTexture* texture = static_cast<CVulkanTexture*>(layer);
				if (!texture->hasDeviceResource())
					continue;
				if (isBoundForOutput(texture))
				{
					if (!WarnedSampledWhileBound)
						os::Printer::log("CVulkanDriver: a draw samples a texture that is bound as its render "
							"target or UAV, it reads zero", layer->getName().getPath(), ELL_WARNING);
					WarnedSampledWhileBound = true;
					continue;
				}
				if (OwnsDevice)
					checkTransientUse(texture->getTransientBlock(), texture->getOwner());
				noteUse(frame.CommandBuffer, texture->getComputeUse(), false);
				const VkImageLayout layout = getSampledLayout(texture);
				if (texture->isInLayout(layout))
					continue;
				suspendRendering();
				texture->transitionTo(frame.CommandBuffer, layout);
			}
			return !shader || !shader->UsesBindless || prepareBindless(frame.CommandBuffer);
		}

		// Per-draw upload of a user shader's uniform blocks, the counterpart of the D3D12 driver's
		// CBV table loop: OnSetConstants() has just written into the CPU scratch mirrors, and each
		// one is copied into the frame's ring here, one descriptor set per used set.
		bool CVulkanDriver::bindUserMaterialDescriptors(CVulkanUserMaterial& shader,
			const SMaterial& material, const SVulkanUserLayout& layout)
		{
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			const SVulkanUserConstants& constants = getConstants(shader);

			for (u32 set = 0; set < MaxUserDescriptorSets; ++set)
			{
				if (!(shader.UsedSetMask & (1u << set)))
					continue;

				VkDescriptorSet descriptorSet = allocateDescriptorSet(layout.SetLayouts[set]);
				if (descriptorSet == VK_NULL_HANDLE)
					return false;

				// Reserved up front: the write structs hold pointers into these two, so a
				// reallocation partway through would leave the earlier writes dangling.
				const size_t bindingCount = shader.DescriptorBindings.size();
				size_t elementCount = 0;
				for (size_t i = 0; i < bindingCount; ++i)
					elementCount += shader.DescriptorBindings[i].Count;
				std::vector<VkDescriptorBufferInfo> buffers;
				std::vector<VkDescriptorImageInfo> images;
				std::vector<VkWriteDescriptorSet> writes;
				buffers.reserve(elementCount);
				images.reserve(elementCount);
				std::vector<VkBufferView> texelViews;
				texelViews.reserve(elementCount);
				std::vector<VkAccelerationStructureKHR> scenes;
				scenes.reserve(elementCount);
				std::vector<VkWriteDescriptorSetAccelerationStructureKHR> sceneWrites;
				sceneWrites.reserve(bindingCount);
				writes.reserve(bindingCount);

				// Same reason as bindDriverUniforms(): every uniform binding in this set has to end
				// up in the ring that the writes below name, so the whole set's worth is reserved
				// before the first allocateUniform().
				const VkDeviceSize alignment = Context.DeviceProperties.limits.minUniformBufferOffsetAlignment;
				VkDeviceSize uniformBytes = 0;
				for (size_t i = 0; i < bindingCount; ++i)
				{
					const SVulkanUserDescriptorBinding& binding = shader.DescriptorBindings[i];
					if (binding.Set != set)
						continue;
					if (binding.Type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER &&
						binding.Type != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
						continue;

					// 16 is the padding block an unreflected binding falls back to below.
					size_t blockBytes = 16;
					for (u32 stage = 0; stage < EVUS_COUNT; ++stage)
					{
						const std::vector<SVulkanUserUniformBlock>& blocks = shader.Blocks[stage];
						for (size_t b = 0; b < blocks.size(); ++b)
							if (blocks[b].Set == set && blocks[b].Binding == binding.Binding &&
								blocks[b].Size > blockBytes)
								blockBytes = blocks[b].Size;
					}
					uniformBytes += (blockBytes + alignment) * binding.Count;
				}
				if (uniformBytes && !reserveUniforms(uniformBytes))
					return false;

				for (size_t i = 0; i < bindingCount; ++i)
				{
					const SVulkanUserDescriptorBinding& binding = shader.DescriptorBindings[i];
					if (binding.Set != set)
						continue;

					VkWriteDescriptorSet write = {};
					write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					write.dstSet = descriptorSet;
					write.dstBinding = binding.Binding;
					write.descriptorCount = 1;
					write.descriptorType = binding.Type;

					if (binding.Type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER ||
						binding.Type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC)
					{
						// One Vulkan descriptor, but one scratch mirror per stage that declared the
						// block: the mirrors are kept in step by the material's own setters, so the
						// first one found is as good as any.
						write.descriptorCount = binding.Count;
						write.pBufferInfo = buffers.data() + buffers.size();
						for (u32 element = 0; element < binding.Count; ++element)
						{
							const std::vector<u8>* block = nullptr;
							for (u32 stage = 0; stage < EVUS_COUNT && !block; ++stage)
							{
								const std::vector<SVulkanUserUniformBlock>& blocks = shader.Blocks[stage];
								for (size_t b = 0; b < blocks.size(); ++b)
									if (blocks[b].Set == set && blocks[b].Binding == binding.Binding &&
										blocks[b].Element == element)
									{
										block = &constants.Blocks[stage][b];
										break;
									}
							}

							// A binding with no reflected block, or an empty one, still has to point at
							// real memory: a descriptor the shader reads and nobody wrote is undefined.
							const u8 padding[16] = {};
							const void* data = padding;
							size_t sizeBytes = sizeof(padding);
							if (block && !block->empty())
							{
								data = block->data();
								sizeBytes = block->size();
							}

							const VkDeviceSize offset = allocateUniform(data, sizeBytes);
							if (offset == VK_WHOLE_SIZE)
								return false;

							VkDescriptorBufferInfo info = {};
							info.buffer = frame.UniformRing;
							info.offset = offset;
							info.range = sizeBytes;
							buffers.push_back(info);
						}
					}
					else if (binding.Type == VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER ||
						binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER)
					{
						// The same slots as the structured buffers below, seen through a typed view.
						const bool unorderedAccess = binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
						write.descriptorCount = binding.Count;
						write.pTexelBufferView = texelViews.data() + texelViews.size();
						for (u32 element = 0; element < binding.Count; ++element)
						{
							const u32 slot = binding.Binding + element - (unorderedAccess ? VulkanComputeUavBindingBase : 0);
							CVulkanHardwareBuffer* const native = !unorderedAccess ? getGraphicsBuffer(slot) :
								slot < MaxPixelUAVSlots ? getNativeBuffer(PixelUAV[slot].Buffer) : nullptr;
							VkBufferView view = native ?
								native->getTexelView(binding.TexelFormat, binding.AnyTexelFormat, unorderedAccess) : VK_NULL_HANDLE;
							if (view == VK_NULL_HANDLE && ResourceOwner->Compute)
								view = ResourceOwner->Compute->getNullTexelView(binding.TexelFormat, unorderedAccess);
							if (view == VK_NULL_HANDLE)
								return false;
							texelViews.push_back(view);
						}
						PixelUavWritten = PixelUavWritten || unorderedAccess;
					}
					else if (binding.Type == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
					{
						VkAccelerationStructureKHR bound[EMCS_MAX_COMPUTE_SRV_SLOTS];
						getRayScenes(bound);
						VkWriteDescriptorSetAccelerationStructureKHR sceneWrite = {};
						sceneWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
						sceneWrite.accelerationStructureCount = write.descriptorCount = binding.Count;
						sceneWrite.pAccelerationStructures = scenes.data() + scenes.size();
						for (u32 element = 0; element < binding.Count; ++element)
						{
							if (binding.Binding + element >= EMCS_MAX_COMPUTE_SRV_SLOTS)
								return false;
							scenes.push_back(bound[binding.Binding + element]);
						}
						sceneWrites.push_back(sceneWrite);
						write.pNext = &sceneWrites.back();
					}
					else if (binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)
					{
						// By register, as in the compute stage: u# is a pixel-stage UAV slot, t# a graphics
						// buffer slot. prepareDrawResources() brought the buffers up to date.
						const SVulkanUserDescriptorBinding* source = binding.CounterOf.size() ?
							shader.findDescriptorBinding(binding.CounterOf.c_str()) : &binding;
						const bool unorderedAccess = source != &binding ||
							(binding.Binding >= VulkanComputeUavBindingBase && binding.Binding < VulkanComputeCbvBindingBase);
						write.descriptorCount = binding.Count;
						write.pBufferInfo = buffers.data() + buffers.size();
						for (u32 element = 0; element < binding.Count; ++element)
						{
							CVulkanHardwareBuffer* native = nullptr;
							if (source && unorderedAccess)
							{
								const u32 slot = source->Binding - VulkanComputeUavBindingBase + element;
								if (source->Binding >= VulkanComputeUavBindingBase && slot < MaxPixelUAVSlots)
									native = getNativeBuffer(PixelUAV[slot].Buffer);
							}
							else if (source)
								native = getGraphicsBuffer(source->Binding + element);

							VkDescriptorBufferInfo info = {};
							info.range = VK_WHOLE_SIZE;
							if (native)
								info.buffer = binding.CounterOf.size() ? native->getCounterBuffer(true) : native->getBuffer();
							if (info.buffer == VK_NULL_HANDLE && ResourceOwner->Compute)
								info.buffer = ResourceOwner->Compute->getNullBuffer(unorderedAccess);
							if (info.buffer == VK_NULL_HANDLE)
								return false;
							buffers.push_back(info);
						}
						PixelUavWritten = PixelUavWritten || unorderedAccess;
					}
					else if (binding.Type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
					{
						write.descriptorCount = binding.Count;
						write.pImageInfo = images.data() + images.size();
						for (u32 element = 0; element < binding.Count; ++element)
						{
							const u32 slot = binding.Binding - VulkanComputeUavBindingBase + element;
							CVulkanTexture* const discard = NullViews.getStorage(binding.ViewType, binding.TexelKind);
							CVulkanTexture* texture = discard;
							if (binding.Binding >= VulkanComputeUavBindingBase && slot < MaxPixelUAVSlots && PixelUAV[slot].Texture)
								texture = static_cast<CVulkanTexture*>(PixelUAV[slot].Texture);
							if (texture && texture != discard && binding.ViewType != VK_IMAGE_VIEW_TYPE_MAX_ENUM &&
								texture->getViewType() != binding.ViewType)
								texture = discard;
							if (texture == discard && !WarnedUserDescriptorType)
							{
								os::Printer::log("CVulkanDriver: a user shader declares a UAV texture with no matching "
									"bindPixelShaderTexture() on its slot, its writes are lost: ",
									binding.Name.c_str(), ELL_WARNING);
								WarnedUserDescriptorType = true;
							}
							if (!texture)
								return false;
							VkDescriptorImageInfo info = {};
							info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
							info.imageView = texture->getStorageView(0);
							images.push_back(info);
						}
						PixelUavWritten = true;
					}
					else if (binding.Type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
						binding.Type == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || binding.Type == VK_DESCRIPTOR_TYPE_SAMPLER)
					{
						// t# and s# both name SMaterial::TextureLayer[#] in every stage, as D3D11 binds
						// them; an array takes consecutive layers.
						const bool samplerOnly = binding.Type == VK_DESCRIPTOR_TYPE_SAMPLER;
						const u32 layerBase = (samplerOnly && binding.Binding >= VulkanComputeSamplerBindingBase) ?
							binding.Binding - VulkanComputeSamplerBindingBase : binding.Binding;
						write.descriptorCount = binding.Count;
						write.pImageInfo = images.data() + images.size();
						for (u32 element = 0; element < binding.Count; ++element)
						{
							const u32 layer = layerBase + element;
							CVulkanTexture* texture = getSampledTexture(
								(layer < MATERIAL_MAX_TEXTURES) ? material.getTexture(layer) : nullptr, binding.ViewType, binding.TexelKind);

							VkDescriptorImageInfo info = {};
							if (!samplerOnly)
							{
								info.imageLayout = getSampledLayout(texture);
								info.imageView = texture->getImageView();
							}
							if (binding.Type != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE)
							{
								info.sampler = (layer < MATERIAL_MAX_TEXTURES) ?
									getLayerSampler(material, layer, material.getTexture(layer) ? texture : nullptr) : VK_NULL_HANDLE;
								if (info.sampler == VK_NULL_HANDLE)
									info.sampler = texture->getSampler();
							}
							images.push_back(info);
						}
					}
					else
					{
						// Nothing on the driver's side to fill it from; the set layout still declares
						// it, so the pipeline is valid.
						if (!WarnedUserDescriptorType)
						{
							os::Printer::log("CVulkanDriver: a user shader declares a descriptor type "
								"this driver does not fill, it is left unwritten: ",
								binding.Name.c_str(), ELL_WARNING);
							WarnedUserDescriptorType = true;
						}
						continue;
					}

					writes.push_back(write);
				}

				if (!writes.empty())
					vk::UpdateDescriptorSets(Context.Device, (u32)writes.size(), writes.data(), 0, nullptr);

				vk::CmdBindDescriptorSets(frame.CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
					layout.PipelineLayout, set, 1, &descriptorSet, 0, nullptr);
			}

			if (shader.UsesBindless)
				vk::CmdBindDescriptorSets(frame.CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, layout.PipelineLayout,
					BindlessTextureSet, BindlessKinds, CurrentBindlessSets, 0, nullptr);

			if (shader.PushConstantSize)
			{
				// One range over every stage that declares a block; the setters keep the mirrors in
				// step, so the longest one holds everything.
				const std::vector<u8>* block = nullptr;
				for (u32 stage = 0; stage < EVUS_COUNT; ++stage)
					for (size_t b = 0; b < shader.Blocks[stage].size(); ++b)
						if (shader.Blocks[stage][b].Set == VulkanPushConstantSet &&
							(!block || shader.Blocks[stage][b].Size > block->size()))
							block = &constants.Blocks[stage][b];
				if (block)
					vk::CmdPushConstants(frame.CommandBuffer, layout.PipelineLayout, shader.PushConstantStages,
						0, (u32)block->size(), block->data());
			}
			return true;
		}

		bool CVulkanDriver::bindDrawState(const SMaterial& material, const core::matrix4& world,
			const core::matrix4& view, const core::matrix4& proj, IVertexDescriptor* descriptor,
			const SVulkanVertexInputState& vertexInput, VkPrimitiveTopology topology,
			const SVulkanStencilOverride* stencil, u32 patchControlPoints, bool meshDraw)
		{
			followScene();
			// Outside beginScene()/endScene() the command buffer is not recording and swallows
			// nothing: refuse, and say so once, the way the D3D12 driver does. A suspended pass is
			// only reopened below, once everything that has to be recorded outside it is.
			if (!SceneOpen || (!RenderingActive && !RenderingSuspended))
			{
				if (!WarnedDrawOutsideScene)
				{
					os::Printer::log("CVulkanDriver: draw outside beginScene()/endScene() -- ignored."
						" A Vulkan command buffer that is not recording accepts nothing.", ELL_WARNING);
					WarnedDrawOutsideScene = true;
				}
				return false;
			}
			const CVulkanUserMaterial* const chosen = getUserMaterial(material.MaterialType);
			if (topology == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM || !isRightMaterial(chosen && chosen->Mesh, meshDraw))
				return false;
			if (!OwnsDevice)
				openRecording(this); // beginScene() did it on the immediate driver

			// A DXC vertex stage numbers its inputs in declaration order, so its layout is matched by
			// semantic as a D3D11 input layout is; a vertex stage reading no attribute is legitimate.
			const SVulkanVertexInputState* input = &vertexInput;
			SVulkanVertexInputState semanticInput;
			if (chosen && chosen->SemanticVertexInputs)
			{
				u32 unfed = 0;
				if (!buildVulkanVertexInputStateBySemantic(descriptor, chosen->VertexInputs, semanticInput, &unfed))
					return false;
				if (unfed && !WarnedUnfedVertexInput)
				{
					os::Printer::log("CVulkanDriver: a user material's vertex stage reads an input the mesh does not "
						"provide; it reads the first attribute instead", chosen->Name.c_str(), ELL_WARNING);
					WarnedUnfedVertexInput = true;
				}
				input = &semanticInput;
			}
			else if (vertexInput.empty() && !meshDraw)
				return false; // the caller already logged what it could not translate
			if (!input->Divisors.empty() && !Context.HasInstanceDivisor)
				return refuse("draw", "an instance step rate above 1 needs EVDF_INSTANCE_STEP_RATE");

			// Resolved once and handed to both the key and the cache: the pipeline the cache builds
			// has to be the one the key describes.
			SVulkanDrawProgram program;
			resolveDrawProgram(material, descriptor, program);
			if (program.Layout == VK_NULL_HANDLE)
				return false;

			if (usesDepthBounds(material) && material.DepthBoundsMin > material.DepthBoundsMax)
				return false; // as on D3D12, which refuses such limits
			SVulkanPipelineKey key = buildPipelineKeyFromMaterial(material, program,
				*input, topology, stencil);
			if (key.Topology == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST)
				key.PatchControlPoints = patchControlPoints;
			if (!key.RasterizerDiscard && writesReadOnly(key.writesDepth(), key.writesStencil()))
				return false;
			if (refusesViews(chosen && chosen->NamesSlice, program.Geometry != VK_NULL_HANDLE,
				program.TessControl != VK_NULL_HANDLE, key.RasterizerDiscard, key.Mesh))
				return false;

			// A patch list with no HS+DS pair makes pipeline creation invalid.
			if (key.Topology == VK_PRIMITIVE_TOPOLOGY_PATCH_LIST &&
				(program.TessControl == VK_NULL_HANDLE || program.TessEval == VK_NULL_HANDLE))
			{
				if (!WarnedPatchWithoutTess)
				{
					os::Printer::log("CVulkanDriver: patches need a hull+domain shader pair -- draw ignored",
						ELL_WARNING);
					WarnedPatchWithoutTess = true;
				}
				return false;
			}

			VkPipeline pipeline = PipelineCache.getOrCreate(Context, key, program.Vertex,
				program.Fragment, input->get(), program.Layout, program.Geometry,
				program.TessControl, program.TessEval, &program.EntryPoints);
			if (pipeline == VK_NULL_HANDLE)
				return false;

			// The active material, exactly as on the D3D12 side: every IMaterialRendererServices
			// method reads ActiveMaterialRendererIndex, and OnSetConstants() below is the only place
			// they are meant to be called from. A built-in type resolves to a null user material, so
			// the callback block is simply skipped for it.
			ActiveMaterialRendererIndex = -1;
			if (material.MaterialType >= 0 &&
				static_cast<u32>(material.MaterialType) < getMaterialRendererCount())
				ActiveMaterialRendererIndex = material.MaterialType;

			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			if (shader && shader->CallBack)
			{
				shader->CallBack->OnSetMaterial(material);
				shader->CallBack->OnSetConstants(this, shader->UserData);
			}

			// The callback may have uploaded or read something back, which suspends the pass or even
			// moves on to another command buffer: nothing is recorded for this draw before here.
			if (!prepareDrawResources(material, shader))
				return false;
			if (meshDraw ? StatsOpen : StatsPaused)
			{
				suspendRendering();
				if (meshDraw)
					endStatistics();
				else
					beginStatistics();
				StatsPaused = meshDraw;
			}
			if (!ensureRendering())
				return false;
			vk::CmdBindPipeline(Frames[CurrentFrameIndex].CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
			if (key.StencilTestEnable)
				vk::CmdSetStencilReference(Frames[CurrentFrameIndex].CommandBuffer, VK_STENCIL_FACE_FRONT_AND_BACK,
					stencil ? 0 : material.Stencil.Ref);
			if (key.usesBlendConstants())
			{
				const float constants[4] = { material.BlendConstant.r, material.BlendConstant.g,
					material.BlendConstant.b, material.BlendConstant.a };
				vk::CmdSetBlendConstants(Frames[CurrentFrameIndex].CommandBuffer, constants);
			}
			if (key.DepthBounds)
				vk::CmdSetDepthBounds(Frames[CurrentFrameIndex].CommandBuffer, core::clamp(material.DepthBoundsMin, 0.f, 1.f),
					core::clamp(material.DepthBoundsMax, 0.f, 1.f));
			if (key.SampleLocations)
			{
				const SVulkanSampleLocations locations(CurrentSamplePositions, key.SampleCount);
				vk::CmdSetSampleLocationsEXT(Frames[CurrentFrameIndex].CommandBuffer, &locations.Info);
			}
			if (key.ShadingRate)
			{
				const core::dimension2d<u32> rate = getShadingRateSize(getShadingRate(material, Context.ShadingRates));
				const VkExtent2D size = { rate.Width, rate.Height };
				// With the rate of the primitive, which there is none of, and then with that of the image.
				const VkFragmentShadingRateCombinerOpKHR combiners[2] = { VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
					key.RateImage ? VK_FRAGMENT_SHADING_RATE_COMBINER_OP_MAX_KHR : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR };
				vk::CmdSetFragmentShadingRateKHR(Frames[CurrentFrameIndex].CommandBuffer, &size, combiners);
			}

			if (!bindDriverUniforms(material, world, view, proj, program.Layout))
				return false;

			// A user shader owns sets 0..3 outright, so its own descriptors go there instead of the
			// built-in two-texture set 0. The uploads must come after OnSetConstants() above: that
			// is what just filled the scratch mirrors.
			const bool bound = shader ?
				bindUserMaterialDescriptors(*shader, material, getUserLayout(ActiveMaterialRendererIndex)) :
				bindMaterialTextures(material, program.Layout);

			// Last, once nothing can fail any more: the draw site that follows ends it, and a begin
			// without its end would leave transform feedback active into the next pipeline bind.
			// Only a pipeline that captures may be drawn with it.
			if (bound && shader && shader->StreamOutput)
				beginTransformFeedbackForDraw();
			return bound;
		}

		void CVulkanDriver::beginTransformFeedbackForDraw()
		{
			if (StreamOutputTargets.empty() || !Context.HasTransformFeedback || TransformFeedbackActive || ViewMask)
				return;

			VkBuffer buffers[MaxStreamOutputBuffers] = {};
			VkBuffer counters[MaxStreamOutputBuffers] = {};
			const VkDeviceSize offsets[MaxStreamOutputBuffers] = {};
			const VkDeviceSize sizes[MaxStreamOutputBuffers] = { VK_WHOLE_SIZE, VK_WHOLE_SIZE, VK_WHOLE_SIZE, VK_WHOLE_SIZE };
			const u32 count = static_cast<u32>(StreamOutputTargets.size());
			for (u32 i = 0; i < count; ++i)
			{
				buffers[i] = getStreamOutputTarget(i)->getBuffer();
				counters[i] = getStreamOutputTarget(i)->getCounterBuffer(true);
				if (buffers[i] == VK_NULL_HANDLE || counters[i] == VK_NULL_HANDLE)
					return;
				noteUse(Frames[CurrentFrameIndex].CommandBuffer, getStreamOutputTarget(i)->ComputeUse, true);
			}

			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			vk::CmdBindTransformFeedbackBuffersEXT(frame.CommandBuffer, 0, count, buffers, offsets, sizes);
			// The counter buffer is the D3D BufferFilledSize: begin resumes at the byte count the
			// previous draw ended on, so draws between two setStreamOutputBuffer() calls append.
			vk::CmdBeginTransformFeedbackEXT(frame.CommandBuffer, 0, count, counters, offsets);
			TransformFeedbackActive = true;
		}

		void CVulkanDriver::endTransformFeedbackForDraw()
		{
			if (!TransformFeedbackActive)
				return;
			VkBuffer counters[MaxStreamOutputBuffers] = {};
			const VkDeviceSize offsets[MaxStreamOutputBuffers] = {};
			const u32 count = static_cast<u32>(StreamOutputTargets.size());
			for (u32 i = 0; i < count; ++i)
				counters[i] = getStreamOutputTarget(i)->getCounterBuffer(false);
			vk::CmdEndTransformFeedbackEXT(Frames[CurrentFrameIndex].CommandBuffer, 0, count, counters, offsets);
			TransformFeedbackActive = false;
		}

		CVulkanHardwareBuffer* CVulkanDriver::getStreamOutputTarget(u32 index) const
		{
			return static_cast<CVulkanHardwareBuffer*>(StreamOutputTargets[index].get());
		}

		void CVulkanDriver::releaseStreamOutputTarget()
		{
			endStreamPiece();
			CountingStreamOutput = false;
			if (StreamOutputTargets.empty())
				return;
			endTransformFeedbackForDraw(); // never active between two draws; defensive

			if (SceneOpen && Context.HasTransformFeedback)
			{
				// What transform feedback wrote becomes vertex data, and the byte count an indirect
				// argument (or a host read). Buffer barriers are not allowed inside a dynamic
				// rendering instance, hence the suspend.
				suspendRendering();
				std::vector<VkBufferMemoryBarrier> barriers;
				for (u32 i = 0; i < StreamOutputTargets.size(); ++i)
				{
					VkBufferMemoryBarrier barrier = {};
					barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
					barrier.srcAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT;
					barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT |
						VK_ACCESS_SHADER_READ_BIT;
					barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
					barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
					barrier.buffer = getStreamOutputTarget(i)->getBuffer();
					barrier.size = VK_WHOLE_SIZE;
					barriers.push_back(barrier);
					barrier.srcAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
					barrier.dstAccessMask = VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_HOST_READ_BIT |
						VK_ACCESS_TRANSFER_READ_BIT;
					barrier.buffer = getStreamOutputTarget(i)->getCounterBuffer(false);
					if (barrier.buffer)
						barriers.push_back(barrier);
				}
				vk::CmdPipelineBarrier(Frames[CurrentFrameIndex].CommandBuffer,
					VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT,
					VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT |
					VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
					0, 0, nullptr, static_cast<u32>(barriers.size()), barriers.data(), 0, nullptr);
			}

			// From here on a draw of these buffers takes the byte-count form, see drawMeshBuffer().
			for (u32 i = 0; i < StreamOutputTargets.size(); ++i)
				getStreamOutputTarget(i)->setStreamOutputCaptured(true);
			StreamOutputTargets.clear();
		}

		bool CVulkanDriver::setStreamOutputBuffer(scene::IVertexBuffer* buffer)
		{
			return bindStreamOutput(&buffer, buffer ? 1 : 0);
		}

		bool CVulkanDriver::bindStreamOutput(scene::IVertexBuffer* const* buffers, u32 count)
		{
			followScene();
			if (!Context.HasTransformFeedback)
			{
				if (!WarnedNoTransformFeedback)
				{
					os::Printer::log("CVulkanDriver::setStreamOutputBuffer: VK_EXT_transform_feedback is "
						"not available on this device, stream output is disabled", ELL_WARNING);
					WarnedNoTransformFeedback = true;
				}
				return false;
			}

			// Whether replacing or merely unbinding, the previous targets have to become readable.
			releaseStreamOutputTarget();
			if (!count)
				return true;

			std::vector<std::shared_ptr<video::IHardwareBuffer>> targets;
			for (u32 i = 0; i < count; ++i)
			{
				auto hardware = buffers[i]->getHardwareBuffer();
				if (!hardware || hardware->getDriverType() != EDT_VULKAN)
				{
					createHardwareBuffer(buffers[i]);
					hardware = buffers[i]->getHardwareBuffer();
				}
				if (!hardware || hardware->getDriverType() != EDT_VULKAN)
				{
					os::Printer::log("CVulkanDriver::setStreamOutputBuffer: the buffer has no Vulkan device "
						"buffer", ELL_ERROR);
					return false;
				}
				if (hardware->getType() != EHBT_STREAM_OUTPUT)
				{
					os::Printer::log("CVulkanDriver::setStreamOutputBuffer: the target must be declared with "
						"setBufferType(scene::EBT_STREAM) before its first use, as on the D3D drivers", ELL_ERROR);
					return false;
				}
				CVulkanHardwareBuffer* native = static_cast<CVulkanHardwareBuffer*>(hardware.get());
				if (native->getBuffer() == VK_NULL_HANDLE || native->getCounterBuffer(true) == VK_NULL_HANDLE)
					return false;
				targets.push_back(hardware);
			}
			StreamOutputTargets.swap(targets);

			// The byte counts start over at zero -- SOSetTargets with a zero offset. On the GPU
			// timeline, since a draw recorded earlier may still be reading the old count.
			if (SceneOpen)
				suspendRendering();
			std::vector<VkBufferMemoryBarrier> barriers;
			for (u32 i = 0; i < count; ++i)
			{
				CVulkanHardwareBuffer* native = getStreamOutputTarget(i);
				noteUse(Frames[CurrentFrameIndex].CommandBuffer, native->ComputeUse, true);
				native->setStreamOutputCaptured(false);
				if (!SceneOpen)
				{
					native->setCounterValue(0);
					continue;
				}
				VkBuffer counter = native->getCounterBuffer(true);
				vk::CmdFillBuffer(Frames[CurrentFrameIndex].CommandBuffer, counter, 0, 4, 0);

				VkBufferMemoryBarrier barrier = {};
				barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
				barrier.dstAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_READ_BIT_EXT |
					VK_ACCESS_TRANSFORM_FEEDBACK_COUNTER_WRITE_BIT_EXT;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.buffer = counter;
				barrier.size = VK_WHOLE_SIZE;
				barriers.push_back(barrier);
				barrier.srcAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
				barrier.dstAccessMask = VK_ACCESS_TRANSFORM_FEEDBACK_WRITE_BIT_EXT;
				barrier.buffer = native->getBuffer();
				barriers.push_back(barrier);
			}
			if (!barriers.empty())
				vk::CmdPipelineBarrier(Frames[CurrentFrameIndex].CommandBuffer,
					VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
					VK_PIPELINE_STAGE_TRANSFORM_FEEDBACK_BIT_EXT, 0, 0, nullptr, static_cast<u32>(barriers.size()),
					barriers.data(), 0, nullptr);
			return true;
		}

		bool CVulkanDriver::setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers)
		{
			if (!resolveStreamOutput(buffers) || !bindStreamOutput(buffers.const_pointer(), buffers.size()))
			{
				if (Context.HasTransformFeedback)
					releaseStreamOutputTarget();
				return false;
			}
			if (buffers.empty() || !OwnsDevice)
				return true;

			if (!StreamCountPool)
			{
				VkQueryPoolCreateInfo info = {};
				info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
				info.queryType = VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT;
				info.queryCount = MaxStreamPieces * MaxStreamOutputBuffers;
				if (vulkanFailed("CVulkanDriver: stream output query pool",
					vk::CreateQueryPool(Context.Device, &info, nullptr, &StreamCountPool)))
				{
					StreamCountPool = VK_NULL_HANDLE;
					return true;
				}
				for (u32 i = 0; i < MaxStreamPieces; ++i)
					FreeStreamPieces.push_back(i);
			}
			readStreamCaptures(false);
			StreamCaptures.emplace_back();
			CountingStreamOutput = true;
			if (SceneOpen)
				beginStreamPiece();
			return true;
		}

		void CVulkanDriver::beginStreamPiece()
		{
			if (!CountingStreamOutput || StreamPieceOpen)
				return;
			// Nobody reads the results: the oldest capture is given up.
			while (FreeStreamPieces.empty() && StreamCaptures.size() > 1)
			{
				FreeStreamPieces = StreamCaptures.front().Pieces;
				StreamCaptures.pop_front();
			}
			if (FreeStreamPieces.empty())
				return;
			SStreamCapture& capture = StreamCaptures.back();
			capture.Pieces.push_back(FreeStreamPieces.back());
			FreeStreamPieces.pop_back();
			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			const u32 first = capture.Pieces.back() * MaxStreamOutputBuffers;
			vk::CmdResetQueryPool(commandBuffer, StreamCountPool, first, MaxStreamOutputBuffers);
			for (u32 stream = 0; stream < MaxStreamOutputBuffers; ++stream)
				vk::CmdBeginQueryIndexedEXT(commandBuffer, StreamCountPool, first + stream, 0, stream);
			StreamPieceOpen = true;
		}

		void CVulkanDriver::endStreamPiece()
		{
			if (!StreamPieceOpen)
				return;
			suspendRendering(); // the queries were begun outside a rendering instance
			StreamPieceOpen = false;
			SStreamCapture& capture = StreamCaptures.back();
			for (u32 stream = 0; stream < MaxStreamOutputBuffers; ++stream)
				vk::CmdEndQueryIndexedEXT(Frames[CurrentFrameIndex].CommandBuffer, StreamCountPool,
					capture.Pieces.back() * MaxStreamOutputBuffers + stream, stream);
			capture.Ticket.Record = RecordSerial;
		}

		void CVulkanDriver::readStreamCaptures(bool wait)
		{
			while (StreamCaptures.size() > (CountingStreamOutput ? 1u : 0u) && isComplete(StreamCaptures.front().Ticket, wait))
			{
				const SStreamCapture& capture = StreamCaptures.front();
				SStreamOutputResult counts[MaxStreamOutputBuffers];
				for (u32 piece : capture.Pieces)
				{
					u64 values[MaxStreamOutputBuffers][2] = {};
					if (vk::GetQueryPoolResults(Context.Device, StreamCountPool, piece * MaxStreamOutputBuffers, MaxStreamOutputBuffers,
						sizeof(values), values, sizeof(values[0]), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
						continue;
					for (u32 stream = 0; stream < MaxStreamOutputBuffers; ++stream)
					{
						counts[stream].PrimitivesWritten += values[stream][0];
						counts[stream].PrimitivesNeeded += values[stream][1];
					}
				}
				std::copy(counts, counts + MaxStreamOutputBuffers, StreamCounts);
				HasStreamCounts = true;
				FreeStreamPieces.insert(FreeStreamPieces.end(), capture.Pieces.begin(), capture.Pieces.end());
				StreamCaptures.pop_front();
			}
		}

		bool CVulkanDriver::getStreamOutputResult(SStreamOutputResult& out, u32 stream, bool wait)
		{
			const c8* const call = "getStreamOutputResult";
			if (!queryFeature(EVDF_STREAM_OUTPUT_BUFFERS) || stream >= MaxStreamOutputBuffers)
				return refuse(call, "EVDF_STREAM_OUTPUT_BUFFERS is absent or no such stream");
			if (!OwnsDevice)
				return refuse(call, "a deferred context has no results");

			if (wait)
				followScene();
			readStreamCaptures(wait);
			if (HasStreamCounts)
				out = StreamCounts[stream];
			return HasStreamCounts;
		}

		CVulkanHardwareBuffer* CVulkanDriver::updateMeshBuffer(scene::IVertexBuffer* buffer)
		{
			auto hardware = buffer->getHardwareBuffer();
			if (!hardware || hardware->getDriverType() != EDT_VULKAN)
				hardware = createHardwareBuffer(buffer);
			else if (hardware->isRequiredUpdate())
				hardware->update(buffer->getHardwareMappingHint(),
					buffer->getVertexCount() * buffer->getVertexSize(), buffer->getVertices());
			CVulkanHardwareBuffer* const native = static_cast<CVulkanHardwareBuffer*>(hardware.get());
			return native && native->getBuffer() != VK_NULL_HANDLE ? native : nullptr;
		}

		CVulkanHardwareBuffer* CVulkanDriver::updateMeshBuffer(scene::IIndexBuffer* buffer)
		{
			auto hardware = buffer->getHardwareBuffer();
			if (!hardware || hardware->getDriverType() != EDT_VULKAN)
				hardware = createHardwareBuffer(buffer);
			else if (hardware->isRequiredUpdate())
				hardware->update(buffer->getHardwareMappingHint(),
					buffer->getIndexCount() * (buffer->getType() == EIT_32BIT ? 4 : 2), buffer->getIndices());
			CVulkanHardwareBuffer* const native = static_cast<CVulkanHardwareBuffer*>(hardware.get());
			return native && native->getBuffer() != VK_NULL_HANDLE ? native : nullptr;
		}

		bool CVulkanDriver::bindMeshBuffer(const scene::IMeshBuffer* mb, CVulkanHardwareBuffer* instances)
		{
			followScene();
			// One binding per stream, indices matching the buffer indices the vertex descriptor
			// assigned. The floor Vulkan guarantees for maxVertexInputBindings is 16.
			const u32 vbCount = mb->getVertexBufferCount();
			if (vbCount > Context.DeviceProperties.limits.maxVertexInputBindings || vbCount > kMaxVertexStreams)
				return refuse("draw", "too many vertex buffers for this device");
			const scene::E_PRIMITIVE_TYPE type = mb->getPrimitiveType();
			const VkPrimitiveTopology topology = mapPrimitiveType(type);
			if (topology == VK_PRIMITIVE_TOPOLOGY_MAX_ENUM)
				return refuse("draw", "unsupported E_PRIMITIVE_TYPE");
			if (type >= scene::EPT_LINES_ADJACENCY && type <= scene::EPT_TRIANGLE_STRIP_ADJACENCY && !HasGeometryShader)
				return refuse("draw", "primitives with adjacency need EVDF_GEOMETRY_SHADER");

			// Buffers are brought up to date before the draw state is bound, since an upload suspends
			// the rendering instance.
			IVertexDescriptor* descriptor = mb->getVertexDescriptor();
			VkBuffer vertexBuffers[kMaxVertexStreams] = {};
			VkDeviceSize vertexOffsets[kMaxVertexStreams] = {};
			for (u32 i = 0; i < vbCount; ++i)
			{
				CVulkanHardwareBuffer* native = instances;
				if (!instances || !descriptor || descriptor->getInstanceDataStepRate(i) != EIDSR_PER_INSTANCE)
				{
					scene::IVertexBuffer* streamVb = mb->getVertexBuffer(i);
					auto streamHardware = streamVb ? streamVb->getHardwareBuffer() : nullptr;
					const bool created = streamHardware && streamHardware->getDriverType() == EDT_VULKAN;
					if (streamVb && streamVb->getVertexCount() > 0)
						native = updateMeshBuffer(streamVb);
					else if (created)
						native = static_cast<CVulkanHardwareBuffer*>(streamHardware.get());
					else
					{
						// An indirect draw whose shader makes the vertices: something valid has to be bound.
						static const u8 zeros[64] = {};
						const SVulkanTransientRange range = Frames[CurrentFrameIndex].Immediate->allocateVertices(zeros, 1, sizeof(zeros));
						vertexBuffers[i] = range.Buffer;
						vertexOffsets[i] = range.Offset;
						if (!range.isValid())
							return false;
						continue;
					}
				}
				if (!native || native->getBuffer() == VK_NULL_HANDLE)
					return false;
				vertexBuffers[i] = native->getBuffer();
				vertexOffsets[i] = native->getOffset();
				noteUse(Frames[CurrentFrameIndex].CommandBuffer, native->ComputeUse, false);
			}

			CVulkanHardwareBuffer* nativeIb = nullptr;
			scene::IIndexBuffer* ib = mb->getIndexBuffer();
			if (isIndexed(mb))
			{
				nativeIb = updateMeshBuffer(ib);
				if (!nativeIb)
					return false;
				noteUse(Frames[CurrentFrameIndex].CommandBuffer, nativeIb->ComputeUse, false);
			}

			// The descriptor's own layout, or the EVT_STANDARD fallback: resolved once and used both
			// for the pipeline key and for pipeline creation, so the two cannot drift.
			SVulkanVertexInputState vertexInput;
			resolveVulkanVertexInputState(descriptor, vertexInput);
			const u32 controlPoints = scene::getPatchControlPoints(type);
			if (!bindDrawState(Material, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION],
				descriptor, vertexInput, topology, nullptr, controlPoints ? controlPoints : 3))
				return false;

			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			if (vbCount)
				vk::CmdBindVertexBuffers(commandBuffer, 0, vbCount, vertexBuffers, vertexOffsets);
			if (nativeIb)
				vk::CmdBindIndexBuffer(commandBuffer, nativeIb->getBuffer(), nativeIb->getOffset(),
					(ib->getType() == EIT_32BIT) ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16);
			return true;
		}

		void CVulkanDriver::drawMeshBuffer(const scene::IMeshBuffer* mb)
		{
			if (!mb || mb->getVertexBufferCount() == 0)
				return;

			CNullDriver::drawMeshBuffer(mb); // counts the primitives

			// Set when stream 0 was filled by transform feedback: the draw then takes its vertex
			// count from the captured byte count, not from the IVertexBuffer (the D3D11 DrawAuto).
			// Transform feedback writes non-indexed vertices, so the index buffer, if any, is left aside.
			CVulkanHardwareBuffer* captured = nullptr;
			if (scene::IVertexBuffer* first = mb->getVertexBuffer(0))
			{
				const auto hardware = first->getHardwareBuffer();
				if (Context.HasTransformFeedback && hardware && hardware->getDriverType() == EDT_VULKAN)
					captured = static_cast<CVulkanHardwareBuffer*>(hardware.get());
				if (captured && !captured->hasStreamOutputCount())
					captured = nullptr;
			}

			// A per-instance stream gives the instance count, a per-vertex one the vertex count,
			// the same split as the D3D11/D3D12 drivers make. Without the former there is one instance.
			IVertexDescriptor* descriptor = mb->getVertexDescriptor();
			u32 vertexCount = 0;
			u32 instanceCount = 1;
			for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
			{
				const u32 count = mb->getVertexBuffer(i) ? mb->getVertexBuffer(i)->getVertexCount() : 0;
				if (!count && !(i == 0 && captured))
					return;
				if (descriptor && descriptor->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE)
					instanceCount = count * descriptor->getInstancesPerRecord(i);
				else
					vertexCount = count;
			}

			if (!bindMeshBuffer(mb))
				return;
			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			const VkBuffer byteCount = captured && mb->getVertexBuffer(0)->getVertexSize() ? captured->getCounterBuffer(false) : VK_NULL_HANDLE;
			if (byteCount != VK_NULL_HANDLE)
				vk::CmdDrawIndirectByteCountEXT(commandBuffer, instanceCount, 0, byteCount, 0, 0, mb->getVertexBuffer(0)->getVertexSize());
			else if (isIndexed(mb))
				vk::CmdDrawIndexed(commandBuffer, mb->getIndexBuffer()->getIndexCount(), instanceCount, 0, 0, 0);
			else
				vk::CmdDraw(commandBuffer, vertexCount, instanceCount, 0, 0);
			endTransformFeedbackForDraw();
		}

		bool CVulkanDriver::drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range)
		{
			SDrawRange draw = range;
			if (!resolveDrawRange(mb, draw) || !bindMeshBuffer(mb))
				return false;

			countPrimitives(mb, draw);
			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			if (isIndexed(mb))
				vk::CmdDrawIndexed(commandBuffer, draw.ElementCount, draw.InstanceCount, draw.FirstElement, draw.BaseVertex, draw.FirstInstance);
			else
				vk::CmdDraw(commandBuffer, draw.ElementCount, draw.InstanceCount, draw.FirstElement, draw.FirstInstance);
			endTransformFeedbackForDraw();
			return true;
		}

		void CVulkanDriver::drawImmediate(const S3DVertex* vertices, u32 vertexCount,
			VkPrimitiveTopology topology, const SMaterial& material, const core::matrix4& world,
			const core::matrix4& view, const core::matrix4& proj, const SVulkanStencilOverride* stencil)
		{
			if (!vertexCount || !ensureRendering())
				return;

			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			const SVulkanTransientRange range =
				frame.Immediate->allocateVertices(vertices, vertexCount, sizeof(S3DVertex));
			if (!range.isValid())
				return;

			// No mesh buffer here, so no descriptor: the EVT_STANDARD layout built at construction.
			if (!bindDrawState(material, world, view, proj, nullptr, S3DVertexInput, topology, stencil))
				return;

			// The range carries its own VkBuffer: a ring that grew mid-frame is no longer the one
			// getBuffer() would return.
			vk::CmdBindVertexBuffers(frame.CommandBuffer, 0, 1, &range.Buffer, &range.Offset);
			vk::CmdDraw(frame.CommandBuffer, vertexCount, 1, 0, 0);
			endTransformFeedbackForDraw();
		}

		void CVulkanDriver::draw2DImmediate(VkPrimitiveTopology topology, const SMaterial& material,
			const core::rect<s32>* clip)
		{
			// Reopened before the scissor is set: a pass that resumes puts the full one back.
			if (ImmediateVertices.size() == 0 || !ensureRendering())
				return;

			setScissorFromClip(clip);
			// Identity world and view plus build2DProjection(): the builders emit screen pixels.
			drawImmediate(ImmediateVertices.pointer(), ImmediateVertices.size(), topology, material,
				core::IdentityMatrix, core::IdentityMatrix,
				CVulkanImmediateGeometry::build2DProjection(CurrentRenderTargetSize));
			if (clip)
				setScissorFromClip(nullptr);
		}

		// Depth off, no culling, unlit: the state every 2D primitive wants. EMT_SOLID and
		// EMT_TRANSPARENT_ALPHA_CHANNEL both draw with solid.frag, only the blend differs.
		SMaterial CVulkanDriver::build2DMaterial(bool alphaBlend, video::ITexture* texture) const
		{
			SMaterial m;
			m.Lighting = false;
			m.ZBuffer = ECFN_DISABLED;
			m.ZWriteEnable = false;
			m.BackfaceCulling = false;
			m.FrontfaceCulling = false;
			m.MaterialType = alphaBlend ? EMT_TRANSPARENT_ALPHA_CHANNEL : EMT_SOLID;
			m.setTexture(0, texture);
			return m;
		}

		void CVulkanDriver::draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
			const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect,
			SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;

			const core::rect<s32> destRect(destPos.X, destPos.Y,
				destPos.X + sourceRect.getWidth(), destPos.Y + sourceRect.getHeight());
			// The builder clips geometrically and re-maps the UVs, so this is right with or without
			// the scissor set below.
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DImageQuad(
				ImmediateVertices, destRect, sourceRect, texture->getSize(), color, clipRect);
			if (ImmediateVertices.size() == 0)
				return;

			const SMaterial m = build2DMaterial(useAlphaChannelOfTexture || color.getAlpha() < 255,
				const_cast<video::ITexture*>(texture));
			draw2DImmediate(topology, m, clipRect);
		}

		void CVulkanDriver::draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
			const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect,
			const video::SColor* const colors, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;

			const SColor white(255, 255, 255, 255);
			const SColor cUL = colors ? colors[0] : white;
			const SColor cUR = colors ? colors[1] : white;
			const SColor cLL = colors ? colors[2] : white;
			const SColor cLR = colors ? colors[3] : white;

			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DImageQuad(
				ImmediateVertices, destRect, sourceRect, texture->getSize(), cUL, cUR, cLL, cLR, clipRect);

			const bool alphaBlend = useAlphaChannelOfTexture || cUL.getAlpha() < 255 ||
				cUR.getAlpha() < 255 || cLL.getAlpha() < 255 || cLR.getAlpha() < 255;
			const SMaterial m = build2DMaterial(alphaBlend, const_cast<video::ITexture*>(texture));
			draw2DImmediate(topology, m, clipRect);
		}

		void CVulkanDriver::draw2DImageBatch(const video::ITexture* texture,
			const core::position2d<s32>& pos, const core::array<core::rect<s32> >& sourceRects,
			const core::array<s32>& indices, s32 kerningWidth, const core::rect<s32>* clipRect,
			SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;

			core::array<core::position2d<s32> > positions(indices.size());
			core::array<core::rect<s32> > rects(indices.size());
			core::position2d<s32> targetPos = pos;
			for (u32 i = 0; i < indices.size(); ++i)
			{
				const s32 index = indices[i];
				if (index < 0 || static_cast<u32>(index) >= sourceRects.size())
					continue;
				const core::rect<s32>& source = sourceRects[index];
				positions.push_back(targetPos);
				rects.push_back(source);
				targetPos.X += source.getWidth() + kerningWidth;
			}
			draw2DImageBatch(texture, positions, rects, clipRect, color, useAlphaChannelOfTexture);
		}

		void CVulkanDriver::draw2DImageBatch(const video::ITexture* texture,
			const core::array<core::position2d<s32> >& positions,
			const core::array<core::rect<s32> >& sourceRects, const core::rect<s32>* clipRect,
			SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;

			// One vertex upload and one draw for the whole batch, as on D3D.
			const u32 count = positions.size() < sourceRects.size() ? positions.size() : sourceRects.size();
			core::array<S3DVertex> quad;
			ImmediateVertices.set_used(0);
			for (u32 i = 0; i < count; ++i)
			{
				const core::rect<s32>& source = sourceRects[i];
				const core::rect<s32> destRect(positions[i].X, positions[i].Y,
					positions[i].X + source.getWidth(), positions[i].Y + source.getHeight());
				CVulkanImmediateGeometry::build2DImageQuad(quad, destRect, source, texture->getSize(), color, clipRect);
				for (u32 v = 0; v < quad.size(); ++v)
					ImmediateVertices.push_back(quad[v]);
			}

			const SMaterial m = build2DMaterial(useAlphaChannelOfTexture || color.getAlpha() < 255,
				const_cast<video::ITexture*>(texture));
			draw2DImmediate(VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, m, clipRect);
		}

		void CVulkanDriver::draw2DRectangle(SColor color, const core::rect<s32>& pos,
			const core::rect<s32>* clip)
		{
			// No texture: bindMaterialTextures() puts the white NullTexture on both layers, so the
			// fragment shader's texture * vertex colour reduces to the vertex colour.
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DRectangle(
				ImmediateVertices, pos, color, color, color, color, clip);

			const SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			draw2DImmediate(topology, m, clip);
		}

		void CVulkanDriver::draw2DRectangle(const core::rect<s32>& pos, SColor colorLeftUp,
			SColor colorRightUp, SColor colorLeftDown, SColor colorRightDown, const core::rect<s32>* clip)
		{
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DRectangle(
				ImmediateVertices, pos, colorLeftUp, colorRightUp, colorLeftDown, colorRightDown, clip);

			const bool alphaBlend = colorLeftUp.getAlpha() < 255 || colorRightUp.getAlpha() < 255 ||
				colorLeftDown.getAlpha() < 255 || colorRightDown.getAlpha() < 255;
			const SMaterial m = build2DMaterial(alphaBlend, nullptr);
			draw2DImmediate(topology, m, clip);
		}

		// A rectangle whose colour or clip array is shorter than `pos` falls back to opaque white and
		// to no clipping, rather than dropping the rectangle: same tolerance as the D3D12 batches.
		void CVulkanDriver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			const irr::core::array<SColor>& color, const irr::core::array<core::rect<s32>>* clip)
		{
			for (u32 i = 0; i < pos.size(); ++i)
			{
				const SColor c = (i < color.size()) ? color[i] : SColor(255, 255, 255, 255);
				const core::rect<s32>* rect = (clip && i < clip->size()) ? &(*clip)[i] : nullptr;
				draw2DRectangle(c, pos[i], rect);
			}
		}

		void CVulkanDriver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			irr::core::array<SColor>& colorLeftUp, irr::core::array<SColor>& colorRightUp,
			irr::core::array<SColor>& colorLeftDown, irr::core::array<SColor>& colorRightDown,
			const irr::core::array<core::rect<s32>>* clip)
		{
			const SColor white(255, 255, 255, 255);
			for (u32 i = 0; i < pos.size(); ++i)
			{
				const SColor cul = (i < colorLeftUp.size()) ? colorLeftUp[i] : white;
				const SColor cur = (i < colorRightUp.size()) ? colorRightUp[i] : white;
				const SColor cld = (i < colorLeftDown.size()) ? colorLeftDown[i] : white;
				const SColor crd = (i < colorRightDown.size()) ? colorRightDown[i] : white;
				const core::rect<s32>* rect = (clip && i < clip->size()) ? &(*clip)[i] : nullptr;
				draw2DRectangle(pos[i], cul, cur, cld, crd, rect);
			}
		}

		void CVulkanDriver::draw2DRectangleOutline(const core::recti& pos, SColor color)
		{
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DRectangleOutline(
				ImmediateVertices, pos, color);

			const SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			draw2DImmediate(topology, m, nullptr);
		}

		void CVulkanDriver::draw2DLine(const core::position2d<s32>& start,
			const core::position2d<s32>& end, SColor color)
		{
			// Always an independent segment, never a strip, so the vertex stream matches the other
			// backends' -- see the line-list family in CVulkanImmediate.h.
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DLine(
				ImmediateVertices, start, end, color);

			const SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			draw2DImmediate(topology, m, nullptr);
		}

		void CVulkanDriver::drawPixel(u32 x, u32 y, const SColor& color)
		{
			// A one-pixel rectangle, not a POINT_LIST: point size is a shader output in Vulkan and
			// the built-in vertex shaders do not write one. Same shape as the D3D12 driver's.
			const core::rect<s32> pixel((s32)x, (s32)y, (s32)x + 1, (s32)y + 1);
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DRectangle(
				ImmediateVertices, pixel, color, color, color, color, nullptr);

			const SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			draw2DImmediate(topology, m, nullptr);
		}

		void CVulkanDriver::draw2DPolygon(core::position2d<s32> center, f32 radius,
			video::SColor color, s32 vertexCount)
		{
			if (vertexCount < 2)
				return;

			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build2DPolygon(
				ImmediateVertices, center, radius, color, vertexCount);

			const SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			draw2DImmediate(topology, m, nullptr);
		}

		void CVulkanDriver::draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
			const void* indexList, u32 primitiveCount, E_VERTEX_TYPE vType,
			scene::E_PRIMITIVE_TYPE pType, E_INDEX_TYPE iType)
		{
			CNullDriver::draw2DVertexPrimitiveList(vertices, vertexCount, indexList, primitiveCount, vType, pType, iType);

			// Points as quads: the size of a point is a shader output here, see drawPixel().
			scene::E_PRIMITIVE_TYPE type = pType;
			if (!build2DPrimitiveList(ImmediateVertices, type, vertices, vertexCount, indexList, primitiveCount,
				vType, pType, iType, true))
				return;

			VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
			switch (type)
			{
			case scene::EPT_LINE_STRIP:     topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
			case scene::EPT_LINES:          topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
			case scene::EPT_TRIANGLE_STRIP: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
			default: break;
			}

			// Textured from the current material's layer 0, as on D3D12: this entry point carries no
			// texture of its own and 2D callers set one through setMaterial().
			const SMaterial m = build2DMaterial(is2DBlendMaterial(Material.MaterialType), Material.getTexture(0));
			draw2DImmediate(topology, m, nullptr);
		}

		// --- 3D immediate primitives. All of them draw with the CURRENT material and transforms, the
		// contract IVideoDriver.h documents: the caller sets those before calling.

		void CVulkanDriver::draw3DLine(const core::vector3df& start, const core::vector3df& end,
			SColor color)
		{
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build3DLine(
				ImmediateVertices, start, end, color);
			drawImmediate(ImmediateVertices.pointer(), ImmediateVertices.size(), topology, Material,
				Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		void CVulkanDriver::draw3DTriangle(const core::triangle3df& triangle, SColor color)
		{
			// No builder for this one: three vertices in world space, nothing to clip or re-map.
			const S3DVertex vertices[3] =
			{
				S3DVertex(triangle.pointA.X, triangle.pointA.Y, triangle.pointA.Z, 0, 0, 0, color, 0, 0),
				S3DVertex(triangle.pointB.X, triangle.pointB.Y, triangle.pointB.Z, 0, 0, 0, color, 0, 0),
				S3DVertex(triangle.pointC.X, triangle.pointC.Y, triangle.pointC.Z, 0, 0, 0, color, 0, 0)
			};
			drawImmediate(vertices, 3, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, Material,
				Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		void CVulkanDriver::draw3DBox(const core::aabbox3d<f32>& box, SColor color)
		{
			const VkPrimitiveTopology topology = CVulkanImmediateGeometry::build3DBox(
				ImmediateVertices, box, color);
			drawImmediate(ImmediateVertices.pointer(), ImmediateVertices.size(), topology, Material,
				Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		void CVulkanDriver::drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length, SColor color)
		{
			if (!mb || mb->getVertexBufferCount() == 0)
				return;
			scene::IVertexBuffer* vb = mb->getVertexBuffer(0);
			if (!vb || vb->getVertexCount() == 0)
				return;

			// Same reduced scope as the D3D12 backend's: stream 0 is read as S3DVertex.
			const S3DVertex* source = static_cast<const S3DVertex*>(vb->getVertices());
			ImmediateVertices.set_used(0);
			ImmediateVertices.reallocate(vb->getVertexCount() * 2);
			for (u32 i = 0; i < vb->getVertexCount(); ++i)
			{
				const core::vector3df& p = source[i].Pos;
				const core::vector3df n = p + source[i].Normal * length;
				ImmediateVertices.push_back(S3DVertex(p.X, p.Y, p.Z, 0, 0, 0, color, 0, 0));
				ImmediateVertices.push_back(S3DVertex(n.X, n.Y, n.Z, 0, 0, 0, color, 0, 0));
			}

			SMaterial m; // depth still tested normally; only lighting and textures are irrelevant
			m.Lighting = false;
			m.setTexture(0, nullptr);
			drawImmediate(ImmediateVertices.pointer(), ImmediateVertices.size(),
				VK_PRIMITIVE_TOPOLOGY_LINE_LIST, m, Matrices[ETS_WORLD], Matrices[ETS_VIEW],
				Matrices[ETS_PROJECTION]);
		}

		ITexture* CVulkanDriver::createDeviceDependentTexture(IImage* surface, const io::path& name,
			void* mipmapData)
		{
			if (!surface)
				return nullptr;

			CVulkanTexture* texture = new CVulkanTexture(Context, *this, surface, TextureCreationFlags, name);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CVulkanDriver: could not create the Vulkan image", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			return texture;
		}

		// Both overloads keep the buffer on the source object, so a mesh drawn every frame uploads
		// once instead of rebuilding its VkBuffer per draw.
		std::shared_ptr<video::IHardwareBuffer> CVulkanDriver::createHardwareBuffer(scene::IIndexBuffer* indexBuffer)
		{
			if (!indexBuffer)
				return nullptr;

			auto existing = indexBuffer->getHardwareBuffer();
			if (existing && existing->getDriverType() == EDT_VULKAN && !existing->isRequiredUpdate())
				return existing;

			// Against the owner's context and upload path: a buffer created while a deferred
			// context recorded a mesh has to outlive that context.
			auto buffer = std::make_shared<CVulkanHardwareBuffer>(ResourceOwner->Context, *ResourceOwner, indexBuffer);
			indexBuffer->setHardwareBuffer(buffer);
			return buffer;
		}

		std::shared_ptr<video::IHardwareBuffer> CVulkanDriver::createHardwareBuffer(scene::IVertexBuffer* vertexBuffer)
		{
			if (!vertexBuffer)
				return nullptr;

			auto existing = vertexBuffer->getHardwareBuffer();
			if (existing && existing->getDriverType() == EDT_VULKAN && !existing->isRequiredUpdate())
				return existing;

			auto buffer = std::make_shared<CVulkanHardwareBuffer>(ResourceOwner->Context, *ResourceOwner, vertexBuffer);
			vertexBuffer->setHardwareBuffer(buffer);
			return buffer;
		}

		ITexture* CVulkanDriver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format)
		{
			return CVulkanDriver::addRenderTargetTexture(size, name, format, 1, 0, 1, ETT_2D, 1);
		}

		void CVulkanDriver::unbindRenderTarget()
		{
			if (!RenderTargetActive)
				return;
			// Colour attachments go straight to the sampled layout: what was rendered is almost
			// always the next pass' input.
			RenderTarget->unbind(Frames[CurrentFrameIndex].CommandBuffer);
			RenderTargetActive = false;
			RenderTarget->reset();
			ReadOnlyDepth = ReadOnlyStencil = false;
			ViewMask = 0;
		}

		bool CVulkanDriver::attachPart(SVulkanAttachment& attachment, ITexture* texture, u32 mip, u32 firstSlice, u32 sliceCount)
		{
			CVulkanTexture* native = static_cast<CVulkanTexture*>(texture);
			attachment.Texture = native;
			attachment.Range = native->getTargetRange(mip, firstSlice, sliceCount);
			attachment.View = native->getTargetView(mip, firstSlice, sliceCount);
			attachment.Format = native->getVkFormat();
			if (attachment.View != VK_NULL_HANDLE && native->getMultisampleView() != VK_NULL_HANDLE)
			{
				attachment.ResolveView = attachment.View;
				attachment.View = native->getMultisampleView();
			}
			if (attachment.View == VK_NULL_HANDLE)
				os::Printer::log("CVulkanDriver: no such mip or slice to render to", texture->getName().getPath(), ELL_ERROR);
			return attachment.View != VK_NULL_HANDLE;
		}

		bool CVulkanDriver::describeTargets(SVulkanPass& pass, ITexture* const* textures, u32 count, ITexture* depthStencil)
		{
			// Truncate at the first unusable entry rather than failing outright, so a caller
			// asking for more targets than it has valid textures still gets the good ones.
			for (u32 i = 0; i < core::min_(count, (u32)SVulkanPass::MaxColorAttachments); ++i)
			{
				const c8* problem = nullptr;
				CVulkanTexture* texture = static_cast<CVulkanTexture*>(textures[i]);
				if (!texture || texture->getDriverType() != EDT_VULKAN || !texture->hasDeviceResource())
					problem = "missing or incomplete render target texture";
				else if (!texture->isRenderTarget() || texture->isDeptStencil())
					problem = "a color target is not a render target texture";
				// Vulkan renders one area at one sample count for the whole set, as D3D does.
				else if (i && texture->getSize() != pass.Size)
					problem = "inconsistent MRT size";
				else if (i && texture->getSampleCount() != pass.Samples)
					problem = "inconsistent MRT sample count";
				if (problem)
				{
					os::Printer::log("CVulkanDriver::setRenderTarget", problem, i ? ELL_WARNING : ELL_ERROR);
					break;
				}

				const u32 layers = getTextureInfo(texture).Slices;
				if (!attachPart(pass.Color[i], texture, 0, 0, layers))
					break;
				pass.Layers = i ? core::min_(pass.Layers, layers) : layers;
				pass.Size = texture->getSize();
				pass.Samples = texture->getSampleCount();
				++pass.ColorCount;
			}
			if (!pass.ColorCount)
				return false;

			// An explicit depth texture wins: it is the deferred-rendering case, where the
			// lighting pass samples back the very depth the G-buffer wrote, which a pooled
			// image (attachment usage only) could not serve.
			if (depthStencil)
			{
				const c8* problem = nullptr;
				CVulkanTexture* depth = static_cast<CVulkanTexture*>(depthStencil);
				if (depth->getDriverType() != EDT_VULKAN || !depth->hasDeviceResource() || !depth->isDeptStencil())
					problem = "the given depthStencil texture has no depth format, falling back on the shared depth buffer";
				else if (depth->getSize() != pass.Size)
					problem = "depth texture size differs from the colour targets, falling back on the shared depth buffer";
				else if (depth->getSampleCount() != pass.Samples)
					problem = "depth texture sample count differs from the colour targets, falling back on the shared depth buffer";
				else if (depth->getLayerCount() < pass.Layers)
					return true; // no depth: the shared one has a single layer as well
				else
					return attachPart(pass.Depth, depth, 0, 0, pass.Layers);
				os::Printer::log("CVulkanDriver::setRenderTarget", problem, ELL_WARNING);
			}

			// One of the pool, sized to this target. It has a single layer, so a layered target gets none.
			if (pass.Layers == 1)
				pass.PooledDepth = DepthPool->checkDepthBuffer(pass.Size.Width, pass.Size.Height, pass.Samples);
			if (pass.PooledDepth)
			{
				pass.Depth.View = pass.PooledDepth->View;
				pass.Depth.Format = pass.PooledDepth->Format;
			}
			return true;
		}

		// Unlike D3D12's OMSetRenderTargets, changing target here means ending one dynamic rendering
		// instance and starting another: the attachments are described afresh each time, and the
		// layout transitions the change needs are illegal inside a running instance.
		bool CVulkanDriver::bindPass(const SVulkanPass& pass)
		{
			followScene();
			endRendering();
			unbindRenderTarget();
			MrtBlend.reset(); // per-target overrides belong to an IRenderTarget set only
			if (!OwnsDevice)
				openRecording(this); // beginScene() did it on the immediate driver
			if (pass.ColorMask != 0xffffffff && !Context.HasIndependentBlend)
				warnNoIndependentBlend();

			for (u32 i = 0; i <= pass.ColorCount && OwnsDevice; ++i)
				if (const CVulkanTexture* texture = i < pass.ColorCount ? pass.Color[i].Texture : pass.Depth.Texture)
					checkTransientUse(texture->getTransientBlock(), texture->getOwner());
			RenderTarget->set(pass);
			RenderTargetActive = true;
			ReadOnlyDepth = pass.ReadOnlyDepth;
			ReadOnlyStencil = pass.ReadOnlyStencil;
			ViewMask = pass.ViewMask;
			RenderTarget->bind(Frames[CurrentFrameIndex].CommandBuffer);
			CurrentRenderTargetSize = pass.Size;
			// A different target resets the viewport to the full surface, as on every other backend.
			beginRendering(false, false, SColor());
			return true;
		}

		bool CVulkanDriver::bindBackBuffer(bool clearColor, bool clearDepth, SColor color)
		{
			followScene();
			endRendering();
			unbindRenderTarget();
			MrtBlend.reset();
			// The swapchain image is still in COLOR_ATTACHMENT_OPTIMAL.
			CurrentRenderTargetSize = core::dimension2d<u32>(SwapchainExtent.width, SwapchainExtent.height);
			beginRendering(clearColor, clearDepth, color);
			return true;
		}

		CNullDriver::STextureInfo CVulkanDriver::getTextureInfo(const ITexture* texture) const
		{
			STextureInfo shape;
			const CVulkanTexture* const native = static_cast<const CVulkanTexture*>(texture);
			if (!native->hasDeviceResource())
				return shape;
			shape.IsTarget = native->isRenderTarget() || native->isDeptStencil();
			shape.MipLevels = native->getMipLevelCount();
			shape.Slices = native->getLayerCount() * native->getDepth();
			shape.Samples = native->getSampleCount();
			shape.IsTiled = native->getTiledRecord() != nullptr;
			shape.Owner = native->getOwner();
			shape.FirstMip = native->getOwnerRange().FirstMip;
			shape.FirstSlice = native->getOwnerRange().FirstSlice;
			return shape;
		}

		ITexture* CVulkanDriver::createTextureView(ITexture* texture, const STextureViewDesc& wanted)
		{
			STextureViewDesc desc = wanted;
			if (!checkTextureView(texture, desc))
				return nullptr;
			CVulkanTexture* const view = new CVulkanTexture(static_cast<CVulkanTexture*>(texture), desc);
			if (view->getImageView() != VK_NULL_HANDLE)
				return view;
			view->drop();
			return nullptr;
		}

		bool CVulkanDriver::addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
			STransientMemory* memory)
		{
			if (!queryFeature(EVDF_TRANSIENT_TARGETS)) // switched off
				return CNullDriver::addTransientTargets(wanted, targets, memory);
			targets.clear();
			if (memory)
				*memory = STransientMemory();
			core::array<STransientTarget> checked = wanted;
			if (!checkTransientTargets(checked))
				return false;

			const std::shared_ptr<SVulkanTransientBlock> block = std::make_shared<SVulkanTransientBlock>(Context.Device);
			std::vector<CVulkanTexture*> textures;
			bool made = true;
			for (u32 i = 0; i < checked.size() && made; ++i)
			{
				STransientTarget& w = checked[i];
				made = w.SampleCount > 1 ? checkMultisampleTexture(w.Format, queryMultisampleLevels(w.Format, w.SampleCount), w.Name) :
					checkRenderTargetFormat(w.Format, w.SampleCount, w.MipLevels, w.Name);
				if (!made)
					break;
				textures.push_back(new CVulkanTexture(Context, *this, w.Size, w.Format, true, w.Name, w.ArraySlices, false,
					w.SampleCount, ETT_2D, w.MipLevels, w.SampleCount > 1, block));
				made = textures.back()->hasDeviceResource();
			}
			bool separate = false;
			if (made)
			{
				VkMemoryAllocateInfo info = {};
				info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
				info.allocationSize = block->Size.Bytes;
				info.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties, block->MemoryTypes, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
				separate = info.memoryTypeIndex == 0xffffffffu;
				made = !separate && !vulkanFailed("vkAllocateMemory", vk::AllocateMemory(Context.Device, &info, nullptr, &block->Memory));
			}
			for (size_t i = 0; i < textures.size() && made; ++i)
				made = textures[i]->placeInBlock();
			for (CVulkanTexture* texture : textures)
			{
				if (made)
				{
					CNullDriver::addTexture(texture);
					targets.push_back(texture);
				}
				texture->drop();
			}
			if (separate)
			{
				os::Printer::log("addTransientTargets: no memory is good for all of the targets, each gets its own", ELL_WARNING);
				return CNullDriver::addTransientTargets(checked, targets, memory);
			}
			if (made && memory)
				*memory = block->Size;
			return made;
		}

		bool CVulkanDriver::startTransientTarget(ITexture* target)
		{
			if (!CNullDriver::startTransientTarget(target))
				return false;
			CVulkanTexture* const texture = const_cast<CVulkanTexture*>(static_cast<CVulkanTexture*>(target)->getOwner());
			SVulkanTransientBlock* const block = texture->getTransientBlock();
			if (!block)
				return true;
			followScene();
			const VkCommandBuffer commandBuffer = beginOrdered();
			if (commandBuffer == VK_NULL_HANDLE)
				return false;
			// A bound target may be the one that loses its memory: the end of its pass must not touch it any more.
			restRenderTarget();
			texture->startTransient(commandBuffer);
			endOrdered(commandBuffer);
			block->start(texture, !OwnsDevice);
			return true;
		}

		bool CVulkanDriver::setRenderPass(const SRenderPassDesc& wanted)
		{
			if (!SceneOpen)
			{
				os::Printer::log("CVulkanDriver::setRenderPass: only valid between beginScene() and endScene()", ELL_ERROR);
				return false;
			}
			SRenderPassDesc desc = wanted;
			SVulkanPass pass;
			u32 samples;
			if (!checkRenderPass(desc, pass.Size, samples, pass.Layers))
				return false;
			pass.Samples = static_cast<VkSampleCountFlagBits>(samples);
			if (desc.Color.empty() && !desc.DepthStencil.Texture &&
				!(Context.DeviceProperties.limits.framebufferNoAttachmentsSampleCounts & samples))
			{
				os::Printer::log("CVulkanDriver::setRenderPass: the device can not rasterize at this sample count without a target", ELL_ERROR);
				return false;
			}

			pass.ColorCount = desc.Color.size();
			pass.ColorMask = packColorMasks(desc.Color);
			pass.ViewMask = desc.ViewMask;
			pass.RateImage = static_cast<CVulkanTexture*>(desc.ShadingRateImage);
			pass.RateTileSize = ShadingRateTileSize;
			if (desc.ViewMask) // the attachments end with the last view, see clearViewRuns()
			{
				pass.Layers = desc.DepthStencil.SliceCount = getViewCount(desc.ViewMask);
				for (u32 i = 0; i < pass.ColorCount; ++i)
					desc.Color[i].SliceCount = pass.Layers;
			}
			for (u32 i = 0; i < pass.ColorCount; ++i)
			{
				const SRenderPassTarget& target = desc.Color[i];
				if (!attachPart(pass.Color[i], target.Texture, target.MipLevel, target.FirstSlice, target.SliceCount))
					return false; // already logged
				if (target.Clear)
					pass.Color[i].clear(target.ClearColor);
			}
			if (desc.DepthStencil.Texture)
			{
				if (!attachPart(pass.Depth, desc.DepthStencil.Texture, desc.DepthStencil.MipLevel, desc.DepthStencil.FirstSlice,
					desc.DepthStencil.SliceCount))
					return false;
				pass.Depth.Clear = desc.ClearDepth;
				pass.ClearStencil = desc.ClearStencil;
				pass.ReadOnlyDepth = desc.ReadOnlyDepth;
				pass.ReadOnlyStencil = desc.ReadOnlyStencil && depthFormatHasStencil(pass.Depth.Format);
			}
			return bindPass(pass);
		}

		bool CVulkanDriver::setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
			bool clearZBufferFlag, SColor color, video::ITexture* depthStencil)
		{
			if (!SceneOpen)
			{
				os::Printer::log("CVulkanDriver::setRenderTarget: only valid between beginScene() "
					"and endScene()", ELL_WARNING);
				return false;
			}
			if (!texture)
				return bindBackBuffer(clearBackBuffer, clearZBufferFlag, color);

			SVulkanPass pass;
			if (!describeTargets(pass, &texture, 1, depthStencil))
				return false;
			// D3D11 swaps red and blue of the clear colour for a texture target (the default target is not swapped).
			if (clearBackBuffer)
				pass.Color[0].clear(getTargetClearColor(texture, color, true));
			pass.Depth.Clear = pass.ClearStencil = clearZBufferFlag;
			return bindPass(pass);
		}

		bool CVulkanDriver::setRenderTarget(const core::array<video::IRenderTarget>& targets,
			const core::array<bool>& clearBackBuffer, bool clearZBufferFlag, SColor color,
			video::ITexture* depthStencil)
		{
			// No target: same contract as the single-target overload, back to the swapchain.
			if (targets.empty())
				return setRenderTarget(static_cast<video::ITexture*>(nullptr), true, clearZBufferFlag,
					color, depthStencil);

			if (!SceneOpen)
			{
				os::Printer::log("CVulkanDriver::setRenderTarget: only valid between beginScene() "
					"and endScene()", ELL_WARNING);
				return false;
			}

			ITexture* textures[SVulkanPass::MaxColorAttachments] = {};
			const u32 count = core::min_(targets.size(), (u32)SVulkanPass::MaxColorAttachments);
			for (u32 i = 0; i < count; ++i)
				textures[i] = targets[i].RenderTexture;
			SVulkanPass pass;
			if (!describeTargets(pass, textures, count, depthStencil))
				return false;

			// One flag per target; the last one stands for the targets past the end of the array, as
			// on the D3D drivers.
			for (u32 i = 0; i < pass.ColorCount; ++i)
				if (clearBackBuffer.empty() || clearBackBuffer[core::min_(i, (u32)clearBackBuffer.size() - 1)])
					pass.Color[i].clear(getTargetClearColor(textures[i], color, true));
			pass.Depth.Clear = pass.ClearStencil = clearZBufferFlag;
			bindPass(pass);

			// The per-target blend and colour mask of the IRenderTarget entries, slots 1 and up:
			// baked into the pipelines drawn while this set is bound (see buildPipelineKeyFromMaterial).
			// Slot 0 follows the material, as CD3D11Driver::setBasicRenderStates() rewrites it.
			// Opt-in (setPerTargetBlend()): by default every target follows the material, as on D3D11.
			for (u32 i = 1; PerTargetBlend && i < pass.ColorCount; ++i)
			{
				const video::IRenderTarget& target = targets[i];
				MrtBlend.Mask |= static_cast<u8>(1u << i);
				MrtBlend.Enable[i] = target.BlendOp != EBO_NONE;
				// The dual-source factors exist on attachment 0 only.
				auto slotFactor = [&](E_BLEND_FACTOR factor) -> E_BLEND_FACTOR
				{
					if (!SMaterialBlend::isSecondSource(factor))
						return factor;
					warnSecondSource();
					return EBF_ONE;
				};
				const E_BLEND_FACTOR source = slotFactor(target.BlendFuncSrc), destination = slotFactor(target.BlendFuncDst);
				MrtBlend.Src[i] = getVulkanBlendFactor(source, false);
				MrtBlend.Dst[i] = getVulkanBlendFactor(destination, false);
				MrtBlend.SrcAlpha[i] = getVulkanBlendFactor(source, true);
				MrtBlend.DstAlpha[i] = getVulkanBlendFactor(destination, true);
				MrtBlend.Write[i] =
					((target.ColorMask & ECP_RED) ? VK_COLOR_COMPONENT_R_BIT : 0) |
					((target.ColorMask & ECP_GREEN) ? VK_COLOR_COMPONENT_G_BIT : 0) |
					((target.ColorMask & ECP_BLUE) ? VK_COLOR_COMPONENT_B_BIT : 0) |
					((target.ColorMask & ECP_ALPHA) ? VK_COLOR_COMPONENT_A_BIT : 0);
			}
			if (MrtBlend.Mask && !Context.HasIndependentBlend)
				warnNoIndependentBlend();
			return true;
		}

		IImage* CVulkanDriver::createScreenShot(video::ECOLOR_FORMAT format, video::E_RENDER_TARGET target)
		{
			if (target != video::ERT_FRAME_BUFFER)
			{
				os::Printer::log("CVulkanDriver::createScreenShot: only ERT_FRAME_BUFFER is supported",
					ELL_WARNING);
				return nullptr;
			}
			if (format == video::ECF_UNKNOWN)
				format = video::ECF_A8R8G8B8;
			if (!HasLastFrame)
			{
				os::Printer::log("CVulkanDriver::createScreenShot: no finished frame to read, or the surface "
					"does not allow copies", ELL_WARNING);
				return nullptr;
			}

			// Tightly packed: vkCmdCopyImageToBuffer with a zero bufferRowLength uses the image
			// width, so there is no D3D-style row-pitch alignment to work around.
			const u32 width = SwapchainExtent.width;
			const u32 height = SwapchainExtent.height;
			const u32 texelBytes = SwapchainFormat == VK_FORMAT_R16G16B16A16_SFLOAT ? 8 : 4;
			const VkDeviceSize sizeBytes = static_cast<VkDeviceSize>(width) * height * texelBytes;

			VkBuffer readback = VK_NULL_HANDLE;
			VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
			if (!createVulkanBuffer(Context, sizeBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
				VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
				readback, readbackMemory))
				return nullptr;

			VkCommandBuffer cb = beginUpload();
			if (cb == VK_NULL_HANDLE)
			{
				vk::DestroyBuffer(Context.Device, readback, nullptr);
				vk::FreeMemory(Context.Device, readbackMemory, nullptr);
				return nullptr;
			}

			VkBufferImageCopy copy = {};
			copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			copy.imageSubresource.layerCount = 1;
			copy.imageExtent.width = width;
			copy.imageExtent.height = height;
			copy.imageExtent.depth = 1;
			// endScene() left it in TRANSFER_SRC, behind a barrier this copy is ordered after.
			vk::CmdCopyImageToBuffer(cb, LastFrameImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
			endUploadAndWait(cb);

			void* mapped = nullptr;
			if (vulkanFailed("CVulkanDriver::createScreenShot: map readback",
				vk::MapMemory(Context.Device, readbackMemory, 0, sizeBytes, 0, &mapped)))
			{
				vk::DestroyBuffer(Context.Device, readback, nullptr);
				vk::FreeMemory(Context.Device, readbackMemory, nullptr);
				return nullptr;
			}

			const core::dimension2d<u32> size(width, height);
			const bool hdrFrame = SwapchainColorSpace == ESCS_SCRGB_LINEAR || SwapchainColorSpace == ESCS_HDR10_ST2084;
			const bool rawFloat = SwapchainColorSpace == ESCS_SCRGB_LINEAR && format == video::ECF_A16B16G16R16F;
			const bool swapRedBlue = SwapchainFormat == VK_FORMAT_R8G8B8A8_UNORM || SwapchainFormat == VK_FORMAT_R8G8B8A8_SRGB;
			SDisplayColorInfo display;
			if (hdrFrame && !rawFloat)
				getDisplayColorInfo(display);

			IImage* result = new CImage(rawFloat ? format : video::ECF_A8R8G8B8, size);
			u8* dst = static_cast<u8*>(result->lock());
			const u32 dstPitch = result->getPitch();
			std::vector<u32> reordered;
			for (u32 y = 0; y < height; ++y)
			{
				const u8* srcRow = static_cast<const u8*>(mapped) + static_cast<size_t>(y) * width * texelBytes;
				u8* dstRow = dst + static_cast<size_t>(y) * dstPitch;
				if (hdrFrame && !rawFloat)
				{
					if (SwapchainFormat == VK_FORMAT_A2R10G10B10_UNORM_PACK32)
					{
						// The conversion expects red in the low bits.
						reordered.resize(width);
						const u32* texels = reinterpret_cast<const u32*>(srcRow);
						for (u32 x = 0; x < width; ++x)
							reordered[x] = (texels[x] & 0xC00FFC00u) | ((texels[x] >> 20) & 0x3ff) | ((texels[x] & 0x3ff) << 20);
						srcRow = reinterpret_cast<const u8*>(reordered.data());
					}
					hdr::convertRowToA8R8G8B8(srcRow, SwapchainColorSpace, width, display.SdrWhiteLuminance, dstRow);
					continue;
				}
				// B,G,R,A in memory is what a 0xAARRGGBB ECF_A8R8G8B8 texel looks like.
				memcpy(dstRow, srcRow, static_cast<size_t>(width) * texelBytes);
				if (swapRedBlue)
					for (u32 x = 0; x < width; ++x)
						core::swap(dstRow[x * 4], dstRow[x * 4 + 2]);
			}

			vk::UnmapMemory(Context.Device, readbackMemory);
			vk::DestroyBuffer(Context.Device, readback, nullptr);
			vk::FreeMemory(Context.Device, readbackMemory, nullptr);
			if (format == video::ECF_A8R8G8B8 || rawFloat)
			{
				result->unlock();
				return result;
			}
			IImage* converted = new CImage(format, size);
			convertColor(dst, video::ECF_A8R8G8B8, size.getArea(), converted->lock(), format);
			converted->unlock();
			result->unlock();
			result->drop();
			return converted;
		}

		// ============================ User shader materials ============================

		namespace
		{
			//! One stage's source held as raw bytes with a trailing NUL, rather than a core::stringc:
			//! an EGSL_PCMP blob is SPIR-V words, full of zero bytes, and a string would truncate it
			//! at the first one. Empty means "no shader for this stage", per IGPUProgrammingServices.
			typedef std::vector<c8> SVulkanSourceBytes;

			bool readShaderSource(io::IReadFile* file, SVulkanSourceBytes& out)
			{
				out.clear();
				if (!file)
					return true;

				const long size = file->getSize();
				if (size <= 0)
					return true;

				out.resize(static_cast<size_t>(size) + 1, 0);
				if (file->read(out.data(), static_cast<u32>(size)) != static_cast<s32>(size))
				{
					out.clear();
					return false;
				}
				return true;
			}

			bool loadShaderSource(io::IFileSystem* fs, const io::path& filename, SVulkanSourceBytes& out)
			{
				out.clear();
				if (!fs || filename.size() == 0)
					return true;

				io::IReadFile* file = fs->createAndOpenFile(filename);
				if (!file)
				{
					os::Printer::log("CVulkanDriver: could not open the shader file ",
						filename.c_str(), ELL_ERROR);
					return false;
				}
				const bool ok = readShaderSource(file, out);
				file->drop();
				return ok;
			}

			//! The buffer minus its terminator; 0 length would mean "measure it", which is wrong for
			//! a blob that legitimately contains zero bytes.
			void fillStage(SVulkanUserShaderStageSource& stage, const SVulkanSourceBytes& bytes,
				const c8* entryPoint)
			{
				if (bytes.size() < 2)
					return;
				stage.Source = bytes.data();
				stage.SourceLength = static_cast<u32>(bytes.size() - 1);
				stage.EntryPoint = entryPoint;
			}

			//! In-memory sources arrive as a bare pointer, so their length has to be measured -- which
			//! makes this path text-only: a pre-compiled SPIR-V blob must come through a file.
			void fillStage(SVulkanUserShaderStageSource& stage, const c8* source, const c8* entryPoint)
			{
				if (!source || !source[0])
					return;
				stage.Source = source;
				stage.SourceLength = 0;
				stage.EntryPoint = entryPoint;
			}
		}

		bool CVulkanDriver::buildUserMaterialLayout(const CVulkanUserMaterial& material,
			SVulkanUserLayout& out)
		{
			std::vector<VkDescriptorSetLayoutBinding> bindings;
			for (u32 set = 0; set < MaxUserDescriptorSets; ++set)
			{
				material.getDescriptorSetLayoutBindings(set, bindings);
				// A set the shader declares nothing in still needs a layout: a VkPipelineLayout is
				// indexed by set number and cannot skip one, exactly as sets 1..3 of the built-ins.
				out.SetLayouts[set] = bindings.empty() ? EmptySetLayout :
					LayoutCache.getOrCreateDescriptorSetLayout(Context, bindings.data(),
						static_cast<u32>(bindings.size()));
				if (out.SetLayouts[set] == VK_NULL_HANDLE)
					return false;
			}

			VkDescriptorSetLayout setLayouts[BindlessBufferSet + 1];
			for (u32 set = 0; set < MaxUserDescriptorSets; ++set)
				setLayouts[set] = out.SetLayouts[set];
			// The driver's own uniforms stay where the built-in shaders have them: a user shader
			// reaching into that set was already rejected at reflection time.
			setLayouts[DriverDescriptorSet] = DriverUniformSetLayout;
			if (material.UsesBindless && !queryFeature(EVDF_BINDLESS))
				return refuse("addHighLevelShaderMaterial", "the shader needs EVDF_BINDLESS");
			setLayouts[BindlessTextureSet] = Context.BindlessLayouts[1];
			setLayouts[BindlessBufferSet] = Context.BindlessLayouts[2];

			VkPushConstantRange pushConstants = {};
			pushConstants.stageFlags = material.PushConstantStages;
			pushConstants.size = material.PushConstantSize;
			if (pushConstants.size > Context.DeviceProperties.limits.maxPushConstantsSize)
			{
				os::Printer::log("CVulkanDriver: the push constant block is larger than this device allows, bytes",
					core::stringc(Context.DeviceProperties.limits.maxPushConstantsSize).c_str(), ELL_ERROR);
				return false;
			}

			out.PipelineLayout = LayoutCache.getOrCreatePipelineLayout(Context, setLayouts,
				(material.UsesBindless ? BindlessBufferSet : DriverDescriptorSet) + 1, pushConstants.size ? &pushConstants : nullptr);
			return out.PipelineLayout != VK_NULL_HANDLE;
		}

		// The single registration path every add*ShaderMaterial* overload funnels into, once its
		// sources are in memory: the material compiles and reflects itself, the driver only builds the
		// layouts that reflection implies and puts it in the registry.
		s32 CVulkanDriver::registerUserShaderMaterial(const SVulkanUserShaderStageSource* stages,
			E_GPU_SHADING_LANGUAGE lang, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, s32 userData, IVertexDescriptor* streamOutputLayout, bool mesh)
		{
			CVulkanUserMaterial* material = new CVulkanUserMaterial();
			material->Mesh = mesh;

			// vertexTypeOut with a geometry stage: the D3D stream-output declaration, which here
			// becomes the transform feedback layout patched into that stage's SPIR-V. Without the
			// extension the material still compiles and simply rasterizes.
			if (streamOutputLayout && stages[EVUS_GEOMETRY].Source)
			{
				if (Context.HasTransformFeedback)
				{
					streamOutputLayout->grab();
					material->StreamOutputLayout = streamOutputLayout;
				}
				else if (!WarnedNoTransformFeedback)
				{
					os::Printer::log("CVulkanDriver: a stream-output material was registered but "
						"VK_EXT_transform_feedback is not available; it will rasterize instead", ELL_WARNING);
					WarnedNoTransformFeedback = true;
				}
			}

			material->FileSystem = FileSystem;
			if (!material->compileFromSource(Context, lang, stages))
			{
				os::Printer::log("CVulkanDriver::addHighLevelShaderMaterial: the material was not "
					"registered, see the compiler diagnostics above", ELL_ERROR);
				material->drop();
				return -1;
			}

			// Must come after the compilation (there is nothing to reflect before it) and before
			// registration: without a pipeline layout the material would be selectable but
			// undrawable, since every pipeline of its is created against that layout.
			SVulkanUserLayout layout;
			bool layoutBuilt = false;
			{
				std::lock_guard<std::mutex> lock(UserLayoutMutex);
				layoutBuilt = buildUserMaterialLayout(*material, layout);
			}
			if (!layoutBuilt)
			{
				os::Printer::log("CVulkanDriver::addHighLevelShaderMaterial: no pipeline layout could "
					"be built for this material", ELL_ERROR);
				material->drop();
				return -1;
			}

			if (callback)
			{
				callback->grab();
				material->CallBack = callback;
			}
			material->UserData = userData;

			// A user shader has no blend state of its own and inherits its base type's, the same way
			// the D3D12 side does: without this every user material would draw opaque whatever base
			// material it was created with.
			material->BaseMaterialType = baseMaterial;
			if (const CVulkanMaterialRenderer* base = getNativeRenderer(baseMaterial))
			{
				material->BlendMode = base->BlendMode;
				material->CustomSrcColorFactor = base->CustomSrcColorFactor;
				material->CustomDstColorFactor = base->CustomDstColorFactor;
				material->CustomSrcAlphaFactor = base->CustomSrcAlphaFactor;
				material->CustomDstAlphaFactor = base->CustomDstAlphaFactor;
				material->CustomBlendOp = base->CustomBlendOp;
			}

			const s32 materialType = addMaterialRenderer(material, nullptr);
			material->drop(); // addMaterialRenderer() grabbed it
			if (materialType < 0)
				return -1;

			std::lock_guard<std::shared_mutex> lock(shaderArrayLock);
			UserLayouts[materialType] = layout;
			return materialType;
		}

		s32 CVulkanDriver::addMeshShaderMaterial(const SMeshShaderDesc& desc)
		{
			if (!hasMeshShader("addMeshShaderMaterial"))
				return -1;
			if (!desc.Mesh.isUsed() || !desc.Pixel.isUsed())
			{
				refuse("addMeshShaderMaterial", "the mesh and the pixel shader have to be there");
				return -1;
			}
			SVulkanUserShaderStageSource stages[EVUS_COUNT];
			fillStage(stages[EVUS_VERTEX], desc.Mesh.Source, desc.Mesh.EntryPoint);
			fillStage(stages[EVUS_HULL], desc.Amplification.Source, desc.Amplification.EntryPoint);
			fillStage(stages[EVUS_FRAGMENT], desc.Pixel.Source, desc.Pixel.EntryPoint);
			return registerUserShaderMaterial(stages, EGSL_DEFAULT, desc.Callback, desc.BaseMaterial, desc.UserData, nullptr, true);
		}

		s32 CVulkanDriver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, const c8* pixelShaderProgram,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			return addHighLevelShaderMaterial(vertexShaderProgram, vertexShaderEntryPointName,
				vsCompileTarget, pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
				geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
				nullptr, nullptr, EHST_HS_5_0, nullptr, nullptr, EDST_DS_5_0,
				inType, outType, verticesOut, callback, baseMaterial, vertexTypeOut, userData,
				shadingLang);
		}

		// The one body: the five other overloads reduce to this one. inType/outType/verticesOut are
		// D3D9-era geometry shader declarations with no Vulkan counterpart -- the SPIR-V module
		// carries its own -- and vertexTypeOut only describes a stream-output the driver has none of.
		s32 CVulkanDriver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, const c8* pixelShaderProgram,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const c8* hullShaderProgram, const c8* hullShaderEntryPointName,
			E_HULL_SHADER_TYPE hsCompileTarget,
			const c8* domainShaderProgram, const c8* domainShaderEntryPointName,
			E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			SVulkanUserShaderStageSource stages[EVUS_COUNT];
			fillStage(stages[EVUS_VERTEX], vertexShaderProgram, vertexShaderEntryPointName);
			fillStage(stages[EVUS_FRAGMENT], pixelShaderProgram, pixelShaderEntryPointName);
			fillStage(stages[EVUS_GEOMETRY], geometryShaderProgram, geometryShaderEntryPointName);
			fillStage(stages[EVUS_HULL], hullShaderProgram, hullShaderEntryPointName);
			fillStage(stages[EVUS_DOMAIN], domainShaderProgram, domainShaderEntryPointName);

			return registerUserShaderMaterial(stages, shadingLang, callback, baseMaterial, userData, vertexTypeOut);
		}

		s32 CVulkanDriver::addHighLevelShaderMaterialFromFiles(
			const io::path& vertexShaderProgramFileName, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, const io::path& pixelShaderProgramFileName,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const io::path& geometryShaderProgramFileName, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			return addHighLevelShaderMaterialFromFiles(vertexShaderProgramFileName,
				vertexShaderEntryPointName, vsCompileTarget, pixelShaderProgramFileName,
				pixelShaderEntryPointName, psCompileTarget, geometryShaderProgramFileName,
				geometryShaderEntryPointName, gsCompileTarget, "", nullptr, EHST_HS_5_0,
				"", nullptr, EDST_DS_5_0, inType, outType, verticesOut, callback, baseMaterial,
				vertexTypeOut, userData, shadingLang);
		}

		s32 CVulkanDriver::addHighLevelShaderMaterialFromFiles(
			const io::path& vertexShaderProgramFile, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, const io::path& pixelShaderProgramFile,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const io::path& geometryShaderProgramFileName, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const io::path& hullShaderProgram, const c8* hullShaderEntryPointName,
			E_HULL_SHADER_TYPE hsCompileTarget,
			const io::path& domainShaderProgram, const c8* domainShaderEntryPointName,
			E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			SVulkanSourceBytes vs, ps, gs, hs, ds;
			if (!loadShaderSource(FileSystem, vertexShaderProgramFile, vs) ||
				!loadShaderSource(FileSystem, pixelShaderProgramFile, ps) ||
				!loadShaderSource(FileSystem, geometryShaderProgramFileName, gs) ||
				!loadShaderSource(FileSystem, hullShaderProgram, hs) ||
				!loadShaderSource(FileSystem, domainShaderProgram, ds))
				return -1;

			SVulkanUserShaderStageSource stages[EVUS_COUNT];
			fillStage(stages[EVUS_VERTEX], vs, vertexShaderEntryPointName);
			fillStage(stages[EVUS_FRAGMENT], ps, pixelShaderEntryPointName);
			fillStage(stages[EVUS_GEOMETRY], gs, geometryShaderEntryPointName);
			fillStage(stages[EVUS_HULL], hs, hullShaderEntryPointName);
			fillStage(stages[EVUS_DOMAIN], ds, domainShaderEntryPointName);
			// Relative includes resolve from the file's own directory, and diagnostics name it.
			stages[EVUS_VERTEX].FileName = vertexShaderProgramFile.c_str();
			stages[EVUS_FRAGMENT].FileName = pixelShaderProgramFile.c_str();
			stages[EVUS_GEOMETRY].FileName = geometryShaderProgramFileName.c_str();
			stages[EVUS_HULL].FileName = hullShaderProgram.c_str();
			stages[EVUS_DOMAIN].FileName = domainShaderProgram.c_str();

			return registerUserShaderMaterial(stages, shadingLang, callback, baseMaterial, userData, vertexTypeOut);
		}

		s32 CVulkanDriver::addHighLevelShaderMaterialFromFiles(
			io::IReadFile* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, io::IReadFile* pixelShaderProgram,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			io::IReadFile* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			return addHighLevelShaderMaterialFromFiles(vertexShaderProgram, vertexShaderEntryPointName,
				vsCompileTarget, pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
				geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
				nullptr, nullptr, EHST_HS_5_0, nullptr, nullptr, EDST_DS_5_0,
				inType, outType, verticesOut, callback, baseMaterial, vertexTypeOut, userData,
				shadingLang);
		}

		s32 CVulkanDriver::addHighLevelShaderMaterialFromFiles(
			io::IReadFile* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, io::IReadFile* pixelShaderProgram,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			io::IReadFile* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			io::IReadFile* hullShaderProgram, const c8* hullShaderEntryPointName,
			E_HULL_SHADER_TYPE hsCompileTarget,
			io::IReadFile* domainShaderProgram, const c8* domainShaderEntryPointName,
			E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			SVulkanSourceBytes vs, ps, gs, hs, ds;
			if (!readShaderSource(vertexShaderProgram, vs) ||
				!readShaderSource(pixelShaderProgram, ps) ||
				!readShaderSource(geometryShaderProgram, gs) ||
				!readShaderSource(hullShaderProgram, hs) ||
				!readShaderSource(domainShaderProgram, ds))
				return -1;

			SVulkanUserShaderStageSource stages[EVUS_COUNT];
			fillStage(stages[EVUS_VERTEX], vs, vertexShaderEntryPointName);
			fillStage(stages[EVUS_FRAGMENT], ps, pixelShaderEntryPointName);
			fillStage(stages[EVUS_GEOMETRY], gs, geometryShaderEntryPointName);
			fillStage(stages[EVUS_HULL], hs, hullShaderEntryPointName);
			fillStage(stages[EVUS_DOMAIN], ds, domainShaderEntryPointName);

			return registerUserShaderMaterial(stages, shadingLang, callback, baseMaterial, userData, vertexTypeOut);
		}

		// The assembly-shader entry points. Vulkan consumes SPIR-V only, so there is no assembler to
		// run and the sources go to the high-level path in the default language: right for a
		// GLSL/HLSL pair, and anything else fails with the front end's own diagnostics rather than
		// silently returning -1.
		s32 CVulkanDriver::addShaderMaterial(const c8* vertexShaderProgram, const c8* pixelShaderProgram,
			IShaderConstantSetCallBack* callback, E_MATERIAL_TYPE baseMaterial, s32 userData)
		{
			return addHighLevelShaderMaterial(vertexShaderProgram, "main", EVST_VS_5_0,
				pixelShaderProgram, "main", EPST_PS_5_0, nullptr, "main", EGST_GS_4_0,
				scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, baseMaterial,
				nullptr, userData, EGSL_DEFAULT);
		}

		s32 CVulkanDriver::addShaderMaterialFromFiles(const io::path& vertexShaderProgramFileName,
			const io::path& pixelShaderProgramFileName, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, s32 userData)
		{
			return addHighLevelShaderMaterialFromFiles(vertexShaderProgramFileName, "main", EVST_VS_5_0,
				pixelShaderProgramFileName, "main", EPST_PS_5_0, "", "main", EGST_GS_4_0,
				scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, baseMaterial,
				nullptr, userData, EGSL_DEFAULT);
		}

		s32 CVulkanDriver::addShaderMaterialFromFiles(io::IReadFile* vertexShaderProgram,
			io::IReadFile* pixelShaderProgram, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, s32 userData)
		{
			return addHighLevelShaderMaterialFromFiles(vertexShaderProgram, "main", EVST_VS_5_0,
				pixelShaderProgram, "main", EPST_PS_5_0, (io::IReadFile*)nullptr, "main", EGST_GS_4_0,
				scene::EPT_TRIANGLES, scene::EPT_TRIANGLE_STRIP, 0, callback, baseMaterial,
				nullptr, userData, EGSL_DEFAULT);
		}

		// --- IMaterialRendererServices. ActiveMaterialRendererIndex is set by bindDrawState() around
		// the CallBack->OnSetConstants() call and is -1 everywhere else, so a call made outside that
		// window resolves to no material and fails cleanly. A built-in type resolves to none either:
		// only a user shader has reflection to look a name up in.

		SVulkanUserConstants& CVulkanDriver::getConstants(const CVulkanUserMaterial& material)
		{
			const auto inserted = UserConstants.emplace(&material, SVulkanUserConstants());
			if (inserted.second)
				material.initConstants(inserted.first->second);
			return inserted.first->second;
		}

		SVulkanComputeConstants& CVulkanDriver::getConstants(const CVulkanComputeMaterial& material)
		{
			const auto inserted = ComputeConstants.emplace(&material, SVulkanComputeConstants());
			if (inserted.second)
				material.initConstants(inserted.first->second);
			return inserted.first->second;
		}

		bool CVulkanDriver::setUserFloats(s32 index, const f32* floats, int count, E_SHADER_TYPE stage)
		{
			const CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader && shader->setVariable(getConstants(*shader), index, floats, count, stage);
		}

		bool CVulkanDriver::setUserInts(s32 index, const s32* ints, int count, E_SHADER_TYPE stage)
		{
			const CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader && shader->setVariable(getConstants(*shader), index, ints, count, stage);
		}

		bool CVulkanDriver::setUserRaw(s32 index, const void* data, u32 byteCount, E_SHADER_TYPE stage)
		{
			const CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader && shader->setVariableRaw(getConstants(*shader), index, data, byteCount, stage);
		}

		bool CVulkanDriver::setComputeRaw(s32 index, const void* data, u32 byteCount)
		{
			const CVulkanComputeMaterial* material = getComputeMaterial(ActiveMaterialRendererIndex);
			return material && material->setVariableRaw(getConstants(*material), index, data, byteCount);
		}

		s32 CVulkanDriver::getVertexShaderConstantID(const c8* name)
		{
			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader ? shader->getVariableID(name, EST_VERTEX_SHADER) : -1;
		}

		s32 CVulkanDriver::getPixelShaderConstantID(const c8* name)
		{
			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader ? shader->getVariableID(name, EST_PIXEL_SHADER) : -1;
		}

		s32 CVulkanDriver::getGeometryShaderConstantID(const c8* name)
		{
			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader ? shader->getVariableID(name, EST_GEOMETRY_SHADER) : -1;
		}

		s32 CVulkanDriver::getHullShaderConstantID(const c8* name)
		{
			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader ? shader->getVariableID(name, EST_HULL_SHADER) : -1;
		}

		s32 CVulkanDriver::getDomainShaderConstantID(const c8* name)
		{
			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader ? shader->getVariableID(name, EST_DOMAIN_SHADER) : -1;
		}

		s32 CVulkanDriver::getShaderConstantBufferID(const c8* name, E_SHADER_TYPE stage)
		{
			if (stage == EST_COMPUTE_SHADER)
			{
				const CVulkanComputeMaterial* material = getComputeMaterial(ActiveMaterialRendererIndex);
				return material ? material->getConstantBufferID(name) : -1;
			}
			CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader ? shader->getConstantBufferID(name, stage) : -1;
		}

		bool CVulkanDriver::setShaderConstantBuffer(s32 id, const void* data, size_t dataSizeBytes,
			E_SHADER_TYPE stage)
		{
			if (stage == EST_COMPUTE_SHADER)
			{
				const CVulkanComputeMaterial* material = getComputeMaterial(ActiveMaterialRendererIndex);
				return material && material->setConstantBuffer(getConstants(*material), id, data, dataSizeBytes);
			}
			const CVulkanUserMaterial* shader = getUserMaterial(ActiveMaterialRendererIndex);
			return shader && shader->setConstantBuffer(getConstants(*shader), id, data, dataSizeBytes, stage);
		}

		bool CVulkanDriver::setVertexShaderConstant(s32 index, const f32* floats, int count)
		{
			return setUserFloats(index, floats, count,
				EST_VERTEX_SHADER);
		}

		bool CVulkanDriver::setVertexShaderConstant(s32 index, const s32* ints, int count)
		{
			return setUserInts(index, ints, count,
				EST_VERTEX_SHADER);
		}

		bool CVulkanDriver::setPixelShaderConstant(s32 index, const f32* floats, int count)
		{
			return setUserFloats(index, floats, count,
				EST_PIXEL_SHADER);
		}

		bool CVulkanDriver::setPixelShaderConstant(s32 index, const s32* ints, int count)
		{
			return setUserInts(index, ints, count,
				EST_PIXEL_SHADER);
		}

		bool CVulkanDriver::setGeometryShaderConstant(s32 index, const f32* floats, int count)
		{
			return setUserFloats(index, floats, count,
				EST_GEOMETRY_SHADER);
		}

		bool CVulkanDriver::setGeometryShaderConstant(s32 index, const s32* ints, int count)
		{
			return setUserInts(index, ints, count,
				EST_GEOMETRY_SHADER);
		}

		bool CVulkanDriver::setHullShaderConstant(s32 index, const f32* floats, int count)
		{
			return setUserFloats(index, floats, count,
				EST_HULL_SHADER);
		}

		bool CVulkanDriver::setHullShaderConstant(s32 index, const s32* ints, int count)
		{
			return setUserInts(index, ints, count,
				EST_HULL_SHADER);
		}

		bool CVulkanDriver::setDomainShaderConstant(s32 index, const f32* floats, int count)
		{
			return setUserFloats(index, floats, count,
				EST_DOMAIN_SHADER);
		}

		bool CVulkanDriver::setDomainShaderConstant(s32 index, const s32* ints, int count)
		{
			return setUserInts(index, ints, count,
				EST_DOMAIN_SHADER);
		}

		bool CVulkanDriver::setVertexShaderConstant(s32 index, const u32* uints, int count)
		{
			return setUserRaw(index, uints,
				(u32)(count * sizeof(u32)), EST_VERTEX_SHADER);
		}

		bool CVulkanDriver::setVertexShaderConstant(s32 index, const f64* doubles, int count)
		{
			return setUserRaw(index, doubles,
				(u32)(count * sizeof(f64)), EST_VERTEX_SHADER);
		}

		bool CVulkanDriver::setVertexShaderConstant(s32 index, const s64* longs, int count)
		{
			return setUserRaw(index, longs,
				(u32)(count * sizeof(s64)), EST_VERTEX_SHADER);
		}

		bool CVulkanDriver::setVertexShaderConstant(s32 index, const u64* ulongs, int count)
		{
			return setUserRaw(index, ulongs,
				(u32)(count * sizeof(u64)), EST_VERTEX_SHADER);
		}

		bool CVulkanDriver::setPixelShaderConstant(s32 index, const u32* uints, int count)
		{
			return setUserRaw(index, uints,
				(u32)(count * sizeof(u32)), EST_PIXEL_SHADER);
		}

		bool CVulkanDriver::setPixelShaderConstant(s32 index, const f64* doubles, int count)
		{
			return setUserRaw(index, doubles,
				(u32)(count * sizeof(f64)), EST_PIXEL_SHADER);
		}

		bool CVulkanDriver::setPixelShaderConstant(s32 index, const s64* longs, int count)
		{
			return setUserRaw(index, longs,
				(u32)(count * sizeof(s64)), EST_PIXEL_SHADER);
		}

		bool CVulkanDriver::setPixelShaderConstant(s32 index, const u64* ulongs, int count)
		{
			return setUserRaw(index, ulongs,
				(u32)(count * sizeof(u64)), EST_PIXEL_SHADER);
		}

		bool CVulkanDriver::setGeometryShaderConstant(s32 index, const u32* uints, int count)
		{
			return setUserRaw(index, uints,
				(u32)(count * sizeof(u32)), EST_GEOMETRY_SHADER);
		}

		bool CVulkanDriver::setGeometryShaderConstant(s32 index, const f64* doubles, int count)
		{
			return setUserRaw(index, doubles,
				(u32)(count * sizeof(f64)), EST_GEOMETRY_SHADER);
		}

		bool CVulkanDriver::setGeometryShaderConstant(s32 index, const s64* longs, int count)
		{
			return setUserRaw(index, longs,
				(u32)(count * sizeof(s64)), EST_GEOMETRY_SHADER);
		}

		bool CVulkanDriver::setGeometryShaderConstant(s32 index, const u64* ulongs, int count)
		{
			return setUserRaw(index, ulongs,
				(u32)(count * sizeof(u64)), EST_GEOMETRY_SHADER);
		}

		bool CVulkanDriver::setHullShaderConstant(s32 index, const u32* uints, int count)
		{
			return setUserRaw(index, uints,
				(u32)(count * sizeof(u32)), EST_HULL_SHADER);
		}

		bool CVulkanDriver::setHullShaderConstant(s32 index, const f64* doubles, int count)
		{
			return setUserRaw(index, doubles,
				(u32)(count * sizeof(f64)), EST_HULL_SHADER);
		}

		bool CVulkanDriver::setHullShaderConstant(s32 index, const s64* longs, int count)
		{
			return setUserRaw(index, longs,
				(u32)(count * sizeof(s64)), EST_HULL_SHADER);
		}

		bool CVulkanDriver::setHullShaderConstant(s32 index, const u64* ulongs, int count)
		{
			return setUserRaw(index, ulongs,
				(u32)(count * sizeof(u64)), EST_HULL_SHADER);
		}

		bool CVulkanDriver::setDomainShaderConstant(s32 index, const u32* uints, int count)
		{
			return setUserRaw(index, uints,
				(u32)(count * sizeof(u32)), EST_DOMAIN_SHADER);
		}

		bool CVulkanDriver::setDomainShaderConstant(s32 index, const f64* doubles, int count)
		{
			return setUserRaw(index, doubles,
				(u32)(count * sizeof(f64)), EST_DOMAIN_SHADER);
		}

		bool CVulkanDriver::setDomainShaderConstant(s32 index, const s64* longs, int count)
		{
			return setUserRaw(index, longs,
				(u32)(count * sizeof(s64)), EST_DOMAIN_SHADER);
		}

		bool CVulkanDriver::setDomainShaderConstant(s32 index, const u64* ulongs, int count)
		{
			return setUserRaw(index, ulongs,
				(u32)(count * sizeof(u64)), EST_DOMAIN_SHADER);
		}

		void CVulkanDriver::setVertexShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CVulkanDriver::setVertexShaderConstant(register): SPIR-V has no register "
				"file to write into, use the by-name variant", ELL_ERROR);
		}

		void CVulkanDriver::setPixelShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CVulkanDriver::setPixelShaderConstant(register): SPIR-V has no register "
				"file to write into, use the by-name variant", ELL_ERROR);
		}

		// ============================ rendering instance control ============================

		void CVulkanDriver::suspendRendering()
		{
			FrameTouched = true; // whoever calls this is about to record something else
			if (!SceneOpen || !RenderingActive)
				return;
			endRendering();
			RenderingSuspended = true;
		}

		void CVulkanDriver::restRenderTarget()
		{
			if (!canRecordIntoFrame() || !RenderTargetActive)
				return;
			suspendRendering();
			RenderTarget->unbind(Frames[CurrentFrameIndex].CommandBuffer);
		}

		bool CVulkanDriver::ensureRendering()
		{
			followScene();
			if (!SceneOpen)
				return false;
			if (RenderingActive || !RenderingSuspended)
				return RenderingActive;

			// What was recorded meanwhile may have moved an attachment out of its layout: a dispatch
			// writing or sampling the bound target.
			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			if (RenderTargetActive)
				RenderTarget->bind(commandBuffer);

			// Same attachments, nothing cleared: the pass simply continues where it left off.
			beginRendering(false, false, SColor(0, 0, 0, 0), true);
			return RenderingActive;
		}

		bool CVulkanDriver::currentTargetHasStencil() const
		{
			return depthFormatHasStencil(RenderTargetActive ? RenderTarget->getDepthFormat() : DepthFormat);
		}

		// ================================ stencil shadows ================================

		// Two passes over the same volume, the technique CD3D12Driver::drawStencilShadowVolume() uses:
		// with zfail the depth-FAILING back faces increment and the depth-failing front faces
		// decrement (Carmack's reverse); with zpass the depth-passing front faces increment and the
		// back faces decrement. Depth is tested with GREATER, this fork's reversed-Z convention, and
		// never written; colour is masked off. The stencil reference is 0.
		void CVulkanDriver::drawStencilShadowVolume(const core::array<core::vector3df>& triangles,
			bool zfail, u32 debugDataVisible)
		{
			const u32 count = triangles.size();
			if (!count || !ensureRendering())
				return;

			if (!currentTargetHasStencil())
			{
				if (!WarnedNoStencil)
				{
					os::Printer::log("CVulkanDriver: stencil shadows need a stencil buffer, set "
						"SIrrlichtCreationParameters::Stencilbuffer", ELL_WARNING);
					WarnedNoStencil = true;
				}
				return;
			}

			ImmediateVertices.set_used(count);
			for (u32 i = 0; i < count; ++i)
				ImmediateVertices[i] = S3DVertex(triangles[i].X, triangles[i].Y, triangles[i].Z,
					0, 0, 0, SColor(255, 255, 255, 255), 0, 0);

			SMaterial material;
			material.MaterialType = EMT_SOLID;
			material.Lighting = false;
			material.ZWriteEnable = false; // stencil marking must never modify the depth buffer
			material.ZBuffer = ECFN_GREATER;
			material.ColorMask = ECP_NONE;

			SVulkanStencilOverride increment;
			SVulkanStencilOverride decrement;
			if (zfail)
			{
				increment.DepthFailOp = VK_STENCIL_OP_INCREMENT_AND_WRAP;
				decrement.DepthFailOp = VK_STENCIL_OP_DECREMENT_AND_WRAP;
			}
			else
			{
				increment.PassOp = VK_STENCIL_OP_INCREMENT_AND_WRAP;
				decrement.PassOp = VK_STENCIL_OP_DECREMENT_AND_WRAP;
			}

			// zfail increments on the BACK faces (front culled), zpass on the FRONT ones.
			material.FrontfaceCulling = zfail;
			material.BackfaceCulling = !zfail;
			drawImmediate(ImmediateVertices.pointer(), count, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
				material, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION], &increment);

			material.FrontfaceCulling = !zfail;
			material.BackfaceCulling = zfail;
			drawImmediate(ImmediateVertices.pointer(), count, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
				material, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION], &decrement);
		}

		void CVulkanDriver::drawStencilShadow(bool clearStencilBuffer, video::SColor leftUpEdge,
			video::SColor rightUpEdge, video::SColor leftDownEdge, video::SColor rightDownEdge)
		{
			if (!ensureRendering() || !currentTargetHasStencil())
				return;

			// A full-target quad, alpha blended, drawn only where the volume passes left the stencil
			// non-zero: the corner alphas are the shadow's opacity.
			const core::rect<s32> full(0, 0, (s32)CurrentRenderTargetSize.Width, (s32)CurrentRenderTargetSize.Height);
			CVulkanImmediateGeometry::build2DRectangle(ImmediateVertices, full, leftUpEdge, rightUpEdge,
				leftDownEdge, rightDownEdge, nullptr);

			SVulkanStencilOverride test;
			test.CompareOp = VK_COMPARE_OP_NOT_EQUAL; // against a reference of 0

			setScissorFromClip(nullptr);
			drawImmediate(ImmediateVertices.pointer(), ImmediateVertices.size(),
				VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, build2DMaterial(true, nullptr),
				core::IdentityMatrix, core::IdentityMatrix,
				CVulkanImmediateGeometry::build2DProjection(CurrentRenderTargetSize), &test);

			if (clearStencilBuffer && !writesReadOnly(false, true))
				clearDepthStencil(VK_IMAGE_ASPECT_STENCIL_BIT);
		}

		// ================================ occlusion queries ================================

		void CVulkanDriver::addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, const scene::IMesh* mesh)
		{
			if (!node || !Occlusion || !Occlusion->isValid())
				return;
			// The base resolves a null mesh from the node, holds the mesh and flags the node EAC_OCC_QUERY.
			CNullDriver::addOcclusionQuery(node, mesh);
			if (CNullDriver::OcclusionQueries.linear_search(SOccQuery(node)) != -1 && !Occlusion->addQuery(node))
				CNullDriver::removeOcclusionQuery(node);
		}

		void CVulkanDriver::removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node)
		{
			if (Occlusion)
				Occlusion->removeQuery(node);
			CNullDriver::removeOcclusionQuery(node);
		}

		void CVulkanDriver::removeAllOcclusionQueries()
		{
			CNullDriver::removeAllOcclusionQueries(); // calls removeOcclusionQuery() per node
		}

		void CVulkanDriver::runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible)
		{
			if (!node || !Occlusion || !Occlusion->isValid() || !ensureRendering())
				return;
			if (ViewMask)
			{
				refuse("runOcclusionQuery", "not in a pass with a ViewMask");
				return;
			}

			const u32 slot = Occlusion->getSlot(node);
			const s32 baseIndex = CNullDriver::OcclusionQueries.linear_search(SOccQuery(node));
			if (slot == ~0u || baseIndex == -1)
				return;
			const scene::IMesh* mesh = CNullDriver::OcclusionQueries[baseIndex].Mesh;
			if (!mesh || mesh->getMeshBufferCount() == 0)
				return;

			// A fresh material, never the driver's current one: no colour or depth writes, and
			// GREATEREQUAL so fragments landing exactly on the depth the node itself wrote still count.
			SMaterial occlusionMaterial;
			occlusionMaterial.Lighting = false;
			occlusionMaterial.AntiAliasing = 0;
			occlusionMaterial.ColorMask = ECP_NONE;
			occlusionMaterial.GouraudShading = false;
			occlusionMaterial.ZWriteEnable = false;
			occlusionMaterial.ZBuffer = ECFN_GREATEREQUAL;

			// The reset below discards what the slot held, so a result still pending from an earlier
			// frame is read first; that frame was submitted, waiting for it is finite.
			if (Occlusion->getPendingRecord(node) != RecordSerial)
				updateOcclusionQuery(node, true);

			const SMaterial savedMaterial = Material;
			const core::matrix4 savedWorld = Matrices[ETS_WORLD];
			Matrices[ETS_WORLD] = node->getAbsoluteTransformation();

			// Reset, begin and end are all outside the rendering instance: the draws between them may
			// suspend and resume it (an upload, a layout change), which a query begun inside forbids.
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];
			suspendRendering();
			Occlusion->resetQuery(frame.CommandBuffer, slot);
			Occlusion->beginQuery(frame.CommandBuffer, slot);
			for (u32 i = 0; i < mesh->getMeshBufferCount(); ++i)
			{
				const scene::IMeshBuffer* buffer = mesh->getMeshBuffer(i);
				if (!buffer)
					continue;
				if (visible)
					setMaterial(buffer->getMaterial());
				else
					Material = occlusionMaterial;
				drawMeshBuffer(buffer);
			}
			suspendRendering();
			Occlusion->endQuery(frame.CommandBuffer, slot);
			Occlusion->markPending(node, RecordSerial);

			Material = savedMaterial;
			Matrices[ETS_WORLD] = savedWorld;
		}

		void CVulkanDriver::runAllOcclusionQueries(bool visible)
		{
			if (!Occlusion)
				return;
			const std::vector<std::shared_ptr<scene::ISceneNode>> nodes = Occlusion->getNodes();
			for (size_t i = 0; i < nodes.size(); ++i)
				runOcclusionQuery(nodes[i], visible);
		}

		void CVulkanDriver::updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block)
		{
			if (!node || !Occlusion)
				return;
			// Through the submission that ran the query, not the query's own availability: a slot used
			// before stays available with its old value until the queued reset executes. Blocking on the
			// scene still being recorded submits it first, as GetData() does on D3D11; a deferred
			// context cannot, its recording belongs to execute(), and the call degrades to a poll.
			if (block)
				followScene();
			SVulkanTicket ticket;
			ticket.Record = Occlusion->getPendingRecord(node);
			if (ticket.Record && isComplete(ticket, block && (OwnsDevice || ticket.Record != RecordSerial)))
				Occlusion->updateResult(node);
		}

		void CVulkanDriver::updateAllOcclusionQueries(bool block)
		{
			if (!Occlusion)
				return;
			const std::vector<std::shared_ptr<scene::ISceneNode>> nodes = Occlusion->getNodes();
			for (size_t i = 0; i < nodes.size(); ++i)
				updateOcclusionQuery(nodes[i], block);
		}

		u32 CVulkanDriver::getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const
		{
			return Occlusion ? Occlusion->getResult(node) : ~0u;
		}

		// ================================== GPU timers ==================================

		void CVulkanDriver::addGpuTimer(const core::stringc& name)
		{
			if (!queryFeature(EVDF_GPU_TIMER))
				return;
			GpuTimer->addTimer(name);
		}

		void CVulkanDriver::removeGpuTimer(const core::stringc& name)
		{
			if (GpuTimer)
				GpuTimer->removeTimer(name);
		}

		void CVulkanDriver::removeAllGpuTimers()
		{
			if (GpuTimer)
				GpuTimer->removeAll();
		}

		void CVulkanDriver::beginGpuTimer(const core::stringc& name)
		{
			followScene();
			if (!queryFeature(EVDF_GPU_TIMER) || !SceneOpen)
				return;

			// The reset inside beginTimer() must be recorded outside a dynamic-rendering instance,
			// same rule runOcclusionQuery() follows for CVulkanOcclusionQuery::resetQuery().
			suspendRendering();
			GpuTimer->beginTimer(Frames[CurrentFrameIndex].CommandBuffer, name, CurrentFrameIndex);
		}

		void CVulkanDriver::endGpuTimer(const core::stringc& name)
		{
			followScene();
			if (!GpuTimer || !GpuTimer->isValid() || !SceneOpen)
				return;
			leaveViews();
			GpuTimer->endTimer(Frames[CurrentFrameIndex].CommandBuffer, name, CurrentFrameIndex);
		}

		void CVulkanDriver::updateGpuTimer(const core::stringc& name, bool block)
		{
			updateAllGpuTimers(block); // the frame's fence covers every timer in it
		}

		void CVulkanDriver::updateAllGpuTimers(bool block)
		{
			if (!GpuTimer || !GpuTimer->isValid())
				return;
			// Oldest first, so the latest frame's result stays. The scene being recorded has none yet.
			for (u32 i = SceneOpen ? 1 : 0; i < FrameCount; ++i)
			{
				const u32 frame = (CurrentFrameIndex + i) % FrameCount;
				SVulkanTicket ticket;
				ticket.Record = Frames[frame].RecordSerial;
				if (!isComplete(ticket, block))
					return;
				GpuTimer->harvestFrame(frame);
			}
		}

		f32 CVulkanDriver::getGpuTimerResult(const core::stringc& name) const
		{
			return GpuTimer ? GpuTimer->getResult(name) : 0.f;
		}

		// ==================== timers by id, statistics, predication ====================

		bool CVulkanDriver::createQueryResources()
		{
			if (QueryResourcesCreated)
				return true;
			if (!Context.Device)
				return false;
			QueryResourcesCreated = true;

			VkQueryPoolCreateInfo timers = {};
			timers.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			timers.queryType = VK_QUERY_TYPE_TIMESTAMP;
			timers.queryCount = FrameCount * 2 * EMCS_MAX_TIMER_QUERIES;
			// A deferred context has no beginScene() to reset and read these two.
			if (OwnsDevice && Context.DeviceProperties.limits.timestampComputeAndGraphics &&
				vulkanFailed("CVulkanDriver: timestamp query pool",
					vk::CreateQueryPool(Context.Device, &timers, nullptr, &TimestampPool)))
				TimestampPool = VK_NULL_HANDLE;

			VkQueryPoolCreateInfo stats = {};
			stats.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
			stats.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
			stats.queryCount = FrameCount * MaxStatisticsPieces;
			// Results come in bit order, which is not the order of SPipelineStatistics.
			stats.pipelineStatistics =
				VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_VERTICES_BIT |
				VK_QUERY_PIPELINE_STATISTIC_INPUT_ASSEMBLY_PRIMITIVES_BIT |
				VK_QUERY_PIPELINE_STATISTIC_VERTEX_SHADER_INVOCATIONS_BIT |
				VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_INVOCATIONS_BIT |
				VK_QUERY_PIPELINE_STATISTIC_GEOMETRY_SHADER_PRIMITIVES_BIT |
				VK_QUERY_PIPELINE_STATISTIC_CLIPPING_PRIMITIVES_BIT |
				VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT |
				VK_QUERY_PIPELINE_STATISTIC_COMPUTE_SHADER_INVOCATIONS_BIT;
			if (OwnsDevice && Context.HasPipelineStatistics &&
				vulkanFailed("CVulkanDriver: pipeline statistics query pool",
					vk::CreateQueryPool(Context.Device, &stats, nullptr, &StatsPool)))
				StatsPool = VK_NULL_HANDLE;

			if (Context.HasConditionalRendering && Occlusion && Occlusion->isValid() &&
				!createVulkanBuffer(Context, CVulkanOcclusionQuery::QueriesPerPool * sizeof(u32),
					VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_CONDITIONAL_RENDERING_BIT_EXT,
					VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, PredicationBuffer, PredicationMemory))
			{
				PredicationBuffer = VK_NULL_HANDLE;
				PredicationMemory = VK_NULL_HANDLE;
			}

			// A new pool has to be reset before its first use, outside a rendering instance.
			VkCommandBuffer cmd = beginOrdered();
			if (cmd)
			{
				if (TimestampPool)
					vk::CmdResetQueryPool(cmd, TimestampPool, 0, timers.queryCount);
				if (StatsPool)
					vk::CmdResetQueryPool(cmd, StatsPool, 0, stats.queryCount);
				endOrdered(cmd);
			}
			return true;
		}

		void CVulkanDriver::destroyQueryResources()
		{
			if (!Context.Device)
				return;
			if (TimestampPool)
				vk::DestroyQueryPool(Context.Device, TimestampPool, nullptr);
			if (StatsPool)
				vk::DestroyQueryPool(Context.Device, StatsPool, nullptr);
			if (StreamCountPool)
				vk::DestroyQueryPool(Context.Device, StreamCountPool, nullptr);
			if (PredicationBuffer)
				vk::DestroyBuffer(Context.Device, PredicationBuffer, nullptr);
			if (PredicationMemory)
				vk::FreeMemory(Context.Device, PredicationMemory, nullptr);
			TimestampPool = StatsPool = StreamCountPool = VK_NULL_HANDLE;
			StreamCaptures.clear();
			FreeStreamPieces.clear();
			CountingStreamOutput = StreamPieceOpen = false;
			PredicationBuffer = VK_NULL_HANDLE;
			PredicationMemory = VK_NULL_HANDLE;
			QueryResourcesCreated = false;
		}

		void CVulkanDriver::harvestQueryFrame(u32 frame)
		{
			// Never waiting: the fence says the results are there, and a frame whose submission
			// failed has none to wait for.
			const f64 period = Context.DeviceProperties.limits.timestampPeriod; // nanoseconds per tick
			const u32 base = frame * 2 * EMCS_MAX_TIMER_QUERIES;
			for (u32 id = 0; id < EMCS_MAX_TIMER_QUERIES; ++id)
			{
				u64 stamps[2] = {};
				if (TimerEnded[frame][id] && vk::GetQueryPoolResults(Context.Device, TimestampPool, base + 2 * id, 2,
					sizeof(stamps), stamps, sizeof(u64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && stamps[1] >= stamps[0])
				{
					TimerResults[id] = static_cast<u64>(static_cast<f64>(stamps[1] - stamps[0]) * period);
					TimerResultValid[id] = true;
				}
				TimerUsed[frame][id] = TimerEnded[frame][id] = false;
			}

			SPipelineStatistics sum;
			bool complete = StatsPieces[frame] > 0;
			for (u32 piece = 0; piece < StatsPieces[frame] && complete; ++piece)
			{
				u64 values[8] = {};
				complete = vk::GetQueryPoolResults(Context.Device, StatsPool, frame * MaxStatisticsPieces + piece, 1,
					sizeof(values), values, sizeof(values), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
				sum.VerticesIn += values[0];
				sum.PrimitivesIn += values[1];
				sum.VertexShaderInvocations += values[2];
				sum.GeometryShaderInvocations += values[3];
				sum.GeometryShaderPrimitives += values[4];
				sum.RasterizedPrimitives += values[5];
				sum.PixelShaderInvocations += values[6];
				sum.ComputeShaderInvocations += values[7];
			}
			StatsPieces[frame] = 0;
			if (complete)
			{
				LastStats = sum;
				StatsValid = true;
			}
		}

		void CVulkanDriver::beginStatistics()
		{
			StatsPaused = false;
			u32& pieces = StatsPieces[CurrentFrameIndex];
			u32 count = 1;
			if (ViewMask && RenderingActive)
			{
				count = 0;
				for (u32 mask = ViewMask; mask; mask &= mask - 1)
					++count;
			}
			if (!StatsArmed || !StatsPool || StatsOpen || pieces + count > MaxStatisticsPieces)
				return;
			OpenStatsQuery = CurrentFrameIndex * MaxStatisticsPieces + pieces;
			vk::CmdBeginQuery(Frames[CurrentFrameIndex].CommandBuffer, StatsPool, OpenStatsQuery, 0);
			pieces += count;
			StatsOpen = true;
		}

		void CVulkanDriver::endStatistics()
		{
			if (!StatsOpen)
				return;
			vk::CmdEndQuery(Frames[CurrentFrameIndex].CommandBuffer, StatsPool, OpenStatsQuery);
			StatsOpen = false;
		}

		void CVulkanDriver::beginTimer(u32 id)
		{
			followScene();
			if (!SceneOpen || id >= EMCS_MAX_TIMER_QUERIES || !createQueryResources() || !TimestampPool)
				return;
			if (TimerUsed[CurrentFrameIndex][id])
			{
				if (!WarnedTimerReuse)
					os::Printer::log("CVulkanDriver::beginTimer: a timer id was begun twice in one frame, "
						"the second pair is ignored", ELL_WARNING);
				WarnedTimerReuse = true;
				return;
			}
			leaveViews();
			vk::CmdWriteTimestamp(Frames[CurrentFrameIndex].CommandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
				TimestampPool, CurrentFrameIndex * 2 * EMCS_MAX_TIMER_QUERIES + 2 * id);
			TimerUsed[CurrentFrameIndex][id] = true;
		}

		void CVulkanDriver::endTimer(u32 id)
		{
			followScene();
			if (!SceneOpen || id >= EMCS_MAX_TIMER_QUERIES || !TimestampPool ||
				!TimerUsed[CurrentFrameIndex][id] || TimerEnded[CurrentFrameIndex][id])
				return;
			leaveViews();
			vk::CmdWriteTimestamp(Frames[CurrentFrameIndex].CommandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
				TimestampPool, CurrentFrameIndex * 2 * EMCS_MAX_TIMER_QUERIES + 2 * id + 1);
			TimerEnded[CurrentFrameIndex][id] = true;
		}

		bool CVulkanDriver::getTimerResult(u32 id, u64& nanoseconds) const
		{
			if (id >= EMCS_MAX_TIMER_QUERIES || !TimerResultValid[id])
				return false;
			nanoseconds = TimerResults[id];
			return true;
		}

		bool CVulkanDriver::getPipelineStatistics(SPipelineStatistics& out) const
		{
			StatsArmed = true; // from the next beginScene() on
			if (!StatsValid)
				return false;
			out = LastStats;
			return true;
		}

		void CVulkanDriver::beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node)
		{
			followScene();
			if (PredicationActive || !SceneOpen || !node || !queryFeature(EVDF_PREDICATION) ||
				!createQueryResources() || !PredicationBuffer)
				return;
			// A node whose query never ran draws normally: there is no result to decide on, and a
			// copy waiting for an unrecorded slot would never complete.
			const u32 slot = Occlusion->getSlot(node);
			if (slot == ~0u || !Occlusion->hasRun(node))
				return;

			suspendRendering();
			const VkCommandBuffer cmd = Frames[CurrentFrameIndex].CommandBuffer;
			// Slots of different pools share a value: the barriers below keep their uses in order.
			PredicationOffset = static_cast<VkDeviceSize>(CVulkanOcclusionQuery::getPoolIndex(slot)) * sizeof(u32);
			CVulkanCompute::bufferBarrier(cmd, PredicationBuffer, PredicationOffset, sizeof(u32),
				VK_ACCESS_CONDITIONAL_RENDERING_READ_BIT_EXT, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_CONDITIONAL_RENDERING_BIT_EXT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			// The latest result the GPU has for this slot: an earlier frame's, or this frame's when
			// the query already ran in it (WAIT orders the two).
			vk::CmdCopyQueryPoolResults(cmd, Occlusion->getPool(slot), CVulkanOcclusionQuery::getPoolIndex(slot), 1, PredicationBuffer,
				PredicationOffset, sizeof(u32), VK_QUERY_RESULT_WAIT_BIT);
			CVulkanCompute::bufferBarrier(cmd, PredicationBuffer, PredicationOffset, sizeof(u32),
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_CONDITIONAL_RENDERING_READ_BIT_EXT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_CONDITIONAL_RENDERING_BIT_EXT);
			PredicationActive = true; // beginRendering() opens the block
		}

		void CVulkanDriver::endPredicatedDraws()
		{
			followScene();
			endConditionalBlock();
			PredicationActive = false;
		}

		void CVulkanDriver::beginConditionalBlock()
		{
			if (!PredicationActive || ConditionalBlockOpen)
				return;
			// Draws are discarded while the 32-bit value is zero: nothing was visible.
			VkConditionalRenderingBeginInfoEXT info = {};
			info.sType = VK_STRUCTURE_TYPE_CONDITIONAL_RENDERING_BEGIN_INFO_EXT;
			info.buffer = PredicationBuffer;
			info.offset = PredicationOffset;
			vk::CmdBeginConditionalRenderingEXT(Frames[CurrentFrameIndex].CommandBuffer, &info);
			ConditionalBlockOpen = true;
		}

		void CVulkanDriver::endConditionalBlock()
		{
			if (!ConditionalBlockOpen)
				return;
			vk::CmdEndConditionalRenderingEXT(Frames[CurrentFrameIndex].CommandBuffer);
			ConditionalBlockOpen = false;
		}

		// ======================= unordered access in the graphics stages =======================

		bool CVulkanDriver::setPixelUAV(u32 slot, scene::IComputeBuffer* buffer, ITexture* texture, const c8* caller)
		{
			if (slot >= MaxPixelUAVSlots)
			{
				os::Printer::log(caller, "slot out of range", ELL_ERROR);
				return false;
			}
			if (buffer || texture)
			{
				if (!Context.HasFragmentStores)
				{
					os::Printer::log(caller, "this device has no fragment shader stores", ELL_ERROR);
					return false;
				}
				// D3D11 shares one slot space between render targets and pixel-stage UAVs.
				if (slot < (RenderTargetActive ? RenderTarget->getColorAttachmentCount() : 1))
				{
					os::Printer::log(caller, "the slot must be at or above the number of bound render targets", ELL_ERROR);
					return false;
				}
			}

			PixelUAV[slot].set(buffer, texture);
			return true;
		}

		bool CVulkanDriver::bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer)
		{
			const c8* const caller = "CVulkanDriver::bindPixelShaderBuffer";
			if (buffer && !prepareComputeBuffer(buffer))
			{
				os::Printer::log(caller, "the buffer has no device buffer", ELL_ERROR);
				return false;
			}
			return setPixelUAV(slot, buffer, nullptr, caller);
		}

		bool CVulkanDriver::bindPixelShaderTexture(u32 slot, ITexture* texture)
		{
			const c8* const caller = "CVulkanDriver::bindPixelShaderTexture";
			if (texture && (texture->getDriverType() != EDT_VULKAN || !texture->isUnorderedAccess()))
			{
				os::Printer::log(caller, "not an addUAVTexture() texture", ELL_ERROR);
				return false;
			}
			return setPixelUAV(slot, nullptr, texture, caller);
		}

		// The layouts follow by themselves, see prepareDrawResources(). Ending the pass is what makes
		// the writes visible to its later draws.
		void CVulkanDriver::unbindPixelShaderResources()
		{
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				setPixelUAV(i, nullptr, nullptr, "");
			if (PixelUavWritten)
				suspendRendering();
		}

		// ==================================== compute ====================================

		std::shared_ptr<video::IHardwareBuffer> CVulkanDriver::createHardwareBuffer(scene::IComputeBuffer* computeBuffer)
		{
			if (!computeBuffer)
				return nullptr;

			auto existing = computeBuffer->getHardwareBuffer();
			if (existing && existing->getDriverType() == EDT_VULKAN && !existing->isRequiredUpdate())
				return existing;

			const u32 size = computeBuffer->getStructureCount() * computeBuffer->getStructureStride();
			if (!size)
			{
				os::Printer::log("CVulkanDriver::createHardwareBuffer: empty compute buffer", ELL_ERROR);
				return nullptr;
			}

			// Device local whatever the hint (see CVulkanHardwareBuffer::wantsDeviceLocal()): a
			// compute buffer is a GPU write target. The flags decide the extra bind points -- vertex
			// for a per-instance stream, indirect for draw/dispatch arguments.
			auto buffer = std::make_shared<CVulkanHardwareBuffer>(ResourceOwner->Context, *ResourceOwner,
				size, EHBT_COMPUTE, EHBA_DEFAULT, computeBuffer->getBufferFlags(),
				computeBuffer->getStructureStride(), computeBuffer->getBufferPointer());
			if (buffer->getBuffer() == VK_NULL_HANDLE)
				return nullptr;
			const ECOLOR_FORMAT element = computeBuffer->getElementFormat();
			if (getElementFormatSize(element))
				buffer->setElementFormat(element == ECF_A8R8G8B8 ? VK_FORMAT_R8G8B8A8_UNORM : // red first, as on Direct3D
					CVulkanTexture::getVulkanFormat(element));
			else if (element != ECF_UNKNOWN)
				os::Printer::log("CVulkanDriver::createHardwareBuffer: the element format can not be used for a buffer", ELL_ERROR);

			computeBuffer->setHardwareBuffer(buffer);
			return buffer;
		}

		CVulkanHardwareBuffer* CVulkanDriver::prepareComputeBuffer(scene::IComputeBuffer* buffer)
		{
			followScene();
			return updateComputeBuffer(buffer);
		}

		CVulkanHardwareBuffer* CVulkanDriver::updateComputeBuffer(scene::IComputeBuffer* buffer)
		{
			if (!buffer || buffer->getStructureCount() == 0)
				return nullptr;

			// Same sequence as the D3D11/D3D12 dispatches: created on first use, re-uploaded when the
			// CPU copy was marked dirty since.
			auto hardware = buffer->getHardwareBuffer();
			if (!hardware || hardware->getDriverType() != EDT_VULKAN)
				hardware = createHardwareBuffer(buffer);
			else if (hardware->isRangedUpdate())
				hardware->updateRange(buffer->getHardwareMappingHint(),
					buffer->getStructureCount() * buffer->getStructureStride(), buffer->getBufferPointer());
			else if (hardware->isRequiredUpdate())
				hardware->update(buffer->getHardwareMappingHint(),
					buffer->getStructureCount() * buffer->getStructureStride(), buffer->getBufferPointer());
			if (!hardware)
				return nullptr;

			CVulkanHardwareBuffer* native = static_cast<CVulkanHardwareBuffer*>(hardware.get());
			return (native->getBuffer() != VK_NULL_HANDLE) ? native : nullptr;
		}

		void CVulkanDriver::runComputeCallback(CVulkanComputeMaterial* material)
		{
			// Same convention as bindDrawState(): the index is set before the callback so
			// getComputeShaderConstantID()/setComputeShaderConstant() know which material is active.
			ActiveMaterialRendererIndex = Material.MaterialType;
			if (material && material->CallBack)
			{
				material->CallBack->OnSetMaterial(Material);
				material->CallBack->OnSetConstants(this, material->UserData);
			}
		}

		// Recorded in call order with the draws around it, as on the D3D11 immediate context, and also
		// valid outside beginScene()/endScene(). A caller reading the result back right after, through
		// IComputeBuffer::downloadFromGPU(), is what waits for it.
		void CVulkanDriver::dispatchComputeShader(const core::vector3d<u32>& groupCount,
			scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst)
		{
			if (!Src || !Dst || Src->getStructureCount() == 0 || Dst->getStructureCount() == 0)
				return;

			CVulkanComputeMaterial* material = getDispatchMaterial();
			if (!material)
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShader: the active material has no "
					"compute shader", ELL_ERROR);
				return;
			}
			if (!Compute || !Compute->isReady())
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShader: compute is unavailable", ELL_ERROR);
				return;
			}

			CVulkanHardwareBuffer* src = prepareComputeBuffer(Src);
			CVulkanHardwareBuffer* dst = prepareComputeBuffer(Dst);
			if (!src || !dst)
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShader: Src/Dst have no device buffer",
					ELL_ERROR);
				return;
			}

			runComputeCallback(material);

			VkCommandBuffer cmd = beginOrdered();
			if (cmd != VK_NULL_HANDLE)
			{
				noteUse(cmd, src->ComputeUse, false);
				noteUse(cmd, dst->ComputeUse, true);
				prepareRayScenes(cmd, *material);
				CVulkanCompute::barrierBeforeDispatch(cmd, src->getBuffer(), dst->getBuffer());
				if (Compute->dispatch(cmd, getComputeArena(cmd), material, getConstants(*material),
					src, dst, groupCount, material->UsesBindless ? prepareBindless(cmd) : nullptr))
					CVulkanCompute::barrierAfterDispatch(cmd, dst->getBuffer());
				endOrdered(cmd);
			}
			ActiveMaterialRendererIndex = -1;
		}

		void CVulkanDriver::dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount,
			scene::IComputeBuffer* Src, ITexture* Dst)
		{
			if (!Src || !Dst || Src->getStructureCount() == 0)
				return;

			if (Dst->getDriverType() != EDT_VULKAN || !Dst->isUnorderedAccess())
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderToTexture: Dst is not a UAV texture "
					"of this driver (see addUAVTexture())", ELL_ERROR);
				return;
			}

			CVulkanComputeMaterial* material = getDispatchMaterial();
			if (!material)
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderToTexture: the active material has "
					"no compute shader", ELL_ERROR);
				return;
			}
			if (!Compute || !Compute->isReady())
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderToTexture: compute is unavailable",
					ELL_ERROR);
				return;
			}

			CVulkanHardwareBuffer* src = prepareComputeBuffer(Src);
			CVulkanTexture* dstTexture = static_cast<CVulkanTexture*>(Dst);
			if (!src || !dstTexture->hasDeviceResource())
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderToTexture: Src has no device buffer",
					ELL_ERROR);
				return;
			}

			runComputeCallback(material);

			VkCommandBuffer cmd = beginOrdered();
			if (cmd != VK_NULL_HANDLE)
			{
				noteUse(cmd, src->ComputeUse, false);
				noteUse(cmd, dstTexture->getComputeUse(), true);
				prepareRayScenes(cmd, *material);
				CVulkanCompute::barrierBeforeDispatch(cmd, src->getBuffer(), VK_NULL_HANDLE);
				Compute->dispatchToTexture(cmd, getComputeArena(cmd), material, getConstants(*material),
					src, dstTexture, groupCount, material->UsesBindless ? prepareBindless(cmd) : nullptr);
				// Left ready to be sampled by the next draw.
				CVulkanCompute::barrierImageToShaderRead(cmd, dstTexture);
				endOrdered(cmd);
			}
			ActiveMaterialRendererIndex = -1;
		}

		void CVulkanDriver::bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer, E_HARDWARE_BUFFER_TYPE binding)
		{
			const bool asUAV = (binding == EHBT_COMPUTE);
			const u32 maxSlot = asUAV ? (u32)EMCS_MAX_COMPUTE_UAV_SLOTS : (u32)EMCS_MAX_COMPUTE_SRV_SLOTS;
			if (slot >= maxSlot)
			{
				os::Printer::log("CVulkanDriver::bindComputeBuffer: slot out of range", ELL_ERROR);
				return;
			}

			(asUAV ? ComputeUAV : ComputeSRV)[slot].set(buffer, nullptr);
		}

		void CVulkanDriver::bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice)
		{
			const u32 maxSlot = asUAV ? (u32)EMCS_MAX_COMPUTE_UAV_SLOTS : (u32)EMCS_MAX_COMPUTE_SRV_SLOTS;
			if (slot >= maxSlot)
			{
				os::Printer::log("CVulkanDriver::bindComputeTexture: slot out of range", ELL_ERROR);
				return;
			}
			if (texture && texture->getDriverType() != EDT_VULKAN)
			{
				os::Printer::log("CVulkanDriver::bindComputeTexture: texture is not a Vulkan one", ELL_ERROR);
				return;
			}
			if (asUAV && texture && !texture->isUnorderedAccess())
			{
				os::Printer::log("CVulkanDriver::bindComputeTexture: texture has no storage usage - use "
					"addUAVTexture()", ELL_ERROR);
				return;
			}

			(asUAV ? ComputeUAV : ComputeSRV)[slot].set(nullptr, texture, mipSlice);
		}

		void CVulkanDriver::dispatchComputeShaderBound(const core::vector3d<u32>& groupCount)
		{
			dispatchBoundResources(getDispatchMaterial(), groupCount, nullptr, 0);
		}

		bool CVulkanDriver::dispatchRays(const core::vector3d<u32>& size)
		{
			const c8* const call = "dispatchRays";
			if (!resolveRayDispatch(size))
				return false;
			CVulkanComputeMaterial* const material = getComputeMaterial(Material.MaterialType);
			if (!material || !material->Rays)
				return refuse(call, "the material is not one of addRayTracingMaterial()");
			return areHitGroupsInside(material->getSceneSlots(), (u32)material->Rays->Shaders.HitGroups.size()) &&
				dispatchBoundResources(material, size, nullptr, 0);
		}

		void CVulkanDriver::dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset)
		{
			if (!argBuffer)
				return;

			CVulkanHardwareBuffer* args = prepareComputeBuffer(argBuffer);
			if (!args)
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderIndirect: args buffer has no device "
					"buffer", ELL_ERROR);
				return;
			}
			if (!(args->getFlags() & EHBF_DRAW_INDIRECT_ARGS))
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderIndirect: the args buffer needs "
					"EHBF_DRAW_INDIRECT_ARGS", ELL_ERROR);
				return;
			}
			if (byteOffset % 4 != 0 || byteOffset + 12 > args->getSize())
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderIndirect: byteOffset must be a "
					"multiple of 4 and leave room for three u32", ELL_ERROR);
				return;
			}

			dispatchBoundResources(getDispatchMaterial(), core::vector3d<u32>(1, 1, 1), args, byteOffset);
		}

		bool CVulkanDriver::dispatchBoundResources(CVulkanComputeMaterial* material, const core::vector3d<u32>& groupCount,
			CVulkanHardwareBuffer* indirectArgs, u32 indirectOffset)
		{
			followScene();
			if (!material)
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderBound: the active material has no "
					"compute shader", ELL_ERROR);
				return false;
			}
			if (!Compute || !Compute->isReady())
			{
				os::Printer::log("CVulkanDriver::dispatchComputeShaderBound: compute is unavailable", ELL_ERROR);
				return false;
			}

			// Slots -> binding numbers, per the convention in CVulkanCompute.h. Every bound buffer is
			// brought up to date here, which is also where a dirty CPU copy gets uploaded.
			SVulkanComputeResources resources;
			std::vector<CVulkanHardwareBuffer*> readBuffers;
			std::vector<CVulkanHardwareBuffer*> writeBuffers;
			std::vector<CVulkanTexture*> writeTextures;
			std::vector<CVulkanTexture*> readTextures;

			for (u32 s = 0; s < EMCS_MAX_COMPUTE_SRV_SLOTS; ++s)
			{
				const SVulkanComputeSlot& slot = ComputeSRV[s];
				if (slot.Buffer)
				{
					CVulkanHardwareBuffer* buffer = prepareComputeBuffer(slot.Buffer);
					if (!buffer)
					{
						os::Printer::log("CVulkanDriver::dispatchComputeShaderBound: an SRV buffer has no "
							"device buffer", ELL_ERROR);
						return false;
					}
					resources.setBuffer(VulkanComputeSrvBindingBase + s, buffer);
					readBuffers.push_back(buffer);
				}
				else if (slot.Texture)
				{
					readTextures.push_back(static_cast<CVulkanTexture*>(slot.Texture));
					resources.setTexture(VulkanComputeSrvBindingBase + s, readTextures.back());
				}
			}

			for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
			{
				const SVulkanComputeSlot& slot = ComputeUAV[u];
				if (slot.Buffer)
				{
					CVulkanHardwareBuffer* buffer = prepareComputeBuffer(slot.Buffer);
					if (!buffer)
					{
						os::Printer::log("CVulkanDriver::dispatchComputeShaderBound: a UAV buffer has no "
							"device buffer", ELL_ERROR);
						return false;
					}
					resources.setBuffer(VulkanComputeUavBindingBase + u, buffer);
					writeBuffers.push_back(buffer);
				}
				else if (slot.Texture)
				{
					CVulkanTexture* texture = static_cast<CVulkanTexture*>(slot.Texture);
					resources.setTexture(VulkanComputeUavBindingBase + u, texture, slot.Mip);
					writeTextures.push_back(texture);
				}
			}

			if (material->UsesSamplers)
			{
				for (u32 i = 0; i < MATERIAL_MAX_TEXTURES && i < VulkanComputeUavBindingBase; ++i)
					resources.Samplers[i] = getLayerSampler(Material, i, resources.ByBinding[i].Texture);
			}

			runComputeCallback(material);

			bool sharedTextures = !material->UsesBindless || isBindlessForComputeQueue();
			for (size_t i = 0; i < readTextures.size(); ++i)
				sharedTextures = sharedTextures && readTextures[i]->isForComputeQueue();
			for (size_t i = 0; i < writeTextures.size(); ++i)
				sharedTextures = sharedTextures && writeTextures[i]->isForComputeQueue();

			VkCommandBuffer cmd = sharedTextures ? beginCompute() : beginOrdered();
			bool dispatched = false;
			if (cmd != VK_NULL_HANDLE)
			{
				// A change of layout is a write.
				for (size_t i = 0; i < readTextures.size(); ++i)
					noteUse(cmd, readTextures[i]->getComputeUse(), !readTextures[i]->isInLayout(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
				for (size_t i = 0; i < writeTextures.size(); ++i)
					noteUse(cmd, writeTextures[i]->getComputeUse(), true);
				for (size_t i = 0; i < readBuffers.size(); ++i)
					noteUse(cmd, readBuffers[i]->ComputeUse, false);
				for (size_t i = 0; i < writeBuffers.size(); ++i)
					noteUse(cmd, writeBuffers[i]->ComputeUse, true);
				if (indirectArgs)
					noteUse(cmd, indirectArgs->ComputeUse, false);
				prepareRayScenes(cmd, *material);

				// Whatever produced each buffer -- an upload, a previous dispatch, the host -- is made
				// visible to this one; the argument buffer of an indirect dispatch as well.
				for (size_t i = 0; i < readBuffers.size(); ++i)
					CVulkanCompute::barrierBeforeDispatch(cmd, readBuffers[i]->getBuffer(), VK_NULL_HANDLE, material->getPipelineStage());
				for (size_t i = 0; i < writeBuffers.size(); ++i)
					CVulkanCompute::barrierBeforeDispatch(cmd, VK_NULL_HANDLE, writeBuffers[i]->getBuffer(), material->getPipelineStage());
				if (indirectArgs)
					CVulkanCompute::bufferBarrier(cmd, indirectArgs->getBuffer(), 0, VK_WHOLE_SIZE,
						VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
						VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT);

				dispatched = Compute->dispatchBound(cmd, getComputeArena(cmd), material, getConstants(*material),
					resources, groupCount, material->UsesBindless ? prepareBindless(cmd) : nullptr,
					indirectArgs ? indirectArgs->getBuffer() : VK_NULL_HANDLE, indirectOffset);

				if (dispatched)
				{
					for (size_t i = 0; i < writeBuffers.size(); ++i)
						CVulkanCompute::barrierAfterDispatch(cmd, writeBuffers[i]->getBuffer(), material->getPipelineStage());
					// Back to the sampled layout so a draw can read the result; the next dispatch
					// that binds one as a UAV moves it to GENERAL again by itself.
					for (size_t i = 0; i < writeTextures.size(); ++i)
						CVulkanCompute::barrierImageToShaderRead(cmd, writeTextures[i]);
				}
				endOrdered(cmd);
			}
			ActiveMaterialRendererIndex = -1;
			return dispatched;
		}

		void CVulkanDriver::unbindComputeResources()
		{
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_SRV_SLOTS; ++i)
				ComputeSRV[i] = SVulkanComputeSlot();
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_UAV_SLOTS; ++i)
				ComputeUAV[i] = SVulkanComputeSlot();
		}

		// Every dispatch here is recorded with full barriers around it, so there is no GPU hazard
		// left to order. What remains is the D3D11 meaning of the call: the buffer
		// stops being a UAV, so the next dispatch may read it through an SRV slot.
		void CVulkanDriver::computeBarrier(scene::IComputeBuffer* buffer)
		{
			if (!buffer)
				return;
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_UAV_SLOTS; ++i)
				if (ComputeUAV[i].Buffer == buffer)
					ComputeUAV[i] = SVulkanComputeSlot();
		}

		void CVulkanDriver::computeBarrierAll()
		{
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_UAV_SLOTS; ++i)
				ComputeUAV[i] = SVulkanComputeSlot();
		}

		// The counter lives in a small host-visible buffer of the append buffer's own (see
		// CVulkanHardwareBuffer::getCounterBuffer()), bound by every dispatch next to the buffer it
		// counts for. Copying it out is a 4-byte buffer copy, in order with the dispatches.
		void CVulkanDriver::copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset,
			scene::IComputeBuffer* appendBuffer)
		{
			if (!dst || !appendBuffer)
				return;

			CVulkanHardwareBuffer* dstHardware = prepareComputeBuffer(dst);
			CVulkanHardwareBuffer* srcHardware = prepareComputeBuffer(appendBuffer);
			if (!dstHardware || !srcHardware)
			{
				os::Printer::log("CVulkanDriver::copyStructureCount: needs a real source and destination "
					"buffer", ELL_ERROR);
				return;
			}
			if (!(srcHardware->getFlags() & (EHBF_COMPUTE_APPEND | EHBF_COMPUTE_CONSUME)))
			{
				os::Printer::log("CVulkanDriver::copyStructureCount: source has no hidden counter - create "
					"it with EHBF_COMPUTE_APPEND/CONSUME", ELL_ERROR);
				return;
			}
			if (dstByteOffset + sizeof(u32) > dstHardware->getSize())
			{
				os::Printer::log("CVulkanDriver::copyStructureCount: dstByteOffset past the end of dst", ELL_ERROR);
				return;
			}

			VkBuffer counter = srcHardware->getCounterBuffer(true);
			if (counter == VK_NULL_HANDLE)
				return;

			VkCommandBuffer cmd = beginCompute();
			if (cmd == VK_NULL_HANDLE)
				return;

			noteUse(cmd, srcHardware->ComputeUse, false);
			noteUse(cmd, dstHardware->ComputeUse, true);
			CVulkanCompute::bufferBarrier(cmd, counter, 0, VK_WHOLE_SIZE,
				VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
			CVulkanCompute::bufferBarrier(cmd, dstHardware->getBuffer(), 0, VK_WHOLE_SIZE,
				VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
				VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

			VkBufferCopy region = {};
			region.srcOffset = 0;
			region.dstOffset = dstByteOffset;
			region.size = sizeof(u32);
			vk::CmdCopyBuffer(cmd, counter, dstHardware->getBuffer(), 1, &region);

			// Any consumer of the count: a dispatch or a draw (as a param or as its arguments), or the
			// read-back copy.
			CVulkanCompute::bufferBarrier(cmd, dstHardware->getBuffer(), 0, VK_WHOLE_SIZE,
				VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
				VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
			endOrdered(cmd);
		}

		// Applied at once rather than on the next bind as D3D11 does: the fill is recorded in order with
		// the dispatches counting into it, and an unbound buffer is no problem.
		void CVulkanDriver::resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value)
		{
			if (!appendBuffer)
				return;

			CVulkanHardwareBuffer* hardware = prepareComputeBuffer(appendBuffer);
			if (!hardware)
			{
				os::Printer::log("CVulkanDriver::resetStructureCount: buffer has no device buffer", ELL_WARNING);
				return;
			}
			if (!hardware->setCounterValue(value))
				os::Printer::log("CVulkanDriver::resetStructureCount: no counter could be created", ELL_ERROR);
		}

		bool CVulkanDriver::beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot)
		{
			if (!buffer || slot >= EMCS_MAX_READBACK_SLOTS)
				return false;

			CVulkanHardwareBuffer* hardware = prepareComputeBuffer(buffer);
			if (!hardware)
				return false;
			return hardware->beginAsyncReadback(slot);
		}

		bool CVulkanDriver::tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst,
			u32 bytes, bool wait)
		{
			if (!buffer || slot >= EMCS_MAX_READBACK_SLOTS || !buffer->getHardwareBuffer())
				return false;
			if (buffer->getHardwareBuffer()->getDriverType() != EDT_VULKAN)
				return false;

			// Not prepareComputeBuffer(): a poll must never trigger an upload of a dirty CPU copy.
			CVulkanHardwareBuffer* hardware = static_cast<CVulkanHardwareBuffer*>(buffer->getHardwareBuffer().get());
			if (wait)
				followScene();
			return hardware->tryAsyncReadback(slot, dst, bytes, wait);
		}

		void CVulkanDriver::drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
			scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
			scene::IComputeBuffer* argBuffer, u32 byteOffset)
		{
			if (!mb || !instanceBuffer || !argBuffer || !instanceStride)
				return;
			IVertexDescriptor* descriptor = mb->getVertexDescriptor();
			if (!descriptor || mb->getVertexBufferCount() == 0)
				return;
			if (!(instanceBuffer->getBufferFlags() & EHBF_VERTEX_ADDITIONAL_BIND))
			{
				os::Printer::log("CVulkanDriver::drawMeshBufferInstancedIndirect: the instance buffer "
					"needs EHBF_VERTEX_ADDITIONAL_BIND to be fetched as vertex data", ELL_ERROR);
				return;
			}
			if (!(argBuffer->getBufferFlags() & EHBF_DRAW_INDIRECT_ARGS) || byteOffset % 4 != 0 ||
				byteOffset + 5 * sizeof(u32) > argBuffer->getBufferSize())
			{
				os::Printer::log("CVulkanDriver::drawMeshBufferInstancedIndirect: the args buffer needs "
					"EHBF_DRAW_INDIRECT_ARGS and five u32 at byteOffset", ELL_ERROR);
				return;
			}
			if (!isIndexed(mb))
			{
				os::Printer::log("CVulkanDriver::drawMeshBufferInstancedIndirect: an indexed mesh buffer "
					"is required", ELL_ERROR);
				return;
			}
			// The stride is baked into the pipeline from the descriptor, so the caller's has to agree with it.
			for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
				if (descriptor->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE && descriptor->getVertexSize(i) != instanceStride)
					os::Printer::log("CVulkanDriver::drawMeshBufferInstancedIndirect: instanceStride "
						"differs from the descriptor's per-instance vertex size, the descriptor's is "
						"used", ELL_WARNING);

			SIndirectDraw draw;
			draw.Arguments = argBuffer;
			draw.ArgumentOffset = byteOffset;
			draw.ArgumentStride = 5 * sizeof(u32);
			draw.InstanceBuffer = instanceBuffer;
			draw.InstanceStride = instanceStride;
			drawIndirect(mb, draw);
		}

		bool CVulkanDriver::drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw)
		{
			SIndirectDraw resolved = draw;
			return resolveIndirectDraw(mb, resolved) && drawIndirect(mb, resolved);
		}

		bool CVulkanDriver::bindMeshDispatch()
		{
			if (!StreamOutputTargets.empty())
				return refuse("dispatchMesh", "a mesh shader writes no stream output");
			return bindDrawState(Material, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION],
				nullptr, SVulkanVertexInputState(), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, nullptr, 3, true);
		}

		bool CVulkanDriver::dispatchMesh(const core::vector3d<u32>& groupCount)
		{
			if (!resolveMeshDispatch(groupCount) || !bindMeshDispatch())
				return false;
			vk::CmdDrawMeshTasksEXT(Frames[CurrentFrameIndex].CommandBuffer, groupCount.X, groupCount.Y, groupCount.Z);
			return true;
		}

		bool CVulkanDriver::dispatchMeshIndirect(const SIndirectDraw& draw)
		{
			SIndirectDraw resolved = draw;
			return resolveIndirectMeshDispatch(resolved) && drawIndirect(nullptr, resolved);
		}

		bool CVulkanDriver::drawIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw)
		{
			const c8* const call = mb ? "drawMeshBufferIndirect" : "dispatchMeshIndirect";
			if (!ensureRendering())
				return false; // bindDrawState() would only warn; nothing can be recorded

			const u32 limit = Context.DeviceProperties.limits.maxDrawIndirectCount;
			if (draw.Count && draw.MaxDrawCount > limit)
				return refuse(call, "MaxDrawCount is above the limit of the device");
			CVulkanHardwareBuffer* const instances = draw.InstanceBuffer ? prepareComputeBuffer(draw.InstanceBuffer) : nullptr;
			CVulkanHardwareBuffer* const count = draw.Count ? prepareComputeBuffer(draw.Count) : nullptr;
			CVulkanHardwareBuffer* const args = prepareComputeBuffer(draw.Arguments);
			if (!args || (draw.InstanceBuffer && !instances) || (draw.Count && !count))
				return refuse(call, "a compute buffer has no device buffer");
			if (!(mb ? bindMeshBuffer(mb, instances) : bindMeshDispatch()))
				return false;

			// The arguments of D3D are VkDrawIndexedIndirectCommand, VkDrawIndirectCommand and
			// VkDrawMeshTasksIndirectCommandEXT, in order.
			const VkCommandBuffer commandBuffer = Frames[CurrentFrameIndex].CommandBuffer;
			noteUse(commandBuffer, args->ComputeUse, false);
			if (count)
				noteUse(commandBuffer, count->ComputeUse, false);
			if (count)
				(!mb ? vk::CmdDrawMeshTasksIndirectCountEXT : isIndexed(mb) ? vk::CmdDrawIndexedIndirectCountKHR :
					vk::CmdDrawIndirectCountKHR)(commandBuffer, args->getBuffer(),
					draw.ArgumentOffset, count->getBuffer(), draw.CountOffset, draw.MaxDrawCount, draw.ArgumentStride);
			else
			{
				const u32 most = Context.HasMultiDrawIndirect ? limit : 1;
				for (u32 first = 0; first < draw.MaxDrawCount; first += core::min_(most, draw.MaxDrawCount - first))
					(!mb ? vk::CmdDrawMeshTasksIndirectEXT : isIndexed(mb) ? vk::CmdDrawIndexedIndirect :
						vk::CmdDrawIndirect)(commandBuffer, args->getBuffer(),
						draw.ArgumentOffset + VkDeviceSize(first) * draw.ArgumentStride, core::min_(most, draw.MaxDrawCount - first), draw.ArgumentStride);
			}
			endTransformFeedbackForDraw();
			return true;
		}

		s32 CVulkanDriver::addComputeShader(const c8* computeShaderProgram,
			const c8* computeShaderEntryPointName, E_COMPUTE_SHADER_TYPE csCompileTarget,
			IShaderConstantSetCallBack* callback, s32 userData)
		{
			if (!Compute || !Compute->isReady())
			{
				os::Printer::log("CVulkanDriver::addComputeShader: compute is unavailable on this device",
					ELL_ERROR);
				return -1;
			}

			// The material compiles and reflects itself; the driver only registers it -- the same
			// split as registerUserShaderMaterial(). The source is text in the build's default
			// language: a bare pointer cannot carry a SPIR-V blob's length, see the file overload.
			CVulkanComputeMaterial* material = new CVulkanComputeMaterial();
			material->Name = "compute shader";
			// An in-memory source has no directory of its own; its includes resolve against the
			// working directory and media/shaders/, as on the D3D drivers.
			if (!material->compileFromSource(Context, EGSL_DEFAULT, computeShaderProgram, 0,
				computeShaderEntryPointName, FileSystem, nullptr) ||
				(material->UsesBindless && !queryFeature(EVDF_BINDLESS) && !refuse("addComputeShader", "the shader needs EVDF_BINDLESS")))
			{
				material->drop();
				return -1;
			}

			if (callback)
			{
				callback->grab();
				material->CallBack = callback;
			}
			material->UserData = userData;

			const s32 materialType = addMaterialRenderer(material, nullptr);
			material->drop(); // addMaterialRenderer() grabbed it
			return materialType;
		}

		s32 CVulkanDriver::addRayTracingMaterial(const SRayTracingDesc& desc)
		{
			if (!resolveRayTracing(desc))
				return -1;
			CVulkanComputeMaterial* const material = new CVulkanComputeMaterial();
			material->Name = "ray tracing shaders";
			s32 materialType = -1;
			if (material->compileRayTracing(Context, desc, FileSystem) &&
				(!material->UsesBindless || queryFeature(EVDF_BINDLESS) || refuse("addRayTracingMaterial", "a shader needs EVDF_BINDLESS")) &&
				Compute->ensurePipeline(material) && createRayTables(*material))
			{
				if (desc.Callback)
					desc.Callback->grab();
				material->CallBack = desc.Callback;
				material->UserData = desc.UserData;
				materialType = addMaterialRenderer(material, nullptr);
			}
			material->drop(); // the driver has its own reference
			return materialType;
		}

		s32 CVulkanDriver::addComputeShaderFromFile(const io::path& computeShaderProgramFileName,
			const c8* computeShaderEntryPointName, E_COMPUTE_SHADER_TYPE csCompileTarget,
			IShaderConstantSetCallBack* callback, s32 userData)
		{
			if (!Compute || !Compute->isReady())
			{
				os::Printer::log("CVulkanDriver::addComputeShaderFromFile: compute is unavailable on this "
					"device", ELL_ERROR);
				return -1;
			}

			SVulkanSourceBytes bytes;
			if (!loadShaderSource(FileSystem, computeShaderProgramFileName, bytes) || bytes.size() < 2)
				return -1;

			// A file starting with the SPIR-V magic word is a pre-compiled module and goes in as
			// such, length included (it contains zero bytes); anything else is source text.
			E_GPU_SHADING_LANGUAGE lang = EGSL_DEFAULT;
			u32 length = 0;
			if (bytes.size() > SpirvHeaderSize)
			{
				u32 magic = 0;
				memcpy(&magic, bytes.data(), sizeof(magic));
				if (magic == SpirvMagicWord)
				{
					lang = EGSL_PCMP;
					length = static_cast<u32>(bytes.size() - 1);
				}
			}

			CVulkanComputeMaterial* material = new CVulkanComputeMaterial();
			material->Name = computeShaderProgramFileName;
			// Includes resolve against the file's own directory first.
			const io::path includeDirectory = FileSystem ? FileSystem->getFileDir(computeShaderProgramFileName) : io::path();
			if (!material->compileFromSource(Context, lang, bytes.data(), length, computeShaderEntryPointName,
				FileSystem, includeDirectory.size() ? includeDirectory.c_str() : nullptr) ||
				(material->UsesBindless && !queryFeature(EVDF_BINDLESS) && !refuse("addComputeShader", "the shader needs EVDF_BINDLESS")))
			{
				material->drop();
				return -1;
			}

			if (callback)
			{
				callback->grab();
				material->CallBack = callback;
			}
			material->UserData = userData;

			const s32 materialType = addMaterialRenderer(material, nullptr);
			material->drop();
			return materialType;
		}

		s32 CVulkanDriver::getComputeShaderConstantID(const c8* name)
		{
			CVulkanComputeMaterial* material = getComputeMaterial(ActiveMaterialRendererIndex);
			return (material && name) ? material->getVariableID(name) : -1;
		}

		bool CVulkanDriver::setComputeShaderConstant(s32 index, const f32* floats, int count)
		{
			const CVulkanComputeMaterial* material = getComputeMaterial(ActiveMaterialRendererIndex);
			return material && material->setVariable(getConstants(*material), index, floats, count);
		}

		bool CVulkanDriver::setComputeShaderConstant(s32 index, const s32* ints, int count)
		{
			const CVulkanComputeMaterial* material = getComputeMaterial(ActiveMaterialRendererIndex);
			return material && material->setVariable(getConstants(*material), index, ints, count);
		}

		bool CVulkanDriver::setComputeShaderConstant(s32 index, const u32* uints, int count)
		{
			return setComputeRaw(index, uints, (u32)(count * sizeof(u32)));
		}

		bool CVulkanDriver::setComputeShaderConstant(s32 index, const f64* doubles, int count)
		{
			return setComputeRaw(index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CVulkanDriver::setComputeShaderConstant(s32 index, const s64* longs, int count)
		{
			return setComputeRaw(index, longs, (u32)(count * sizeof(s64)));
		}

		bool CVulkanDriver::setComputeShaderConstant(s32 index, const u64* ulongs, int count)
		{
			return setComputeRaw(index, ulongs, (u32)(count * sizeof(u64)));
		}

		// ============================ textures and render targets ============================

		ITexture* CVulkanDriver::addUAVTexture(const core::dimension2d<u32>& size, const io::path& name,
			const ECOLOR_FORMAT format)
		{
			if (!checkTextureFormat(format, EFU_UNORDERED_ACCESS, name))
				return nullptr;
			CVulkanTexture* texture = new CVulkanTexture(Context, *this, size, format, false, name, 1, true);
			if (!texture->hasDeviceResource() || !texture->isUnorderedAccess())
			{
				os::Printer::log("CVulkanDriver::addUAVTexture: image creation failed", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		ITexture* CVulkanDriver::addUAVTexture3D(const core::vector3d<u32>& size, const io::path& name,
			const ECOLOR_FORMAT format, u32 mipLevels)
		{
			if (!checkTextureFormat(format, EFU_UNORDERED_ACCESS, name))
				return nullptr;
			CVulkanTexture* texture = new CVulkanTexture(Context, *this, size, format, name, mipLevels);
			if (!texture->hasDeviceResource() || !texture->isUnorderedAccess())
			{
				os::Printer::log("CVulkanDriver::addUAVTexture3D: image creation failed", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		// ================================ Tiled resources ================================

		//! What every tiled image is created with: D3D lets two tiles share one tile of the pool.
		static const VkImageCreateFlags TiledImageFlags = VK_IMAGE_CREATE_SPARSE_BINDING_BIT |
			VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT | VK_IMAGE_CREATE_SPARSE_ALIASED_BIT;

		//! A tile pool as blocks of VkDeviceMemory of one memory type: resize() appends a block, and
		//! frees the last ones once they are past the new size. The application may keep the pool past
		//! the end of its driver, hence the device object.
		class CVulkanTilePool : public CTilePoolBase, public IDeviceObject
		{
		public:
			CVulkanTilePool(const SVulkanContext& context, IVulkanUploadContext& upload, u32 memoryType)
				: MemoryTypeIndex(memoryType), Context(context), Upload(upload), Link(upload.getLiveObjects(), *this) {}

			virtual ~CVulkanTilePool()
			{
				if (Link.leave())
					CVulkanTilePool::releaseDeviceObjects();
			}

			virtual void releaseDeviceObjects() _IRR_OVERRIDE_
			{
				while (!Blocks.empty())
					releaseLastBlock();
				DriverGone = true;
			}

			virtual bool resize(u32 tileCount) _IRR_OVERRIDE_
			{
				if (tileCount == 0 || DriverGone)
					return false;
				if (tileCount < TileCount && !canShrinkTo(tileCount))
				{
					os::Printer::log("ITilePool::resize: a tile past the new size is still mapped", ELL_ERROR);
					return false;
				}
				const u32 capacity = Blocks.empty() ? 0 : Blocks.back().FirstTile + Blocks.back().TileCount;
				if (tileCount > capacity)
				{
					SBlock block;
					block.FirstTile = capacity;
					block.TileCount = tileCount - capacity;
					VkMemoryAllocateInfo info = {};
					info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
					info.allocationSize = static_cast<VkDeviceSize>(block.TileCount) * TILED_RESOURCE_TILE_BYTES;
					info.memoryTypeIndex = MemoryTypeIndex;
					if (vulkanFailed("CVulkanDriver: tile pool memory",
						vk::AllocateMemory(Context.Device, &info, nullptr, &block.Memory)))
						return false;
					Blocks.push_back(block);
				}
				while (Blocks.back().FirstTile >= tileCount)
					releaseLastBlock();
				TileCount = tileCount;
				MappedCount.resize(tileCount, 0);
				return true;
			}

			//! The memory holding pool tile `tile` (below getTileCount()), and its offset in there.
			VkDeviceMemory locate(u32 tile, VkDeviceSize& offset) const
			{
				size_t i = 0;
				while (tile >= Blocks[i].FirstTile + Blocks[i].TileCount)
					++i;
				offset = static_cast<VkDeviceSize>(tile - Blocks[i].FirstTile) * TILED_RESOURCE_TILE_BYTES;
				return Blocks[i].Memory;
			}

			const u32 MemoryTypeIndex;

		private:
			struct SBlock
			{
				VkDeviceMemory Memory = VK_NULL_HANDLE;
				u32 FirstTile = 0;
				u32 TileCount = 0;
			};

			void releaseLastBlock()
			{
				SVulkanRetired retired;
				retired.Memory = Blocks.back().Memory;
				Upload.retire(retired);
				Blocks.pop_back();
			}

			std::vector<SBlock> Blocks;
			const SVulkanContext& Context;
			IVulkanUploadContext& Upload;
			bool DriverGone = false;
			CLiveDeviceObjects::CLink Link;
		};

		ITilePool* CVulkanDriver::createTilePool(u32 tileCount)
		{
			if (!queryFeature(EVDF_TILED_RESOURCES) || tileCount == 0)
			{
				os::Printer::log("CVulkanDriver::createTilePool: tiled resources unavailable or empty pool", ELL_ERROR);
				return nullptr;
			}

			// The memory types are the same for every sparse colour image, so any one tells them.
			VkImageCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			info.flags = TiledImageFlags;
			info.imageType = VK_IMAGE_TYPE_2D;
			info.format = VK_FORMAT_R8G8B8A8_UNORM;
			info.extent = { 256, 256, 1 };
			info.mipLevels = 1;
			info.arrayLayers = 1;
			info.samples = VK_SAMPLE_COUNT_1_BIT;
			info.tiling = VK_IMAGE_TILING_OPTIMAL;
			info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
			VkImage probe = VK_NULL_HANDLE;
			if (vulkanFailed("CVulkanDriver::createTilePool: vkCreateImage",
				vk::CreateImage(Context.Device, &info, nullptr, &probe)))
				return nullptr;
			VkMemoryRequirements requirements = {};
			vk::GetImageMemoryRequirements(Context.Device, probe, &requirements);
			vk::DestroyImage(Context.Device, probe, nullptr);

			const u32 memoryType = findMemoryTypeIndex(Context.MemoryProperties, requirements.memoryTypeBits,
				VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (memoryType == 0xffffffffu)
			{
				os::Printer::log("CVulkanDriver::createTilePool: no memory type for sparse images", ELL_ERROR);
				return nullptr;
			}

			CVulkanTilePool* pool = new CVulkanTilePool(ResourceOwner->Context, *ResourceOwner, memoryType);
			if (!pool->resize(tileCount))
			{
				pool->drop();
				return nullptr;
			}
			return pool;
		}

		ITexture* CVulkanDriver::addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, u32 mipLevels, u32 arraySlices, bool isRenderTarget)
		{
			if (!queryFeature(EVDF_TILED_RESOURCES) || IImage::isDepthFormat(format))
			{
				os::Printer::log("CVulkanDriver::addTiledTexture: no tiled resources, or a depth format", name, ELL_ERROR);
				return nullptr;
			}
			CVulkanTexture* texture = new CVulkanTexture(ResourceOwner->Context, *ResourceOwner, size, format,
				mipLevels, arraySlices, isRenderTarget, TiledImageFlags, name, STiledTextureTag());
			// The sampler is made last: without it some step before failed.
			if (!texture->hasDeviceResource() || texture->getSampler() == VK_NULL_HANDLE)
			{
				os::Printer::log("CVulkanDriver::addTiledTexture: image creation failed", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		//! The record of a tiled texture of this driver; null, logged for `caller`, for any other.
		static STiledTextureRecord* getTiledRecord(const ITexture* texture, const c8* caller)
		{
			STiledTextureRecord* const record = texture && texture->getDriverType() == EDT_VULKAN ?
				static_cast<const CVulkanTexture*>(texture)->getTiledRecord() : nullptr;
			if (!record)
				os::Printer::log(caller, "not a tiled texture of this driver", ELL_ERROR);
			return record;
		}

		//! The texels tile (x, y) of a level covers: cut at the edge of the level, as Vulkan wants it.
		static void getTileBox(const STiledTextureRecord& record, u32 mip, u32 x, u32 y,
			VkOffset3D& offset, VkExtent3D& extent)
		{
			const u32 left = x * record.Shape.TexelsWide;
			const u32 top = y * record.Shape.TexelsHigh;
			offset.x = static_cast<s32>(left);
			offset.y = static_cast<s32>(top);
			offset.z = 0;
			extent.width = core::min_(record.Shape.TexelsWide, core::max_(1u, record.Size.Width >> mip) - left);
			extent.height = core::min_(record.Shape.TexelsHigh, core::max_(1u, record.Size.Height >> mip) - top);
			extent.depth = 1;
		}

		bool CVulkanDriver::getTileShape(const ITexture* texture, STileShape& out) const
		{
			const STiledTextureRecord* const record = getTiledRecord(texture, "CVulkanDriver::getTileShape");
			if (record)
				out = record->Shape;
			return record != nullptr;
		}

		bool CVulkanDriver::updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
			ITilePool* pool, const u32* poolTileIndices)
		{
			followScene();
			const c8* const caller = "CVulkanDriver::updateTileMappings";
			STiledTextureRecord* const record = getTiledRecord(texture, caller);
			CVulkanTilePool* const vkPool = static_cast<CVulkanTilePool*>(pool);
			if (!record || !record->validate(regions, regionCount, vkPool, poolTileIndices, caller))
				return false;
			if (vkPool && !((record->MemoryTypeBits >> vkPool->MemoryTypeIndex) & 1))
			{
				os::Printer::log(caller, "this image cannot use the memory of the pool", ELL_ERROR);
				return false;
			}

			std::vector<VkSparseImageMemoryBind> tileBinds;
			std::vector<VkSparseMemoryBind> tailBinds;
			for (u32 i = 0; i < regionCount; ++i)
			{
				const STileRegion& region = regions[i];
				const bool tail = record->isMipTail(region.MipLevel);
				if (tail && record->SingleMipTail && region.ArraySlice != 0)
				{
					os::Printer::log(caller, "the slices of this image share one mip tail, that of slice 0", ELL_ERROR);
					return false;
				}
				u32 poolTile = vkPool ? poolTileIndices[i] : 0;
				for (u32 y = region.Y; y < region.Y + region.Height; ++y)
					for (u32 x = region.X; x < region.X + region.Width; ++x, ++poolTile)
					{
						VkDeviceSize offset = 0;
						const VkDeviceMemory memory = vkPool ? vkPool->locate(poolTile, offset) : VK_NULL_HANDLE;
						if (tail)
						{
							VkSparseMemoryBind bind = {};
							bind.resourceOffset = record->MipTailOffset + record->MipTailStride * region.ArraySlice +
								static_cast<VkDeviceSize>(x) * TILED_RESOURCE_TILE_BYTES;
							bind.size = TILED_RESOURCE_TILE_BYTES;
							bind.memory = memory;
							bind.memoryOffset = offset;
							tailBinds.push_back(bind);
						}
						else
						{
							VkSparseImageMemoryBind bind = {};
							bind.subresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
							bind.subresource.mipLevel = region.MipLevel;
							bind.subresource.arrayLayer = region.ArraySlice;
							getTileBox(*record, region.MipLevel, x, y, bind.offset, bind.extent);
							bind.memory = memory;
							bind.memoryOffset = offset;
							tileBinds.push_back(bind);
						}
					}
			}

			VkSparseImageMemoryBindInfo tiles = {};
			tiles.image = static_cast<CVulkanTexture*>(texture)->getImage();
			tiles.bindCount = static_cast<u32>(tileBinds.size());
			tiles.pBinds = tileBinds.data();
			VkSparseImageOpaqueMemoryBindInfo tails = {};
			tails.image = tiles.image;
			tails.bindCount = static_cast<u32>(tailBinds.size());
			tails.pBinds = tailBinds.data();
			VkBindSparseInfo bindInfo = {};
			bindInfo.sType = VK_STRUCTURE_TYPE_BIND_SPARSE_INFO;
			bindInfo.imageBindCount = tileBinds.empty() ? 0 : 1;
			bindInfo.pImageBinds = &tiles;
			bindInfo.imageOpaqueBindCount = tailBinds.empty() ? 0 : 1;
			bindInfo.pImageOpaqueBinds = &tails;
			if (!bindSparse(bindInfo))
				return false;

			for (u32 i = 0; i < regionCount; ++i)
			{
				const STileRegion& region = regions[i];
				const u32 subresource = region.MipLevel + region.ArraySlice * record->MipLevels;
				u32 poolTile = vkPool ? poolTileIndices[i] : 0;
				for (u32 y = region.Y; y < region.Y + region.Height; ++y)
					for (u32 x = region.X; x < region.X + region.Width; ++x, ++poolTile)
						record->account(STiledTextureRecord::tileKey(subresource, x, y, 0), vkPool, poolTile);
			}
			return true;
		}

		bool CVulkanDriver::updateTiles(ITexture* texture, const STileRegion& region, const void* data)
		{
			const c8* const caller = "CVulkanDriver::updateTiles";
			const STiledTextureRecord* const record = getTiledRecord(texture, caller);
			if (!record || !data || !record->validate(&region, 1, nullptr, nullptr, caller))
				return false;
			if (record->isMipTail(region.MipLevel))
			{
				os::Printer::log(caller, "packed mips have no per-tile layout; write them through lock()", ELL_ERROR);
				return false;
			}

			const VkDeviceSize bytes = static_cast<VkDeviceSize>(region.getTileCount()) * TILED_RESOURCE_TILE_BYTES;
			SVulkanStaging staging;
			void* mapped = nullptr;
			if (!createVulkanStaging(Context, bytes, staging, mapped))
				return false;
			memcpy(mapped, data, static_cast<size_t>(bytes));
			vk::UnmapMemory(Context.Device, staging.Memory);

			// A tile over the edge of the level is a whole one in `data` all the same.
			std::vector<VkBufferImageCopy> copies;
			for (u32 y = region.Y; y < region.Y + region.Height; ++y)
				for (u32 x = region.X; x < region.X + region.Width; ++x)
				{
					VkBufferImageCopy copy = {};
					copy.bufferOffset = static_cast<VkDeviceSize>(copies.size()) * TILED_RESOURCE_TILE_BYTES;
					copy.bufferRowLength = record->Shape.TexelsWide;
					copy.bufferImageHeight = record->Shape.TexelsHigh;
					copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
					copy.imageSubresource.mipLevel = region.MipLevel;
					copy.imageSubresource.baseArrayLayer = region.ArraySlice;
					copy.imageSubresource.layerCount = 1;
					getTileBox(*record, region.MipLevel, x, y, copy.imageOffset, copy.imageExtent);
					copies.push_back(copy);
				}

			CVulkanTexture* const vkTexture = static_cast<CVulkanTexture*>(texture);
			VkCommandBuffer commandBuffer = beginOrdered(vkTexture->getFillUse());
			if (commandBuffer == VK_NULL_HANDLE)
			{
				retireBuffer(staging.Buffer, staging.Memory);
				return false;
			}
			const SSubresourceRange level(region.MipLevel, 1, region.ArraySlice, 1);
			vkTexture->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, level);
			vk::CmdCopyBufferToImage(commandBuffer, staging.Buffer, vkTexture->getImage(),
				VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, static_cast<u32>(copies.size()), copies.data());
			vkTexture->transitionTo(commandBuffer, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, level);
			endOrdered(commandBuffer, &staging);
			return true;
		}

		// The array path of CNullDriver::getTexture(files, type): the slices are already textures of
		// this driver, and the base adds the result to its cache itself.
		ITexture* CVulkanDriver::createDeviceDependentTexture(const core::array<ITexture*>& surfaces,
			const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData)
		{
			CVulkanTexture* texture = new CVulkanTexture(Context, *this, surfaces, Type, name);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CVulkanDriver: could not create the array texture", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			return texture;
		}

		ITexture* CVulkanDriver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 sampleCount, u32 sampleQuality,
			u32 arraySlices, E_TEXTURE_TYPE type)
		{
			return CVulkanDriver::addRenderTargetTexture(size, name, format, sampleCount, sampleQuality,
				arraySlices, type, 1);
		}

		ITexture* CVulkanDriver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 sampleCount, u32 sampleQuality,
			u32 arraySlices, E_TEXTURE_TYPE type, u32 mipLevels)
		{
			const ECOLOR_FORMAT actual = (format == ECF_UNKNOWN) ? ECF_A8R8G8B8 : format;

			// A count the device cannot rasterize into colour and depth at once falls back to one sample.
			u32 samples = (sampleCount > 1) ? sampleCount : 1;
			if (!checkRenderTargetFormat(actual, samples, mipLevels, name))
				return nullptr;
			checkMultisampleArray(samples, arraySlices, name);
			if (samples > 1 && queryMultisampleLevels(actual, samples) == 0)
			{
				os::Printer::log("CVulkanDriver::addRenderTargetTexture: the device does not support "
					"this sample count, a single-sample target is created", name, ELL_WARNING);
				samples = 1;
			}

			CVulkanTexture* texture = new CVulkanTexture(Context, *this, size, actual, true, name,
				arraySlices ? arraySlices : 1, false, samples, type, mipLevels);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CVulkanDriver::addRenderTargetTexture: image creation failed", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		ITexture* CVulkanDriver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap)
		{
			if (multiSamples <= 1)
				return addRenderTargetTexture(size, name, format, 1, 0, 1, ETT_2D, mipmap ? 0 : 1);
			if (!checkMultisampleTexture(format, queryMultisampleLevels(format, multiSamples), name))
				return nullptr;
			CVulkanTexture* texture = new CVulkanTexture(Context, *this, size, format, true, name, 1, false, multiSamples, ETT_2D, 1, true);
			if (!texture->hasDeviceResource() || texture->getImageView() == VK_NULL_HANDLE)
			{
				os::Printer::log("addRenderTargetTexture: could not create the multisampled texture", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		// One slice, no depth: slices are written by a full-screen blit, never depth-tested -- the
		// same choice CD3D11Driver::setRenderTargetSlice() makes.
		bool CVulkanDriver::setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
			bool clearTarget, SColor color)
		{
			if (!texture || texture->getDriverType() != EDT_VULKAN || !texture->isRenderTarget())
			{
				os::Printer::log("CVulkanDriver::setRenderTargetSlice: not a Vulkan render target", ELL_ERROR);
				return false;
			}
			if (!SceneOpen)
			{
				os::Printer::log("CVulkanDriver::setRenderTargetSlice: only valid between beginScene() "
					"and endScene()", ELL_WARNING);
				return false;
			}

			SVulkanPass pass;
			if (!attachPart(pass.Color[0], texture, 0, arraySlice, 1))
				return false;
			pass.ColorCount = 1;
			pass.Size = texture->getSize();
			pass.Samples = static_cast<CVulkanTexture*>(texture)->getSampleCount();
			if (clearTarget)
				pass.Color[0].clear(getTargetClearColor(texture, color, false));
			return bindPass(pass);
		}

		bool CVulkanDriver::setRenderTarget(E_RENDER_TARGET target, bool clearTarget, bool clearZBuffer,
			SColor color)
		{
			if (target == ERT_FRAME_BUFFER)
				return setRenderTarget(static_cast<video::ITexture*>(nullptr), clearTarget, clearZBuffer, color);

			os::Printer::log("CVulkanDriver::setRenderTarget: only ERT_FRAME_BUFFER is supported (no "
				"stereo/aux buffers)", ELL_WARNING);
			return false;
		}

		bool CVulkanDriver::copyTexture(ITexture* dest, ITexture* source, u32 destSlice)
		{
			if (!dest || !source || dest == source)
				return false;

			if (dest->getDriverType() != EDT_VULKAN || source->getDriverType() != EDT_VULKAN)
			{
				os::Printer::log("CVulkanDriver::copyTexture: both textures must belong to this driver", ELL_ERROR);
				return false;
			}

			CVulkanTexture* d = static_cast<CVulkanTexture*>(dest);
			CVulkanTexture* s = static_cast<CVulkanTexture*>(source);
			if (!d->hasDeviceResource() || !s->hasDeviceResource())
				return false;
			if (d->getOwner() != d || s->getOwner() != s)
			{
				os::Printer::log("copyTexture: not for a texture view", ELL_ERROR);
				return false;
			}

			// vkCmdCopyImage moves texels without conversion: the VkFormats have to agree (not just
			// the ECOLOR_FORMATs, ECF_R8G8B8 being promoted on upload) and so do the sizes.
			if (d->getSize() != s->getSize() || d->getDepth() != s->getDepth() || d->getVkFormat() != s->getVkFormat() ||
				d->getNumMultiSamples() != s->getNumMultiSamples())
			{
				os::Printer::log("CVulkanDriver::copyTexture: size, format or sample mismatch", ELL_ERROR);
				return false;
			}
			if (destSlice >= d->getLayerCount())
			{
				os::Printer::log("CVulkanDriver::copyTexture: destination slice out of range", ELL_ERROR);
				return false;
			}

			// In order with the draws that produced the source.
			followCopy(d, s);
			VkCommandBuffer cmd = beginOrdered();
			if (cmd == VK_NULL_HANDLE)
				return false;

			s->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
			d->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

			// Every level both carry; layer 0 of the source into `destSlice`.
			const u32 levels = core::min_(s->getMipLevelCount(), d->getMipLevelCount());
			std::vector<VkImageCopy> regions(levels);
			for (u32 level = 0; level < levels; ++level)
			{
				VkImageCopy& region = regions[level];
				region = VkImageCopy();
				region.srcSubresource.aspectMask = s->getAspectMask();
				region.srcSubresource.mipLevel = level;
				region.srcSubresource.layerCount = 1;
				region.dstSubresource.aspectMask = d->getAspectMask();
				region.dstSubresource.mipLevel = level;
				region.dstSubresource.baseArrayLayer = destSlice;
				region.dstSubresource.layerCount = 1;
				region.extent.width = core::max_(1u, s->getSize().Width >> level);
				region.extent.height = core::max_(1u, s->getSize().Height >> level);
				region.extent.depth = core::max_(1u, s->getDepth() >> level);
			}
			vk::CmdCopyImage(cmd, s->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				d->getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, regions.data());
			d->getSamplePositions() = s->getSamplePositions(); // a depth copy takes them along

			// A bound target goes back to its attachment layout with the next draw.
			s->transitionTo(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
			d->transitionTo(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

			endOrdered(cmd);
			return true;
		}

		CVulkanTexture* CVulkanDriver::checkRegionTexture(ITexture* texture, const c8* caller)
		{
			CVulkanTexture* const own = (texture && texture->getDriverType() == EDT_VULKAN) ? static_cast<CVulkanTexture*>(texture) : nullptr;
			if (own && own->hasDeviceResource() && own->getOwner() == own)
				return own;
			os::Printer::log(caller, (own && own->getOwner() != own) ? "not for a texture view" : "not a texture of this driver", ELL_ERROR);
			return nullptr;
		}

		namespace
		{
			VkOffset3D regionOffset(const STextureRegion& region)
			{
				const VkOffset3D offset = { static_cast<s32>(region.X), static_cast<s32>(region.Y), static_cast<s32>(region.Z) };
				return offset;
			}

			VkExtent3D regionExtent(const STextureRegion& region)
			{
				const VkExtent3D extent = { region.Width, region.Height, region.Depth };
				return extent;
			}

			VkImageSubresourceLayers regionLayers(const STextureRegion& region)
			{
				const VkImageSubresourceLayers layers = { VK_IMAGE_ASPECT_COLOR_BIT, region.MipLevel, region.ArraySlice, 1 };
				return layers;
			}

			//! A region of an image on one side, its texels without gaps in a buffer on the other.
			VkBufferImageCopy regionBufferCopy(const STextureRegion& region, VkDeviceSize offset)
			{
				VkBufferImageCopy copy = {};
				copy.bufferOffset = offset;
				copy.imageSubresource = regionLayers(region);
				copy.imageOffset = regionOffset(region);
				copy.imageExtent = regionExtent(region);
				return copy;
			}

			void bufferBarrier(VkCommandBuffer cmd, VkBuffer buffer, VkAccessFlags access, VkPipelineStageFlags stage)
			{
				VkBufferMemoryBarrier barrier = {};
				barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
				barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
				barrier.dstAccessMask = access;
				barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
				barrier.buffer = buffer;
				barrier.size = VK_WHOLE_SIZE;
				vk::CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, stage, 0, 0, nullptr, 1, &barrier, 0, nullptr);
			}

			//! What a copy from or to a region touches.
			SSubresourceRange regionRange(const STextureRegion& region)
			{
				return SSubresourceRange(region.MipLevel, 1, region.ArraySlice, 1);
			}

			//! The layout that a copy leaves; a bound target goes back to its own with the next draw.
			const VkImageLayout LayoutAfterCopy = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		}

		bool CVulkanDriver::updateTextureRegion(ITexture* texture, const STextureRegion& where, const void* data,
			u32 rowPitch, u32 slicePitch)
		{
			const c8* const caller = "CVulkanDriver::updateTextureRegion";
			CVulkanTexture* const target = checkRegionTexture(texture, caller);
			if (!target || !data)
				return false;
			const STextureShape shape = target->getShape();
			STextureRegion region = where;
			if (!shape.resolve(region, caller))
				return false;
			const STextureRegionLayout layout = shape.getLayout(region);
			if (!rowPitch)
				rowPitch = layout.RowBytes;
			if (!slicePitch)
				slicePitch = rowPitch * layout.Rows;
			const VkDeviceSize bytes = layout.getTotalBytes();

			// Small ones go through the ring of the frame. Offsets have to be a multiple of the texel size.
			SVulkanTransientRange range;
			SVulkanStaging staging;
			void* mapped = nullptr;
			if (canFillInFrame(target->getFillUse()) && bytes <= (1 << 20) && !(shape.BlockBytes & (shape.BlockBytes - 1)))
				mapped = Frames[CurrentFrameIndex].Immediate->reserve(bytes, 16, range);
			if (!mapped)
			{
				if (!createVulkanStaging(Context, bytes, staging, mapped))
					return false;
				range.Buffer = staging.Buffer;
				range.Offset = 0;
			}
			layout.copy(mapped, layout.RowBytes, static_cast<size_t>(layout.RowBytes) * layout.Rows, data, rowPitch, slicePitch);
			if (staging.Memory)
				vk::UnmapMemory(Context.Device, staging.Memory);

			VkCommandBuffer cmd = beginOrdered(target->getFillUse());
			if (cmd == VK_NULL_HANDLE)
			{
				if (staging.Buffer)
					retireBuffer(staging.Buffer, staging.Memory);
				return false;
			}
			target->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regionRange(region));
			const VkBufferImageCopy copy = regionBufferCopy(region, range.Offset);
			vk::CmdCopyBufferToImage(cmd, range.Buffer, target->getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			target->transitionTo(cmd, LayoutAfterCopy, regionRange(region));
			endOrdered(cmd, staging.Buffer ? &staging : nullptr);
			return true;
		}

		bool CVulkanDriver::copyTextureRegion(ITexture* dst, const STextureRegion& dstWhere, ITexture* src,
			const STextureRegion& srcWhere)
		{
			const c8* const caller = "CVulkanDriver::copyTextureRegion";
			CVulkanTexture* const target = checkRegionTexture(dst, caller);
			CVulkanTexture* const source = checkRegionTexture(src, caller);
			if (!target || !source)
				return false;
			const STextureShape srcShape = source->getShape();
			STextureRegion dstRegion = dstWhere, srcRegion = srcWhere;
			if (!resolveTextureCopy(target->getShape(), dstRegion, srcShape, srcRegion, caller))
				return false;

			// A mip of a slice is in one layout, so it can't be read and written at once.
			SVulkanStaging between;
			if (target == source && srcRegion.MipLevel == dstRegion.MipLevel && srcRegion.ArraySlice == dstRegion.ArraySlice)
			{
				between.Size = srcShape.getLayout(srcRegion).getTotalBytes();
				if (!createVulkanBuffer(Context, between.Size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
					VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, between.Buffer, between.Memory))
					return false;
			}
			followCopy(target, source);
			VkCommandBuffer cmd = beginOrdered();
			if (cmd == VK_NULL_HANDLE)
			{
				if (between.Buffer)
					retireBuffer(between.Buffer, between.Memory);
				return false;
			}

			source->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, regionRange(srcRegion));
			if (between.Buffer)
			{
				const VkBufferImageCopy out = regionBufferCopy(srcRegion, 0), in = regionBufferCopy(dstRegion, 0);
				vk::CmdCopyImageToBuffer(cmd, source->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, between.Buffer, 1, &out);
				bufferBarrier(cmd, between.Buffer, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
				target->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regionRange(dstRegion));
				vk::CmdCopyBufferToImage(cmd, between.Buffer, target->getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &in);
			}
			else
			{
				target->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, regionRange(dstRegion));
				VkImageCopy copy = {};
				copy.srcSubresource = regionLayers(srcRegion);
				copy.srcOffset = regionOffset(srcRegion);
				copy.dstSubresource = regionLayers(dstRegion);
				copy.dstOffset = regionOffset(dstRegion);
				copy.extent = regionExtent(srcRegion);
				vk::CmdCopyImage(cmd, source->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
					target->getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
				source->transitionTo(cmd, LayoutAfterCopy, regionRange(srcRegion));
			}
			target->transitionTo(cmd, LayoutAfterCopy, regionRange(dstRegion));
			endOrdered(cmd, between.Buffer ? &between : nullptr);
			return true;
		}

#ifdef VK_USE_PLATFORM_WIN32_KHR
		bool CVulkanDriver::createSharedMemory(CVulkanTexture& texture, const SSharedTexture* source)
		{
			const c8* const caller = source ? "CVulkanDriver::openSharedTexture" : "CVulkanDriver::addSharedTexture";
			texture.Shared = std::make_unique<CVulkanTexture::SSharedMemory>();
			CVulkanTexture::SSharedMemory& shared = *texture.Shared;
			const bool opaque = !source || source->Driver == EDT_VULKAN;
			const VkExternalMemoryHandleTypeFlagBits memoryType = opaque ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT :
				source->Driver == EDT_DIRECT3D11 ? VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT :
				VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
			const VkExternalSemaphoreHandleTypeFlagBits semaphoreType = opaque ? VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT :
				VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;

			VkExternalMemoryImageCreateInfo external = {};
			external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
			external.handleTypes = memoryType;
			VkImageCreateInfo info = {};
			info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			info.pNext = &external;
			info.imageType = VK_IMAGE_TYPE_2D;
			info.format = texture.getVkFormat();
			info.extent = { texture.getSize().Width, texture.getSize().Height, 1 };
			info.mipLevels = 1;
			info.arrayLayers = 1;
			info.samples = VK_SAMPLE_COUNT_1_BIT;
			info.tiling = VK_IMAGE_TILING_OPTIMAL;
			// What the image of a D3D render target allows; every device has to say the same.
			info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
				VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

			VkPhysicalDeviceExternalImageFormatInfo asked = {};
			asked.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO;
			asked.handleType = memoryType;
			VkPhysicalDeviceImageFormatInfo2 image = {};
			image.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2;
			image.pNext = &asked;
			image.format = info.format;
			image.type = info.imageType;
			image.tiling = info.tiling;
			image.usage = info.usage;
			VkExternalImageFormatProperties answer = {};
			answer.sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES;
			VkImageFormatProperties2 properties = {};
			properties.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2;
			properties.pNext = &answer;
			const VkExternalMemoryFeatureFlags needed = source ? VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT : VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT;
			if (vk::GetPhysicalDeviceImageFormatProperties2(Context.PhysicalDevice, &image, &properties) != VK_SUCCESS ||
				!(answer.externalMemoryProperties.externalMemoryFeatures & needed))
			{
				os::Printer::log(caller, "the device does not share this format", ELL_ERROR);
				return false;
			}
			if (vulkanFailed(caller, vk::CreateImage(Context.Device, &info, nullptr, &shared.Image)))
				return false;

			VkMemoryRequirements requirements = {};
			vk::GetImageMemoryRequirements(Context.Device, shared.Image, &requirements);
			u32 types = requirements.memoryTypeBits;
			if (!opaque)
			{
				VkMemoryWin32HandlePropertiesKHR handle = {};
				handle.sType = VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR;
				if (vulkanFailed(caller, vk::GetMemoryWin32HandlePropertiesKHR(Context.Device, memoryType, source->Memory, &handle)))
					return false;
				types &= handle.memoryTypeBits;
			}
			VkMemoryDedicatedAllocateInfo dedicated = {};
			dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
			dedicated.image = shared.Image;
			VkImportMemoryWin32HandleInfoKHR import = {};
			import.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR;
			import.handleType = memoryType;
			VkExportMemoryAllocateInfo exported = {};
			exported.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
			exported.handleTypes = memoryType;
			if (source)
			{
				import.handle = source->Memory;
				dedicated.pNext = &import;
			}
			else
				dedicated.pNext = &exported;
			VkMemoryAllocateInfo alloc = {};
			alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			alloc.pNext = &dedicated;
			alloc.allocationSize = requirements.size;
			alloc.memoryTypeIndex = findMemoryTypeIndex(Context.MemoryProperties, types, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
			if (alloc.memoryTypeIndex == 0xFFFFFFFFu ||
				vulkanFailed(caller, vk::AllocateMemory(Context.Device, &alloc, nullptr, &shared.Memory)) ||
				vulkanFailed(caller, vk::BindImageMemory(Context.Device, shared.Image, shared.Memory, 0)))
				return false;

			VkExportSemaphoreCreateInfo exportable = {};
			exportable.sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO;
			exportable.handleTypes = semaphoreType;
			VkSemaphoreTypeCreateInfo timeline = {};
			timeline.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
			timeline.pNext = source ? nullptr : &exportable;
			timeline.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
			VkSemaphoreCreateInfo semaphore = {};
			semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
			semaphore.pNext = &timeline;
			if (vulkanFailed(caller, vk::CreateSemaphore(Context.Device, &semaphore, nullptr, &shared.Semaphore)))
				return false;

			if (source)
			{
				VkImportSemaphoreWin32HandleInfoKHR fence = {};
				fence.sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR;
				fence.semaphore = shared.Semaphore;
				fence.handleType = semaphoreType;
				fence.handle = source->Fence;
				return !vulkanFailed(caller, vk::ImportSemaphoreWin32HandleKHR(Context.Device, &fence));
			}
			VkMemoryGetWin32HandleInfoKHR memoryHandle = {};
			memoryHandle.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
			memoryHandle.memory = shared.Memory;
			memoryHandle.handleType = memoryType;
			VkSemaphoreGetWin32HandleInfoKHR fenceHandle = {};
			fenceHandle.sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR;
			fenceHandle.semaphore = shared.Semaphore;
			fenceHandle.handleType = semaphoreType;
			return !vulkanFailed(caller, vk::GetMemoryWin32HandleKHR(Context.Device, &memoryHandle, &shared.Handles.Memory)) &&
				!vulkanFailed(caller, vk::GetSemaphoreWin32HandleKHR(Context.Device, &fenceHandle, &shared.Handles.Fence));
		}

		ITexture* CVulkanDriver::addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, SSharedTexture& out)
		{
			if (!queryFeature(EVDF_SHARED_TEXTURES) || !isSharableFormat(format, "CVulkanDriver::addSharedTexture"))
				return nullptr;
			CVulkanTexture* const texture = static_cast<CVulkanTexture*>(addRenderTargetTexture(size, name, format));
			if (!texture)
				return nullptr;
			if (!createSharedMemory(*texture, nullptr))
			{
				removeTexture(texture);
				return nullptr;
			}
			describeSharedTexture(EDT_VULKAN, texture, texture->Shared->Handles, out);
			return texture;
		}

		ITexture* CVulkanDriver::openSharedTexture(const SSharedTexture& source, const io::path& name)
		{
			const c8* const caller = "CVulkanDriver::openSharedTexture";
			if (!queryFeature(EVDF_SHARED_TEXTURES) || !isSharableFormat(source.Format, caller))
				return nullptr;
			if ((source.Driver != EDT_VULKAN && source.Driver != EDT_DIRECT3D11 && source.Driver != EDT_DIRECT3D12) ||
				!source.Memory || !source.Fence)
			{
				os::Printer::log(caller, "not a shared texture", ELL_ERROR);
				return nullptr;
			}
			CVulkanTexture* const texture = static_cast<CVulkanTexture*>(addRenderTargetTexture(source.Size, name, source.Format));
			if (!texture)
				return nullptr;
			if (!createSharedMemory(*texture, &source))
			{
				removeTexture(texture);
				return nullptr;
			}
			return texture;
		}

		u64 CVulkanDriver::copySharedTexture(ITexture* texture, u64 after, bool send)
		{
			const c8* const caller = send ? "CVulkanDriver::sendSharedTexture" : "CVulkanDriver::receiveSharedTexture";
			CVulkanTexture* const own = checkRegionTexture(texture, caller);
			if (!own || !own->Shared || SceneOpen)
			{
				os::Printer::log(caller, "needs a shared texture, between two scenes", ELL_ERROR);
				return 0;
			}
			CVulkanTexture::SSharedMemory& shared = *own->Shared;
			VkCommandBuffer cmd = beginUpload();
			if (cmd == VK_NULL_HANDLE)
				return 0;

			// Between two copies the image belongs to no device in particular.
			VkImageMemoryBarrier barrier = {};
			barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
			barrier.image = shared.Image;
			barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
			barrier.srcQueueFamilyIndex = send ? VK_QUEUE_FAMILY_IGNORED : VK_QUEUE_FAMILY_EXTERNAL;
			barrier.dstQueueFamilyIndex = send ? VK_QUEUE_FAMILY_IGNORED : Context.GraphicsQueueFamily;
			barrier.oldLayout = send ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
			barrier.newLayout = send ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
			barrier.dstAccessMask = send ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT;
			// The semaphore is waited for at all stages.
			vk::CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

			own->transitionTo(cmd, send ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
			VkImageCopy copy = {};
			copy.srcSubresource = copy.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			copy.extent = { own->getSize().Width, own->getSize().Height, 1 };
			vk::CmdCopyImage(cmd, send ? own->getImage() : shared.Image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
				send ? shared.Image : own->getImage(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
			own->transitionTo(cmd, LayoutAfterCopy);

			barrier.oldLayout = barrier.newLayout;
			barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
			barrier.srcQueueFamilyIndex = Context.GraphicsQueueFamily;
			barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
			barrier.srcAccessMask = barrier.dstAccessMask;
			barrier.dstAccessMask = 0;
			vk::CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

			SVulkanUpload& upload = OpenUploads.back();
			upload.Timeline = shared.Semaphore;
			upload.WaitFor = after;
			const u64 result = nextSharedTicket(shared.Last, after);
			upload.SignalAs = result;
			SVulkanTicket ticket;
			endUpload(cmd, nullptr, &ticket);
			return ticket.Upload ? result : 0;
		}
#endif

		bool CVulkanDriver::beginTextureReadback(ITexture* texture, const STextureRegion& where, u32 slot)
		{
			followScene();
			const c8* const caller = "CVulkanDriver::beginTextureReadback";
			CVulkanTexture* const source = checkRegionTexture(texture, caller);
			if (!source)
				return false;
			const STextureShape shape = source->getShape();
			STextureRegion region = where;
			if (slot >= EMCS_MAX_READBACK_SLOTS || !shape.resolve(region, caller))
				return false;

			CVulkanTexture::SReadbackSlot& readback = source->Readbacks[slot];
			readback.Started = false;
			readback.Layout = shape.getLayout(region);
			const VkDeviceSize bytes = readback.Layout.getTotalBytes();
			if (readback.Capacity < bytes)
			{
				const STextureRegionLayout layout = readback.Layout;
				source->releaseReadback(readback);
				readback.Layout = layout;
				void* mapped = nullptr;
				if (!createVulkanBuffer(Context, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
					VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, readback.Buffer, readback.Memory))
					return false;
				if (vulkanFailed(caller, vk::MapMemory(Context.Device, readback.Memory, 0, VK_WHOLE_SIZE, 0, &mapped)))
				{
					source->releaseReadback(readback);
					return false;
				}
				readback.Mapped = static_cast<const u8*>(mapped);
				readback.Capacity = bytes;
			}

			VkCommandBuffer cmd = beginOrdered();
			if (cmd == VK_NULL_HANDLE)
				return false;
			source->transitionTo(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, regionRange(region));
			const VkBufferImageCopy copy = regionBufferCopy(region, 0);
			vk::CmdCopyImageToBuffer(cmd, source->getImage(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Buffer, 1, &copy);
			source->transitionTo(cmd, LayoutAfterCopy, regionRange(region));
			bufferBarrier(cmd, readback.Buffer, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_HOST_BIT);
			endOrdered(cmd, nullptr, &readback.Ticket);
			readback.Recording = readback.Ticket.Record ? Recording : nullptr;
			readback.Started = true;
			return true;
		}

		bool CVulkanDriver::tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait)
		{
			const c8* const caller = "CVulkanDriver::tryReadTexture";
			CVulkanTexture* const source = checkRegionTexture(texture, caller);
			if (!source || slot >= EMCS_MAX_READBACK_SLOTS || !dst)
				return false;
			CVulkanTexture::SReadbackSlot& readback = source->Readbacks[slot];
			if (!readback.Started)
				return false;
			const STextureRegionLayout& layout = readback.Layout;
			if (bytes < layout.getTotalBytes())
			{
				os::Printer::log(caller, "the destination is smaller than the region", ELL_ERROR);
				return false;
			}
			if (wait)
				followScene();
			if (readback.Recording)
			{
				readback.Ticket = SVulkanTicket();
				readback.Ticket.Upload = readback.Recording->load();
				if (!readback.Ticket.Upload)
					return false; // the recording has not been executed
			}
			if (!isComplete(readback.Ticket, wait))
				return false;
			memcpy(dst, readback.Mapped, static_cast<size_t>(layout.getTotalBytes()));
			return true;
		}

		IVideoDriver* CVulkanDriver::createDeferredContext()
		{
			CVulkanDeferredContext* deferred = new CVulkanDeferredContext(this);
			// Same rule as the D3D drivers: never hand back a context whose first draw would fail.
			if (!deferred->isReady())
			{
				os::Printer::log("CVulkanDriver::createDeferredContext: the deferred context could not "
					"be built, see the messages above", ELL_ERROR);
				deferred->drop();
				return nullptr;
			}
			return deferred;
		}

		void CVulkanDriver::executeDeferredContext(IDeferredContext* context)
		{
			if (!context)
			{
				os::Printer::log("CVulkanDriver::executeDeferredContext: null context", ELL_ERROR);
				return;
			}
			context->execute(this);
		}

		IVideoDriver* createVulkanDriver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window)
		{
			CVulkanDriver* driver = new CVulkanDriver(params, io, window);
			if (!driver->initDriver(window))
			{
				driver->drop();
				driver = nullptr;
			}
			return driver;
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
