// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Native Vulkan driver, structured like CD3D12Driver: an explicit API with per-frame command
// buffers, a pipeline cache keyed on render state, and per-material descriptor set layouts.
//
// Requires VK_KHR_dynamic_rendering (core in 1.3). The alternative is explicit VkRenderPass and
// VkFramebuffer objects, which do not fit IVideoDriver::setRenderTarget()'s "bind these targets
// now" model without caching a render pass per target combination. initDriver() fails cleanly if
// the extension is missing so createDeviceEx() can fall back to another backend.
//
// Two kinds of material live in the one registry SMaterial::MaterialType indexes: the built-in
// E_MATERIAL_TYPEs, whose pre-compiled SPIR-V is embedded (CVulkanDefaultShaders.h) and served by
// CVulkanMaterialRenderer, and user shaders created through addHighLevelShaderMaterial(), which are
// CVulkanUserMaterial objects carrying their own compiled modules, reflection and descriptor set
// layouts. Compute shaders are a third kind: CVulkanComputeMaterial objects registered through
// addComputeShader(), dispatched by CVulkanCompute (see dispatchComputeShader()).

#ifndef __C_VULKAN_DRIVER_H_INCLUDED__
#define __C_VULKAN_DRIVER_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CNullDriver.h"
#include "CVulkanHelpers.h"
#include "CTextureRegionHelpers.h"
#include "CVulkanPipelineCache.h"
#include "CVulkanPipelineStore.h"
#include "CVulkanMaterialRenderer.h"
#include "CVulkanUserMaterial.h"
#include "CVulkanVertexDescriptor.h"
#include "CVulkanImmediate.h"
#include "CVulkanRenderTarget.h"
#include "CVulkanCompute.h"
#include "CVulkanOcclusionQuery.h"
#include "CVulkanGpuTimer.h"
#include "CVulkanSamplerCache.h"
#include "IDeferredContext.h"
#include "SIrrCreationParameters.h"
#include "CDisplayHDRInfo.h"
#include <atomic>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

//! Debug builds ask the loader for VK_LAYER_KHRONOS_validation and VK_EXT_debug_utils, and route
//! whatever they report through os::Printer::log. Both are looked up before use, so a machine with
//! no SDK (hence no layer) still gets a working instance -- and, since the loader itself implements
//! debug_utils, still gets loader diagnostics. Never on in release: the layer costs several times
//! the frame time. Define this by hand to test a release build against validation.
#if defined(_DEBUG) && !defined(_IRR_VULKAN_DEBUG_LAYER_)
#define _IRR_VULKAN_DEBUG_LAYER_
#endif

namespace irr
{
	namespace video
	{
		class CVulkanTexture;
		class CVulkanHardwareBuffer;
		class CVulkanAccelerationStructure;
		struct SVulkanRayMemory;
		struct SVulkanRaySizes;
		struct SVulkanRayBuild;

		//! One frame in flight: its command buffer, the fence that says the GPU is done with it,
		//! and the transient allocators reset when it comes round again. Mirrors
		//! SD3D12FrameContext -- same reason, the CPU must not touch resources the GPU still reads.
		struct SVulkanFrameContext
		{
			VkCommandPool CommandPool = VK_NULL_HANDLE;
			//! The buffer being recorded, one of CommandBuffers: a frame submitted in several slices
			//! (see submitOpenFrame()) takes a further one per slice.
			VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
			std::vector<VkCommandBuffer> CommandBuffers;
			u32 CurrentCommandBuffer = 0;
			//! Signalled when this frame's submission completes; waited on before reusing it.
			VkFence Fence = VK_NULL_HANDLE;
			//! Signalled by AcquireNextImageKHR, waited on by the submission.
			VkSemaphore ImageAvailable = VK_NULL_HANDLE;
			//! All reset together each frame; descriptor sets are allocated per draw from
			//! DescriptorPools[CurrentDescriptorPool], and a further pool is appended whenever a
			//! frame outruns the one before it. A fixed budget silently dropped every draw past it.
			std::vector<VkDescriptorPool> DescriptorPools;
			u32 CurrentDescriptorPool = 0;
			//! Host-visible ring for per-draw uniforms, the counterpart of the D3D12 constant ring.
			//! Grows on demand; see Retired below.
			VkBuffer UniformRing = VK_NULL_HANDLE;
			VkDeviceMemory UniformRingMemory = VK_NULL_HANDLE;
			u8* UniformRingMapped = nullptr;
			VkDeviceSize UniformRingCapacity = 0;
			VkDeviceSize UniformRingNext = 0;
			//! Rings this frame outgrew, plus whatever retire() was handed while it was recorded.
			//! Descriptor sets and commands already recorded still point into them, so they are only
			//! destroyed once the fence proves the GPU is done with this frame.
			std::vector<SVulkanRetired> Retired;
			//! Descriptor sets and uniforms of the dispatches recorded into this frame; null until
			//! the first one.
			CVulkanComputeArena* ComputeArena = nullptr;
			//! CVulkanDriver::RecordSerial of the last submission Fence stands for.
			u64 RecordSerial = 0;
			//! Transient vertex storage for the 2D/immediate paths, rewound when the frame comes
			//! round. Owned here; a pointer because the ring holds a context reference.
			CVulkanImmediateRing* Immediate = nullptr;
		};

		//! A one-shot command buffer and what has to outlive its execution. Recycled as a whole.
		struct SVulkanUpload
		{
			VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
			VkFence Fence = VK_NULL_HANDLE;
			CVulkanComputeArena* ComputeArena = nullptr; //!< Null until a dispatch goes in.
			u64 Serial = 0;
			VkDeviceSize StagingBytes = 0;
			u64 ComputeWait = 0; //!< The batch of the compute queue it runs behind.
			std::vector<SVulkanRetired> Retired;
			//! Timeline semaphore of a shared texture the submission waits for and signals, 0 for no wait.
			VkSemaphore Timeline = VK_NULL_HANDLE;
			u64 WaitFor = 0, SignalAs = 0;
		};

		//! One command buffer of the compute queue.
		struct SVulkanComputeBatch
		{
			VkCommandBuffer CommandBuffer = VK_NULL_HANDLE;
			CVulkanComputeArena* Arena = nullptr;
			u64 Serial = 0; //!< The value ComputeTimeline gets at its end.
		};

		class CVulkanDriver : public CNullDriver, public IVulkanUploadContext,
			public IMaterialRendererServices
		{
			//! The deferred context is a second driver on the same device (see CVulkanDeferredContext.h);
			//! it reaches the immediate driver's members the way CD3D12DeferredContext reaches its owner's.
			friend class CVulkanDeferredContext;
		public:
			CVulkanDriver(const irr::SIrrlichtCreationParameters& params, io::IFileSystem* io, HWND window);
			virtual ~CVulkanDriver();

			//! A CVulkanDeferredContext recording on this device, or 0 (logged) when it could not be
			//! built. Record into it from any thread, then executeDeferredContext() it from the thread
			//! that owns this driver; it draws into its own render target texture, as the D3D12 one does.
			virtual IVideoDriver* createDeferredContext() _IRR_OVERRIDE_;
			virtual void executeDeferredContext(IDeferredContext* context) _IRR_OVERRIDE_;

			//! Full device bring-up: loader, instance, surface, physical/logical device, swapchain,
			//! frame contexts, shader modules and built-in materials. Returns false (logged) on any
			//! failure, leaving the object safe to drop().
			bool initDriver(HWND hwnd);

			// --- IVideoDriver: scene lifecycle ---
			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0) _IRR_OVERRIDE_;
			virtual bool endScene() _IRR_OVERRIDE_;
			virtual const wchar_t* getName() const _IRR_OVERRIDE_ { return Name.c_str(); }
			virtual E_DRIVER_TYPE getDriverType() const _IRR_OVERRIDE_ { return EDT_VULKAN; }
			virtual void OnResize(const core::dimension2d<u32>& size) _IRR_OVERRIDE_;
			virtual bool queryFeature(E_VIDEO_DRIVER_FEATURE feature) const _IRR_OVERRIDE_;

			// --- IVideoDriver: state ---
			virtual void setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat) _IRR_OVERRIDE_;
			virtual const core::matrix4& getTransform(E_TRANSFORMATION_STATE state) const _IRR_OVERRIDE_
			{
				return Matrices[state];
			}
			virtual void setMaterial(const SMaterial& material) _IRR_OVERRIDE_;
			virtual void setViewPort(const core::rect<s32>& area) _IRR_OVERRIDE_;

			//! Up to 16 viewports (D3D11.x feature set, multiViewport feature); the shader picks one
			//! with SV_ViewportArrayIndex / gl_ViewportIndex.
			virtual void setViewPorts(const core::array<core::rect<s32> >& areas) _IRR_OVERRIDE_;
			virtual bool setViewPortRanges(const core::array<SViewport>& viewports) _IRR_OVERRIDE_;
			virtual bool setScissorRects(const core::array<core::rect<s32> >& rects) _IRR_OVERRIDE_;
			virtual bool queryTextureFormat(ECOLOR_FORMAT format, u32 usage = EFU_SAMPLE) const _IRR_OVERRIDE_;
			//! The area setViewPort() last accepted, not an empty rect: GUI code divides by it.
			virtual const core::rect<s32>& getViewPort() const _IRR_OVERRIDE_ { return ViewPort; }
			virtual void clearZBuffer() _IRR_OVERRIDE_;

			//! The three planes the built-in fragment shaders evaluate (ClipPlanesCB, set 4
			//! binding 2); a disabled one is uploaded as (0,0,0,1), which never clips.
			virtual bool setClipPlane(u32 index, const core::plane3df& plane, bool enable = false) _IRR_OVERRIDE_;
			virtual void enableClipPlane(u32 index, bool enable) _IRR_OVERRIDE_;

			// --- IVideoDriver: capabilities. Fixed answers, except the texture size, which the
			// physical device reports.
			virtual ECOLOR_FORMAT getColorFormat() const _IRR_OVERRIDE_ { return ECF_A8R8G8B8; }
			virtual const core::dimension2d<u32>& getScreenSize() const _IRR_OVERRIDE_ { return ScreenSize; }
			virtual const core::dimension2d<u32>& getCurrentRenderTargetSize() const _IRR_OVERRIDE_
			{
				return CurrentRenderTargetSize;
			}
			virtual core::dimension2du getMaxTextureSize() const _IRR_OVERRIDE_;
			//! 8 == MAX_LIGHTS in common.glsl; the CNullDriver default of 0 would say lighting is dead.
			virtual u32 getMaximalDynamicLightAmount() const _IRR_OVERRIDE_ { return 8; }
			virtual u32 getMaximalPrimitiveCount() const _IRR_OVERRIDE_ { return 0xFFFFFFFF; }
			virtual core::stringc getVendorInfo() _IRR_OVERRIDE_ { return VendorInfo; }
			//! Vulkan has no D3D-style quality levels: 1 when the device can rasterize that many
			//! samples into a colour+depth attachment, 0 otherwise. Not an IVideoDriver method.
			virtual u32 queryMultisampleLevels(ECOLOR_FORMAT format, u32 numSamples) const;

