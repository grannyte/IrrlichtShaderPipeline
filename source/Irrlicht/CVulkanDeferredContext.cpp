// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h
// See CVulkanDeferredContext.h for the architecture and the threading contract.

#include "CVulkanDeferredContext.h"
#ifdef _IRR_COMPILE_WITH_VULKAN_

#include "CVulkanTexture.h"
#include "CVulkanOcclusionQuery.h"
#include "os.h"

namespace irr
{
	namespace video
	{
		// The CVulkanDriver base constructor stores the parameters, the file system and the window
		// size and builds the EVT_STANDARD input state; nothing touches the loader or a device until
		// initDriver(), which this context never calls. Everything device-side is copied from
		// `immediate` below.
		CVulkanDeferredContext::CVulkanDeferredContext(CVulkanDriver* immediate)
			: CVulkanDriver(immediate->Params, immediate->FileSystem, (HWND)0)
			, ImmediateDriver(immediate)
		{
			if (!immediate->Context.Device)
			{
				os::Printer::log("CVulkanDeferredContext: the immediate driver has no device", ELL_ERROR);
				return;
			}

			// Borrowed handles and capability flags: one SVulkanContext copy is the whole "device"
			// of this context. The destructor of CVulkanDriver skips every owner-side teardown when
			// OwnsDevice is false, and every lookup/creation that must reach the owner's tables goes
			// through ResourceOwner.
			OwnsDevice = false;
			ResourceOwner = immediate;
			Context = immediate->Context;
			SamplePositionCounts = immediate->SamplePositionCounts;
			ViewSupport = immediate->ViewSupport;
			ShadingRateTileSize = immediate->ShadingRateTileSize;
			DepthFormat = immediate->DepthFormat;
			SwapchainFormat = immediate->SwapchainFormat;
			HasGeometryShader = immediate->HasGeometryShader;
			HasPreciseOcclusionQuery = immediate->HasPreciseOcclusionQuery;
			TransformFeedbackEnabled = immediate->TransformFeedbackEnabled;
			// The compute half is shared: what a dispatch needs per recording is in the frame slots
			// and in this driver's constants. The queries are this context's own.
			Compute = immediate->Compute;
			if (immediate->Occlusion && immediate->Occlusion->isValid())
			{
				Occlusion = new CVulkanOcclusionQuery(Context);
				if (Occlusion->create())
					Occlusion->setPreciseCounts(HasPreciseOcclusionQuery);
			}
			NullTexture = immediate->NullTexture;
			NullViews = immediate->NullViews;
			MaterialTextureSetLayout = immediate->MaterialTextureSetLayout;
			EmptySetLayout = immediate->EmptySetLayout;
			DriverUniformSetLayout = immediate->DriverUniformSetLayout;
			BuiltInPipelineLayout = immediate->BuiltInPipelineLayout;

			// There is no swapchain image, hence no semaphore for a submission to wait on. One-shot
			// uploads go through the owner's pool, see beginUpload().
			FrameImageWaited = true;

			// Two frame slots of our own, so a recording can be prepared while the previous
			// submission is still executing, same as the owner and as the D3D12 context's ring.
			if (!createFrameContexts())
			{
				os::Printer::log("CVulkanDeferredContext: frame contexts failed", ELL_ERROR);
				return;
			}

			DepthPool = new CVulkanDepthBufferPool(Context, DepthFormat);
			RenderTarget = new CVulkanRenderTarget;

			// The offscreen target, the size of the owner's current target (the swapchain, unless it
			// is mid-pass). Created through the owner so it sits in the shared texture cache, which
			// is the only owner it has: this context never drops it.
			CurrentRenderTargetSize = immediate->CurrentRenderTargetSize;
			if (CurrentRenderTargetSize.Width == 0 || CurrentRenderTargetSize.Height == 0)
				CurrentRenderTargetSize = immediate->ScreenSize;
			Target = immediate->addRenderTargetTexture(CurrentRenderTargetSize,
				"CVulkanDeferredContext_Target", ECF_A8R8G8B8);
			if (!Target)
			{
				os::Printer::log("CVulkanDeferredContext: render target creation failed", ELL_ERROR);
				return;
			}

			Ready = true;
			beginRecording();
			Ready = SceneOpen;
		}

		CVulkanDeferredContext::~CVulkanDeferredContext()
		{
			// A submission still running must not lose its command buffer or descriptor pools;
			// ~CVulkanDriver() then tears down what this object created and nothing of the owner's.
			waitForCompletion();
			if (SceneOpen && Context.Device)
			{
				// A recording that was never executed: close the buffer so the pool reset is legal.
				discardRecording();
			}
			if (Context.Device)
			{
				std::lock_guard<std::mutex> lock(ResourceOwner->BindlessMutex);
				for (u32 i = 0; i < FrameCount; ++i)
					ResourceOwner->BindlessRecorders.erase(Frames[i].CommandBuffer);
			}
			if (NextTarget)
				ImmediateDriver->removeTexture(NextTarget);
			for (size_t i = 0; i < OldTargets.size(); ++i)
				ImmediateDriver->removeTexture(OldTargets[i]);
		}

