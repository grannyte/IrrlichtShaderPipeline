#pragma once

// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h
//
#ifndef __C_D3D11_DEFERRED_CONTEXT_H_INCLUDED__
#define __C_D3D11_DEFERRED_CONTEXT_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_11_

#include "CD3D11Driver.h"

namespace irr
{
	namespace video
	{
		class CD3D11DeferredContext : public CD3D11Driver
		{
		public:
			// `immediate` is shared (Device is AddRef()'d), not owned --
			// caller guarantees it outlives this object.
			explicit CD3D11DeferredContext(CD3D11Driver* immediate);
			virtual ~CD3D11DeferredContext();

			// No backbuffer/Present concept on a deferred context -- both
			// no-ops, same reasoning as the Option-A design.
			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0) override;
			virtual bool endScene() override;

			// IDeferredContext -- overridden because CD3D11Driver's own
			// implementation assumes Option-A semantics (restore a saved
			// immediate Context/BridgeCalls on the SAME instance), which
			// doesn't apply here: this object's Context/BridgeCalls are
			// permanently its own.
			virtual void execute(IVideoDriver* driver = nullptr) override;
			virtual void beginRecording() override;
			virtual void waitForCompletion() override;
			virtual IDeferredContext* getDeferredContextControl() override { return this; }

			// No own render target: this context records command lists that execute against the
			// immediate driver's context, so it reports the interface's "none created" values.
			virtual core::dimension2d<u32> getRecordingSize() const override { return core::dimension2d<u32>(0, 0); }
			virtual ITexture* getRenderTarget() const override { return nullptr; }

			// Recording into a deferred context's own deferred context
			// isn't a supported nesting -- fail loudly rather than silently
			// constructing something half-working.
			virtual IVideoDriver* createDeferredContext() override;

			// Same reasoning as getRendererFor() below -- this object's own table is never populated.
			virtual IVertexDescriptor* getVertexDescriptor(u32 id) const override
			{
				return ImmediateDriver->getVertexDescriptor(id);
			}
			virtual IVertexDescriptor* getVertexDescriptor(const core::stringc& pName) const override
			{
				return ImmediateDriver->getVertexDescriptor(pName);
			}
			virtual u32 getVertexDescriptorCount() const override
			{
				return ImmediateDriver->getVertexDescriptorCount();
			}
			virtual IVertexDescriptor* addVertexDescriptor(const core::stringc& pName) override
			{
				return ImmediateDriver->addVertexDescriptor(pName);
			}

			//! Tile mappings only exist on the immediate context: call these from its thread.
			virtual ITilePool* createTilePool(u32 tileCount) override { return ImmediateDriver->createTilePool(tileCount); }
			virtual ITexture* addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, u32 mipLevels = 0, u32 arraySlices = 1, bool isRenderTarget = false) override
			{
				return ImmediateDriver->addTiledTexture(size, name, format, mipLevels, arraySlices, isRenderTarget);
			}

			virtual void setAnisotropyLimit(u8 limit) override { ImmediateDriver->setAnisotropyLimit(limit); }
			virtual u8 getAnisotropyLimit() const override { return ImmediateDriver->getAnisotropyLimit(); }

			//! Refused: the swapchain belongs to the immediate driver.
			virtual bool setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space) override { return false; }
			virtual E_SWAPCHAIN_COLOR_SPACE getSwapchainColorSpace() const override { return ImmediateDriver->getSwapchainColorSpace(); }
			virtual bool getDisplayColorInfo(SDisplayColorInfo& out) const override { return ImmediateDriver->getDisplayColorInfo(out); }
			virtual bool setVsync(bool enabled) override { return false; }
			virtual bool getVsync() const override { return ImmediateDriver->getVsync(); }
			virtual bool setMaxFrameLatency(u32 frames) override { return false; }
			virtual void waitForNextFrame() override {}
			virtual bool setHDRMetadata(const SHDRMetadata& metadata) override { return false; }
			virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const override { return ImmediateDriver->getVideoMemoryInfo(out); }
			// The copies are submitted on their own, between two scenes of the immediate driver.
			virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, SSharedTexture& out) override { return 0; }
			virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) override { return 0; }
			virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) override { return 0; }
			virtual u64 receiveSharedTexture(ITexture* texture, u64 after) override { return 0; }

			//! Refused: readbacks are fetched on the immediate driver, the recording has to be executed first.
			virtual bool tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait = false) override;

			//! Refused: the commands recorded here have no place on the GPU yet.
			virtual u64 insertFence() override { return CNullDriver::insertFence(); }
			virtual bool isTicketDone(u64 ticket) override { return CNullDriver::isTicketDone(ticket); }
			virtual bool waitForTicket(u64 ticket) override { return CNullDriver::waitForTicket(ticket); }
			virtual bool beginQueue(E_GPU_QUEUE queue) override { return CNullDriver::beginQueue(queue); }
			virtual u64 endQueue() override { return CNullDriver::endQueue(); }

			// Same table as getRendererFor() below -- this object's own count is always 0.
			virtual u32 getMaterialRendererCount() const override
			{
				return ImmediateDriver->getMaterialRendererCount();
			}
			virtual IMaterialRenderer* getMaterialRenderer(u32 idx) override
			{
				return ImmediateDriver->getMaterialRenderer(idx);
			}
			virtual const char* getMaterialRendererName(u32 idx) const override
			{
				return ImmediateDriver->getMaterialRendererName(idx);
			}

			// Registration must land in the SAME table getRendererFor() reads, or a material created
			// while recording gets an index only valid here and resolves to a different renderer.
			virtual s32 addMaterialRenderer(IMaterialRenderer* renderer, const char* name = 0) override
			{
				return ImmediateDriver->addMaterialRenderer(renderer, name);
			}
			virtual IGPUProgrammingServices* getGPUProgrammingServices() override
			{
				return ImmediateDriver->getGPUProgrammingServices();
			}
			virtual SShaderCompileStatistics getShaderCompileStatistics() const override { return ImmediateDriver->getShaderCompileStatistics(); }

		protected:
			// Redirect to the immediate driver's authoritative table
			// instead of this object's own (never populated) one.
			virtual IMaterialRenderer* getRendererFor(u32 materialType) override
			{
				return ImmediateDriver->getMaterialRenderer(materialType);
			}
			virtual std::atomic<const CD3D11Driver*>& materialOwner() override
			{
				return ImmediateDriver->MaterialOwner;
			}

		private:
			CD3D11Driver* ImmediateDriver;
			ID3D11Query* CompletionQuery;
			bool WarnedReadInRecording = false;
			void createCompletionQuery();
		};
	}
}
#endif // _IRR_COMPILE_WITH_DIRECT3D_11_
#endif