			// --- IVideoDriver: drawing ---
			virtual void drawMeshBuffer(const scene::IMeshBuffer* mb) _IRR_OVERRIDE_;
			//! Debug aid: one line per vertex along its normal. EVT_STANDARD only, as on D3D12.
			virtual void drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length = 10.f,
				SColor color = 0xffffffff) _IRR_OVERRIDE_;

			// The 3D immediate primitives. All three draw with the CURRENT material and transforms,
			// the contract IVideoDriver.h documents -- no 2D projection is substituted.
			virtual void draw3DLine(const core::vector3df& start, const core::vector3df& end,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void draw3DTriangle(const core::triangle3df& triangle,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void draw3DBox(const core::aabbox3d<f32>& box,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			//! Scaled blit with per-corner tint. CNullDriver's fallback drops `destRect`'s size, so
			//! this override is what makes a stretched image actually stretch.
			virtual void draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				const video::SColor* const colors = 0, bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			//! Both batches are loops over the single-image path -- one draw per image, like the
			//! D3D12 backend; batching them into one vertex buffer is a later optimisation.
			virtual void draw2DImageBatch(const video::ITexture* texture, const core::position2d<s32>& pos,
				const core::array<core::rect<s32> >& sourceRects, const core::array<s32>& indices,
				s32 kerningWidth = 0, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::array<core::position2d<s32> >& positions,
				const core::array<core::rect<s32> >& sourceRects, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;

			virtual void draw2DRectangle(SColor color, const core::rect<s32>& pos,
				const core::rect<s32>* clip = 0) _IRR_OVERRIDE_;
			virtual void draw2DRectangle(const core::rect<s32>& pos, SColor colorLeftUp, SColor colorRightUp,
				SColor colorLeftDown, SColor colorRightDown, const core::rect<s32>* clip = 0) _IRR_OVERRIDE_;
			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				const irr::core::array<SColor>& color,
				const irr::core::array<core::rect<s32>>* clip = 0) _IRR_OVERRIDE_;
			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				irr::core::array<SColor>& colorLeftUp, irr::core::array<SColor>& colorRightUp,
				irr::core::array<SColor>& colorLeftDown, irr::core::array<SColor>& colorRightDown,
				const irr::core::array<core::rect<s32>>* clip = 0) _IRR_OVERRIDE_;
			virtual void draw2DRectangleOutline(const core::recti& pos,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			virtual void draw2DLine(const core::position2d<s32>& start, const core::position2d<s32>& end,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void drawPixel(u32 x, u32 y, const SColor& color) _IRR_OVERRIDE_;
			virtual void draw2DPolygon(core::position2d<s32> center, f32 radius,
				video::SColor color = SColor(100, 255, 255, 255), s32 vertexCount = 10) _IRR_OVERRIDE_;
			//! EVT_STANDARD only; an index list is flattened on the CPU, so the ring holds a plain
			//! non-indexed stream. Same restriction as the D3D12 backend.
			virtual void draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
				const void* indexList, u32 primitiveCount, E_VERTEX_TYPE vType = EVT_STANDARD,
				scene::E_PRIMITIVE_TYPE pType = scene::EPT_TRIANGLES,
				E_INDEX_TYPE iType = EIT_16BIT) _IRR_OVERRIDE_;

			// --- IVideoDriver: render targets ---
			//! `texture` == 0 goes back to the swapchain image. `depthStencil` is honoured when it
			//! carries a depth format; otherwise a depth image is borrowed from DepthPool.
			virtual bool setRenderTarget(video::ITexture* texture, bool clearBackBuffer = true,
				bool clearZBuffer = true, SColor color = video::SColor(0, 0, 0, 0),
				video::ITexture* depthStencil = 0) _IRR_OVERRIDE_;
			//! MRT, each target cleared or loaded as its own clearBackBuffer entry says.
			virtual bool setRenderTarget(const core::array<video::IRenderTarget>& targets,
				const core::array<bool>& clearBackBuffer, bool clearZBuffer, SColor color,
				video::ITexture* depthStencil) _IRR_OVERRIDE_;

			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name = "rt", const ECOLOR_FORMAT format = ECF_UNKNOWN) _IRR_OVERRIDE_;

			//! Multisample/array form. `arraySlices` > 1 gives an ETT_2D_ARRAY target whose slices are
			//! bound one at a time through setRenderTargetSlice(), ETT_CUBE and ETT_CUBE_ARRAY ones whose
			//! slices are the faces. A `sampleCount` the device lacks, or on an array, falls back to 1.
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices,
				E_TEXTURE_TYPE type = ETT_2D) _IRR_OVERRIDE_;
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices,
				E_TEXTURE_TYPE type, u32 mipLevels) _IRR_OVERRIDE_;

			//! Binds one slice of a render-target array as the current colour target.
			virtual bool setRenderPass(const SRenderPassDesc& desc) _IRR_OVERRIDE_;
			virtual ITexture* createTextureView(ITexture* texture, const STextureViewDesc& desc) _IRR_OVERRIDE_;
			virtual bool addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
				STransientMemory* memory = 0) _IRR_OVERRIDE_;
			virtual bool startTransientTarget(ITexture* target) _IRR_OVERRIDE_;
			virtual u32 getBindlessIndex(ITexture* texture) _IRR_OVERRIDE_;
			virtual u32 getBindlessIndex(scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;

			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap = false) _IRR_OVERRIDE_;

			virtual bool setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
				bool clearTarget = true, SColor color = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;

			//! ERT_FRAME_BUFFER goes back to the swapchain; the other E_RENDER_TARGET values have no
			//! Vulkan equivalent and are refused.
			virtual bool setRenderTarget(E_RENDER_TARGET target, bool clearTarget = true,
				bool clearZBuffer = true, SColor color = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;

			//! vkCmdCopyImage between two textures of one size and format, depth included. Recorded
			//! on the frame's command buffer when a scene is open (the rendering instance is
			//! suspended around it), on a one-shot upload buffer otherwise.
			virtual bool copyTexture(ITexture* dest, ITexture* source, u32 destSlice = 0) _IRR_OVERRIDE_;

			//! A texture with STORAGE usage, the target of dispatchComputeShaderToTexture().
			virtual ITexture* addUAVTexture(const core::dimension2d<u32>& size,
				const io::path& name = "uav", const ECOLOR_FORMAT format = ECF_A32B32G32R32F) _IRR_OVERRIDE_;
			virtual ITexture* addUAVTexture3D(const core::vector3d<u32>& size,
				const io::path& name = "uav3d", const ECOLOR_FORMAT format = ECF_A8R8G8B8,
				u32 mipLevels = 1) _IRR_OVERRIDE_;

			// --- IVideoDriver: tiled resources ---
			// Sparse images over blocks of device memory. A change of mapping waits for the GPU, inside a
			// scene as well: group the regions of a frame into one call. Where the slices of an array
			// share one mip tail, it is mapped through slice 0.
			virtual ITilePool* createTilePool(u32 tileCount) _IRR_OVERRIDE_;
			virtual ITexture* addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels = 0, u32 arraySlices = 1, bool isRenderTarget = false) _IRR_OVERRIDE_;
			virtual bool getTileShape(const ITexture* texture, STileShape& out) const _IRR_OVERRIDE_;
			virtual bool updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
				ITilePool* pool, const u32* poolTileIndices) _IRR_OVERRIDE_;
			virtual bool updateTiles(ITexture* texture, const STileRegion& region, const void* data) _IRR_OVERRIDE_;

			// Regions of textures
			virtual bool updateTextureRegion(ITexture* texture, const STextureRegion& region, const void* data,
				u32 rowPitch = 0, u32 slicePitch = 0) _IRR_OVERRIDE_;
			virtual bool copyTextureRegion(ITexture* dst, const STextureRegion& dstRegion,
				ITexture* src, const STextureRegion& srcRegion) _IRR_OVERRIDE_;
			virtual bool beginTextureReadback(ITexture* texture, const STextureRegion& region, u32 slot) _IRR_OVERRIDE_;
			virtual bool tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait = false) _IRR_OVERRIDE_;

			//! Cube maps, 2D arrays and volumes: every slice is copied on the GPU into one layer of a new
			//! image, so the slices only have to be Vulkan textures of one size and format.
			virtual ITexture* createDeviceDependentTexture(const core::array<ITexture*>& surfaces,
				const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData = 0) _IRR_OVERRIDE_;

			// --- IVideoDriver: stencil shadows. The swapchain depth buffer carries a stencil aspect
			// when SIrrlichtCreationParameters::Stencilbuffer asked for one; without it both calls
			// are no-ops, as on the other backends.
			virtual void drawStencilShadowVolume(const core::array<core::vector3df>& triangles,
				bool zfail = true, u32 debugDataVisible = 0) _IRR_OVERRIDE_;
			virtual void drawStencilShadow(bool clearStencilBuffer = false,
				video::SColor leftUpEdge = video::SColor(0, 0, 0, 0),
				video::SColor rightUpEdge = video::SColor(0, 0, 0, 0),
				video::SColor leftDownEdge = video::SColor(0, 0, 0, 0),
				video::SColor rightDownEdge = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;

			// --- IVideoDriver: occlusion queries, one VK_QUERY_TYPE_OCCLUSION slot per node (see
			// CVulkanOcclusionQuery). runOcclusionQuery() records the query on the frame's command
			// buffer; the result is read back by updateOcclusionQuery() once that frame completed.
			virtual void addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node,
				const scene::IMesh* mesh = 0) _IRR_OVERRIDE_;
			virtual void removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node) _IRR_OVERRIDE_;
			virtual void removeAllOcclusionQueries() _IRR_OVERRIDE_;
			virtual void runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible = false) _IRR_OVERRIDE_;
			virtual void runAllOcclusionQueries(bool visible = false) _IRR_OVERRIDE_;
			virtual void updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block = true) _IRR_OVERRIDE_;
			virtual void updateAllOcclusionQueries(bool block = true) _IRR_OVERRIDE_;
			virtual u32 getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const _IRR_OVERRIDE_;

			// --- IVideoDriver: GPU timers, one VK_QUERY_TYPE_TIMESTAMP pool shared by every named
			// timer (see CVulkanGpuTimer). GPU_TIMER_WHOLE_FRAME is stamped by beginScene()/endScene()
			// like the D3D11 driver's own whole-frame timer.
			virtual void addGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void removeGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void removeAllGpuTimers() _IRR_OVERRIDE_;
			virtual void beginGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void endGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void updateGpuTimer(const core::stringc& name, bool block = true) _IRR_OVERRIDE_;
			virtual void updateAllGpuTimers(bool block = true) _IRR_OVERRIDE_;
			virtual f32 getGpuTimerResult(const core::stringc& name) const _IRR_OVERRIDE_;

			//! VK_EXT_debug_utils labels. Those still open when the recording ends are closed with it.
			virtual void beginDebugEvent(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void endDebugEvent() _IRR_OVERRIDE_;
			virtual bool areDebugEventsActive() const _IRR_OVERRIDE_;

			// --- IVideoDriver: timers by id, per-frame pipeline statistics and predication
			// (VK_EXT_conditional_rendering over the node's occlusion result).
			virtual void beginTimer(u32 id) _IRR_OVERRIDE_;
			virtual void endTimer(u32 id) _IRR_OVERRIDE_;
			virtual bool getTimerResult(u32 id, u64& nanoseconds) const _IRR_OVERRIDE_;
			virtual bool getPipelineStatistics(SPipelineStatistics& out) const _IRR_OVERRIDE_;
			virtual void beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node) _IRR_OVERRIDE_;
			virtual void endPredicatedDraws() _IRR_OVERRIDE_;

			// --- IVideoDriver: unordered access in the graphics stages. Slot s is register u<s> of
			// a user material. A storage buffer in the t# range reads the compute buffer bound to
			// that slot by bindComputeBuffer(slot, buffer, EHBT_SHADER_RESOURCE).
			virtual bool bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual bool bindPixelShaderTexture(u32 slot, ITexture* texture) _IRR_OVERRIDE_;
			virtual void unbindPixelShaderResources() _IRR_OVERRIDE_;

			// --- IVideoDriver: compute. A dispatch is recorded in call order, into the open frame or,
			// outside beginScene()/endScene(), on its own command buffer (beginOrdered()). Nothing
			// waits for it but a CPU read of the result.
			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IComputeBuffer* computeBuffer) _IRR_OVERRIDE_;
			virtual void dispatchComputeShader(const core::vector3d<u32>& groupCount,
				scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst) _IRR_OVERRIDE_;
			virtual void dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount,
				scene::IComputeBuffer* Src, ITexture* Dst) _IRR_OVERRIDE_;

			//! The multi-slot compute path CD3D11Driver offers: buffers and textures are bound to
			//! numbered slots, then dispatched against whatever the active compute material declares
			//! at those slots (see CVulkanComputeMaterial's reflected binding table).
			virtual void bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer,
				E_HARDWARE_BUFFER_TYPE binding) _IRR_OVERRIDE_;
			virtual void bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice = 0) _IRR_OVERRIDE_;
			virtual void dispatchComputeShaderBound(const core::vector3d<u32>& groupCount) _IRR_OVERRIDE_;
			virtual void unbindComputeResources() _IRR_OVERRIDE_;
			virtual void computeBarrier(scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual void computeBarrierAll() _IRR_OVERRIDE_;
			virtual void dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset) _IRR_OVERRIDE_;
			//! The hidden append/consume counter is emulated: DXC compiles an HLSL
			//! AppendStructuredBuffer to a data buffer plus a one-uint counter buffer, which the
			//! dispatch binds from CVulkanHardwareBuffer::getCounterBuffer(). copyStructureCount() is
			//! then a 4-byte copy and resetStructureCount() a host write (applied at once, every
			//! dispatch having been waited on).
			virtual void copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset,
				scene::IComputeBuffer* appendBuffer) _IRR_OVERRIDE_;
			virtual void resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value = 0) _IRR_OVERRIDE_;
			virtual bool beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot) _IRR_OVERRIDE_;
			virtual bool tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst,
				u32 bytes, bool wait) _IRR_OVERRIDE_;
			virtual bool drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range) _IRR_OVERRIDE_;
			virtual bool drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw) _IRR_OVERRIDE_;
			virtual s32 addMeshShaderMaterial(const SMeshShaderDesc& desc) _IRR_OVERRIDE_;
			virtual s32 addRayTracingMaterial(const SRayTracingDesc& desc) _IRR_OVERRIDE_;
			virtual bool dispatchMesh(const core::vector3d<u32>& groupCount) _IRR_OVERRIDE_;
			virtual bool dispatchMeshIndirect(const SIndirectDraw& draw) _IRR_OVERRIDE_;

			// --- IVideoDriver: acceleration structures, in CVulkanAccelerationStructure.cpp ---
			virtual IAccelerationStructure* createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate = false) _IRR_OVERRIDE_;
			virtual IAccelerationStructure* createSceneAccelerationStructure(u32 maxInstances) _IRR_OVERRIDE_;
			virtual bool updateAccelerationStructure(IAccelerationStructure* mesh, bool rebuild = false) _IRR_OVERRIDE_;
			virtual bool dispatchRays(const core::vector3d<u32>& size) _IRR_OVERRIDE_;
			virtual bool buildSceneAccelerationStructure(IAccelerationStructure* scene, const SRayInstance* instances, u32 count) _IRR_OVERRIDE_;
			virtual bool beginQueue(E_GPU_QUEUE queue) _IRR_OVERRIDE_;
			virtual u64 endQueue() _IRR_OVERRIDE_;
			virtual u64 insertFence() _IRR_OVERRIDE_;
			virtual bool isTicketDone(u64 ticket) _IRR_OVERRIDE_ { return reachTicket(ticket, false); }
			virtual bool waitForTicket(u64 ticket) _IRR_OVERRIDE_ { return reachTicket(ticket, true); }
			virtual void drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
				scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
				scene::IComputeBuffer* argBuffer, u32 byteOffset) _IRR_OVERRIDE_;

			//! Stream output through VK_EXT_transform_feedback. `buffer` must have been declared with
			//! setBufferType(scene::EBT_STREAM); every draw until the next call (0 unbinds) appends the
			//! primitives of its geometry stage into it, and the byte count lands in the buffer's
			//! counter so a later drawMeshBuffer() of that buffer draws exactly what was captured
			//! (the D3D11 DrawAuto). False (logged once) when the device lacks the extension.
			virtual bool setStreamOutputBuffer(scene::IVertexBuffer* buffer) _IRR_OVERRIDE_;
			virtual bool setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers) _IRR_OVERRIDE_;
			virtual bool getStreamOutputResult(SStreamOutputResult& out, u32 stream = 0, bool wait = false) _IRR_OVERRIDE_;

			// --- IGPUProgrammingServices: compute shaders. The source language is the build's
			// default (see CVulkanShaderCompiler.h); a file whose first word is the SPIR-V magic is
			// taken as a pre-compiled module.
			virtual s32 addComputeShader(const c8* computeShaderProgram,
				const c8* computeShaderEntryPointName = "main",
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
				IShaderConstantSetCallBack* callback = 0, s32 userData = 0) _IRR_OVERRIDE_;
			virtual s32 addComputeShaderFromFile(const io::path& computeShaderProgramFileName,
				const c8* computeShaderEntryPointName = "main",
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_5_0,
				IShaderConstantSetCallBack* callback = 0, s32 userData = 0) _IRR_OVERRIDE_;

			virtual bool setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space) _IRR_OVERRIDE_;
			virtual E_SWAPCHAIN_COLOR_SPACE getSwapchainColorSpace() const _IRR_OVERRIDE_ { return SwapchainColorSpace; }
			virtual bool getDisplayColorInfo(SDisplayColorInfo& out) const _IRR_OVERRIDE_;
			virtual bool setVsync(bool enabled) _IRR_OVERRIDE_;
			virtual bool getVsync() const _IRR_OVERRIDE_ { return Params.Vsync; }
			virtual bool setMaxFrameLatency(u32 frames) _IRR_OVERRIDE_;
			virtual void waitForNextFrame() _IRR_OVERRIDE_;
			virtual bool setHDRMetadata(const SHDRMetadata& metadata) _IRR_OVERRIDE_;
			virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const _IRR_OVERRIDE_;
			virtual SPipelineCacheStatistics getPipelineCacheStatistics() const _IRR_OVERRIDE_ { return ResourceOwner->PipelineStore.getStatistics(); }
			virtual void savePipelineCache() _IRR_OVERRIDE_ { ResourceOwner->PipelineStore.save(); }