		bool CVulkanDeferredContext::beginScene(bool, bool, SColor, const SExposedVideoData&, core::rect<s32>*)
		{
			// The recording is already open (constructor/beginRecording()); a scene here has no
			// swapchain image to acquire.
			return Ready;
		}

		bool CVulkanDeferredContext::endScene()
		{
			return Ready;
		}

		void CVulkanDeferredContext::OnResize(const core::dimension2d<u32>& size)
		{
			if (!Ready || size.Width == 0 || size.Height == 0 ||
				size == (NextTarget ? NextTarget : Target)->getSize())
				return;
			if (NextTarget)
				ImmediateDriver->removeTexture(NextTarget);
			NextTarget = nullptr;
			if (size == Target->getSize())
				return;
			NextTarget = ImmediateDriver->addRenderTargetTexture(size, "CVulkanDeferredContext_Target",
				ECF_A8R8G8B8);
			if (!NextTarget)
				os::Printer::log("CVulkanDeferredContext::OnResize: render target creation failed, "
					"keeping the current one", ELL_ERROR);
		}

		void CVulkanDeferredContext::finishPass()
		{
			releaseStreamOutputTarget();
			endPredicatedDraws();
			endRendering();
			unbindRenderTarget();
			// As every texture: what is recorded next, wherever, finds it in the sampled layout.
			readyBindless(Frames[CurrentFrameIndex].CommandBuffer, false);
			endDebugEvents();
		}

		void CVulkanDeferredContext::discardRecording()
		{
			finishPass();
			vk::EndCommandBuffer(Frames[CurrentFrameIndex].CommandBuffer);
			SceneOpen = false;
			if (DepthPool)
				DepthPool->forgetLayouts();
			finishRecordedRayScenes(false);
			// Its queries never reach the GPU: nothing may wait for them.
			if (Occlusion)
				Occlusion->cancelPending(RecordSerial);
		}

		bool CVulkanDeferredContext::setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
			bool clearZBuffer, SColor color, video::ITexture* depthStencil)
		{
			// "The frame buffer" of this context is its own target, never the owner's swapchain.
			if (texture && texture != Target)
				return CVulkanDriver::setRenderTarget(texture, clearBackBuffer, clearZBuffer, color, depthStencil);
			if (!SceneOpen)
			{
				os::Printer::log("CVulkanDeferredContext::setRenderTarget: no recording is open", ELL_WARNING);
				return false;
			}
			return bindOwnTarget(clearBackBuffer, clearZBuffer, color);
		}

		bool CVulkanDeferredContext::bindOwnTarget(bool clearColor, bool clearDepth, SColor color)
		{
			SVulkanPass pass;
			if (!describeTargets(pass, &Target, 1, nullptr))
				return false;
			if (clearColor)
				pass.Color[0].clear(SColorf(color));
			pass.Depth.Clear = pass.ClearStencil = clearDepth;
			return bindPass(pass);
		}

		bool CVulkanDeferredContext::tryReadTexture(ITexture*, u32, void*, u32, bool)
		{
			if (!WarnedReadInRecording)
				os::Printer::log("CVulkanDeferredContext::tryReadTexture: a readback is fetched on the immediate driver", ELL_WARNING);
			WarnedReadInRecording = true;
			return false;
		}

		IVideoDriver* CVulkanDeferredContext::createDeferredContext()
		{
			os::Printer::log("CVulkanDeferredContext::createDeferredContext: nesting deferred contexts "
				"is not supported, create it from the immediate driver", ELL_ERROR);
			return nullptr;
		}

		bool CVulkanDeferredContext::prepareRecordingState()
		{
			RenderTargetActive = false;
			RenderTarget->reset();
			// A recording always starts from an opaque black target, as the D3D12 context's does.
			if (bindOwnTarget(true, true, SColor(255, 0, 0, 0)))
				return true;
			os::Printer::log("CVulkanDeferredContext: could not bind the render target", ELL_ERROR);
			return false;
		}

