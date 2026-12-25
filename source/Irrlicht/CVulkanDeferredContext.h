// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Real VkCommandBuffer counterpart to CD3D12DeferredContext -- draws into its own render target
// since a Vulkan command buffer can't submit mid-frame into the swapchain-bracketed primary one.

#ifndef __C_VULKAN_DEFERRED_CONTEXT_H_INCLUDED__
#define __C_VULKAN_DEFERRED_CONTEXT_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanDriver.h"

namespace irr
{
	namespace video
	{
		class CVulkanDeferredContext : public CVulkanDriver, public IDeferredContext
		{
		public:
			//! `immediate` is borrowed, not owned; the caller keeps it alive for as long as this
			//! context exists, as with the D3D11 and D3D12 deferred contexts.
			explicit CVulkanDeferredContext(CVulkanDriver* immediate);
			virtual ~CVulkanDeferredContext();

			//! Whether construction built everything a recording needs; the immediate driver's
			//! createDeferredContext() refuses to hand out a context that did not.
			bool isReady() const { return Ready; }

			//! No swapchain of its own: beginRecording()/execute() are the frame boundaries.
			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0) _IRR_OVERRIDE_;
			virtual bool endScene() _IRR_OVERRIDE_;

			//! Resizes the context's own target, from the next beginRecording() on; an open recording
			//! finishes at the old size. getRenderTarget() returns another texture after that. Call it
			//! from the thread the immediate driver runs on, as every creation of a texture.
			virtual void OnResize(const core::dimension2d<u32>& size) _IRR_OVERRIDE_;