#ifdef VK_USE_PLATFORM_WIN32_KHR
			virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, SSharedTexture& out) _IRR_OVERRIDE_;
			virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) _IRR_OVERRIDE_;
			virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) _IRR_OVERRIDE_ { return copySharedTexture(texture, after, true); }
			virtual u64 receiveSharedTexture(ITexture* texture, u64 after) _IRR_OVERRIDE_ { return copySharedTexture(texture, after, false); }
			//! Between the texture and the memory other devices see; the ticket, 0 on failure.
			u64 copySharedTexture(ITexture* texture, u64 after, bool send);
			//! The image other devices see and the semaphore of its tickets: made here, or opened from `source`.
			bool createSharedMemory(CVulkanTexture& texture, const SSharedTexture* source);
#endif

			//! The last finished frame, also while the next scene is already open. An HDR one is converted
			//! to SDR, except scRGB asked for as ECF_A16B16G16R16F.
			virtual IImage* createScreenShot(video::ECOLOR_FORMAT format = video::ECF_UNKNOWN,
				video::E_RENDER_TARGET target = video::ERT_FRAME_BUFFER) _IRR_OVERRIDE_;

			// --- IVideoDriver: resources ---
			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IIndexBuffer* indexBuffer) _IRR_OVERRIDE_;
			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IVertexBuffer* vertexBuffer) _IRR_OVERRIDE_;

			//! Keeps NativeRenderers/UserRenderers in step with MaterialRenderers, so
			//! material.MaterialType can be resolved back to the SPIR-V modules, layouts and blend
			//! state a pipeline key needs.
			virtual s32 addMaterialRenderer(IMaterialRenderer* renderer, const c8* name = 0) _IRR_OVERRIDE_;

			// --- IGPUProgrammingServices: user shader materials ---
			// Each one is a CVulkanUserMaterial (its own compiler front end and SPIR-V reflection),
			// registered in the SAME registry as the built-ins, so SMaterial::MaterialType selects it
			// like any other type. `shadingLang` reaches CVulkanShaderCompiler untouched -- GLSL, HLSL
			// or a pre-compiled SPIR-V blob, whichever this build carries. A stage that fails to
			// compile logs its front end's diagnostics and the call returns -1, nothing registered.
			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget, const c8* pixelShaderProgram,
				const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName = 0,
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1, const c8* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = 0, E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const c8* geometryShaderProgram = 0, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				const c8* hullShaderProgram = 0, const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,
				const c8* domainShaderProgram = 0, const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFileName, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget, const io::path& pixelShaderProgramFileName,
				const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const io::path& geometryShaderProgramFileName, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFile, const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1, const io::path& pixelShaderProgramFile = "",
				const c8* pixelShaderEntryPointName = "main", E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				const io::path& geometryShaderProgramFileName = "", const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				const io::path& hullShaderProgram = "", const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,
				const io::path& domainShaderProgram = "", const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget, io::IReadFile* pixelShaderProgram,
				const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				io::IReadFile* geometryShaderProgram, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram, const c8* vertexShaderEntryPointName = "main",
				E_VERTEX_SHADER_TYPE vsCompileTarget = EVST_VS_1_1, io::IReadFile* pixelShaderProgram = 0,
				const c8* pixelShaderEntryPointName = "main", E_PIXEL_SHADER_TYPE psCompileTarget = EPST_PS_1_1,
				io::IReadFile* geometryShaderProgram = 0, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				io::IReadFile* hullShaderProgram = 0, const c8* hullShaderEntryPointName = "main",
				E_HULL_SHADER_TYPE hsCompileTarget = EHST_HS_5_0,
				io::IReadFile* domainShaderProgram = 0, const c8* domainShaderEntryPointName = "main",
				E_DOMAIN_SHADER_TYPE dsCompileTarget = EDST_DS_5_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES,
				scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;

			//! The legacy assembly-shader entry points. Vulkan consumes SPIR-V only, so there is no
			//! assembler to run: the sources are handed to the high-level path in the default
			//! language instead, which is right for a GLSL/HLSL pair and fails with the front end's
			//! own diagnostics for anything else.
			virtual s32 addShaderMaterial(const c8* vertexShaderProgram = 0, const c8* pixelShaderProgram = 0,
				IShaderConstantSetCallBack* callback = 0, E_MATERIAL_TYPE baseMaterial = EMT_SOLID,
				s32 userData = 0) _IRR_OVERRIDE_;
			virtual s32 addShaderMaterialFromFiles(const io::path& vertexShaderProgramFileName,
				const io::path& pixelShaderProgramFileName, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = EMT_SOLID, s32 userData = 0) _IRR_OVERRIDE_;
			virtual s32 addShaderMaterialFromFiles(io::IReadFile* vertexShaderProgram,
				io::IReadFile* pixelShaderProgram, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = EMT_SOLID, s32 userData = 0) _IRR_OVERRIDE_;

			// --- IMaterialRendererServices, the IShaderConstantSetCallBack side of the API. Every
			// method below only means anything during the CallBack->OnSetConstants() bindDrawState()
			// issues: ActiveMaterialRendererIndex names the user material being drawn there, and is
			// -1 the rest of the time, so a stray call fails cleanly with -1/false.

			//! Nothing to do: Vulkan wants every render state at pipeline-creation time, so the
			//! material is already baked into the SVulkanPipelineKey by the time a renderer could
			//! ask for it -- the same empty body the D3D12 backend keeps, for the same reason.
			virtual void setBasicRenderStates(const SMaterial& material, const SMaterial& lastMaterial,
				bool resetAllRenderstates) _IRR_OVERRIDE_ {}

			virtual s32 getVertexShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual s32 getPixelShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual s32 getGeometryShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual s32 getHullShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual s32 getDomainShaderConstantID(const c8* name) _IRR_OVERRIDE_;

			virtual bool setVertexShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Wider scalar types, every stage. These never transpose: only the f32 path can be
			//! looking at a 4x4 matrix. What the shader may actually declare is a shader-model
			//! question, not an API one.
			virtual bool setVertexShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;

			//! Compute stage: meaningful only during a compute material's OnSetConstants(), which
			//! dispatchComputeShader() issues with ActiveMaterialRendererIndex naming that material.
			virtual s32 getComputeShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;

			//! Register-based path: assembly shaders have no Vulkan equivalent, see addShaderMaterial().
			virtual void setVertexShaderConstant(const f32* data, s32 startRegister,
				s32 constantAmount = 1) _IRR_OVERRIDE_;
			virtual void setPixelShaderConstant(const f32* data, s32 startRegister,
				s32 constantAmount = 1) _IRR_OVERRIDE_;

			virtual IVideoDriver* getVideoDriver() _IRR_OVERRIDE_ { return this; }

			//! Whole-block access next to the per-variable setters above, for a caller that would
			//! rather hand over its own struct than name every field. Not part of
			//! IMaterialRendererServices; same -1/false-outside-OnSetConstants() rule as the rest.
			s32 getShaderConstantBufferID(const c8* name, E_SHADER_TYPE stage);
			bool setShaderConstantBuffer(s32 id, const void* data, size_t dataSizeBytes, E_SHADER_TYPE stage);

			// --- IVulkanUploadContext: command recording for textures and buffers ---
			virtual VkCommandBuffer beginUpload() _IRR_OVERRIDE_;
			virtual void endUpload(VkCommandBuffer commandBuffer, const SVulkanStaging* staging = nullptr,
				SVulkanTicket* ticket = nullptr) _IRR_OVERRIDE_;
			virtual void endUploadAndWait(VkCommandBuffer commandBuffer) _IRR_OVERRIDE_;
			virtual VkCommandBuffer beginCopy(VkDeviceSize bytes) _IRR_OVERRIDE_;
			virtual bool endCopyAndWait(VkCommandBuffer commandBuffer) _IRR_OVERRIDE_;
			virtual void followScene() _IRR_OVERRIDE_
			{
				if (OwnsDevice && SceneOpen && RecordThread.load() != std::this_thread::get_id())
					RecordThread = std::this_thread::get_id();
			}
			virtual VkCommandBuffer beginOrdered(const SVulkanComputeUse* filled = nullptr) _IRR_OVERRIDE_;
			virtual void endOrdered(VkCommandBuffer commandBuffer, const SVulkanStaging* staging = nullptr,
				SVulkanTicket* ticket = nullptr) _IRR_OVERRIDE_;
			virtual void endOrderedAndWait(VkCommandBuffer commandBuffer) _IRR_OVERRIDE_;
			virtual VkCommandBuffer beginCompute(const SVulkanComputeUse* filled = nullptr) _IRR_OVERRIDE_;
			virtual void noteUse(VkCommandBuffer commandBuffer, SVulkanComputeUse& use, bool writes) _IRR_OVERRIDE_;
			virtual bool isComplete(const SVulkanTicket& ticket, bool wait) _IRR_OVERRIDE_;
			virtual void retire(const SVulkanRetired& retired) _IRR_OVERRIDE_;
			virtual bool bindSparse(const VkBindSparseInfo& bindInfo) _IRR_OVERRIDE_;
			virtual void noteBindlessLayout(VkCommandBuffer commandBuffer, CVulkanTexture* texture, bool ready) _IRR_OVERRIDE_;
			virtual void replaceBindless() _IRR_OVERRIDE_;
			virtual void forgetBindless(CVulkanTexture* texture, CVulkanHardwareBuffer* buffer, u32& index) _IRR_OVERRIDE_;

			//! Shared device state handed to textures, buffers and the pipeline cache instead of a
			//! back-pointer to this class.
			const SVulkanContext& getContext() const { return Context; }

		protected:
			virtual ITexture* createDeviceDependentTexture(IImage* surface, const io::path& name,
				void* mipmapData = 0) _IRR_OVERRIDE_;

			//! False on a deferred context: the device, the loader and the process-wide shader
			//! compiler state belong to the immediate driver and are left alone by the destructor.
			bool OwnsDevice = true;
			//! The driver whose caches own every texture, buffer and material this one draws with:
			//! `this` on the immediate driver, the immediate driver on a deferred context. Resources
			//! are created against its Context and upload context so they outlive a deferred context,
			//! and the material registry is always read through it.
			CVulkanDriver* ResourceOwner = nullptr;
			//! Serialize the shared graphics queue (submit, present, upload) and the one-shot upload
			//! scope between the immediate driver and deferred contexts recording on other threads.
			//! Only the ResourceOwner's instances are ever locked.
			std::mutex QueueMutex;
			std::recursive_mutex UploadMutex;

			// --- one-shot submissions, the ResourceOwner's only, guarded by its UploadMutex ---
			std::vector<SVulkanUpload> OpenUploads;		//!< Being recorded; nested scopes stack.
			std::deque<SVulkanUpload> PendingUploads;	//!< Submitted, oldest first.
			std::vector<SVulkanUpload> FreeUploads;
			VkDeviceSize PendingStagingBytes = 0;
			u64 UploadSerial = 0;
			u64 CompletedUploadSerial = 0;
			//! Recycles every finished submission, waiting for those up to `waitSerial`. Takes the lock.
			void reclaimUploads(u64 waitSerial);
			//! Frees everything the one-shot submissions and retire() still hold; the device is idle.
			void destroyUploads();

			// --- the copy queue, the ResourceOwner's only, guarded by its CopyMutex; null without one ---
			std::mutex CopyMutex;
			VkQueue CopyQueue = VK_NULL_HANDLE;
			VkCommandPool CopyPool = VK_NULL_HANDLE;
			VkCommandBuffer CopyCommands = VK_NULL_HANDLE;	//!< One at a time, its thread waits for it.
			VkFence CopyFence = VK_NULL_HANDLE;
			void createCopyQueue();
			void destroyCopyQueue();

			// --- deferred destruction, the ResourceOwner's only, guarded by its RetireMutex ---
			//! A retired handle may be used by any recording that was open when it was retired. It
			//! moves to a submission's list once all of those have been submitted.
			std::mutex RetireMutex;
			struct SVulkanRetiredEntry
			{
				SVulkanRetired Handles;
				u64 Stamp;
			};
			struct SVulkanOpenRecording
			{
				const void* Key;
				u64 Stamp;
			};
			std::deque<SVulkanRetiredEntry> RetiredLoose;	//!< Ascending stamps.
			std::vector<SVulkanOpenRecording> OpenRecordings;
			u64 RetireClock = 0;
			//! Announces a recording that may reference resources; idempotent per key.
			void openRecording(const void* key);
			void closeRecording(const void* key);
			//! Moves out what the submission about to be made by `key` is the last possible user of.
			void drainRetired(const void* key, std::vector<SVulkanRetired>& out);

			//! destroyVulkanRetired(), and the bindless index may be given to another resource.
			void destroyRetired(const SVulkanRetired& retired);

			// --- bindless, see CVulkanBindless.cpp; the ResourceOwner's only, guarded by its BindlessMutex ---
			//! Textures and buffers: each has indices and a descriptor set of its own.
			static const u32 BindlessKinds = 2;
			static const u32 MaxBindlessIndices = 16384;
			struct SVulkanBindlessEntry
			{
				CVulkanTexture* Texture = nullptr;
				CVulkanHardwareBuffer* Buffer = nullptr;
			};
			std::mutex BindlessMutex;	//!< No other lock is taken while it is held.
			std::vector<SVulkanBindlessEntry> BindlessEntries[BindlessKinds];
			std::vector<u32> BindlessFree[BindlessKinds];
			VkDescriptorPool BindlessPools[BindlessKinds] = {};
			VkDescriptorSet BindlessSets[BindlessKinds] = {};
			std::atomic<bool> BindlessBuffersMoved{ false };	//!< Some of BindlessSets[1] is out of date.
			std::atomic<u32> BindlessOutputs{ 0 };	//!< Indexed textures that belong to the graphics queue.
			//! Indexed textures that are not in the sampled layout, and the deferred context, by its command
			//! buffer, that left them so. Null for the driver itself.
			std::map<CVulkanTexture*, VkCommandBuffer> BindlessUnready;
			std::set<VkCommandBuffer> BindlessRecorders;	//!< Those of the deferred contexts.
			//! What a bindless draw or dispatch may have read, and writes to anything indexed.
			SVulkanComputeUse BindlessUse;
			static bool hasBindlessLimits(const VkPhysicalDeviceDescriptorIndexingFeatures& features,
				const VkPhysicalDeviceDescriptorIndexingProperties& limits, u32 boundSets);
			bool createBindlessLayouts();
			bool createBindlessSet(u32 kind);
			void destroyBindless();
			void describeBindless(u32 kind, u32 index);
			u32 addBindless(CVulkanTexture* texture, CVulkanHardwareBuffer* buffer, SVulkanComputeUse& use,
				u32& index, VkCommandBuffer recorder);

			// Of each driver object.
			bool BindlessRead = false;	//!< The open recording has a draw or dispatch that reads by index.
			VkDescriptorSet CurrentBindlessSets[BindlessKinds] = {};
			//! For BindlessUnready.
			VkCommandBuffer getBindlessRecorder() const;
			//! Brings what this recorder left in other layouts back to the sampled one, except the bound
			//! outputs with `skipOutputs`. Outside of a rendering instance, or the pass is suspended.
			void readyBindless(VkCommandBuffer commandBuffer, bool skipOutputs);
			//! For a draw or dispatch that reads by index: layouts, order with the compute queue, and the sets to
			//! bind; null when they can not be made.
			const VkDescriptorSet* prepareBindless(VkCommandBuffer commandBuffer);
			//! Whether a bindless dispatch may run on the compute queue.
			bool isBindlessForComputeQueue();

			//! A texture of this driver, or null (logged).
			static CVulkanTexture* checkRegionTexture(ITexture* texture, const c8* caller);
			//! Set in a deferred context, to be filled with an upload serial once the recording is submitted.
			SRecordingToken Recording;

			// --- the frame's position on the GPU timeline, per driver object ---
			// --- the compute queue, the ResourceOwner's only; null without EVDF_ASYNC_COMPUTE ---
			//! Work between beginQueue() and endQueue() is recorded into a batch. A batch runs behind all the
			//! graphics work submitted before it; graphics work waits for a batch only if noteUse() finds a
			//! resource both use. Batches are recorded and submitted by the thread that opened the queue.
			VkQueue ComputeQueue = VK_NULL_HANDLE;
			VkCommandPool ComputePool = VK_NULL_HANDLE;
			VkSemaphore ComputeTimeline = VK_NULL_HANDLE;	//!< Signalled by each batch with its serial.
			VkSemaphore OrderTimeline = VK_NULL_HANDLE;		//!< Signalled by the graphics queue for a batch to wait on.
			u64 OrderSerial = 0;
			std::atomic<u64> ComputeSerial{ 0 };			//!< Last batch submitted.
			std::atomic<u64> CompletedCompute{ 0 };
			std::atomic<std::thread::id> ComputeThread;		//!< The thread whose work goes to the queue now.
			SVulkanComputeBatch OpenBatch;
			std::deque<SVulkanComputeBatch> PendingBatches;	//!< Submitted, oldest first.
			std::vector<SVulkanComputeBatch> FreeBatches;
			bool FrameTouched = false;	//!< The open frame has commands that a new batch has to follow.
			u64 FrameComputeWait = 0;	//!< The batch those commands have to follow.
			void createComputeQueue();
			void destroyComputeQueue();
			bool onComputeQueue() const { return ComputeQueue && ComputeThread.load() == std::this_thread::get_id(); }
			//! Makes OpenBatch one that runs behind everything issued so far.
			bool openBatch();
			//! Submits OpenBatch if there is one. The open frame is left alone.
			bool submitCompute();
			//! Whether the compute queue is past a batch.
			bool reachCompute(u64 serial, bool wait);
			void reclaimCompute();
			//! vkQueueSubmit() on the graphics queue behind a batch, 0 for none. Under the QueueMutex;
			//! `submit` waits for one more semaphore at most; its pNext can only be the values of a timeline.
			VkResult submitGraphics(VkSubmitInfo submit, u64 computeWait, VkFence fence);

			u64 RecordSerial = 1;			//!< Of the commands being recorded now.
			u64 CompletedRecordSerial = 0;
			//! The only thread allowed to touch the open frame: the one that called beginScene(), then the
			//! last one that recorded something, see followScene().
			std::atomic<std::thread::id> RecordThread;
			std::atomic<std::thread::id> SceneThread; //!< The one that called beginScene().
			VkFence FlushFence = VK_NULL_HANDLE;
			//! insertFence(): where each ticket the GPU has not been seen to reach yet stands, oldest first.
			std::deque<SVulkanTicket> Tickets;
			u64 LastTicket = 0;
			bool reachTicket(u64 ticket, bool wait);
			//! A one-shot submission behind everything submitted so far, 0 on failure.
			u64 markSubmitted();
			//! The slices of a frame below `Slice` are done with `Upload`, ahead of the frame's own fence.
			SVulkanTicket SliceMark;
			//! Whether the calling thread may record into the open frame.
			bool canRecordIntoFrame() const
			{
				return (!OwnsDevice || RecordThread.load() == std::this_thread::get_id()) && SceneOpen;
			}
			//! followScene() for a copy, unless both ends are textures that are only loaded.
			void followCopy(const ITexture* to, const ITexture* from)
			{
				if (to->isRenderTarget() || to->isUnorderedAccess() || from->isRenderTarget() || from->isUnorderedAccess())
					followScene();
			}
			//! canRecordIntoFrame() for a write from the CPU, see beginOrdered(). `filled` may be null.
			bool canFillInFrame(const SVulkanComputeUse* filled) const
			{
				if (!canRecordIntoFrame())
					return false;
				if (!filled || !OwnsDevice || RecordThread.load() == SceneThread.load())
					return true;
				// Any draw that reads the bindless arrays may have read what has an index.
				const u64 used = filled->Frame, read = filled->Indexed ? BindlessUse.Frame.load() : 0;
				return used == RecordSerial || used == SVulkanComputeUse::AnyFrame ||
					read == RecordSerial || read == SVulkanComputeUse::AnyFrame;
			}
			//! Submits what the open frame has recorded and carries on in a new command buffer.
			//! `fence` may be null. The rendering instance is left suspended.
			bool submitOpenFrame(VkFence fence);
			//! submitOpenFrame(), then waits for it.
			bool flushOpenFrame();
			bool addFrameCommandBuffer(SVulkanFrameContext& frame);
			//! Rewinds a slot whose fence has been waited on.
			void resetFrameContext(SVulkanFrameContext& frame);
			//! Where the dispatches recorded into `commandBuffer` take their descriptors from.
			CVulkanComputeArena& getComputeArena(VkCommandBuffer commandBuffer);

			bool createInstance();
			//! Hooks the debug-utils messenger up to the log. No-op unless the instance was built
			//! with VK_EXT_debug_utils; never fatal, so it returns nothing.
			void createDebugMessenger();
			bool createSurface(HWND hwnd);
			//! Picks a discrete GPU with graphics+present support and the required extensions,
			//! falling back to the first suitable device.
			bool pickPhysicalDevice();
			bool createLogicalDevice();
			//! Fills Context.ShadingRates and, when the device has such attachments, ShadingRateTileSize.
			void readShadingRates(bool attachments);
			//! Swapchain, depth buffer and, with Params.AntiAlias, the multisampled colour buffer.
			//! Tries `space`, then the space in use, then the 8-bit default.
			bool createSwapchain(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space);
			void destroySwapchain();
			//! The surface's format for a colour space; false when it does not list one.
			bool pickSurfaceFormat(E_SWAPCHAIN_COLOR_SPACE space, VkSurfaceFormatKHR& out) const;
			VkPresentModeKHR pickPresentMode() const;
			//! A single-mip 2D image of the swapchain's size with its memory, and a view unless `view` is null.
			bool createSwapchainSizedImage(VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage,
				VkImageAspectFlags aspect, VkImage& image, VkDeviceMemory& memory, VkImageView* view);
			//! Copies the finished frame for createScreenShot(); the swapchain image must be in COLOR_ATTACHMENT_OPTIMAL.
			void recordFrameCopy(VkCommandBuffer commandBuffer);
			//! Puts SwapchainResolveImage into the swapchain image; both keep the attachment layout.
			void recordResolveCopy(VkCommandBuffer commandBuffer);
			//! Tears down and rebuilds the swapchain after a resize or an OUT_OF_DATE present.
			bool recreateSwapchain(const core::dimension2d<u32>& size) { return recreateSwapchain(size, SwapchainColorSpace); }
			bool recreateSwapchain(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space);
			bool createFrameContexts();
			void destroyFrameContexts();
			//! Compiles the embedded SPIR-V (CVulkanDefaultShaders.h) into VkShaderModules and
			//! registers one material renderer per built-in E_MATERIAL_TYPE.
			bool createBuiltInMaterialRenderers();
			//! Set layouts for sets 0..4 plus the one pipeline layout every built-in draw uses. Sets
			//! 1..3 are empty: a layout has no holes, and those belong to user shaders.
			bool createDescriptorLayouts();
			//! 1x1 opaque white, bound wherever a material leaves a texture layer unset -- set 0 has
			//! a fixed two-binding layout that must be complete on every draw.
			bool createNullTexture();
			//! Sub-allocates from the current frame's uniform ring; returns the offset, or
			//! VK_WHOLE_SIZE when the ring is exhausted.
			VkDeviceSize allocateUniform(const void* data, size_t sizeBytes);
			//! Makes room for `bytes` of uniforms in one contiguous ring, growing it if needed, so a
			//! run of allocateUniform() calls whose descriptors share one VkBuffer cannot straddle a
			//! growth. Call once before writing a descriptor set's blocks.
			bool reserveUniforms(VkDeviceSize bytes);
			//! Retires the current ring and allocates one at least `needed` bytes big.
			bool growUniformRing(VkDeviceSize needed);
			//! Appends one more descriptor pool to the current frame. Called when the pools it
			//! already has are full.
			bool addDescriptorPool(SVulkanFrameContext& frame);
			//! One set from the current frame's pool, which beginScene() reset. VK_NULL_HANDLE
			//! (warned once) when the pool is full for this frame.
			VkDescriptorSet allocateDescriptorSet(VkDescriptorSetLayout layout);
			//! Begins dynamic rendering on the bound render target, which knows what it clears, or on the
			//! current swapchain image when none is set, with the clears asked for here. `resume` goes on
			//! with a suspended pass: nothing is cleared and the viewports stay.
			void beginRendering(bool clearColor, bool clearDepth, SColor color, bool resume = false);
			void endRendering();
			void recordAttachmentBarrier();
			//! Clears the whole of the bound depth or stencil, in the middle of a pass.
			void clearDepthStencil(VkImageAspectFlags aspects);
			void recordClears(const VkClearAttachment* clears, u32 count);
			//! For a ViewMask with a gap, an instance per run of set bits: AMD's driver clears the slices in the
			//! gap as well with a load operation, and misses some with CmdClearAttachments() over several runs.
			void clearViewRuns(const VkClearAttachment* clears, u32 count);
			void clearViewRuns();	//!< what the bound pass clears when it begins
			//! Puts the swapchain back in play after a render target pass, without clearing.
			void unbindRenderTarget();

			//! The registered built-in renderer for a material type, or 0 for an index that was never
			//! registered, holds a user shader, or holds a renderer this driver did not build.
			CVulkanMaterialRenderer* getNativeRenderer(s32 index) const;

			//! The registered user shader material for a type, or 0 when that index is a built-in.
			//! The two lookups are exclusive: a registration is one or the other.
			CVulkanUserMaterial* getUserMaterial(s32 index) const;

			//! The registered compute material for a type, or 0 for anything else.
			CVulkanComputeMaterial* getComputeMaterial(s32 index) const;
			//! That of the current material, for a dispatch: 0 as well when it is one for dispatchRays().
			CVulkanComputeMaterial* getDispatchMaterial() const;

			//! What this driver has set on the uniform blocks of a material, zeros the first time.
			SVulkanUserConstants& getConstants(const CVulkanUserMaterial& material);
			SVulkanComputeConstants& getConstants(const CVulkanComputeMaterial& material);
			//! The constant setters of IMaterialRendererServices, on the material whose callback runs.
			bool setUserFloats(s32 index, const f32* floats, int count, E_SHADER_TYPE stage);
			bool setUserInts(s32 index, const s32* ints, int count, E_SHADER_TYPE stage);
			//! Wider-than-4-byte scalars: the typed setters above assume 4-byte elements, so a 64-bit
			//! type set through them would copy half its bytes.
			bool setUserRaw(s32 index, const void* data, u32 byteCount, E_SHADER_TYPE stage);
			bool setComputeRaw(s32 index, const void* data, u32 byteCount);

			//! Brings `buffer`'s hardware copy up to date (creating it on first use) and returns it.
			//! 0 (logged) when the buffer is empty or the allocation failed.
			CVulkanHardwareBuffer* prepareComputeBuffer(scene::IComputeBuffer* buffer);
			//! The same without a place in the frame, for something a loader thread may do.
			CVulkanHardwareBuffer* updateComputeBuffer(scene::IComputeBuffer* buffer);
			//! For the buffers of a mesh, which must not be empty.
			CVulkanHardwareBuffer* updateMeshBuffer(scene::IVertexBuffer* buffer);
			CVulkanHardwareBuffer* updateMeshBuffer(scene::IIndexBuffer* buffer);

			// --- acceleration structures ---
			//! False (logged): no EVDF_RAY_QUERY.
			bool initRayQuery();
			void clearRayQuery();
			//! Brings the buffers up to date and describes the build of a mesh from them.
			bool describeRayMesh(const std::vector<SRayTriangles>& parts, bool allowUpdate, SVulkanRayBuild& build);
			void describeRayScene(VkDeviceAddress instances, u32 count, u32 maxInstances, SVulkanRayBuild& build);
			//! After everything the caller issued so far. Takes `staging`, which may be null.
			bool recordRayBuild(CVulkanAccelerationStructure& target, const SVulkanRayMemory& scratch, SVulkanRayBuild& build,
				bool refit, const SVulkanStaging* staging);
			CVulkanAccelerationStructure* createRayScene(u32 maxInstances);
			bool fillRayScene(CVulkanAccelerationStructure& scene, const SRayInstance* instances, u32 count);
			//! Moves a mesh to memory of the right size once the GPU has said what that is.
			void compactRayMesh(CVulkanAccelerationStructure& mesh);
			//! What a shader finds at t0 to t15.
			void getRayScenes(VkAccelerationStructureKHR* scenes) const;
			//! The same for the dispatch of a material that asks for it.
			void prepareRayScenes(VkCommandBuffer commandBuffer, const CVulkanComputeMaterial& material);
			//! The shader tables of a material with a pipeline. False (logged) on failure.
			bool createRayTables(CVulkanComputeMaterial& material);
			//! The ResourceOwner's only.
			CVulkanAccelerationStructure* EmptyRayScene = nullptr;
			std::shared_ptr<SVulkanRaySizes> RaySizes;
			SVulkanComputeUse RayUse; //!< Of all structures.
			//! On a deferred context: the meshes of the scenes built in the open recording, see fillRayScene().
			std::vector<std::pair<CVulkanAccelerationStructure*, std::vector<std::shared_ptr<SVulkanRayMemory> > > > RecordedRayScenes;
			void finishRecordedRayScenes(bool executed);

			//! Runs the active compute material's OnSetConstants() with ActiveMaterialRendererIndex
			//! set, so the compute constant setters above write into that material's scratch.
			void runComputeCallback(CVulkanComputeMaterial* material);

			//! The shared tail of dispatchComputeShaderBound() and dispatchComputeShaderIndirect():
			//! translates the SRV/UAV slots into a binding table, brings every bound buffer up to
			//! date, then records one dispatch. `indirectArgs` null means a direct
			//! dispatch of `groupCount`. dispatchRays() is one too, of so many rays. False if nothing ran.
			bool dispatchBoundResources(CVulkanComputeMaterial* material, const core::vector3d<u32>& groupCount,
				CVulkanHardwareBuffer* indirectArgs, u32 indirectOffset);

			//! The stencil half of a pipeline key that SMaterial cannot express, for the two shadow
			//! passes; everything else in the key still comes from the material.
			struct SVulkanStencilOverride
			{
				VkCompareOp CompareOp = VK_COMPARE_OP_ALWAYS;
				VkStencilOp FailOp = VK_STENCIL_OP_KEEP;
				VkStencilOp DepthFailOp = VK_STENCIL_OP_KEEP;
				VkStencilOp PassOp = VK_STENCIL_OP_KEEP;
			};

			//! Whether the bound depth attachment carries a stencil aspect at all.
			bool currentTargetHasStencil() const;

			//! Suspends the running dynamic rendering instance, so a barrier, copy, query reset or
			//! dispatch can be recorded on the frame's command buffer. The next draw reopens it
			//! through ensureRendering(), so a run of such commands costs a single split.
			void suspendRendering();
			//! suspendRendering(), and the bound targets go to the layout they are sampled in. The next draw takes them back.
			void restRenderTarget();
			//! Reopens a suspended instance on the same attachments without clearing. False when there
			//! is nothing to draw into: no scene, or no target.
			bool ensureRendering();

			//! What a user material's pipelines are created against, built once at registration.
			//! Sets the shader leaves unused get the empty layout: a VkPipelineLayout is indexed by
			//! set number and cannot carry a hole.
			struct SVulkanUserLayout
			{
				VkDescriptorSetLayout SetLayouts[MaxUserDescriptorSets] = {};
				VkPipelineLayout PipelineLayout = VK_NULL_HANDLE;
			};

			//! Turns CVulkanUserMaterial::getDescriptorSetLayoutBindings() into the layouts above,
			//! through LayoutCache so materials declaring the same bindings share one object.
			//! False (logged) when a layout could not be created.
			bool buildUserMaterialLayout(const CVulkanUserMaterial& material, SVulkanUserLayout& out);

			//! The ResourceOwner's layout of a user material, read under the registry lock.
			/** \param index material type; an empty layout for anything that is not a user material.
			\return a copy, safe while other threads register materials. */
			SVulkanUserLayout getUserLayout(s32 index) const;

			//! Compiles, reflects and registers one user material -- the single point every
			//! addHighLevelShaderMaterial*/addShaderMaterial* overload funnels into, once its sources
			//! are in memory. `stages` holds EVUS_COUNT entries. -1 (logged) on any failure, with
			//! nothing registered.
			//! `streamOutputLayout` is the vertexTypeOut of the public API: with a geometry stage, its
			//! attributes become the transform feedback layout of that stage (see CVulkanSpirvXfb.h).
			s32 registerUserShaderMaterial(const SVulkanUserShaderStageSource* stages,
				E_GPU_SHADING_LANGUAGE lang, IShaderConstantSetCallBack* callback,
				E_MATERIAL_TYPE baseMaterial, s32 userData, IVertexDescriptor* streamOutputLayout = nullptr,
				bool mesh = false);

			//! Transform feedback around one draw: bindDrawState() begins it after the pipeline is
			//! bound (a pipeline cannot be bound while it is active), the draw sites end it.
			void beginTransformFeedbackForDraw();
			void endTransformFeedbackForDraw();
			//! Makes what the bound stream-output targets received readable as vertex data and their
			//! byte counts readable as indirect arguments, then forgets the targets.
			void releaseStreamOutputTarget();
			//! A count of 0 leaves nothing bound.
			bool bindStreamOutput(scene::IVertexBuffer* const* buffers, u32 count);
			CVulkanHardwareBuffer* getStreamOutputTarget(u32 index) const;
			void beginStreamPiece();
			void endStreamPiece();
			//! Takes the counts of the captures that the GPU is done with.
			void readStreamCaptures(bool wait);

			//! Everything a draw's pipeline needs from whichever renderer owns this material type.
			//! Resolved once and used both for the key and for pipeline creation, so the two cannot
			//! name different modules or a different layout.
			struct SVulkanDrawProgram
			{
				VkShaderModule Vertex = VK_NULL_HANDLE;
				VkShaderModule Fragment = VK_NULL_HANDLE;
				VkShaderModule Geometry = VK_NULL_HANDLE;
				VkShaderModule TessControl = VK_NULL_HANDLE;
				VkShaderModule TessEval = VK_NULL_HANDLE;
				VkPipelineLayout Layout = VK_NULL_HANDLE;
				//! Per stage: a user material compiled from D3D-style HLSL names each stage's entry
				//! point differently ("vsMain", "psMain", ...); the built-ins are all "main".
				SVulkanStageEntryPoints EntryPoints;
			};

			//! A user material's own five modules and layout, or the built-in pair (its second-UV
			//! variant on an EVT_2TCOORDS mesh, EMT_SOLID's for an unregistered type) plus the shared
			//! BuiltInPipelineLayout.
			void resolveDrawProgram(const SMaterial& material, IVertexDescriptor* descriptor,
				SVulkanDrawProgram& out) const;

			//! Every pipeline state SMaterial and the bound attachments determine. The vertex layout
			//! hash comes from `vertexInput` and the module/layout hashes from `program`, so caller
			//! and pipeline creation cannot disagree.
			SVulkanPipelineKey buildPipelineKeyFromMaterial(const SMaterial& material,
				const SVulkanDrawProgram& program, const SVulkanVertexInputState& vertexInput,
				VkPrimitiveTopology topology, const SVulkanStencilOverride* stencil = nullptr) const;

			//! Pipeline + descriptor sets for one draw: the counterpart of the D3D12 driver's
			//! bindDrawState(). False (already logged, or silent outside a scene) means "skip it".
			//! meshDraw: a dispatchMesh() follows. Refuses a material for the other kind of draw.
			bool bindDrawState(const SMaterial& material, const core::matrix4& world,
				const core::matrix4& view, const core::matrix4& proj, IVertexDescriptor* descriptor,
				const SVulkanVertexInputState& vertexInput, VkPrimitiveTopology topology,
				const SVulkanStencilOverride* stencil = nullptr, u32 patchControlPoints = 3, bool meshDraw = false);

			//! Uploads and binds the buffers of a mesh buffer, and the state of the current material.
			//! instances replaces the per-instance buffers. The draw call has to follow.
			bool bindMeshBuffer(const scene::IMeshBuffer* mb, CVulkanHardwareBuffer* instances = nullptr);

			//! The same for dispatchMesh(), which has no buffers.
			bool bindMeshDispatch();

			//! The arguments are checked already. No mesh buffer: a dispatchMeshIndirect().
			bool drawIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw);

			//! Set 4: the five uniform blocks, each sub-allocated from the frame's ring. Bound
			//! against `layout`, which is the drawing pipeline's own -- set 4 is identical in all of
			//! them, so the sets stay compatible.
			bool bindDriverUniforms(const SMaterial& material, const core::matrix4& world,
				const core::matrix4& view, const core::matrix4& proj, VkPipelineLayout layout);
			//! Set 0: TextureLayer[0] and [1] as combined image samplers, NullTexture for the rest.
			//! Built-in materials only -- a user shader owns set 0 and gets bindUserMaterialDescriptors().
			bool bindMaterialTextures(const SMaterial& material, VkPipelineLayout layout);

			//! Sets 0..MaxUserDescriptorSets-1 of a user shader, one descriptor set per used set:
			//! every uniform block through the frame's ring, every sampler from the matching
			//! SMaterial::TextureLayer. A block declared by two stages is ONE descriptor with two
			//! scratch mirrors, so the first mirror found is the one uploaded.
			bool bindUserMaterialDescriptors(CVulkanUserMaterial& shader, const SMaterial& material,
				const SVulkanUserLayout& layout);

			//! Brings everything the draw reads or writes into the state its descriptors promise:
			//! image layouts, and buffers with a pending CPU update. Suspends the pass only when
			//! something has to move, so it comes before the ensureRendering() of the draw. False: no draw.
			bool prepareDrawResources(const SMaterial& material, const CVulkanUserMaterial* shader);
			//! What a sampled descriptor of the draw names for a material layer.
			/** The layer's texture, NullTexture when there is none, and a transparent black texel when
			it is bound for output at the same time: D3D11 unbinds such a view, and it reads zero.
			`declared` is what the shader expects: a missing or different kind of texture reads zero
			there unless it is a missing 2D one of floats. MAX_ENUM takes any. */
			CVulkanTexture* getSampledTexture(ITexture* texture, VkImageViewType declared,
				SVulkanSpirvImage::E_TEXEL_KIND kind = SVulkanSpirvImage::ETK_FLOAT);
			//! The layout a draw has to find it in: that of the attachment for a depth the pass has read only.
			VkImageLayout getSampledLayout(const CVulkanTexture* texture) const;
			//! Whether some of what `texture` shows is an attachment, or a pixel-stage UAV.
			bool isBoundForOutput(const CVulkanTexture* texture, const SSubresourceRange& range = SSubresourceRange()) const;

			//! Uploads `vertices` to the frame's immediate ring and draws them non-indexed.
			void drawImmediate(const S3DVertex* vertices, u32 vertexCount, VkPrimitiveTopology topology,
				const SMaterial& material, const core::matrix4& world, const core::matrix4& view,
				const core::matrix4& proj, const SVulkanStencilOverride* stencil = nullptr);
			//! The tail every 2D primitive shares: scissor from `clip`, ImmediateVertices drawn
			//! through build2DProjection() with identity world and view, then the scissor restored.
			void draw2DImmediate(VkPrimitiveTopology topology, const SMaterial& material,
				const core::rect<s32>* clip);
			//! The unlit, depth-test-free material every 2D primitive draws with.
			SMaterial build2DMaterial(bool alphaBlend, video::ITexture* texture) const;
			//! `clip` == 0 restores what setScissorRects() asked for, or the viewports.
			void setScissorFromClip(const core::rect<s32>* clip);
			//! The state behind the setViewPort() family; false when no area is left to draw into.
			bool applyViewPorts(const SViewport* viewports, u32 count);
			//! One viewport over the whole target and no scissor. Records nothing.
			void resetViewPorts(const core::dimension2d<u32>& size);
			void recordViewPorts();
			void recordScissors(const core::rect<s32>* clip);

			//! One mip and some slices of a texture of this driver, in the layout tracking and as a view.
			//! False, logged, when there is no such view.
			static bool attachPart(SVulkanAttachment& attachment, ITexture* texture, u32 mip, u32 firstSlice, u32 sliceCount);
			//! Mip 0 of the textures with their depth buffer, for the setRenderTarget() family. Cut off at the
			//! first unusable texture; false, logged, when none is left.
			bool describeTargets(SVulkanPass& pass, ITexture* const* textures, u32 count, ITexture* depthStencil);
			//! Every setRenderTarget() form with a texture and setRenderPass() end here.
			bool bindPass(const SVulkanPass& pass);
			//! The swapchain image and its depth buffer.
			bool bindBackBuffer(bool clearColor, bool clearDepth, SColor color);

			virtual STextureInfo getTextureInfo(const ITexture* texture) const _IRR_OVERRIDE_;

			core::stringw Name;
			//! getVendorInfo(); filled from VkPhysicalDeviceProperties once the device is up.
			core::stringc VendorInfo = "Vulkan (native)";
			SIrrlichtCreationParameters Params;
			HWND Window = 0;

			VkInstance Instance = VK_NULL_HANDLE;
			VkDebugUtilsMessengerEXT DebugMessenger = VK_NULL_HANDLE;
			//! Whether VK_EXT_debug_utils was actually enabled on Instance; gates messenger and labels.
			bool DebugUtilsEnabled = false;
			VkSurfaceKHR Surface = VK_NULL_HANDLE;
			SVulkanContext Context;

			VkSwapchainKHR Swapchain = VK_NULL_HANDLE;
			VkFormat SwapchainFormat = VK_FORMAT_UNDEFINED;
			VkExtent2D SwapchainExtent = { 0, 0 };
			std::vector<VkImage> SwapchainImages;
			std::vector<VkImageView> SwapchainImageViews;
			//! Signalled by a frame's submission, waited on by its present. One per image, since no fence
			//! tells when a present is done with it; acquiring the same image again does.
			std::vector<VkSemaphore> RenderFinished;
			//! Index returned by the last AcquireNextImageKHR; the image being rendered to.
			u32 CurrentImageIndex = 0;
			//! A presented image belongs to the presentation engine and can not be read any more, so
			//! endScene() copies each frame here first, for createScreenShot().
			VkImage LastFrameImage = VK_NULL_HANDLE;
			VkDeviceMemory LastFrameMemory = VK_NULL_HANDLE;
			VkImageLayout LastFrameLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			bool HasLastFrame = false;
			//! Whether the surface granted TRANSFER_SRC on its images, i.e. whether a screenshot can
			//! be copied out of them at all. Optional per the spec, so it has to be checked.
			bool SwapchainCanReadBack = false;

			VkImage DepthImage = VK_NULL_HANDLE;
			VkDeviceMemory DepthMemory = VK_NULL_HANDLE;
			VkImageView DepthImageView = VK_NULL_HANDLE;
			VkFormat DepthFormat = VK_FORMAT_D32_SFLOAT;

			//! Samples of the default target. Above 1, passes render into SwapchainMsaaImage and
			//! resolve into the swapchain image when they end.
			VkSampleCountFlagBits SwapchainSamples = VK_SAMPLE_COUNT_1_BIT;
			VkImage SwapchainMsaaImage = VK_NULL_HANDLE;
			VkDeviceMemory SwapchainMsaaMemory = VK_NULL_HANDLE;
			VkImageView SwapchainMsaaView = VK_NULL_HANDLE;
			//! AMD resolves into an sRGB swapchain image without encoding, but not into any other
			//! sRGB image. Passes resolve into this one there, and endScene() copies it. Null elsewhere.
			VkImage SwapchainResolveImage = VK_NULL_HANDLE;
			VkDeviceMemory SwapchainResolveMemory = VK_NULL_HANDLE;
			VkImageView SwapchainResolveView = VK_NULL_HANDLE;

			E_SWAPCHAIN_COLOR_SPACE SwapchainColorSpace = ESCS_SRGB_NONLINEAR;
			mutable CDisplayHDRInfo DisplayHDRInfo;
			//! VK_EXT_swapchain_colorspace: without it no surface lists an HDR colour space.
			bool HasSwapchainColorSpaceExtension = false;

			//! Frames in flight. Two is enough to overlap CPU recording with GPU execution without
			//! adding latency, the same count the D3D12 driver uses.
			static const u32 FrameCount = 2;
			SVulkanFrameContext Frames[FrameCount];
			u32 CurrentFrameIndex = 0;

			//! Dedicated pool for the one-shot upload command buffers, kept apart from the frame
			//! pools so an upload can happen outside beginScene()/endScene().
			VkCommandPool UploadPool = VK_NULL_HANDLE;

			//! Unused on a deferred context: Context.PipelineStore is that of the owner.
			CVulkanPipelineStore PipelineStore;
			//! Creates the pipelines earlier runs drew this material with, ahead of the first draw.
			void preparePipelines(s32 materialType);
			//! Creates that of a compute material in the background when pipelines are saved.
			void prepareCompute(CVulkanComputeMaterial* material);
			//! Closes the labels a recording leaves open: they must not reach into the next one.
			void endDebugEvents();
			u32 OpenDebugEvents = 0;

			CVulkanPipelineCache PipelineCache;
			CVulkanPipelineLayoutCache LayoutCache;
			//! The sampler every material texture binding uses, keyed on the SMaterialLayer (filter,
			//! anisotropy, wrap, LOD bias, min/max reduction, min LOD) and SMaterial::UseMipMaps --
			//! what the D3D drivers derive from the layer per draw. A texture's own sampler is only
			//! the fallback when the cache cannot create one.
			CVulkanSamplerCache Samplers;
			//! The sampler of one layer; one that asks for no filter at all gets D3D11's default.
			/** \param texture What it samples, null if nothing is known of that. */
			VkSampler getLayerSampler(const SMaterial& material, u32 layer, const CVulkanTexture* texture);
			//! Owns the VkShaderModules the material renderers below borrow; outlives them.
			CVulkanShaderModuleCache ShaderModules;
			//! Parallel to CNullDriver::MaterialRenderers, so material.MaterialType indexes all
			//! three. A renderer this driver did not build leaves a null hole in both, as on the
			//! D3D12 side; a given index is a built-in or a user shader, never both.
			std::vector<CVulkanMaterialRenderer*> NativeRenderers;
			std::vector<CVulkanUserMaterial*> UserRenderers;
			std::unordered_map<const CVulkanUserMaterial*, SVulkanUserConstants> UserConstants;
			std::unordered_map<const CVulkanComputeMaterial*, SVulkanComputeConstants> ComputeConstants;
			//! Only the UserRenderers entries carry anything; a built-in draws with
			//! BuiltInPipelineLayout and needs no per-material layout.
			std::vector<SVulkanUserLayout> UserLayouts;
			//! Compute materials, same index convention. The one registry holds three kinds.
			std::vector<CVulkanComputeMaterial*> ComputeRenderers;

			//! The compute layouts, pipeline cache and descriptor pool; null until initDriver().
			CVulkanCompute* Compute = nullptr;
			//! The multi-slot bindings for dispatchComputeShaderBound(), valid until
			//! unbindComputeResources(). A slot holds a buffer or a texture, never both.
			typedef SResourceSlot SVulkanComputeSlot;
			SVulkanComputeSlot ComputeSRV[EMCS_MAX_COMPUTE_SRV_SLOTS];
			SVulkanComputeSlot ComputeUAV[EMCS_MAX_COMPUTE_UAV_SLOTS];

			//! bindPixelShaderBuffer()/bindPixelShaderTexture(): slot s is binding 16 + s of a user
			//! material (the compiler's u-register shift). Holds a reference on what is bound.
			static const u32 MaxPixelUAVSlots = 8;
			SVulkanComputeSlot PixelUAV[MaxPixelUAVSlots];
			bool setPixelUAV(u32 slot, scene::IComputeBuffer* buffer, ITexture* texture, const c8* caller);
			//! What a draw reads at t<slot>: bindGraphicsBuffer(), else the slot of bindComputeBuffer(). Null for zeros.
			CVulkanHardwareBuffer* getGraphicsBuffer(u32 slot) const;
			//! A draw of the running pass may have written a UAV: endRendering() makes it visible.
			bool PixelUavWritten = false;

			// --- Timers by id, statistics, predication. Created on first use; the pools have one
			// range per frame in flight, reset at beginScene() and read once its fence has passed.
			bool createQueryResources();
			void destroyQueryResources();
			//! Reads the timers and statistics frame slot `frame` recorded; its fence has passed.
			void harvestQueryFrame(u32 frame);
			//! A query cannot span two command buffers: a frame submitted in pieces has one statistics
			//! query per piece, added up by harvestQueryFrame(). A pass with a ViewMask is a piece of its own and
			//! has a query per view.
			void beginStatistics();
			void endStatistics();
			//! Before a timestamp, which takes one query per view inside a pass with a ViewMask.
			void leaveViews() { if (ViewMask) suspendRendering(); }
			//! The conditional block of a predicated run lives inside one rendering instance, so every
			//! instance opened meanwhile starts its own.
			void beginConditionalBlock();
			void endConditionalBlock();
			static const u32 MaxStatisticsPieces = 128;
			bool QueryResourcesCreated = false;
			VkQueryPool TimestampPool = VK_NULL_HANDLE;	//!< FrameCount x 2 x EMCS_MAX_TIMER_QUERIES
			VkQueryPool StatsPool = VK_NULL_HANDLE;		//!< FrameCount x MaxStatisticsPieces
			bool TimerUsed[FrameCount][EMCS_MAX_TIMER_QUERIES] = {};
			bool TimerEnded[FrameCount][EMCS_MAX_TIMER_QUERIES] = {};
			u64 TimerResults[EMCS_MAX_TIMER_QUERIES] = {};
			bool TimerResultValid[EMCS_MAX_TIMER_QUERIES] = {};
			bool WarnedTimerReuse = false;
			//! getPipelineStatistics() arms the per-frame query on its first call (const method).
			mutable bool StatsArmed = false;
			u32 StatsPieces[FrameCount] = {};
			bool StatsOpen = false;
			//! The statistics of Vulkan may not be on around a mesh shader draw: off until the next other draw.
			bool StatsPaused = false;
			u32 OpenStatsQuery = 0;
			SPipelineStatistics LastStats;
			bool StatsValid = false;
			//! One 32-bit occlusion result per query slot, copied by beginPredicatedDraws().
			VkBuffer PredicationBuffer = VK_NULL_HANDLE;
			VkDeviceMemory PredicationMemory = VK_NULL_HANDLE;
			VkDeviceSize PredicationOffset = 0;
			bool PredicationActive = false;
			bool ConditionalBlockOpen = false;

			//! Occlusion query pool and per-node records; null until initDriver().
			CVulkanOcclusionQuery* Occlusion = nullptr;
			//! GPU timer pool and per-name records, one range per frame-in-flight slot (CurrentFrameIndex);
			//! null until initDriver().
			CVulkanGpuTimer* GpuTimer = nullptr;

			//! The user material bindDrawState() is currently drawing, i.e. the one every
			//! IMaterialRendererServices method reads; -1 outside a draw. Equal to
			//! SMaterial::MaterialType, the two registries being one.
			s32 ActiveMaterialRendererIndex = -1;
			bool WarnedUserEntryPoints = false;
			bool WarnedUserDescriptorType = false;
			bool WarnedUnfedVertexInput = false;
			//! ShaderManager registers materials from several threads; LayoutCache is not thread safe.
			std::mutex UserLayoutMutex;

			//! Whether createLogicalDevice() could enable the geometry stage, which is what
			//! queryFeature(EVDF_GEOMETRY_SHADER) reports: a user material may well declare one.
			bool HasGeometryShader = false;

			//! Pixels covered by one texel of a shading rate image, 0 without such images.

			//! In force in the open rendering instance.
			SSamplePositions CurrentSamplePositions;
			//! Those DepthImage was cleared with.
			SSamplePositions DepthSamplePositions;
			//! Whether occlusionQueryPrecise was enabled, i.e. whether a query counts samples exactly
			//! rather than merely non-zero when anything was visible.
			bool HasPreciseOcclusionQuery = false;
			bool WarnedNoStencil = false;

			//! Per-target blend overrides of the bound MRT set, from the IRenderTarget entries of the
			//! last setRenderTarget(array); copied into SVulkanPipelineKey::TargetOverrideMask and
			//! friends by buildPipelineKeyFromMaterial(). Bit 0 is never set: the first target follows
			//! the material, as on D3D11.
			struct SVulkanMrtBlend
			{
				u8 Mask = 0;
				bool Enable[8] = {};
				VkBlendFactor Src[8] = {};
				VkBlendFactor Dst[8] = {};
				VkBlendFactor SrcAlpha[8] = {};
				VkBlendFactor DstAlpha[8] = {};
				VkColorComponentFlags Write[8] = {};
				void reset() { Mask = 0; }
			};
			SVulkanMrtBlend MrtBlend;
			mutable bool WarnedNoIndependentBlend = false;
			void warnNoIndependentBlend() const;
			void warnSecondSource() const;
			//! One-time warnings for the D3D11.x material state a device lacks (const key builder).
			mutable bool WarnedNoLogicOp = false;
			mutable bool WarnedNoConservativeRaster = false;
			mutable bool WarnedSrc1OnMrtSlot = false;
			//! setViewPorts(): the count baked into the pipeline key (1 without multiViewport).
			u32 ViewportCount = 1;
			VkViewport Viewports[16] = {};
			core::rect<s32> ViewportAreas[16];
			//! setScissorRects()
			core::array<core::rect<s32> > ScissorRects;

			//! Whether createLogicalDevice() enabled VK_EXT_transform_feedback; Context.HasTransformFeedback
			//! is that plus the resolved entry points.
			bool TransformFeedbackEnabled = false;
			bool WarnedNoTransformFeedback = false;
			//! The stream-output targets, kept alive: every draw until they are unbound appends into them.
			std::vector<std::shared_ptr<video::IHardwareBuffer>> StreamOutputTargets;
			bool TransformFeedbackActive = false;

			//! The counts of one setStreamOutputBuffers(). A query lives in one command buffer, so every
			//! one of the capture has its own piece: a query for each stream, at 4 * piece.
			struct SStreamCapture
			{
				std::vector<u32> Pieces;
				SVulkanTicket Ticket;
			};
			static const u32 MaxStreamOutputBuffers = 4;
			static const u32 MaxStreamPieces = 64;
			VkQueryPool StreamCountPool = VK_NULL_HANDLE;
			std::vector<u32> FreeStreamPieces;
			std::deque<SStreamCapture> StreamCaptures; // the last one is open while CountingStreamOutput
			bool CountingStreamOutput = false;
			bool StreamPieceOpen = false;
			bool HasStreamCounts = false;
			SStreamOutputResult StreamCounts[MaxStreamOutputBuffers];

			// Set layouts, cached and owned by LayoutCache; copies only.
			VkDescriptorSetLayout MaterialTextureSetLayout = VK_NULL_HANDLE;	//!< set 0
			VkDescriptorSetLayout EmptySetLayout = VK_NULL_HANDLE;			//!< sets 1..3
			VkDescriptorSetLayout DriverUniformSetLayout = VK_NULL_HANDLE;	//!< set DriverDescriptorSet
			//! The single layout every built-in material's pipeline is created against.
			VkPipelineLayout BuiltInPipelineLayout = VK_NULL_HANDLE;

			//! EVT_STANDARD vertex input, built once: the 2D and immediate paths have no mesh
			//! buffer to resolve a layout from.
			SVulkanVertexInputState S3DVertexInput;
			//! Scratch for the CVulkanImmediateGeometry builders, kept to avoid a per-call malloc.
			core::array<S3DVertex> ImmediateVertices;

			//! Bound by setRenderTarget(); RenderTargetActive says whether rendering goes there
			//! rather than to the swapchain image.
			CVulkanRenderTarget* RenderTarget = nullptr;
			CVulkanDepthBufferPool* DepthPool = nullptr;
			bool RenderTargetActive = false;
			//! The swapchain extent, or the bound target's size. Drives the 2D projection.
			core::dimension2d<u32> CurrentRenderTargetSize;

			//! Stands in for every unset SMaterial::TextureLayer, see createNullTexture().
			CVulkanTexture* NullTexture = nullptr;
			//! What a null view of each kind reads and writes, shared with the deferred contexts.
			SVulkanNullTextures NullViews;
			bool WarnedViewType = false;
			bool WarnedMinMaxFormat = false;

			//! Set between beginScene() and endScene(); drawing outside that is ignored with one
			//! logged warning, as a Vulkan command buffer that is not recording accepts nothing.
			bool SceneOpen = false;
			//! The acquired image's semaphore was consumed by a submitOpenFrame(), so endScene() must not wait on it again.
			bool FrameImageWaited = false;
			//! An OnResize() arriving with a scene open, applied after the present in endScene().
			bool ResizePending = false;
			core::dimension2d<u32> PendingResize;
			//! Likewise for setSwapchainColorSpace() and setVsync().
			bool ColorSpacePending = false;
			E_SWAPCHAIN_COLOR_SPACE PendingColorSpace = ESCS_SRGB_NONLINEAR;
			bool PresentModePending = false;
			u32 MaxFrameLatency = 0;
			//! Of the last setHDRMetadata(), for swapchains made after it.
			std::unique_ptr<SHDRMetadata> HDRMetadata;
			void applyHDRMetadata();
			bool WarnedDrawOutsideScene = false;
			bool WarnedPatchWithoutTess = false;
			bool WarnedSampledWhileBound = false;
			bool RenderingActive = false;
			//! suspendRendering() ended the instance and the next draw has to reopen it.
			bool RenderingSuspended = false;

			SMaterial Material;
			core::matrix4 Matrices[ETS_COUNT];
			core::rect<s32> ViewPort;
			//! setClipPlane()/enableClipPlane(); three, the count ClipPlanesCB declares.
			core::plane3df ClipPlanes[3];
			bool ClipPlaneEnabled[3] = { false, false, false };
		};

		//! Creates the Vulkan driver. Returns nullptr (logged) when the loader is absent or the
		//! device lacks dynamic rendering, so the caller can try another driver type.
		IVideoDriver* createVulkanDriver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window);

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