		void CVulkanDeferredContext::beginRecording()
		{
			if (!Ready)
				return;
			if (SceneOpen)
			{
				os::Printer::log("CVulkanDeferredContext::beginRecording: the previous recording was "
					"not executed, discarding it", ELL_WARNING);
				discardRecording();
			}
			if (NextTarget)
			{
				// The old one stays in the cache until execute(), which runs on the owner's thread.
				OldTargets.push_back(Target);
				Target = NextTarget;
				NextTarget = nullptr;
				ScreenSize = Target->getSize();
			}

			CurrentFrameIndex = (CurrentFrameIndex + 1) % FrameCount;
			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			// Same per-slot reset as CVulkanDriver::beginScene(), minus the swapchain: the fence
			// proves the GPU is done with everything this slot recorded two executes ago. A slot whose
			// recording was discarded has nothing to wait for; execute() resets the fence.
			if (Submitted[CurrentFrameIndex])
				vk::WaitForFences(Context.Device, 1, &frame.Fence, VK_TRUE, UINT64_MAX);
			Submitted[CurrentFrameIndex] = false;
			resetFrameContext(frame);

			VkCommandBufferBeginInfo begin = {};
			begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
			if (vulkanFailed("CVulkanDeferredContext: vkBeginCommandBuffer",
				vk::BeginCommandBuffer(frame.CommandBuffer, &begin)))
				return;
			{
				std::lock_guard<std::mutex> lock(ResourceOwner->BindlessMutex);
				ResourceOwner->BindlessRecorders.insert(frame.CommandBuffer);
			}
			BindlessRead = false;

			SceneOpen = true;
			Recording = std::make_shared<std::atomic<u64>>(0);
			RenderingActive = false;
			if (!prepareRecordingState())
			{
				vk::EndCommandBuffer(frame.CommandBuffer);
				SceneOpen = false;
			}
			// An idle recording holds back nobody's deferred destruction: it only references its own
			// target so far. The first draw or copy announces it again (see bindPass()
			// and bindDrawState()).
			closeRecording(this);
		}

		void CVulkanDeferredContext::execute(IVideoDriver*)
		{
			if (!Ready || !SceneOpen)
			{
				os::Printer::log("CVulkanDeferredContext::execute: nothing recorded (call "
					"beginRecording() after each execute())", ELL_WARNING);
				return;
			}

			SVulkanFrameContext& frame = Frames[CurrentFrameIndex];

			// Close the pass and hand the target over in the sampled layout: the owner draws it next.
			finishPass();
			if (vulkanFailed("CVulkanDeferredContext: vkEndCommandBuffer",
				vk::EndCommandBuffer(frame.CommandBuffer)))
			{
				SceneOpen = false;
				finishRecordedRayScenes(false);
				if (Occlusion)
					Occlusion->cancelPending(RecordSerial);
				closeRecording(this);
				return;
			}

			// The recording executes here, after everything the immediate driver was told before this
			// call: what its open frame has so far goes first. The recording expects every texture in the
			// sampled layout, and may start a transient target on the memory of one that is bound there.
			ImmediateDriver->followScene();
			ImmediateDriver->restRenderTarget();
			if (BindlessRead)
				if (const VkCommandBuffer before = ImmediateDriver->beginOrdered())
				{
					ImmediateDriver->readyBindless(before, false);
					ImmediateDriver->endOrdered(before);
				}
			ImmediateDriver->submitOpenFrame(VK_NULL_HANDLE);
			// What the recording uses is not known here, so it waits for all of the compute queue.
			ImmediateDriver->submitCompute();
			drainRetired(this, frame.Retired);
			frame.RecordSerial = RecordSerial++;

			VkSubmitInfo submit = {};
			submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			submit.commandBufferCount = 1;
			submit.pCommandBuffers = &frame.CommandBuffer;

			// The owner's frame and this submission are ordered by the queue, and
			// the target is only ever read by a frame recorded after execute() returned. The lock
			// is the owner's; the queue is shared with its endScene() and every upload.
			vk::ResetFences(Context.Device, 1, &frame.Fence);
			{
				std::lock_guard<std::mutex> queueLock(ResourceOwner->QueueMutex);
				if (!vulkanFailed("CVulkanDeferredContext: vkQueueSubmit",
					ImmediateDriver->submitGraphics(submit, ImmediateDriver->ComputeSerial, frame.Fence)))
					Submitted[CurrentFrameIndex] = true;
			}
			finishRecordedRayScenes(Submitted[CurrentFrameIndex]);
			closeRecording(this);
			SceneOpen = false;
			if (Submitted[CurrentFrameIndex] && Recording.use_count() > 1)
			{
				// A readback waits for this recording. The fence of an upload submitted now covers it, and
				// unlike the one of the slot it may be asked for from another thread.
				SVulkanTicket ticket;
				if (VkCommandBuffer after = ImmediateDriver->beginUpload())
					ImmediateDriver->endUpload(after, nullptr, &ticket);
				*Recording = ticket.Upload;
			}
			if (!Submitted[CurrentFrameIndex] && Occlusion)
				Occlusion->cancelPending(frame.RecordSerial);

			for (size_t i = 0; i < OldTargets.size(); ++i)
				ImmediateDriver->removeTexture(OldTargets[i]);
			OldTargets.clear();
		}

		void CVulkanDeferredContext::waitForCompletion()
		{
			if (!Context.Device)
				return;
			for (u32 i = 0; i < FrameCount; ++i)
			{
				if (!Submitted[i])
					continue;
				vk::WaitForFences(Context.Device, 1, &Frames[i].Fence, VK_TRUE, UINT64_MAX);
				// Stays signalled until beginRecording() reuses the slot; nothing left to wait for.
				Submitted[i] = false;
			}
		}
	}
}
#endif // _IRR_COMPILE_WITH_VULKAN_