			//! The swapchain is the owner's: its state can be read here but not changed.
			virtual bool setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE) _IRR_OVERRIDE_ { return false; }
			virtual E_SWAPCHAIN_COLOR_SPACE getSwapchainColorSpace() const _IRR_OVERRIDE_ { return ImmediateDriver->getSwapchainColorSpace(); }
			virtual bool getDisplayColorInfo(SDisplayColorInfo& out) const _IRR_OVERRIDE_ { return ImmediateDriver->getDisplayColorInfo(out); }
			virtual bool setVsync(bool) _IRR_OVERRIDE_ { return false; }
			virtual bool getVsync() const _IRR_OVERRIDE_ { return ImmediateDriver->getVsync(); }
			virtual bool setMaxFrameLatency(u32 frames) _IRR_OVERRIDE_ { return false; }
			virtual void waitForNextFrame() _IRR_OVERRIDE_ {}
			virtual bool setHDRMetadata(const SHDRMetadata& metadata) _IRR_OVERRIDE_ { return false; }
			virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const _IRR_OVERRIDE_ { return ImmediateDriver->getVideoMemoryInfo(out); }
			// The copies are submitted on their own, between two scenes of the immediate driver.
			virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, SSharedTexture& out) _IRR_OVERRIDE_ { return 0; }
			virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) _IRR_OVERRIDE_ { return 0; }
			virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) _IRR_OVERRIDE_ { return 0; }
			virtual u64 receiveSharedTexture(ITexture* texture, u64 after) _IRR_OVERRIDE_ { return 0; }

			//! Refused: readbacks are fetched on the immediate driver, the recording has to be executed first.
			virtual bool tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait = false) _IRR_OVERRIDE_;

			//! Refused: the commands recorded here have no place on the GPU yet.
			virtual u64 insertFence() _IRR_OVERRIDE_ { return CNullDriver::insertFence(); }
			virtual bool isTicketDone(u64 ticket) _IRR_OVERRIDE_ { return CNullDriver::isTicketDone(ticket); }
			virtual bool waitForTicket(u64 ticket) _IRR_OVERRIDE_ { return CNullDriver::waitForTicket(ticket); }
			virtual bool beginQueue(E_GPU_QUEUE queue) _IRR_OVERRIDE_ { return CNullDriver::beginQueue(queue); }
			virtual u64 endQueue() _IRR_OVERRIDE_ { return CNullDriver::endQueue(); }

			//! A null texture (ERT_FRAME_BUFFER) means this context's own target, not the owner's
			//! swapchain; any other texture binds as on the immediate driver.
			virtual bool setRenderTarget(video::ITexture* texture, bool clearBackBuffer = true,
				bool clearZBuffer = true, SColor color = video::SColor(0, 0, 0, 0),
				video::ITexture* depthStencil = 0) _IRR_OVERRIDE_;

			// IDeferredContext
			//! Ends the recording, submits it on the shared queue with this slot's fence and
			//! leaves the target in the sampled layout. `driver` is unused: the submission needs
			//! nothing from the caller, the queue being shared.
			virtual void execute(IVideoDriver* driver = nullptr) _IRR_OVERRIDE_;
			//! Moves to the next frame slot, waits for the GPU to be done with it and starts a new
			//! recording targeting the cleared render target. Called once by the constructor.
			virtual void beginRecording() _IRR_OVERRIDE_;
			virtual size_t pendingCommandCount() const _IRR_OVERRIDE_ { return 0; }
			//! Blocks until every submission made by execute() has completed.
			virtual void waitForCompletion() _IRR_OVERRIDE_;
			virtual IDeferredContext* getDeferredContextControl() _IRR_OVERRIDE_ { return this; }
			virtual const io::IAttributes& getDriverAttributes() const _IRR_OVERRIDE_ { return ImmediateDriver->getDriverAttributes(); }
			virtual core::dimension2d<u32> getRecordingSize() const _IRR_OVERRIDE_
			{
				return Target ? Target->getSize() : core::dimension2d<u32>(0, 0);
			}

			//! Nesting is refused, as on the D3D drivers.
			virtual IVideoDriver* createDeferredContext() _IRR_OVERRIDE_;

			// --- Texture cache, vertex descriptors and material registry: the immediate driver's ---
			//! A deferred context records commands; it owns no GPU resource of the scene. Every
			//! lookup and creation below forwards, so a texture exists once and a material registered
			//! after this context was created is still visible from it.
			virtual ITexture* getTexture(const io::path& filename) _IRR_OVERRIDE_ { return ImmediateDriver->getTexture(filename); }
			virtual ITexture* getTexture(io::IReadFile* file) _IRR_OVERRIDE_ { return ImmediateDriver->getTexture(file); }
			virtual ITexture* getTexture(const core::array<io::path>& files, E_TEXTURE_TYPE Type) _IRR_OVERRIDE_ { return ImmediateDriver->getTexture(files, Type); }
			virtual ITexture* findTexture(const io::path& filename) _IRR_OVERRIDE_ { return ImmediateDriver->findTexture(filename); }
			virtual ITexture* getTextureByIndex(u32 index) _IRR_OVERRIDE_ { return ImmediateDriver->getTextureByIndex(index); }
			virtual u32 getTextureCount() const _IRR_OVERRIDE_ { return ImmediateDriver->getTextureCount(); }
			virtual void renameTexture(ITexture* texture, const io::path& newName) _IRR_OVERRIDE_ { ImmediateDriver->renameTexture(texture, newName); }
			virtual ITexture* addTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format = ECF_A8R8G8B8) _IRR_OVERRIDE_ { return ImmediateDriver->addTexture(size, name, format); }
			virtual ITexture* addTexture(const io::path& name, IImage* image, void* mipmapData = 0) _IRR_OVERRIDE_ { return ImmediateDriver->addTexture(name, image, mipmapData); }
			virtual ITexture* addTextureArray(const core::array<IImage*>& images, E_TEXTURE_TYPE type, const io::path& name) _IRR_OVERRIDE_ { return ImmediateDriver->addTextureArray(images, type, name); }
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name = "rt", const ECOLOR_FORMAT format = ECF_UNKNOWN) _IRR_OVERRIDE_
			{
				return ImmediateDriver->addRenderTargetTexture(size, name, format);
			}
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type = ETT_2D) _IRR_OVERRIDE_
			{
				return ImmediateDriver->addRenderTargetTexture(size, name, format, sampleCount, sampleQuality, arraySlices, type);
			}
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type, u32 mipLevels) _IRR_OVERRIDE_
			{
				return ImmediateDriver->addRenderTargetTexture(size, name, format, sampleCount, sampleQuality, arraySlices, type, mipLevels);
			}
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap = false) override
			{
				return ImmediateDriver->addRenderTargetTexture(size, name, format, multiSamples, mipmap);
			}
			virtual ITexture* addUAVTexture(const core::dimension2d<u32>& size, const io::path& name,
				const ECOLOR_FORMAT format = ECF_UNKNOWN) _IRR_OVERRIDE_
			{
				return ImmediateDriver->addUAVTexture(size, name, format);
			}
			virtual ITexture* addUAVTexture3D(const core::vector3d<u32>& size, const io::path& name = "uav3d",
				const ECOLOR_FORMAT format = ECF_A8R8G8B8, u32 mipLevels = 1) _IRR_OVERRIDE_
			{
				return ImmediateDriver->addUAVTexture3D(size, name, format, mipLevels);
			}
			virtual ITilePool* createTilePool(u32 tileCount) _IRR_OVERRIDE_ { return ImmediateDriver->createTilePool(tileCount); }
			virtual ITexture* addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels = 0, u32 arraySlices = 1, bool isRenderTarget = false) _IRR_OVERRIDE_
			{
				return ImmediateDriver->addTiledTexture(size, name, format, mipLevels, arraySlices, isRenderTarget);
			}
			virtual bool addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
				STransientMemory* memory = 0) _IRR_OVERRIDE_ { return ImmediateDriver->addTransientTargets(wanted, targets, memory); }
			virtual IAccelerationStructure* createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate = false) _IRR_OVERRIDE_
			{
				return ImmediateDriver->createMeshAccelerationStructure(parts, allowUpdate);
			}
			virtual IAccelerationStructure* createSceneAccelerationStructure(u32 maxInstances) _IRR_OVERRIDE_ { return ImmediateDriver->createSceneAccelerationStructure(maxInstances); }
			virtual void removeTexture(ITexture* texture) _IRR_OVERRIDE_ { ImmediateDriver->removeTexture(texture); }
			virtual void removeAllTextures() _IRR_OVERRIDE_ { ImmediateDriver->removeAllTextures(); }

			//! At once, not at execute(): a recording cannot hold a queue operation.
			virtual bool updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
				ITilePool* pool, const u32* poolTileIndices) _IRR_OVERRIDE_
			{
				return ImmediateDriver->updateTileMappings(texture, regions, regionCount, pool, poolTileIndices);
			}
			virtual bool updateTiles(ITexture* texture, const STileRegion& region, const void* data) _IRR_OVERRIDE_ { return ImmediateDriver->updateTiles(texture, region, data); }

			virtual IVertexDescriptor* getVertexDescriptor(u32 id) const _IRR_OVERRIDE_ { return ImmediateDriver->getVertexDescriptor(id); }
			virtual IVertexDescriptor* getVertexDescriptor(const core::stringc& pName) const _IRR_OVERRIDE_ { return ImmediateDriver->getVertexDescriptor(pName); }
			virtual u32 getVertexDescriptorCount() const _IRR_OVERRIDE_ { return ImmediateDriver->getVertexDescriptorCount(); }
			virtual IVertexDescriptor* addVertexDescriptor(const core::stringc& pName) _IRR_OVERRIDE_ { return ImmediateDriver->addVertexDescriptor(pName); }

			virtual IGPUProgrammingServices* getGPUProgrammingServices() _IRR_OVERRIDE_ { return ImmediateDriver->getGPUProgrammingServices(); }
			virtual s32 addMaterialRenderer(IMaterialRenderer* renderer, const c8* name = 0) _IRR_OVERRIDE_ { return ImmediateDriver->addMaterialRenderer(renderer, name); }
			virtual IMaterialRenderer* getMaterialRenderer(u32 idx) _IRR_OVERRIDE_ { return ImmediateDriver->getMaterialRenderer(idx); }
			virtual u32 getMaterialRendererCount() const _IRR_OVERRIDE_ { return ImmediateDriver->getMaterialRendererCount(); }
			virtual const c8* getMaterialRendererName(u32 idx) const _IRR_OVERRIDE_ { return ImmediateDriver->getMaterialRendererName(idx); }
			virtual void setMaterialRendererName(s32 idx, const c8* name) _IRR_OVERRIDE_ { ImmediateDriver->setMaterialRendererName(idx, name); }

			//! The render target texture every recording draws into. Named
			//! "CVulkanDeferredContext_Target" in the immediate driver's cache, which owns it; after
			//! execute() it is in the sampled layout, ready to be drawn by the immediate driver. OnResize() replaces it, so ask again per use.
			virtual ITexture* getRenderTarget() const _IRR_OVERRIDE_ { return Target; }

		protected:
			virtual const CNullDriverCommon* getRayOwner() const _IRR_OVERRIDE_ { return ImmediateDriver; }
			virtual SShaderCompileStatistics getShaderCompileStatistics() const _IRR_OVERRIDE_ { return ImmediateDriver->getShaderCompileStatistics(); }

		private:
			CVulkanDriver* ImmediateDriver;
			ITexture* Target = nullptr;
			ITexture* NextTarget = nullptr; //!< From OnResize(), taken by the next beginRecording().
			//! Replaced targets, removed from the owner's cache by the next execute().
			std::vector<ITexture*> OldTargets;
			bool WarnedReadInRecording = false;
			bool Ready = false;
			//! Whether execute() submitted the slot and nobody has waited for it since.
			bool Submitted[FrameCount] = {};

			//! Closes the open command buffer without submitting it.
			void discardRecording();
			//! Ends the pass and the stream output capture, if any, and hands the target over.
			void finishPass();
			//! Binds Target (cleared to opaque black) with a depth buffer from the pool on the
			//! current frame's command buffer, so the first draw of a recording has somewhere to go.
			bool prepareRecordingState();
			bool bindOwnTarget(bool clearColor, bool clearDepth, SColor color);
		};
	}
}
#endif // _IRR_COMPILE_WITH_VULKAN_
#endif
