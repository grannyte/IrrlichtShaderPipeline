// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// D3D12 video driver: device/queue/swapchain/heaps/sync, buffer and texture
// management, pipeline state construction, and scene drawing.

#include "CD3D12Driver.h"
#include "C2DPrimitiveList.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <cmath>
#include <cstdlib>
#include <set>
#include <mutex>
#include "CAttributes.h"
#include "CVertexDescriptor.h"
#include "CD3D12DeferredContext.h"
#include "CD3D12AccelerationStructure.h"
#include "CImage.h"
#include "CColorConverter.h"
#include "IImageLoader.h"
#include "IImageWriter.h"
#include "IWriteFile.h"
#include "CMeshManipulator.h"
#include "coreutil.h"
#include "CDriverProfile.h"
#include "CFxcCompiler.h"
#include "CDXGIFormats.h"
#include "CDXGISwapchainColorSpace.h"
#include "CDXGIVideoMemory.h"
#include "HDROutput.h"
#include "BindlessShaderInclude.h"

namespace irr
{
	namespace video
	{
		namespace profile
		{
			std::atomic<bool> Enabled{ false };
			SAtomicCounters Counters{};
			static thread_local u64 ThreadBlockedNs = 0;

			void addThreadBlocked(u64 ns) { ThreadBlockedNs += ns; }
		}

		void IRRCALLCONV setDriverProfiling(bool enable) { profile::Enabled.store(enable, std::memory_order_relaxed); }
		bool IRRCALLCONV isDriverProfiling() { return profile::on(); }
		u64 IRRCALLCONV getThreadDriverBlockedNs() { return profile::ThreadBlockedNs; }

		void IRRCALLCONV getDriverProfileCounters(SDriverProfileCounters& out)
		{
			const profile::SAtomicCounters& c = profile::Counters;
			auto get = [](const std::atomic<u64>& v) { return v.load(std::memory_order_relaxed); };
			for (u32 i = 0; i < EDSS_COUNT; ++i)
			{
				out.SyncCount[i] = get(c.SyncCount[i]);
				out.SyncWaitNs[i] = get(c.SyncWaitNs[i]);
			}
			out.SyncWaitMaxNs = get(c.SyncWaitMaxNs);
			out.UploadLockWaits = get(c.UploadLockWaits);
			out.UploadLockWaitNs = get(c.UploadLockWaitNs);
			out.UploadLockWaitMaxNs = get(c.UploadLockWaitMaxNs);
			out.ComputeFenceWaits = get(c.ComputeFenceWaits);
			out.ComputeFenceWaitNs = get(c.ComputeFenceWaitNs);
			out.PsoMisses = get(c.PsoMisses);
			out.PsoCreateNs = get(c.PsoCreateNs);
			out.PsoCreateMaxNs = get(c.PsoCreateMaxNs);
			out.Barriers = get(c.Barriers);
			out.SrvTables = get(c.SrvTables);
			out.Draws = get(c.Draws);
			out.BindDrawStateNs = get(c.BindDrawStateNs);
			out.DynamicUploads = get(c.DynamicUploads);
			out.DynamicUploadBytes = get(c.DynamicUploadBytes);
			out.FrameWaits = get(c.FrameWaits);
			out.FrameWaitNs = get(c.FrameWaitNs);
			out.PendingFlushes = get(c.PendingFlushes);
			out.AsyncReadbacks = get(c.AsyncReadbacks);
			out.ShadowCopies = get(c.ShadowCopies);
			out.ShadowCopyBytes = get(c.ShadowCopyBytes);
			out.PresentCalls = get(c.PresentCalls);
			out.PresentNs = get(c.PresentNs);
			out.PresentMaxNs = get(c.PresentMaxNs);
			out.PresentLong = get(c.PresentLong);
			out.PresentLongNs = get(c.PresentLongNs);
			out.PresentLongGpuBehind = get(c.PresentLongGpuBehind);
			out.PresentLongGpuBehindNs = get(c.PresentLongGpuBehindNs);
			out.PresentLongGpuDone = get(c.PresentLongGpuDone);
			out.PresentLongGpuDoneNs = get(c.PresentLongGpuDoneNs);
			out.ComputeGpuLists = get(c.ComputeGpuLists);
			out.ComputeGpuNs = get(c.ComputeGpuNs);
			out.ComputeGpuMaxNs = get(c.ComputeGpuMaxNs);
			out.ComputeGpuLongLists = get(c.ComputeGpuLongLists);
			out.ComputeGpuUntimed = get(c.ComputeGpuUntimed);
			out.FrameGpuTimed = get(c.FrameGpuTimed);
			out.FrameGpuNs = get(c.FrameGpuNs);
			out.FrameGpuMaxNs = get(c.FrameGpuMaxNs);
		}

		static std::atomic<bool> DynamicStreamShadow{ true };
		void IRRCALLCONV setDynamicStreamShadow(bool enable) { DynamicStreamShadow.store(enable, std::memory_order_relaxed); }
		bool IRRCALLCONV isDynamicStreamShadow() { return DynamicStreamShadow.load(std::memory_order_relaxed); }

		// Declared this way (no #include of the CImageLoaderXXX.h headers) for the same
		// reason as CNullDriver.cpp: CImageLoaderDDS.h, for example, defines its endianness
		// functions (DDSLittleLong etc.) directly in the header without "inline", so a second
		// #include of that header in another translation unit causes an LNK2005 (symbol
		// already defined in CImageLoaderDDS.obj) -- the factories (defined in their own
		// .cpp) avoid the problem.
		IImageLoader* createImageLoaderBMP();
		IImageLoader* createImageLoaderJPG();
		IImageLoader* createImageLoaderTGA();
		IImageLoader* createImageLoaderPSD();
		IImageLoader* createImageLoaderDDS();
		IImageLoader* createImageLoaderPCX();
		IImageLoader* createImageLoaderPNG();
		IImageLoader* createImageLoaderWAL();
		IImageLoader* createImageLoaderHalfLife();
		IImageLoader* createImageLoaderLMP();
		IImageLoader* createImageLoaderPPM();
		IImageLoader* createImageLoaderRGB();
		IImageWriter* createImageWriterBMP();
		IImageWriter* createImageWriterJPG();
		IImageWriter* createImageWriterTGA();
		IImageWriter* createImageWriterPSD();
		IImageWriter* createImageWriterPCX();
		IImageWriter* createImageWriterPNG();
		IImageWriter* createImageWriterPPM();

		CD3D12Driver::CD3D12Driver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window, CD3D12Driver* sharedResources)
			// CNullDriver handles all of the common groundwork: FileSystem (grab), MeshManipulator,
			// DriverAttributes, the 12 image loaders / 7 writers, the standard vertex descriptors,
			// ViewPort = screen size, setFog(), and the default texture creation flags
			// (ETCF_OPTIMIZED_FOR_QUALITY + ETCF_CREATE_MIP_MAPS). None of this is redone here --
			// that was exactly the duplication that inheriting from CNullDriverCommon used to
			// force.
			: CNullDriver(io, params.WindowSize)
			, Params(params)
			, ResourceOwner(sharedResources ? sharedResources->ResourceOwner : this)
			, RTVHeap(sharedResources ? sharedResources->OwnedRTVHeap : OwnedRTVHeap)
			, DSVHeap(sharedResources ? sharedResources->OwnedDSVHeap : OwnedDSVHeap)
			, CBVSRVUAVHeap(sharedResources ? sharedResources->OwnedCBVSRVUAVHeap : OwnedCBVSRVUAVHeap)
			, UploadAllocator(sharedResources ? sharedResources->OwnedUploadAllocator : OwnedUploadAllocator)
			, UploadCommandList(sharedResources ? sharedResources->OwnedUploadCommandList : OwnedUploadCommandList)
			, UploadInProgress(sharedResources ? sharedResources->OwnedUploadInProgress : OwnedUploadInProgress)
			, UploadFence(sharedResources ? sharedResources->OwnedUploadFence : OwnedUploadFence)
			, UploadFenceValue(sharedResources ? sharedResources->OwnedUploadFenceValue : OwnedUploadFenceValue)
			, UploadFenceEvent(sharedResources ? sharedResources->OwnedUploadFenceEvent : OwnedUploadFenceEvent)
			, UploadMutex(sharedResources ? sharedResources->OwnedUploadMutex : OwnedUploadMutex)
		{
#ifdef _DEBUG
			setDebugName("CD3D12Driver");
#endif
			WindowSize = params.WindowSize;
			CurrentRenderTargetSize = WindowSize;
			if (sharedResources)
			{
				FeatureOptions = sharedResources->FeatureOptions; // same device, and draws depend on it
				FeatureOptions2 = sharedResources->FeatureOptions2;
				ShadingRates = sharedResources->ShadingRates;
				ShadingRateTileSize = sharedResources->ShadingRateTileSize;
				SamplePositionCounts = sharedResources->SamplePositionCounts;
				Dxil = sharedResources->Dxil;
				HasMeshShaders = sharedResources->HasMeshShaders;
				HasRayQuery = sharedResources->HasRayQuery;
				FeatureOptions3 = sharedResources->FeatureOptions3;
				ViewSupport = sharedResources->ViewSupport;
			}

			// Initial "back buffer" state (1 target, swap chain format) -- see
			// CurrentRTVCount/CurrentRTVFormats.
			CurrentRTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;

			// Three user clip planes, same bounds as CD3D11Driver.
			ClipPlanes.push_back(core::plane3df());
			ClipPlanes.push_back(core::plane3df());
			ClipPlanes.push_back(core::plane3df());
		}

		const std::shared_ptr<CLiveDeviceObjects>& getLiveObjects(const CD3D12Driver* driver)
		{
			return driver->getLiveObjects();
		}

		CD3D12Driver::~CD3D12Driver()
		{
			if (DirectQueue && Fence)
			{
				// Wait for the GPU to finish before destroying anything.
				UINT64 finalValue = signalFence();
				if (Fence->GetCompletedValue() < finalValue)
				{
					Fence->SetEventOnCompletion(finalValue, FenceEvent);
					::WaitForSingleObject(FenceEvent, INFINITE);
				}
			}
			if (Async.Queue)
				waitStreamLocked(Async, ComputeFenceValue); // signalFence() submitted it all
			PipelineLibrary.shutdown(); // does nothing on a deferred context, which never opened its own
			// Only after the wait: the slot's next holder continues from FenceValue.
			if (ResourceOwner != this)
				ResourceOwner->releaseRecorderSlot(RecorderSlot, FenceValue);
			// CRITICAL ORDER. ~CNullDriver() (which runs after this body) calls
			// deleteAllTextures() -- but by then CD3D12Driver's members, including the retire
			// queue, will ALREADY be destroyed (a derived destructor releases its members before
			// the base destructor runs). And ~CD3D12Texture calls exactly
			// Driver->retireResource(). Destroy the textures here, while everything is still alive.
			//
			// This is the same trap the old "if (ResourceOwner == this) removeAllTextures();"
			// used to avoid -- it must not be lost when moving to CNullDriver.
			// deleteAllTextures() is a no-op for a deferred context (its cache stays empty, it
			// delegates everything to the immediate driver).
			removeAllGpuTimers();
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				setPixelUAV(i, nullptr, nullptr, "");
			CD3D12Driver::unbindComputeResources();
			unbindGraphicsBuffers();
			clearOutputs();

			deleteAllTextures();
			NullTexture = nullptr;
			// What the application still holds: it may well be dropped after this driver.
			LiveObjects->releaseAll();

			// The GPU is idle (waited for above): no in-flight command list can reference anything
			// anymore -- drain the queue without consulting the fence, which permanently releases
			// the resources the texture destructors just deposited into it.
			drainRetiredResources(true);

			if (FenceEvent)
				::CloseHandle(FenceEvent);

			// UploadFenceEvent is shared with ImmediateDriver for a CD3D12DeferredContext
			// (see its declaration in the .h) -- only close it if this instance actually
			// owns it.
			if (ResourceOwner == this && UploadFenceEvent)
				::CloseHandle(UploadFenceEvent);

			// NativeRenderers owns nothing (see its declaration): the drop() of each
			// IMaterialRenderer, of the vertex descriptors, of the image loaders/writers,
			// of the mesh manipulator, and of DriverAttributes is done by ~CNullDriver().
			NativeRenderers.clear();
		}

		// ============================== Phase 1: foundation ==============================

		bool CD3D12Driver::initDriver(HWND hwnd)
		{
			if (!createDeviceAndQueue())
				return false;

			DXGI_ADAPTER_DESC1 adapterDesc = {};
			Adapter->GetDesc1(&adapterDesc);
			PipelineLibrary.init(Device.Get(), adapterDesc, Params.ReadOnlyShaderCache ? io::path() : Params.PipelineCacheDirectory);
			ShaderCache.init(Params.PipelineCacheDirectory, Params.VerifyShaderCache, Params.ReadOnlyShaderCache);

			if (!createDescriptorHeaps())
				return false;

			chooseBackBufferSamples();
			if (!createSwapChain(hwnd, WindowSize, Params.ColorSpace))
				return false;

			ExposedData.D3D12.D3DDev12 = Device.Get();
			ExposedData.D3D12.HWnd = hwnd;

			updateRenderTargetViews();

			// The 4 standard descriptors ("standard"/"2tcoords"/"tangents"/"standardcolorf",
			// in that order -- every mesh loader in the engine indexes into them) are the ones
			// from CNullDriver::createVertexDescriptors(), same as on CD3D11Driver.
			createVertexDescriptors();

			if (!createDepthStencilBuffer(WindowSize.Width, WindowSize.Height))
			{
				os::Printer::log("CD3D12Driver: createDepthStencilBuffer a echoue"
					" (zBuffer ne sera pas disponible)", ELL_WARNING);
				// Not fatal: continue without a depth buffer rather than failing the whole
				// initialization, but beginScene(zBuffer=true) will have no real effect.
			}

			if (!createRootSignature())
			{
				os::Printer::log("CD3D12Driver: createRootSignature a echoue", ELL_ERROR);
				return false; // fatal: without a root signature, no PSO can be created (phase 4+)
			}

			if (!createComputeRootSignature())
			{
				os::Printer::log("CD3D12Driver: createComputeRootSignature a echoue"
					" (addComputeShader()/dispatchComputeShader() ne fonctionneront pas)", ELL_WARNING);
				// Not fatal: the graphics pipeline doesn't depend on it, see getOrCreateComputePSO()
				// which returns nullptr cleanly if ComputeRootSignature is absent.
			}

			if (!createMipGenPipeline())
			{
				os::Printer::log("CD3D12Driver: createMipGenPipeline a echoue"
					" (ETCF_CREATE_MIP_MAPS/regenerateMipMapLevels() ne produiront qu'une seule mip level)", ELL_WARNING);
				// Not fatal: CD3D12Texture::generateMips() checks getOrCreateMipGenPSO()
				// and just logs a warning if the dedicated pipeline isn't available.
			}

			// Same default values as CNullDriver::CNullDriver() -- without this,
			// getTextureCreationFlag(ETCF_CREATE_MIP_MAPS) would default to false and no
			// texture load would ever request a mipmap chain.
			setTextureCreationFlag(video::ETCF_OPTIMIZED_FOR_QUALITY, true);
			setTextureCreationFlag(video::ETCF_CREATE_MIP_MAPS, true);

			if (!createBuiltInMaterialRenderers())
			{
				os::Printer::log("CD3D12Driver: createBuiltInMaterialRenderers a echoue", ELL_ERROR);
				return false; // fatal: without the registry, buildPSOKeyFromMaterial()/choosePixelShaderForMaterial() can't resolve anything
			}

			if (!createFrameDrawResources())
			{
				os::Printer::log("CD3D12Driver: createFrameDrawResources a echoue", ELL_ERROR);
				return false; // fatal: without the constant ring/shader-visible SRV heap, drawMeshBuffer() can't bind anything
			}

			HRESULT hr = Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
				Frames[0].CommandAllocator.Get(), nullptr, IID_PPV_ARGS(&CommandList));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommandList a echoue", ELL_ERROR);
				return false;
			}
			CommandList.As(&CommandList5);
			CommandList.As(&CommandList6);
			CommandList->Close();

			hr = Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&UploadAllocator));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommandAllocator (upload) a echoue", ELL_ERROR);
				return false;
			}
			hr = Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
				UploadAllocator.Get(), nullptr, IID_PPV_ARGS(&UploadCommandList));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommandList (upload) a echoue", ELL_ERROR);
				return false;
			}
			UploadCommandList->Close();

			hr = Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&Fence));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateFence a echoue", ELL_ERROR);
				return false;
			}
			FenceEvent = ::CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (!FenceEvent)
			{
				os::Printer::log("CD3D12Driver: CreateEvent a echoue", ELL_ERROR);
				return false;
			}

			// Fence dedicated to endUploadAndWait(), distinct from Fence/FenceEvent above (see its
			// declaration in the .h for the reason: shared with the CD3D12DeferredContext
			// instances, unlike Fence/FenceEvent which stay private to each instance).
			hr = Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&UploadFence));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateFence (upload) a echoue", ELL_ERROR);
				return false;
			}
			Direct.Queue = DirectQueue.Get();
			Direct.Fence = UploadFence.Get();
			Direct.FenceValue = &UploadFenceValue;
			UploadFenceEvent = ::CreateEvent(nullptr, FALSE, FALSE, nullptr);
			if (!UploadFenceEvent)
			{
				os::Printer::log("CD3D12Driver: CreateEvent (upload) a echoue", ELL_ERROR);
				return false;
			}

			// Must come after Fence/FenceEvent/UploadCommandList: createNullTexture() goes through
			// CD3D12Texture::lock()/unlock(), which call beginUpload()/endUploadAndWait().
			if (!createNullTexture())
			{
				os::Printer::log("CD3D12Driver: createNullTexture a echoue"
					" (drawMeshBuffer() sur un materiau sans texture produira un handle SRV nul)", ELL_WARNING);
				// Not fatal: see allocateSRVTableSlot(), which logs its own warning and
				// binds nothing rather than dereferencing a null pointer.
			}

			if (!createStreamOutputResources())
			{
				os::Printer::log("CD3D12Driver: createStreamOutputResources a echoue"
					" (setStreamOutputBuffer() echouera, le reste du driver n'est pas affecte)", ELL_WARNING);
				// Not fatal: nothing besides setStreamOutputBuffer() (Milestone B) depends on
				// StreamOutputCounter/StreamOutputCounterUpload.
			}

			Name = L"Direct3D 12 (natif)";
			os::Printer::log("CD3D12Driver initialise", core::stringc(Name).c_str(), ELL_INFORMATION);
			return true;
		}

		bool CD3D12Driver::createDeviceAndQueue()
		{
			UINT factoryFlags = 0;
#ifdef _DEBUG
			{
				ComPtr<ID3D12Debug> debugController;
				if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
				{
					debugController->EnableDebugLayer();
					// GPU-Based Validation: the standard debug layer only validates what is
					// submitted (API parameters), not what the GPU actually does during
					// execution -- an illegal GPU access (SRV/UAV/vertex out of bounds, etc.) only
					// surfaces as DXGI_ERROR_DEVICE_REMOVED/DRIVER_INTERNAL_ERROR, with the
					// message "the root cause occurred EARLIER" and no useful call stack. GBV
					// instruments the shaders to detect these accesses at the moment they
					// occur (see SetBreakOnSeverity below), at a significant CPU/GPU cost --
					// reserved for debug builds. It is not compatible with GPU capture tools
					// (VS Graphics Debugger, PIX): their capture layer crashes if it is enabled
					// while their hook DLL is already loaded in the process, so skip it whenever
					// one is detected.
					bool captureToolAttached = GetModuleHandleW(L"DXCaptureReplay.dll") != nullptr
						|| GetModuleHandleW(L"WinPixGpuCapturer.dll") != nullptr;
					ComPtr<ID3D12Debug1> debugController1;
					if (!captureToolAttached && SUCCEEDED(debugController.As(&debugController1)))
						debugController1->SetEnableGPUBasedValidation(TRUE);
				}
				factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
			}
#endif
			HRESULT hr = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&DXGIFactory));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateDXGIFactory2 a echoue", ELL_ERROR);
				return false;
			}

			// Candidate levels, highest first: probing each in turn (ppDevice=nullptr, so no
			// device is actually constructed) tells us the true ceiling for an adapter without
			// paying for a real ID3D12Device, and without hardcoding 11_0 as if it were the max.
			static const D3D_FEATURE_LEVEL candidateLevels[] = {
				D3D_FEATURE_LEVEL_12_2, D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0,
				D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
			};

			auto probe = [](IDXGIAdapter1* adapter, D3D_FEATURE_LEVEL& level)
			{
				for (D3D_FEATURE_LEVEL candidateLevel : candidateLevels)
				{
					if (FAILED(D3D12CreateDevice(adapter, candidateLevel, _uuidof(ID3D12Device), nullptr)))
						continue;
					level = candidateLevel;
					return true;
				}
				return false;
			};

			D3D_FEATURE_LEVEL bestFeatureLevel = D3D_FEATURE_LEVEL_11_0;
			ComPtr<IDXGIAdapter1> candidate;
			if (Params.DisplayAdapter)
			{
				// A specific one, numbered as on D3D11: the plain DXGI order, software adapter included.
				hr = DXGIFactory->EnumAdapters1(Params.DisplayAdapter, &candidate);
				if (FAILED(hr) || !probe(candidate.Get(), bestFeatureLevel))
				{
					os::Printer::log("CD3D12Driver: display adapter missing or without D3D12 support",
						core::stringc(Params.DisplayAdapter).c_str(), ELL_ERROR);
					return false;
				}
				candidate.As(&Adapter);
			}

			// Otherwise the hardware adapter with the most dedicated VRAM that supports at least
			// D3D_FEATURE_LEVEL_11_0, remembering the highest level each one actually offers.
			SIZE_T bestVRAM = 0;
			for (UINT i = 0; !Params.DisplayAdapter && DXGIFactory->EnumAdapterByGpuPreference(i,
				DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate)) != DXGI_ERROR_NOT_FOUND; ++i)
			{
				DXGI_ADAPTER_DESC1 desc;
				candidate->GetDesc1(&desc);
				D3D_FEATURE_LEVEL supportedLevel = D3D_FEATURE_LEVEL_11_0;
				if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || !probe(candidate.Get(), supportedLevel))
					continue;

				// An integrated GPU may report no dedicated memory at all.
				if (!Adapter || desc.DedicatedVideoMemory > bestVRAM)
				{
					bestVRAM = desc.DedicatedVideoMemory;
					bestFeatureLevel = supportedLevel;
					candidate.As(&Adapter);
				}
			}
			if (!Adapter && SUCCEEDED(DXGIFactory->EnumWarpAdapter(IID_PPV_ARGS(&candidate))) &&
				probe(candidate.Get(), bestFeatureLevel))
			{
				os::Printer::log("CD3D12Driver: no hardware adapter supports D3D12, using the software one (WARP)", ELL_WARNING);
				candidate.As(&Adapter);
			}
			if (!Adapter)
			{
				os::Printer::log("CD3D12Driver: aucun adaptateur compatible D3D12 trouve", ELL_ERROR);
				return false;
			}

			hr = D3D12CreateDevice(Adapter.Get(), bestFeatureLevel, IID_PPV_ARGS(&Device));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: D3D12CreateDevice a echoue", ELL_ERROR);
				return false;
			}
			{
				DXGI_ADAPTER_DESC1 adapterDesc = {};
				Adapter->GetDesc1(&adapterDesc);
				os::Printer::log(core::stringc(adapterDesc.Description).c_str(), ELL_INFORMATION);
				switch (adapterDesc.VendorId)
				{
				case 0x1002: VendorName = "Advanced Micro Devices, inc."; break;
				case 0x10DE: VendorName = "NVIDIA Corporation"; break;
				case 0x102B: VendorName = "Matrox Electronic Systems Ltd."; break;
				case 0x121A: VendorName = "3dfx Interactive Inc"; break;
				case 0x5333: VendorName = "S3 Graphics Co., Ltd."; break;
				case 0x8086: VendorName = "Intel Corporation"; break;
				default: VendorName = "Unknown VendorId: "; VendorName += (u32)adapterDesc.VendorId; break;
				}
			}
			if (FAILED(Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &FeatureOptions, sizeof(FeatureOptions))))
				::ZeroMemory(&FeatureOptions, sizeof(FeatureOptions));
			if (FAILED(Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS2, &FeatureOptions2, sizeof(FeatureOptions2))))
				FeatureOptions2 = {};
			if (FeatureOptions2.ProgrammableSamplePositionsTier != D3D12_PROGRAMMABLE_SAMPLE_POSITIONS_TIER_NOT_SUPPORTED)
				SamplePositionCounts = 2 | 4 | 8 | 16;
			D3D12_FEATURE_DATA_D3D12_OPTIONS6 options6 = {};
			if (SUCCEEDED(Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options6, sizeof(options6))) &&
				options6.VariableShadingRateTier != D3D12_VARIABLE_SHADING_RATE_TIER_NOT_SUPPORTED)
				ShadingRates = options6.AdditionalShadingRatesSupported ? 0x7f : 0x0f;
			if (options6.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_2)
				ShadingRateTileSize = options6.ShadingRateImageTileSize;
			DriverAttributes->setAttribute("ShadingRates", (s32)ShadingRates);
			DriverAttributes->setAttribute("ShadingRateTileSize", (s32)ShadingRateTileSize);
			if (FAILED(Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &FeatureOptions3, sizeof(FeatureOptions3))))
				::ZeroMemory(&FeatureOptions3, sizeof(FeatureOptions3));
			// The D3D11.x additions, see doc/d3d11-feature-api.md.
			DriverAttributes->setAttribute("ShaderFloat64", FeatureOptions.DoublePrecisionFloatShaderOps != 0);
			DriverAttributes->setAttribute("ShaderModel", 51);
			if (Params.PreferShaderModel6)
			{
				core::stringc reason;
				Dxil = CD3D12DxilCompiler::probe(Device.Get(), reason);
				if (Dxil.isEnabled())
				{
					DriverAttributes->setAttribute("ShaderInt64", Dxil.Int64);
					DriverAttributes->setAttribute("ShaderInt16", Dxil.Native16Bit);
					DriverAttributes->setAttribute("ShaderModel", (s32)(60 + Dxil.Model - 1));
					os::Printer::log("CD3D12Driver: user shaders compile as shader model 6", core::stringc(Dxil.Model - 1).c_str(), ELL_INFORMATION);
				}
				else
					os::Printer::log("CD3D12Driver: PreferShaderModel6 has no effect, user shaders compile with FXC: ", reason.c_str(), ELL_WARNING);
			}
			D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7 = {};
			HasMeshShaders = Dxil.Model > 5 &&
				SUCCEEDED(Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7))) &&
				options7.MeshShaderTier != D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;
			// SV_ViewID came with shader model 6.1.
			SViewSupport views;
			if (FeatureOptions3.ViewInstancingTier != D3D12_VIEW_INSTANCING_TIER_NOT_SUPPORTED && Dxil.Model > 1)
				views = { D3D12_MAX_VIEW_INSTANCE_COUNT, true, true };
			setViewSupport(views);
			D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5 = {};
			HasRayQuery = Dxil.Model > 5 &&
				SUCCEEDED(Device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))) &&
				options5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
			DriverAttributes->setAttribute("MaxRayRecursion", HasRayQuery ? D3D12_RAYTRACING_MAX_DECLARABLE_TRACE_RECURSION_DEPTH : 0);
			RaySizes = std::make_shared<SD3D12RaySizes>();
			DriverAttributes->setAttribute("LogicOpOnUnorm", FeatureOptions.OutputMergerLogicOp != 0 &&
				formatSupportsLogicOp(DXGI_FORMAT_R8G8B8A8_UNORM));
			DriverAttributes->setAttribute("TiledResourcesTier", (s32)FeatureOptions.TiledResourcesTier);
			DriverAttributes->setAttribute("ConservativeRasterizationTier", (s32)FeatureOptions.ConservativeRasterizationTier);

#ifdef _DEBUG
			// EnableDebugLayer() alone only sends its messages to OutputDebugString: they
			// never reach the engine log (os::Printer) and can't be correlated to the
			// passes that trigger them. InfoQueue makes them actionable: break in the debugger
			// ON the offending draw (the call stack then points directly at the pass), instead of
			// a wall of text with no context.
			{
				ComPtr<ID3D12InfoQueue> infoQueue;
				if (SUCCEEDED(Device.As(&infoQueue)))
				{
					// IRR_D3D12_NO_BREAK in the environment keeps the process alive on an error so
					// the message reaches the log (through logD3D12Failure()) when no debugger is
					// attached; the default breaks, which is what a debugging session wants.
					const bool breakOnError = std::getenv("IRR_D3D12_NO_BREAK") == 0;
					infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, breakOnError ? TRUE : FALSE);
					infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, breakOnError ? TRUE : FALSE);

					// The suboptimal clear-value warnings (#820/#821) are emitted by EVERY
					// post-process pass every frame (about thirty of them): purely a perf concern, they
					// would drown out any genuinely interesting message.
					D3D12_MESSAGE_ID ignored[] = {
						D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
						D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE,
					};
					D3D12_INFO_QUEUE_FILTER filter = {};
					filter.DenyList.NumIDs = _countof(ignored);
					filter.DenyList.pIDList = ignored;
					infoQueue->AddStorageFilterEntries(&filter);
				}
			}
#endif

			D3D12_COMMAND_QUEUE_DESC queueDesc = {};
			queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
			queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
			hr = Device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&DirectQueue));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommandQueue a echoue", ELL_ERROR);
				return false;
			}

			ComPtr<IDXGIFactory5> factory5;
			if (SUCCEEDED(DXGIFactory.As(&factory5)))
			{
				BOOL allowTearing = FALSE;
				if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
					&allowTearing, sizeof(allowTearing))))
					TearingSupported = (allowTearing == TRUE);
			}

			for (auto& frame : Frames)
			{
				hr = Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
					IID_PPV_ARGS(&frame.CommandAllocator));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: CreateCommandAllocator a echoue", ELL_ERROR);
					return false;
				}
			}

			return true;
		}

		bool CD3D12Driver::createDescriptorHeaps()
		{
			// These heaps are CPU-only (shader-visible = false): a descriptor costs a few
			// bytes of system RAM, nothing more. Sizing them generously therefore costs almost
			// nothing, while running out breaks rendering silently.
			//
			// NativeFrameCount + 32 (~35 RTV) was too tight for real deferred rendering: the
			// G-buffer of a deferred renderer plus its post-process chain (bloom, blur...)
			// comfortably exceeds 32 live render targets, and generateMips() borrows one more
            // along the way. Once the heap was full, addRenderTargetTexture() returned a texture
			// with no RTV, and setRenderTarget() ended up looping with "no valid MRT target".
			RTVHeap.init(Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, NativeFrameCount + 1024, false);

			// Back buffer + pool of self-managed depth/stencil buffers (checkRTTDepthBuffer(), one
			// per distinct RTT size) + now also the explicit DEPTH render-target-textures, which
			// also consume a DSV slot (see CD3D12Texture::createDepthStencilView()).
			DSVHeap.init(Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 256, false);

			CBVSRVUAVHeap.init(Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16384, false);
			return true;
		}

		bool CD3D12Driver::createSwapChain(HWND hwnd, const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space)
		{
			DXGI_SWAP_CHAIN_DESC1 desc = {};
			desc.Width = size.Width;
			desc.Height = size.Height;
			desc.Format = getSwapchainBufferFormat(ESCS_SRGB_NONLINEAR); // resizeBackBuffers() below changes it
			desc.Stereo = FALSE;
			desc.SampleDesc = { 1, 0 };
			desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			desc.BufferCount = NativeFrameCount;
			desc.Scaling = DXGI_SCALING_STRETCH;
			desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
			desc.Flags = getSwapChainFlags();

			ComPtr<IDXGISwapChain1> swapChain1;
			HRESULT hr = DXGIFactory->CreateSwapChainForHwnd(
				DirectQueue.Get(), hwnd, &desc, nullptr, nullptr, &swapChain1);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateSwapChainForHwnd a echoue", ELL_ERROR);
				return false;
			}
			DXGIFactory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

			hr = swapChain1.As(&SwapChain);
			if (FAILED(hr))
				return false;

			ExposedData.D3D12.SwapChain = SwapChain.Get();
			FrameLatency.open(SwapChain.Get());
			resizeBackBuffers(size, space);
			if (BackBufferBound)
				CurrentRTVFormats[0] = getSwapchainViewFormat(SwapchainColorSpace);
			CurrentFrameIndex = SwapChain->GetCurrentBackBufferIndex();
			return true;
		}

		void CD3D12Driver::resizeBackBuffers(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space)
		{
			const HRESULT resized = resizeSwapchainBuffers(SwapChain.Get(), NativeFrameCount, size,
				getSwapChainFlags(), space, SwapchainColorSpace);
			if (FAILED(resized))
			{
				core::stringc message = "CD3D12Driver::resizeBackBuffers: ResizeBuffers failed, hr=0x";
				char hex[16];
				snprintf(hex, sizeof(hex), "%08lX", static_cast<unsigned long>(resized));
				message += hex;
				os::Printer::log(message.c_str(), ELL_ERROR);
			}
			if (HDRMetadata && isHDRColorSpace(SwapchainColorSpace))
				setSwapchainHDRMetadata(SwapChain.Get(), *HDRMetadata);
			DriverAttributes->setAttribute("SwapchainColorSpace", (s32)SwapchainColorSpace);
		}

		bool CD3D12Driver::setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space)
		{
			if (!SwapChain || space > ESCS_HDR10_ST2084)
				return false;
			if (SceneOpen)
			{
				PendingColorSpace = space;
				ColorSpacePending = true;
				return true;
			}
			if (space != SwapchainColorSpace)
				applyResize(WindowSize, space);
			return SwapchainColorSpace == space;
		}

		bool CD3D12Driver::setMaxFrameLatency(u32 frames)
		{
			if (!SwapChain || frames > CDXGIFrameLatency::MaxFrames)
				return false;
			PendingFrameLatency = -1;
			if (frames == FrameLatency.getFrames())
				return true;
			if (SceneOpen)
			{
				PendingFrameLatency = frames;
				return true;
			}
			applyResize(WindowSize, SwapchainColorSpace, frames);
			return FrameLatency.getFrames() == frames;
		}

		bool CD3D12Driver::setHDRMetadata(const SHDRMetadata& metadata)
		{
			if (!SwapChain || !isHDRColorSpace(SwapchainColorSpace) || !metadata.isValid())
			{
				os::Printer::log("setHDRMetadata: needs a HDR swapchain and values in range", ELL_ERROR);
				return false;
			}
			HDRMetadata = std::make_unique<SHDRMetadata>(metadata);
			return setSwapchainHDRMetadata(SwapChain.Get(), metadata);
		}

		bool CD3D12Driver::getVideoMemoryInfo(SVideoMemoryInfo& out) const
		{
			return getDXGIVideoMemoryInfo(Adapter.Get(), out);
		}

		bool CD3D12Driver::getDisplayColorInfo(SDisplayColorInfo& out) const
		{
			return DisplayHDRInfo.get(static_cast<HWND>(ExposedData.D3D12.HWnd), out);
		}

		void CD3D12Driver::updateRenderTargetViews()
		{
			// The view format differs from the buffer's for ESCS_SRGB_LINEAR.
			D3D12_RENDER_TARGET_VIEW_DESC viewDesc = {};
			viewDesc.Format = getSwapchainViewFormat(SwapchainColorSpace);
			viewDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
			for (UINT i = 0; i < NativeFrameCount; ++i)
			{
				HRESULT hr = SwapChain->GetBuffer(i, IID_PPV_ARGS(&Frames[i].BackBuffer));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: SwapChain->GetBuffer a echoue", ELL_ERROR);
					continue;
				}
				if (!BackBufferRTVsAllocated)
				{
					UINT rtvIndex;
					CD3DX12_CPU_DESCRIPTOR_HANDLE handle;
					RTVHeap.allocate(rtvIndex, handle);
					Frames[i].RTVHandle = handle;
				}
				Device->CreateRenderTargetView(Frames[i].BackBuffer.Get(), &viewDesc, Frames[i].RTVHandle);
			}
			BackBufferRTVsAllocated = true;
			createMultisampledBackBuffer();
		}

		void CD3D12Driver::chooseBackBufferSamples()
		{
			// The largest supported count not above the one asked for, colour and depth alike.
			for (UINT samples = 2; samples <= 32 && samples <= Params.AntiAlias; samples *= 2)
			{
				bool supported = true;
				const DXGI_FORMAT formats[2] = { getSwapchainBufferFormat(ESCS_SRGB_NONLINEAR), DepthStencilFormat };
				for (DXGI_FORMAT format : formats)
				{
					D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels = {};
					levels.Format = format;
					levels.SampleCount = samples;
					supported = supported && SUCCEEDED(Device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
						&levels, sizeof(levels))) && levels.NumQualityLevels;
				}
				if (supported)
					BackBufferSamples = samples;
			}
		}

		void CD3D12Driver::createMultisampledBackBuffer()
		{
			const bool first = !MultisampledRTV.ptr;
			MultisampledBackBuffer.Reset();
			if (BackBufferSamples > 1)
			{
				D3D12_HEAP_PROPERTIES heapProps = {};
				heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
				D3D12_RESOURCE_DESC desc = Frames[0].BackBuffer->GetDesc();
				desc.Alignment = 0;
				desc.Format = getSwapchainResolveSourceFormat(SwapchainColorSpace);
				desc.SampleDesc = { BackBufferSamples, 0 };
				desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
				desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
				D3D12_CLEAR_VALUE clearValue = {};
				clearValue.Format = getSwapchainViewFormat(SwapchainColorSpace);

				UINT rtvIndex;
				const HRESULT hr = Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
					D3D12_RESOURCE_STATE_RENDER_TARGET, &clearValue, IID_PPV_ARGS(&MultisampledBackBuffer));
				if (FAILED(hr) || (first && !RTVHeap.allocate(rtvIndex, MultisampledRTV)))
				{
					logD3D12Failure("CD3D12Driver: multisampled back buffer", hr, Device.Get());
					MultisampledBackBuffer.Reset();
					BackBufferSamples = 1;
				}
				else
				{
					D3D12_RENDER_TARGET_VIEW_DESC viewDesc = {};
					viewDesc.Format = clearValue.Format;
					viewDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
					Device->CreateRenderTargetView(MultisampledBackBuffer.Get(), &viewDesc, MultisampledRTV);
				}
			}
			if (BackBufferBound)
				CurrentRTVSampleCount = BackBufferSamples;
			DriverAttributes->setAttribute("AntiAlias", BackBufferSamples > 1 ? (s32)BackBufferSamples : 0);
		}

		bool CD3D12Driver::createDepthStencilBuffer(UINT width, UINT height)
		{
			if (width == 0 || height == 0)
				return false;

			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			desc.Width = width;
			desc.Height = height;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DepthStencilFormat;
			desc.SampleDesc = { BackBufferSamples, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
			desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

			D3D12_CLEAR_VALUE clearValue = {};
			clearValue.Format = DepthStencilFormat;
			// 0.0f, not 1.0f: must match the value actually used by clearZBuffer()/
			// setRenderTarget() (inverted depth convention, see their comment) -- otherwise D3D12
			// refuses to use this optimized clear value and Clear() degrades in performance.
			clearValue.DepthStencil.Depth = 0.0f;
			clearValue.DepthStencil.Stencil = 0;

			// Release the old resource before creating a new one at the new size
			// (called from OnResize()) -- the DSV view is rewritten at the same heap slot
			// below, no need for free()/allocate() on every resize.
			DepthStencilBuffer.Reset();
			DepthSamplePositions = SSamplePositions();

			HRESULT hr = Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue, IID_PPV_ARGS(&DepthStencilBuffer));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommittedResource (depth) a echoue", ELL_ERROR);
				HasDepthStencilBuffer = false;
				return false;
			}

			if (!HasDepthStencilBuffer)
			{
				if (!DSVHeap.allocate(DSVHeapIndex, DSVHandle))
				{
					os::Printer::log("CD3D12Driver: heap DSV plein", ELL_ERROR);
					return false;
				}
			}

			D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
			dsvDesc.Format = DepthStencilFormat;
			dsvDesc.ViewDimension = BackBufferSamples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
			Device->CreateDepthStencilView(DepthStencilBuffer.Get(), &dsvDesc, DSVHandle);

			HasDepthStencilBuffer = true;
			return true;
		}

		// Pool of depth/stencil buffers dedicated to render-target-textures, indexed by
		// size -- same strategy as CD3D11Driver::checkDepthBuffer()/DepthBuffers (see
		// CD3D11Driver.cpp), simplified here: no refcounting (no equivalent
		// removeDepthSurface()), the pool grows as distinct RTT sizes are encountered and
		// lives until the driver is destroyed.
		SD3D12RTTDepthBuffer* CD3D12Driver::checkRTTDepthBuffer(const core::dimension2d<u32>& size, UINT sampleCount)
		{
			if (size.Width == 0 || size.Height == 0)
				return nullptr;

			for (auto& depth : RTTDepthBuffers)
			{
				if (depth->Size == size && depth->SampleCount == sampleCount)
					return depth.get();
			}

			auto depth = std::make_unique<SD3D12RTTDepthBuffer>();
			depth->Size = size;
			depth->SampleCount = sampleCount;

			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			desc.Width = size.Width;
			desc.Height = size.Height;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DepthStencilFormat;
			// Must match the SampleDesc.Count of the RTV(s) bound at the same time as
			// this DSV (see CD3D12Driver::setRenderTarget()) -- Quality stays 0, same as
			// CD3D12Texture::createResource() (see its comment).
			desc.SampleDesc = { sampleCount, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
			desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

			D3D12_CLEAR_VALUE clearValue = {};
			clearValue.Format = DepthStencilFormat;
			// 0.0f: same reason as createDepthStencilBuffer() (inverted depth convention).
			clearValue.DepthStencil.Depth = 0.0f;
			clearValue.DepthStencil.Stencil = 0;

			HRESULT hr = Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue, IID_PPV_ARGS(&depth->Buffer));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver::checkRTTDepthBuffer: CreateCommittedResource a echoue", ELL_ERROR);
				return nullptr;
			}

			CD3DX12_CPU_DESCRIPTOR_HANDLE handle;
			if (!DSVHeap.allocate(depth->DSVHeapIndex, handle))
			{
				os::Printer::log("CD3D12Driver::checkRTTDepthBuffer: heap DSV plein", ELL_ERROR);
				return nullptr;
			}
			depth->DSVHandle = handle;

			D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
			dsvDesc.Format = DepthStencilFormat;
			// A multisampled resource (sampleCount > 1, see desc.SampleDesc
			// above) requires the TEXTURE2DMS view -- TEXTURE2D (single-sample) on an MSAA
			// resource is a mismatch that the debug layer flags, and that WARP/some drivers
			// silently accept at creation time but crash on the first
			// ClearDepthStencilView/OMSetRenderTargets that follows.
			dsvDesc.ViewDimension = (sampleCount > 1) ?
				D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
			Device->CreateDepthStencilView(depth->Buffer.Get(), &dsvDesc, depth->DSVHandle);

			SD3D12RTTDepthBuffer* raw = depth.get();
			RTTDepthBuffers.push_back(std::move(depth));
			return raw;
		}

		bool CD3D12Driver::createRootSignature()
		{
			// The DEFAULT layout: VS+PS present, no user CBV table -- see the declaration comment.
			// Goes through the same cache as every material root signature rather than creating a
			// private object, so the ~24 built-in materials (which compute exactly this key in
			// buildMaterialRootSignature(): compileBuiltIn() produces a VS+PS and reflects nothing)
			// get this very object back instead of a duplicate.
			const u32 builtInLayoutKey =
				(1u << (UserCBVLayoutStageBit + ED3D12UCS_VERTEX)) |
				(1u << (UserCBVLayoutStageBit + ED3D12UCS_PIXEL));

			ID3D12RootSignature* defaultRootSignature = getOrCreateRootSignature(builtInLayoutKey);
			if (!defaultRootSignature)
				return false;

			RootSignature = defaultRootSignature;
			return true;
		}

		//! The tables of IrrBindless.hlsl. All kinds of textures share one: a shader reads a descriptor through
		//! the array of its kind. Volatile, as only the descriptors that are read have to be there.
		static void makeBindlessParameters(D3D12_DESCRIPTOR_RANGE1 (&ranges)[BindlessTextureKinds + 1], D3D12_ROOT_PARAMETER1 (&params)[2])
		{
			for (UINT i = 0; i <= BindlessTextureKinds; ++i)
			{
				ranges[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
				ranges[i].NumDescriptors = UINT_MAX;
				ranges[i].BaseShaderRegister = 0;
				ranges[i].RegisterSpace = BindlessFirstSpace + i;
				ranges[i].Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
				ranges[i].OffsetInDescriptorsFromTableStart = 0;
			}
			for (UINT i = 0; i < 2; ++i)
			{
				params[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
				params[i].DescriptorTable.NumDescriptorRanges = i ? 1 : BindlessTextureKinds;
				params[i].DescriptorTable.pDescriptorRanges = i ? &ranges[BindlessTextureKinds] : ranges;
				params[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
			}
		}

		ID3D12RootSignature* CD3D12Driver::getOrCreateRootSignature(u32 layoutKey)
		{
			// Concurrent user-shader registrations share this cache; never called with the lock held.
			std::lock_guard<std::shared_mutex> lck(shaderArrayLock);
			auto cached = RootSignatureCache.find(layoutKey);
			if (cached != RootSignatureCache.end())
				return cached->second.Get();

			if (!Device)
			{
				os::Printer::log("CD3D12Driver::getOrCreateRootSignature: pas de device", ELL_ERROR);
				return nullptr;
			}

			// Layout (see also the comment at the top of CD3D12PSOCache.h). The first 7 parameters are
			// FIXED and present in every material root signature -- bindTransformsAndTexture()/
			// bindLighting()/bindFog() hardcode their indices (WorldConstantSlot..FogConstantSlot,
			// CD3D12Driver.h) precisely so they need not know which material is bound:
			//   [0] CBV b0, root descriptor  -- world matrix, per object, visible in VS.
			//   [1] CBV b1, root descriptor  -- view+projection matrices, visible in VS.
			//   [2] Descriptor table, MaxUserShaderTextureSlots SRVs t0.. -- textures, visible to ALL.
			//   [3] Descriptor table, MaxUserShaderTextureSlots samplers s0.. -- filter/addressing per
			//       SMaterialLayer, visible to ALL (see allocateSamplerTableSlot()).
			//   [4] CBV b2, root descriptor -- user clip planes, visible in PS
			//       (see setClipPlane()/bindTransformsAndTexture()).
			//   [5] CBV b3 (LightingConstantSlot), root descriptor, visible in VS AND PS -- dynamic
			//       lighting (SMaterial::Lighting/AmbientColor/DiffuseColor/SpecularColor/
			//       EmissiveColor/ColorMaterial/NormalizeNormals + the light list
			//       CNullDriver::Lights, see addDynamicLight()/getDynamicLight()). VSMain
			//       (calcLighting(), D3D12DefaultShaderHLSL) reads it for per-vertex lighting of the
			//       ~24 standard built-in types, same VS/PS split as
			//       CD3D11FixedPipelineRenderer.cpp's standardVS()/coords2TVS()/tangentsVS() -- see
			//       bindLighting() (CD3D12Driver.cpp) for the layout details.
			//       PSMainNormalMap*/PSMainParallaxMap* read it TOO, on the PS side this time --
			//       per-pixel lighting is needed for these 6 types (the normal perturbed by the
			//       normal map varies per texel, a per-vertex normal wouldn't be enough), hence the
			//       ALL visibility rather than VERTEX alone.
			//   [6] CBV b4 (FogConstantSlot), root descriptor, visible in PS only -- fog (
			//       SMaterial::FogEnable + setFog()/getFog(), see bindFog()/CD3D12DefaultShaders.h's
			//       FogCB/calcFogFactor()). Same pattern as rootParams[4] (ClipPlanes): root
			//       descriptor PS-only, content evaluated entirely in the pixel shader (fogDist is
			//       computed by VSMain and interpolated, but the fog decision itself -- mode/
			//       start/end/density/enableFog -- is only read by PSMainXxx).
			//   [7..] Descriptor tables, CBV b0..b7 (see MaxUserShaderCBVSlotsPerStage) -- user
			//       cbuffers, ONE PER (stage, register space) PAIR SET IN layoutKey, i.e. one per pair
			//       the shader actually declares a cbuffer at (see reflectCBuffer()/
			//       SD3D12UserShaderCBuffer::Space). Walked stage-major/space-ascending below, which is
			//       the order buildMaterialRootSignature() mirrors when filling
			//       CD3D12MaterialRenderer::UserCBVTables -- the two MUST stay in step, since that
			//       vector is what bindDrawState() feeds to SetGraphicsRootDescriptorTable().
			//       A built-in material sets none of these bits and stops at 7 parameters.
			//   [next] With PixelUAVLayoutBit: descriptor table, UAV u0..u7 of space0, visible in PS (see
			//       bindPixelShaderBuffer()/allocatePixelUAVTable()).
			//   [last two] With BindlessLayoutBit: the tables of IrrBindless.hlsl, see CD3D12Bindless.cpp.
			// b0/b1/b2/b3/b4 are root descriptors (no table): faster to update per draw, a single CBV
			// each. [7..] are tables: multiple user cbuffers per (stage, space) are possible, and a
			// table is the only way to expose several without blowing up the number of root parameters.
			D3D12_ROOT_PARAMETER1 rootParams[MaxRootParameters] = {};
			const bool mesh = (layoutKey & MeshLayoutBit) != 0;
			const D3D12_SHADER_VISIBILITY vertexVisibility = mesh ? D3D12_SHADER_VISIBILITY_MESH : D3D12_SHADER_VISIBILITY_VERTEX;

			// The driver's internal CBVs (b0..b4) are in space4, NOT space0 -- see the long
			// comment at the top of CD3D12DefaultShaders.h. In short: the engine's user shaders
			// are written for D3D11 and declare their cbuffers as register(bN), hence
			// space0. As long as the driver occupied space0 with its own constants, any PSO
			// using a user shader with a cbuffer failed at creation ("Root Signature
			// doesn't match Pixel Shader: Shader CBV descriptor range (BaseShaderRegister=0,
			// RegisterSpace=0) is not fully bound") -- black screen. space0..space3 now belong to
			// user shaders (the rootParams[FirstUserCBVRootSlot..] tables below).
			rootParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
			rootParams[0].Descriptor.ShaderRegister = 0;
			rootParams[0].Descriptor.RegisterSpace = DriverConstantRegisterSpace;
			rootParams[0].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
			rootParams[0].ShaderVisibility = vertexVisibility;

			rootParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
			rootParams[1].Descriptor.ShaderRegister = 1;
			rootParams[1].Descriptor.RegisterSpace = DriverConstantRegisterSpace;
			rootParams[1].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
			rootParams[1].ShaderVisibility = vertexVisibility;

			// MaxUserShaderTextureSlots (9) descriptors (t0..t8) instead of the earlier 2 (t0/t1)
			// -- raised to 9 after surveying a real user shader catalog, whose most
			// texture-hungry shaders declared 9. Covers both the ~12
			// built-in multi-texture E_MATERIAL_TYPE values (EMT_SOLID_2_LAYER, EMT_LIGHTMAP*,
			// EMT_DETAIL_MAP, EMT_SPHERE_MAP, EMT_REFLECTION_2_LAYER,
			// EMT_TRANSPARENT_REFLECTION_2_LAYER -- see CD3D12DefaultShaders.h/
			// createBuiltInMaterialRenderers(), which only read t0/t1) and user shaders with
			// N textures (addHighLevelShaderMaterial*). allocateSRVTableSlot() always fills all 9
			// descriptors (NullTexture for any register beyond the layers actually used by
			// the material), so a material with fewer than 9 textures stays valid even if its shader
			// doesn't declare every register -- and a shader with NON-CONTIGUOUS registers (e.g.
			// t0/t1/t3, t2 skipped) is also still valid: D3D12 only requires the root signature to be a
			// superset of the registers actually declared, not an exact match
			// (see the MaxUserShaderTextureSlots comment in CD3D12Driver.h).
			D3D12_DESCRIPTOR_RANGE1 srvRange = {};
			srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			srvRange.NumDescriptors = MaxUserShaderTextureSlots;
			srvRange.BaseShaderRegister = 0;
			srvRange.RegisterSpace = 0;
			// The bound texture changes from one draw to the next. Out of bounds of a buffer reads zero, as on Direct3D 11.
			srvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE |
				D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_STATIC_KEEPING_BUFFER_BOUNDS_CHECKS;
			srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

			rootParams[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			rootParams[2].DescriptorTable.NumDescriptorRanges = 1;
			rootParams[2].DescriptorTable.pDescriptorRanges = &srvRange;
			// ALL visibility, not PIXEL: a vertex shader is fully entitled to sample
			// a texture (vertex texture fetch). This is the case for displacement-mapped terrain, whose
			// VS reads a heightmap to displace the patch's vertices. With PIXEL visibility, D3D12
			// validation rejects the PSO ("Root Signature doesn't match Vertex Shader: Shader
			// [sampler|SRV] descriptor range ... is not fully bound in root signature") and
			// CreateGraphicsPipelineState returns E_INVALIDARG: the material can then NEVER
			// be drawn.
			rootParams[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			// Sampler table s0 (replaces the old single static linear/
			// wrap sampler) -- a different descriptor is copied in per draw according to the
			// current SMaterialLayer's filter/addressing settings, see allocateSamplerTableSlot().
			// MaxUserShaderTextureSlots (9) descriptors (s0..s8), same reason as srvRange
			// above -- one sampler per texture layer.
			D3D12_DESCRIPTOR_RANGE1 samplerRange = {};
			samplerRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
			samplerRange.NumDescriptors = MaxUserShaderTextureSlots;
			samplerRange.BaseShaderRegister = 0;
			samplerRange.RegisterSpace = 0;
			samplerRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE;
			samplerRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

			rootParams[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			rootParams[3].DescriptorTable.NumDescriptorRanges = 1;
			rootParams[3].DescriptorTable.pDescriptorRanges = &samplerRange;
			// ALL visibility, same reason as rootParams[2] above: the sampler must follow the
			// SRV wherever it's sampled, including in a vertex shader.
			rootParams[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			// CBV b2 -- user clip planes (setClipPlane/enableClipPlane),
			// evaluated on the pixel shader side (see CD3D12DefaultShaders.h).
			rootParams[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
			rootParams[4].Descriptor.ShaderRegister = 2;
			rootParams[4].Descriptor.RegisterSpace = DriverConstantRegisterSpace;
			rootParams[4].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
			rootParams[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			// CBV b0..b7 tables -- user cbuffers (see addHighLevelShaderMaterial()/
			// CD3D12MaterialRenderer::reflectCBuffer()). DATA_VOLATILE (not
			// DATA_STATIC_WHILE_SET_AT_EXECUTE): unlike b0/b1/b2, the content changes from one draw to
			// the next for the same user shader (written by
			// IShaderConstantSetCallBack::OnSetConstants() on every draw), so it isn't "static during
			// execution" in the sense of that flag.
			//
			// ONLY the pairs set in layoutKey get a parameter -- the whole point of building this per
			// material. A GS/HS/DS table now exists only for a material that HAS that stage AND
			// declares a cbuffer for it, instead of all ED3D12UCS_COUNT*MaxUserShaderRegisterSpaces
			// (20) existing unconditionally and being rebound on every draw.
			//
			// The ranges must outlive the D3D12SerializeVersionedRootSignature() call below (each root
			// param's pDescriptorRanges just points at one), hence the array living in this function's
			// scope rather than being built inline per stage.
			const D3D12_SHADER_VISIBILITY kStageVisibility[ED3D12UCS_COUNT] = {
				vertexVisibility,                 // ED3D12UCS_VERTEX
				D3D12_SHADER_VISIBILITY_PIXEL,    // ED3D12UCS_PIXEL
				D3D12_SHADER_VISIBILITY_GEOMETRY, // ED3D12UCS_GEOMETRY
				mesh ? D3D12_SHADER_VISIBILITY_AMPLIFICATION : D3D12_SHADER_VISIBILITY_HULL, // ED3D12UCS_HULL
				D3D12_SHADER_VISIBILITY_DOMAIN,   // ED3D12UCS_DOMAIN
			};

			D3D12_DESCRIPTOR_RANGE1 userCBVRanges[ED3D12UCS_COUNT * MaxUserShaderRegisterSpaces] = {};
			UINT paramCount = FirstUserCBVRootSlot;
			UINT rangeCount = 0;
			for (UINT stage = 0; stage < ED3D12UCS_COUNT; ++stage)
			{
				for (UINT space = 0; space < MaxUserShaderRegisterSpaces; ++space)
				{
					if (!(layoutKey & (1u << (stage * MaxUserShaderRegisterSpaces + space))))
						continue;

					D3D12_DESCRIPTOR_RANGE1& range = userCBVRanges[rangeCount++];
					range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
					range.NumDescriptors = MaxUserShaderCBVSlotsPerStage;
					range.BaseShaderRegister = 0;
					range.RegisterSpace = space;
					range.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
					range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

					D3D12_ROOT_PARAMETER1& param = rootParams[paramCount++];
					param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
					param.DescriptorTable.NumDescriptorRanges = 1;
					param.DescriptorTable.pDescriptorRanges = &range;
					param.ShaderVisibility = kStageVisibility[stage];
				}
			}

			D3D12_DESCRIPTOR_RANGE1 pixelUAVRange = {};
			if (layoutKey & PixelUAVLayoutBit)
			{
				pixelUAVRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
				pixelUAVRange.NumDescriptors = MaxPixelUAVSlots;
				// Volatile descriptors: an access through the null one of an empty slot is then defined.
				pixelUAVRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
				pixelUAVRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

				D3D12_ROOT_PARAMETER1& param = rootParams[paramCount++];
				param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
				param.DescriptorTable.NumDescriptorRanges = 1;
				param.DescriptorTable.pDescriptorRanges = &pixelUAVRange;
				param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			}

			D3D12_DESCRIPTOR_RANGE1 bindlessRanges[BindlessTextureKinds + 1] = {};
			if (layoutKey & BindlessLayoutBit)
			{
				D3D12_ROOT_PARAMETER1 params[2] = {};
				makeBindlessParameters(bindlessRanges, params);
				rootParams[paramCount++] = params[0];
				rootParams[paramCount++] = params[1];
			}

			// CBV b3, space4 (DriverConstantRegisterSpace) -- dynamic lighting, same pattern as
			// rootParams[4] (ClipPlanes) above: single root descriptor visible on the VS side only
			// (see bindLighting()/CD3D12DefaultShaders.h).
			rootParams[LightingConstantSlot].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
			rootParams[LightingConstantSlot].Descriptor.ShaderRegister = 3;
			rootParams[LightingConstantSlot].Descriptor.RegisterSpace = DriverConstantRegisterSpace;
			rootParams[LightingConstantSlot].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
			// ALL (not VERTEX alone) -- PSMainNormalMap*/PSMainParallaxMap* (CD3D12DefaultShaders.h)
			// now call calcLighting() from the pixel shader, see the comment above.
			rootParams[LightingConstantSlot].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			// CBV b4, space4 (DriverConstantRegisterSpace) -- fog, same pattern as rootParams[4]
			// (ClipPlanes) above: single root descriptor, but visible on the PS side (see bindFog()/
			// CD3D12DefaultShaders.h).
			rootParams[FogConstantSlot].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
			rootParams[FogConstantSlot].Descriptor.ShaderRegister = 4;
			rootParams[FogConstantSlot].Descriptor.RegisterSpace = DriverConstantRegisterSpace;
			rootParams[FogConstantSlot].Descriptor.Flags = D3D12_ROOT_DESCRIPTOR_FLAG_DATA_STATIC_WHILE_SET_AT_EXECUTE;
			rootParams[FogConstantSlot].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			const bool hasGS = (layoutKey & (1u << (UserCBVLayoutStageBit + ED3D12UCS_GEOMETRY))) != 0;
			const bool hasHS = (layoutKey & (1u << (UserCBVLayoutStageBit + ED3D12UCS_HULL))) != 0;
			const bool hasDS = (layoutKey & (1u << (UserCBVLayoutStageBit + ED3D12UCS_DOMAIN))) != 0;

			D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {};
			desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
			// paramCount, NOT _countof(rootParams): that array is only sized for the worst case
			// (MaxRootParameters), and the tail beyond paramCount is zeroed padding that
			// D3D12SerializeVersionedRootSignature would reject as invalid parameters.
			desc.Desc_1_1.NumParameters = paramCount;
			desc.Desc_1_1.pParameters = rootParams;
			desc.Desc_1_1.NumStaticSamplers = 0;
			desc.Desc_1_1.pStaticSamplers = nullptr;
			// DENY_*_SHADER_ROOT_ACCESS is now derived from the stage bits in layoutKey rather than
			// omitted wholesale: a material without a GS/HS/DS cannot read any root argument from that
			// stage by definition, and saying so lets the driver skip broadcasting root arguments to
			// it. Denying a stage is compatible with the ALL-visibility parameters above ([2]/[3]/[5]):
			// ALL means "every stage not denied". VS/PS are never denied -- every graphics material has
			// both (compileFromHLSL() requires them, compileBuiltIn() always produces them).
			//
			// ALLOW_STREAM_OUTPUT is required as soon as a PSO created through this root signature
			// declares a D3D12_STREAM_OUTPUT_DESC (see getPSOForMaterial()/hasStreamOutput) -- without
			// it, CreateGraphicsPipelineState simply and purely fails for any GS+stream-output material
			// ("Graphics pipeline state object uses stream-output, but the root signature does not have
			// the D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT flag set", found via the debug layer
			// while diagnosing VSGS_StreamOutput_ReadbackValidation) -- the entire draw is then
			// silently skipped (getOrCreate() returns nullptr, bindDrawState() returns false), not just
			// the stream-output. Gated on hasGS because hasStreamOutput is itself gated on a GS being
			// present; a signature without a GS can never back a stream-output PSO.
			D3D12_ROOT_SIGNATURE_FLAGS flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
			if (hasGS)
				flags |= D3D12_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT;
			else
				flags |= D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;
			if (!hasHS)
				flags |= D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS;
			if (!hasDS)
				flags |= D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS;
			if (mesh)
				flags = D3D12_ROOT_SIGNATURE_FLAG_DENY_VERTEX_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
					D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS | D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS |
					(hasHS ? D3D12_ROOT_SIGNATURE_FLAG_NONE : D3D12_ROOT_SIGNATURE_FLAG_DENY_AMPLIFICATION_SHADER_ROOT_ACCESS);
			desc.Desc_1_1.Flags = flags;

			ComPtr<ID3DBlob> serialized, errors;
			HRESULT hr = D3D12SerializeVersionedRootSignature(&desc, &serialized, &errors);
			if (FAILED(hr))
			{
				if (errors)
					os::Printer::log("CD3D12Driver: D3D12SerializeVersionedRootSignature: ",
						static_cast<const char*>(errors->GetBufferPointer()), ELL_ERROR);
				else
					os::Printer::log("CD3D12Driver: D3D12SerializeVersionedRootSignature a echoue", ELL_ERROR);
				return nullptr;
			}

			ComPtr<ID3D12RootSignature> rootSignature;
			hr = Device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
				IID_PPV_ARGS(&rootSignature));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateRootSignature a echoue", ELL_ERROR);
				return nullptr;
			}

			CD3D12PipelineLibrary::identify(rootSignature.Get(), serialized.Get());
			ID3D12RootSignature* raw = rootSignature.Get();
			RootSignatureCache[layoutKey] = std::move(rootSignature);
			return raw;
		}

		bool CD3D12Driver::buildMaterialRootSignature(CD3D12MaterialRenderer* renderer)
		{
			if (!renderer)
				return false;

			const bool stagePresent[ED3D12UCS_COUNT] = {
				renderer->VS != nullptr, // ED3D12UCS_VERTEX
				renderer->PS != nullptr, // ED3D12UCS_PIXEL
				renderer->GS != nullptr, // ED3D12UCS_GEOMETRY
				renderer->HS != nullptr, // ED3D12UCS_HULL
				renderer->DS != nullptr, // ED3D12UCS_DOMAIN
			};

			u32 layoutKey = (renderer->UsesPixelUAVs ? PixelUAVLayoutBit : 0) | (renderer->Mesh ? MeshLayoutBit : 0) |
				(renderer->UsesBindless ? BindlessLayoutBit : 0);
			for (UINT stage = 0; stage < ED3D12UCS_COUNT; ++stage)
			{
				if (stagePresent[stage])
					layoutKey |= 1u << (UserCBVLayoutStageBit + stage);

				const std::vector<SD3D12UserShaderCBuffer>* buffers =
					renderer->getStageBuffers(static_cast<E_D3D12_USER_CBV_STAGE>(stage));
				if (!buffers)
					continue;

				for (const SD3D12UserShaderCBuffer& buffer : *buffers)
				{
					// reflectCBuffer() already rejects a cbuffer outside [0, MaxUserShaderRegisterSpaces)
					// with a clear error, so this is belt-and-braces -- but an out-of-range space here
					// would shift every subsequent bit and silently desynchronize the layout from
					// UserCBVTables below, so it is worth not trusting.
					if (buffer.Space >= MaxUserShaderRegisterSpaces)
						continue;
					layoutKey |= 1u << (stage * MaxUserShaderRegisterSpaces + buffer.Space);
				}
			}

			ID3D12RootSignature* rootSignature = getOrCreateRootSignature(layoutKey);
			if (!rootSignature)
			{
				os::Printer::log("CD3D12Driver::buildMaterialRootSignature: root signature indisponible"
					" pour ce materiau -- il ne pourra pas etre dessine", ELL_ERROR);
				return false;
			}
			renderer->RootSignature = rootSignature;

			// Same walk, same order as getOrCreateRootSignature() above -- this is what makes
			// UserCBVTables[i].RootSlot the index that parameter genuinely has in `rootSignature`.
			// Any change to the iteration order there must be mirrored here (and vice versa).
			renderer->UserCBVTables.clear();
			UINT rootSlot = FirstUserCBVRootSlot;
			for (UINT stage = 0; stage < ED3D12UCS_COUNT; ++stage)
			{
				for (UINT space = 0; space < MaxUserShaderRegisterSpaces; ++space)
				{
					if (!(layoutKey & (1u << (stage * MaxUserShaderRegisterSpaces + space))))
						continue;

					SD3D12UserCBVTable table;
					table.RootSlot = rootSlot++;
					table.Stage = static_cast<E_D3D12_USER_CBV_STAGE>(stage);
					table.Space = space;
					renderer->UserCBVTables.push_back(table);
				}
			}
			renderer->PixelUAVRootSlot = rootSlot; // only there with UsesPixelUAVs
			renderer->BindlessRootSlot = rootSlot + (renderer->UsesPixelUAVs ? 1 : 0); // and UsesBindless

			return true;
		}

		bool CD3D12Driver::createMipGenPipeline()
		{
			// Minimal root signature, distinct from RootSignature (phase 3) -- a full-screen
			// blit only needs its source texture (t0) and a linear/clamp sampler,
			// no World/View/Proj/clip planes (see D3D12MipGenShaderHLSL,
			// CD3D12DefaultShaders.h). The sampler is a static sampler embedded in the root
			// signature rather than a table (like t0 below): only one filter/addressing
			// combination is possible for this blit, no need for the SamplerCache/
			// ShaderVisibleSamplerHeap reserved for user SMaterialLayer entries.
			D3D12_DESCRIPTOR_RANGE1 srvRange = {};
			srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			srvRange.NumDescriptors = 1;
			srvRange.BaseShaderRegister = 0;
			srvRange.RegisterSpace = 0;
			srvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
			srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

			D3D12_ROOT_PARAMETER1 rootParam = {};
			rootParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			rootParam.DescriptorTable.NumDescriptorRanges = 1;
			rootParam.DescriptorTable.pDescriptorRanges = &srvRange;
			rootParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			D3D12_STATIC_SAMPLER_DESC staticSampler = {};
			staticSampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
			staticSampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			staticSampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			staticSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			staticSampler.MaxLOD = D3D12_FLOAT32_MAX;
			staticSampler.ShaderRegister = 0;
			staticSampler.RegisterSpace = 0;
			staticSampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {};
			desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
			desc.Desc_1_1.NumParameters = 1;
			desc.Desc_1_1.pParameters = &rootParam;
			desc.Desc_1_1.NumStaticSamplers = 1;
			desc.Desc_1_1.pStaticSamplers = &staticSampler;
			desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE; // no vertex buffer/input layout (SV_VertexID)

			ComPtr<ID3DBlob> serialized, errors;
			HRESULT hr = D3D12SerializeVersionedRootSignature(&desc, &serialized, &errors);
			if (FAILED(hr))
			{
				if (errors)
					os::Printer::log("CD3D12Driver: D3D12SerializeVersionedRootSignature (mipgen): ",
						static_cast<const char*>(errors->GetBufferPointer()), ELL_ERROR);
				else
					os::Printer::log("CD3D12Driver: D3D12SerializeVersionedRootSignature (mipgen) a echoue", ELL_ERROR);
				return false;
			}

			hr = Device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
				IID_PPV_ARGS(&MipGenRootSignature));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateRootSignature (mipgen) a echoue", ELL_ERROR);
				return false;
			}
			CD3D12PipelineLibrary::identify(MipGenRootSignature.Get(), serialized.Get());

			UINT compileFlags = 0;
#ifdef _DEBUG
			compileFlags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
			compileFlags |= D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_AVOID_FLOW_CONTROL | D3DCOMPILE_ALL_RESOURCES_BOUND;
#endif
			ComPtr<ID3DBlob> compileErrors;
			hr = compileWithFxc(ShaderCache, nullptr, D3D12MipGenShaderHLSL, "D3D12MipGenShaderHLSL",
				nullptr, "VSMipGen", "vs_5_1", compileFlags, &MipGenVS, &compileErrors);
			if (FAILED(hr))
			{
				if (compileErrors)
					os::Printer::log("CD3D12Driver: compilation VSMipGen: ",
						static_cast<const char*>(compileErrors->GetBufferPointer()), ELL_ERROR);
				return false;
			}

			compileErrors.Reset();
			hr = compileWithFxc(ShaderCache, nullptr, D3D12MipGenShaderHLSL, "D3D12MipGenShaderHLSL",
				nullptr, "PSMipGen", "ps_5_1", compileFlags, &MipGenPS, &compileErrors);
			if (FAILED(hr))
			{
				if (compileErrors)
					os::Printer::log("CD3D12Driver: compilation PSMipGen: ",
						static_cast<const char*>(compileErrors->GetBufferPointer()), ELL_ERROR);
				return false;
			}

			return true;
		}

		ID3D12PipelineState* CD3D12Driver::getOrCreateMipGenPSO(DXGI_FORMAT rtvFormat)
		{
			if (!MipGenVS || !MipGenPS || !MipGenRootSignature)
				return nullptr;

			// Minimal key: no blend/depth/stencil/input layout (see createMipGenPipeline()),
			// only RTVFormat actually varies from one texture to another -- fixed VSHash/PSHash
			// (same blobs for every format) guarantee that only one PSO per distinct
			// DXGI_FORMAT is created, all sharing MipGenRootSignature (never the material
			// pipeline's RootSignature, see PSOCache.getOrCreate() below).
			SPSOKey key;
			key.VSHash = std::hash<void*>()(MipGenVS.Get());
			key.PSHash = std::hash<void*>()(MipGenPS.Get());
			key.BlendMode = SPSOKey::EBlendMode::None;
			key.DepthTestEnable = false;
			key.DepthWriteEnable = false;
			key.CullMode = D3D12_CULL_MODE_NONE;
			key.FillMode = D3D12_FILL_MODE_SOLID;
			key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			key.RTVFormats[0] = rtvFormat;
			key.DSVFormat = DXGI_FORMAT_UNKNOWN;
			key.InputLayoutHash = 0; // no input layout: VSMipGen only reads SV_VertexID
			// Same PSOCache is shared with the material pipeline, so the key must say which root
			// signature this PSO is built against -- see SPSOKey::RootSignatureHash. The fixed
			// VSHash/PSHash above already separate mipgen PSOs from every material PSO in practice,
			// but leaving this at 0 would make the key claim a root signature it does not use.
			key.RootSignatureHash = std::hash<void*>()(MipGenRootSignature.Get());

			SD3D12PipelineInputs inputs;
			inputs.RootSignature = MipGenRootSignature.Get();
			inputs.VS = MipGenVS.Get();
			inputs.PS = MipGenPS.Get();
			return PSOCache.getOrCreate(ResourceOwner->PipelineLibrary, key, inputs);
		}

		bool CD3D12Driver::createComputeRootSignature()
		{
			// Milestone D: compute root signature, distinct from RootSignature (graphics) --
			// a compute shader has no VS/PS/blend/etc to share, just its input/output
			// resources and its user cbuffer.
			//   [0] Descriptor table, SRV t0..t15 -- the EMCS_MAX_COMPUTE_SRV_SLOTS read slots of
			//       bindComputeBuffer()/bindComputeTexture(); dispatchComputeShader()'s Src is t0.
			//   [1] Descriptor table, UAV u0..u15 -- the write slots; dispatchComputeShader()'s Dst is u0.
			//   [2] Descriptor table, CBV b0..b7 in space0 (UserShaderRegisterSpace) -- user cbuffer(s),
			//       same MaxUserShaderCBVSlotsPerStage-wide table shape buildMaterialRootSignature()
			//       emits on the graphics side. Unlike graphics, this signature stays driver-wide and
			//       hardcodes space0: see the MaxUserShaderRegisterSpaces comment
			//       (CD3D12MaterialRenderer.h) on compute not being covered by the per-space handling.
			// The SRV/UAV ranges are DESCRIPTORS_VOLATILE as well: a slot the shader never declares
			// need not hold a valid descriptor then, although dispatchBoundResources() fills every
			// unbound slot with a null view anyway so an undeclared-but-read slot yields zeros.
			//   [3], [4] In ComputeBindlessRootSignature only: the tables of IrrBindless.hlsl.
			D3D12_ROOT_PARAMETER1 rootParams[ComputeBindlessRootSlot + BindlessKinds] = {};
			D3D12_DESCRIPTOR_RANGE1 bindlessRanges[BindlessTextureKinds + 1] = {};
			D3D12_ROOT_PARAMETER1 bindlessParams[2] = {};
			makeBindlessParameters(bindlessRanges, bindlessParams);
			rootParams[ComputeBindlessRootSlot] = bindlessParams[0];
			rootParams[ComputeBindlessRootSlot + 1] = bindlessParams[1];

			D3D12_DESCRIPTOR_RANGE1 srvRange = {};
			srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			srvRange.NumDescriptors = EMCS_MAX_COMPUTE_SRV_SLOTS;
			srvRange.BaseShaderRegister = 0;
			srvRange.RegisterSpace = 0;
			srvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
			srvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

			rootParams[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			rootParams[0].DescriptorTable.NumDescriptorRanges = 1;
			rootParams[0].DescriptorTable.pDescriptorRanges = &srvRange;
			rootParams[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			D3D12_DESCRIPTOR_RANGE1 uavRange = {};
			uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
			uavRange.NumDescriptors = EMCS_MAX_COMPUTE_UAV_SLOTS;
			uavRange.BaseShaderRegister = 0;
			uavRange.RegisterSpace = 0;
			uavRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE | D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
			uavRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

			rootParams[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			rootParams[1].DescriptorTable.NumDescriptorRanges = 1;
			rootParams[1].DescriptorTable.pDescriptorRanges = &uavRange;
			rootParams[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			D3D12_DESCRIPTOR_RANGE1 cbvRange = {};
			cbvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
			cbvRange.NumDescriptors = MaxUserShaderCBVSlotsPerStage;
			cbvRange.BaseShaderRegister = 0;
			cbvRange.RegisterSpace = UserShaderRegisterSpace;
			cbvRange.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE;
			cbvRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

			rootParams[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			rootParams[2].DescriptorTable.NumDescriptorRanges = 1;
			rootParams[2].DescriptorTable.pDescriptorRanges = &cbvRange;
			rootParams[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			D3D12_VERSIONED_ROOT_SIGNATURE_DESC desc = {};
			desc.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
			desc.Desc_1_1.pParameters = rootParams;
			// s0..s15 sample as a default SMaterialLayer does (bilinear, repeat); without them no
			// compute shader using a sampler could be created. The layers of the material are not looked at.
			D3D12_STATIC_SAMPLER_DESC samplers[MATERIAL_MAX_TEXTURES] = {};
			for (UINT i = 0; i < MATERIAL_MAX_TEXTURES; ++i)
			{
				samplers[i].Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
				samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
				samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
				samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
				samplers[i].ShaderRegister = i;
				samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
			}
			desc.Desc_1_1.NumStaticSamplers = MATERIAL_MAX_TEXTURES;
			desc.Desc_1_1.pStaticSamplers = samplers;
			desc.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE; // no input assembler/rasterizer for compute

			for (const bool bindless : { false, true })
			{
				if (bindless && FeatureOptions.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_2)
					break;
				desc.Desc_1_1.NumParameters = bindless ? _countof(rootParams) : ComputeBindlessRootSlot;
				ComPtr<ID3DBlob> serialized, errors;
				HRESULT hr = D3D12SerializeVersionedRootSignature(&desc, &serialized, &errors);
				if (FAILED(hr))
				{
					if (errors)
						os::Printer::log("CD3D12Driver: D3D12SerializeVersionedRootSignature (compute): ",
							static_cast<const char*>(errors->GetBufferPointer()), ELL_ERROR);
					else
						os::Printer::log("CD3D12Driver: D3D12SerializeVersionedRootSignature (compute) a echoue", ELL_ERROR);
					return false;
				}

				ComPtr<ID3D12RootSignature>& signature = bindless ? ComputeBindlessRootSignature : ComputeRootSignature;
				hr = Device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
					IID_PPV_ARGS(&signature));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: CreateRootSignature (compute) a echoue", ELL_ERROR);
					return false;
				}
				CD3D12PipelineLibrary::identify(signature.Get(), serialized.Get());
			}

			return true;
		}

		ID3D12PipelineState* CD3D12Driver::getOrCreateComputePSO(ID3DBlob* computeShader, bool bindless)
		{
			// The owner's for every context, which may ask from their own threads.
			if (ResourceOwner != this)
				return ResourceOwner->getOrCreateComputePSO(computeShader, bindless);
			if (!computeShader || !ComputeRootSignature)
				return nullptr;
			const size_t hash = std::hash<void*>()(computeShader);
			{
				std::lock_guard<std::mutex> lock(ComputePSOMutex);
				auto it = ComputePSOCache.find(hash);
				if (it != ComputePSOCache.end())
					return it->second.Get();
			}

			// Not under the lock: another context may want one that is there already.
			ComPtr<ID3D12PipelineState> pso = PipelineLibrary.getCompute(
				(bindless ? ComputeBindlessRootSignature : ComputeRootSignature).Get(), computeShader);
			if (!pso)
				return nullptr;

			std::lock_guard<std::mutex> lock(ComputePSOMutex);
			ComputePSOCache[hash] = pso;
			return pso.Get();
		}

		// S3DVertex (Pos 12b + Normal 12b + Color 4b packed ARGB + TCoords 8b = 36b stride).
		// See the comment at the top of CD3D12DefaultShaders.h -- must stay in sync
		// with the layout expected by D3D12DefaultShaderHLSL.
		static const D3D12_INPUT_ELEMENT_DESC kS3DVertexInputLayout[4] =
		{
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			// R8G8B8A8 and NOT B8G8R8A8, even though SColor (u32 0xAARRGGBB) is B,G,R,A in memory:
			// CD3D11VertexDescriptor::getFormat() returns R8G8B8A8_UNORM for any UBYTE*4 and doesn't
			// correct anything either. Engine shaders that care about the true color compensate
			// themselves with a ".bgra" (see IrrRocketRenderer's RmlUI shader) -- same reasoning
			// as for textures, see getD3D12ColorFormat() in CD3D12Texture.cpp.
			{ "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM,  0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		};

		//! Returns the CD3D12MaterialRenderer registered for this MaterialType, or nullptr
		//! if the index is out of bounds (stale/corrupt MaterialType) or if the entry exists but
		//! wasn't built by this driver (a "foreign" renderer registered via
		//! addMaterialRenderer(), see NativeRenderers).
		const CD3D12MaterialRenderer* CD3D12Driver::getNativeMaterialRenderer(const SMaterial& material) const
		{
			return getNativeRenderer(material.MaterialType);
		}

		ID3DBlob* CD3D12Driver::getSolidVertexShader() const
		{
			const CD3D12MaterialRenderer* solid = getNativeRenderer(EMT_SOLID);
			return solid ? solid->VS.Get() : nullptr;
		}

		ID3DBlob* CD3D12Driver::getSolidPixelShader() const
		{
			const CD3D12MaterialRenderer* solid = getNativeRenderer(EMT_SOLID);
			return solid ? solid->PS.Get() : nullptr;
		}

		ID3DBlob* CD3D12Driver::choosePixelShaderForMaterial(const SMaterial& material, IVertexDescriptor* descriptor) const
		{
			const CD3D12MaterialRenderer* renderer = getNativeMaterialRenderer(material);
			// EVT_2TCOORDS mesh AND a renderer that has a UV2 variant (the 12
			// multi-texture materials) -> Layer1Texture samples at its own UV (see
			// CD3D12DefaultShaders.h) rather than at the same UV as BaseTexture.
			if (renderer && renderer->PS2TCoords && descriptor && descriptor->getID() == EVT_2TCOORDS)
				return renderer->PS2TCoords.Get();
			// EMT_SOLID fallback: MaterialType never registered (registry not yet populated,
			// corrupt material) or "foreign" renderer (see above) -- draw solid opaque
			// rather than dereference a null ID3DBlob* in getOrCreate()/D3DCompile.
			return (renderer && renderer->PS) ? renderer->PS.Get() : getSolidPixelShader();
		}

		ID3DBlob* CD3D12Driver::chooseVertexShaderForMaterial(const SMaterial& material, IVertexDescriptor* descriptor) const
		{
			const CD3D12MaterialRenderer* renderer = getNativeMaterialRenderer(material);
			if (renderer && renderer->VS2TCoords && descriptor && descriptor->getID() == EVT_2TCOORDS)
				return renderer->VS2TCoords.Get();
			return (renderer && renderer->VS) ? renderer->VS.Get() : getSolidVertexShader();
		}

		D3D12_BLEND CD3D12Driver::getD3D12BlendFactor(E_BLEND_FACTOR factor, bool forAlphaChannel)
		{
			switch (factor)
			{
			case EBF_ZERO: return D3D12_BLEND_ZERO;
			case EBF_ONE: return D3D12_BLEND_ONE;
			case EBF_DST_COLOR: return forAlphaChannel ? D3D12_BLEND_DEST_ALPHA : D3D12_BLEND_DEST_COLOR;
			case EBF_ONE_MINUS_DST_COLOR: return forAlphaChannel ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
			case EBF_SRC_COLOR: return forAlphaChannel ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_SRC_COLOR;
			case EBF_ONE_MINUS_SRC_COLOR: return forAlphaChannel ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
			case EBF_SRC_ALPHA: return D3D12_BLEND_SRC_ALPHA;
			case EBF_ONE_MINUS_SRC_ALPHA: return D3D12_BLEND_INV_SRC_ALPHA;
			case EBF_DST_ALPHA: return D3D12_BLEND_DEST_ALPHA;
			case EBF_ONE_MINUS_DST_ALPHA: return D3D12_BLEND_INV_DEST_ALPHA;
			case EBF_SRC_ALPHA_SATURATE: return D3D12_BLEND_SRC_ALPHA_SAT;
			// Dual-source: the pixel shader's SV_Target1. Render target 0 only, the caller checks.
			case EBF_SRC1_COLOR: return forAlphaChannel ? D3D12_BLEND_SRC1_ALPHA : D3D12_BLEND_SRC1_COLOR;
			case EBF_ONE_MINUS_SRC1_COLOR: return forAlphaChannel ? D3D12_BLEND_INV_SRC1_ALPHA : D3D12_BLEND_INV_SRC1_COLOR;
			case EBF_SRC1_ALPHA: return D3D12_BLEND_SRC1_ALPHA;
			case EBF_ONE_MINUS_SRC1_ALPHA: return D3D12_BLEND_INV_SRC1_ALPHA;
			case EBF_CONSTANT: return D3D12_BLEND_BLEND_FACTOR;
			case EBF_ONE_MINUS_CONSTANT: return D3D12_BLEND_INV_BLEND_FACTOR;
			default: return D3D12_BLEND_ONE;
			}
		}

		D3D12_BLEND_OP CD3D12Driver::getD3D12BlendOp(u32 operation)
		{
			switch (operation)
			{
			case EBO_SUBTRACT: return D3D12_BLEND_OP_SUBTRACT;
			case EBO_REVSUBTRACT: return D3D12_BLEND_OP_REV_SUBTRACT;
			// The _FACTOR and _ALPHA variants have no equivalent, the plain ones are the closest.
			case EBO_MIN: case EBO_MIN_FACTOR: case EBO_MIN_ALPHA: return D3D12_BLEND_OP_MIN;
			case EBO_MAX: case EBO_MAX_FACTOR: case EBO_MAX_ALPHA: return D3D12_BLEND_OP_MAX;
			default: return D3D12_BLEND_OP_ADD;
			}
		}

		void CD3D12Driver::warnSecondSource() const
		{
			if (!WarnedSrc1OnMrtSlot)
				os::Printer::log("CD3D12Driver: EBF_SRC1_* is only valid on render target 0, using EBF_ONE on the "
					"other targets", ELL_WARNING);
			WarnedSrc1OnMrtSlot = true;
		}

		bool CD3D12Driver::usesBlendConstant(const SMaterial& material, const CD3D12MaterialRenderer* renderer) const
		{
			SMaterialBlend blend;
			for (u32 i = 0; i < (material.TargetBlendOperation ? MATERIAL_MAX_BLEND_TARGETS : 1); ++i)
				if (blend.read(material, i) && blend.usesConstant())
					return true;
			// These read their factors from MaterialTypeParam.
			return MrtBlend.Constant || material.MaterialType == EMT_ONETEXTURE_BLEND ||
				(renderer && renderer->BaseMaterialType == EMT_ONETEXTURE_BLEND);
		}

		D3D12_DEPTH_STENCILOP_DESC CD3D12Driver::getD3D12StencilFace(const SStencilFace& face)
		{
			// D3D12_STENCIL_OP lists the E_STENCIL_OP values in the same order, from 1.
			return { static_cast<D3D12_STENCIL_OP>(face.FailOp + 1), static_cast<D3D12_STENCIL_OP>(face.DepthFailOp + 1),
				static_cast<D3D12_STENCIL_OP>(face.PassOp + 1), getD3D12DepthFunc(static_cast<E_COMPARISON_FUNC>(face.Func)) };
		}

		bool CD3D12Driver::formatSupportsLogicOp(DXGI_FORMAT format) const
		{
			std::map<DXGI_FORMAT, bool>::const_iterator cached = LogicOpFormatSupport.find(format);
			if (cached != LogicOpFormatSupport.end())
				return cached->second;
			D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
			support.Format = format;
			bool ok = false;
			if (Device && SUCCEEDED(Device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
				ok = (support.Support2 & D3D12_FORMAT_SUPPORT2_OUTPUT_MERGER_LOGIC_OP) != 0;
			LogicOpFormatSupport[format] = ok;
			return ok;
		}

		bool CD3D12Driver::targetsSupportLogicOp(u32 colorMasks) const
		{
			if ((MrtBlend.Mask && CurrentRTVCount > 1) || !sameColorMasks(colorMasks))
				return false;
			for (UINT i = 0; i < CurrentRTVCount && i < 8; ++i)
				if (!formatSupportsLogicOp(CurrentRTVFormats[i]))
					return false;
			return true;
		}

		D3D12_COMPARISON_FUNC CD3D12Driver::getD3D12DepthFunc(E_COMPARISON_FUNC func)
		{
			switch (func)
			{
			case ECFN_LESSEQUAL: return D3D12_COMPARISON_FUNC_LESS_EQUAL;
			case ECFN_EQUAL: return D3D12_COMPARISON_FUNC_EQUAL;
			case ECFN_LESS: return D3D12_COMPARISON_FUNC_LESS;
			case ECFN_NOTEQUAL: return D3D12_COMPARISON_FUNC_NOT_EQUAL;
			case ECFN_GREATEREQUAL: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
			case ECFN_GREATER: return D3D12_COMPARISON_FUNC_GREATER;
			case ECFN_ALWAYS: return D3D12_COMPARISON_FUNC_ALWAYS;
			case ECFN_NEVER: return D3D12_COMPARISON_FUNC_NEVER;
			case ECFN_DISABLED: default: return D3D12_COMPARISON_FUNC_ALWAYS;
			}
		}

		SPSOKey CD3D12Driver::buildPSOKeyFromMaterial(const SMaterial& material, IVertexDescriptor* descriptor,
			scene::E_PRIMITIVE_TYPE primitiveType) const
		{
			SPSOKey key;
			key.VSHash = std::hash<void*>()(chooseVertexShaderForMaterial(material, descriptor));
			key.PSHash = std::hash<void*>()(choosePixelShaderForMaterial(material, descriptor));

			// resolveInputLayout() falls back to kS3DVertexInputLayout if descriptor is
			// null -- same result as before for all callers that don't pass a
			// descriptor (2D/immediate drawing, shadow volumes, occlusion queries).
			std::vector<D3D12_INPUT_ELEMENT_DESC> layoutStorage;
			const D3D12_INPUT_ELEMENT_DESC* layoutElements = nullptr;
			UINT layoutCount = 0;
			const CD3D12MaterialRenderer* renderer = getNativeMaterialRenderer(material);
			key.Mesh = renderer && renderer->Mesh;
			if (!key.Mesh)
				resolveInputLayout(descriptor, layoutStorage, layoutElements, layoutCount);
			key.InputLayoutHash = hashInputLayout(layoutElements, layoutCount);

			// "Base" blend read from the CD3D12MaterialRenderer registered for this
			// MaterialType (see createBuiltInMaterialRenderers() for the ~24 built-in types,
			// registerUserShaderMaterial() for user shaders) -- replaces the old
			// switch(material.MaterialType), same result for each type.
			if (renderer)
			{
				key.BlendMode = renderer->BlendMode;
				key.CustomSrcBlend = renderer->CustomSrcBlend;
				key.CustomDestBlend = renderer->CustomDestBlend;
				key.CustomSrcBlendAlpha = renderer->CustomSrcBlendAlpha;
				key.CustomDestBlendAlpha = renderer->CustomDestBlendAlpha;
				key.CustomBlendOp = key.CustomBlendOpAlpha = renderer->CustomBlendOp;
				// Milestone B: two materials can only share a PSO if they have the same
				// GS (or none) AND the same stream-output mode (see SPSOKey::GSHash/StreamOutputHash).
				if (renderer->GS)
					key.GSHash = std::hash<void*>()(renderer->GS.Get());
				if (renderer->StreamOutputVertexType)
					key.StreamOutputHash = std::hash<void*>()(renderer->StreamOutputVertexType);
				// Milestone C: HS/DS only exist together (see CD3D12MaterialRenderer::HS/DS) --
				// their presence switches the topology to PATCH, the only value D3D12 accepts for
				// a PSO with HS/DS bound (see drawMeshBuffer(), which must then emit
				// D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST rather than triangle-list).
				// Require HS *and* DS: getPSOForMaterial() only passes non-null blobs to the PSO, so
				// an HS without a DS produced a PATCH topology without a complete tessellation stage, which
				// D3D12 validation rejects ("the input topology type is patch. You need either a
				// Hull Shader and Domain Shader, or a Geometry Shader") -> E_INVALIDARG, material
				// never drawn. Without both, keep a regular triangle topology.
				if (renderer->HS && renderer->DS)
				{
					key.HSHash = std::hash<void*>()(renderer->HS.Get());
					key.DSHash = std::hash<void*>()(renderer->DS.Get());
					key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
				}
				else if (key.Mesh && renderer->HS)
					key.HSHash = std::hash<void*>()(renderer->HS.Get());
			}
			else
			{
				// MaterialType never registered, or "foreign" renderer (see
				// SD3D12MaterialRendererEntry::Native): opaque fallback, same as choosePixelShaderForMaterial().
				key.BlendMode = SPSOKey::EBlendMode::None;
			}

			// Must agree with the root signature getPSOForMaterial() actually passes to
			// CD3D12PSOCache::getOrCreate(), hence the shared rootSignatureForRenderer().
			key.RootSignatureHash = std::hash<void*>()(rootSignatureForRenderer(renderer));

			// EMT_ONETEXTURE_BLEND: "BlendFunc = source * sourceFactor + dest * destFactor"
			// (EMaterialTypes.h), factors encoded PER INSTANCE in SMaterial::MaterialTypeParam
			// via pack_textureBlendFunc() -- unlike the rest of the fields above, these can't
			// be "baked" once and for all into the registered CD3D12MaterialRenderer
			// (two SMaterial with the same EMT_ONETEXTURE_BLEND MaterialType can have different
			// factors), so always decoded here on every call, unchanged from before. This
			// driver only decodes the non-separate variant (same RGB/alpha factor, see
			// SPSOKey::CustomSrcBlend/CustomDestBlend) -- pack_textureBlendFuncSeparate() (distinct
			// RGB/alpha factors) is not handled here.
			// Also applies to a user shader whose BASE material is EMT_ONETEXTURE_BLEND
			// (see CD3D12MaterialRenderer::BaseMaterialType): its MaterialType is a user
			// index, not EMT_ONETEXTURE_BLEND, but its factors are still encoded per instance
			// in MaterialTypeParam exactly the same way.
			if (material.MaterialType == EMT_ONETEXTURE_BLEND ||
				(renderer && renderer->BaseMaterialType == EMT_ONETEXTURE_BLEND))
			{
				E_BLEND_FACTOR srcFact, dstFact;
				E_MODULATE_FUNC modulate;
				u32 alphaSource;
				unpack_textureBlendFunc(srcFact, dstFact, modulate, alphaSource, material.MaterialTypeParam);
				key.BlendMode = SPSOKey::EBlendMode::Custom;
				key.CustomSrcBlend = getD3D12BlendFactor(srcFact, false);
				key.CustomDestBlend = getD3D12BlendFactor(dstFact, false);
				// D3D11's ONETEXTURE_BLEND never sets the alpha factors: they stay at reset() ZERO/ZERO.
				key.CustomSrcBlendAlpha = D3D12_BLEND_ZERO;
				key.CustomDestBlendAlpha = D3D12_BLEND_ZERO;
				// modulate and alphaSource are ignored, as in CD3D11MaterialRenderer_ONETEXTURE_BLEND.
			}

			// The 12 single-UV multi-texture types (EMT_SOLID_2_LAYER, EMT_LIGHTMAP*,
			// EMT_DETAIL_MAP, EMT_SPHERE_MAP, EMT_REFLECTION_2_LAYER,
			// EMT_TRANSPARENT_REFLECTION_2_LAYER) now have their own PS/BlendMode (see
			// createBuiltInMaterialRenderers(), CD3D12DefaultShaders.h) -- no longer a "solid" fallback.
			// The 6 normal map/parallax map types (EVT_TANGENTS) also have their own
			// VS (VSMainTangents)/PS/BlendMode now (see createBuiltInMaterialRenderers()).
			// The 12 types above now sample Layer1Texture at a dedicated UV
			// (TEXCOORD1, distinct from BaseTexture) when the drawn mesh uses the
			// "2tcoords" descriptor (EVT_2TCOORDS) -- see choosePixelShaderForMaterial()/
			// chooseVertexShaderForMaterial() (VS2TCoords/PS2TCoords) and the comment at the top of
			// CD3D12DefaultShaders.h. BlendMode/CustomSrcBlend/etc. above stay the same for
			// both variants (only the PS/VS changes, not the PSO blend state).

			// SMaterial::BlendOperation/BlendFactor, generic and independent of MaterialType --
			// a mechanism that COpenGLDriver/CD3D9Driver/CD3D8Driver apply in their
			// setBasicRenderStates(), and that CD3D11Driver itself NEVER reads (verified: neither
			// "BlendOperation" nor "BlendFactor" appear in CD3D11*.cpp).
			//
			// BlendFactor != 0 is essential, not just a safety guard: EMF_BLEND_OPERATION
			// only sets BlendOperation = EBO_ADD (SMaterial::setFlag()) without ever touching
			// BlendFactor, which therefore stays 0 until the caller has explicitly packed
			// factors (pack_textureBlendFunc[Separate]()). But unpack_textureBlendFuncSeparate(0)
			// returns EBF_ZERO EVERYWHERE: the blend becomes src*0 + dst*0, i.e. BLACK. A node
			// that merely calls setMaterialFlag(EMF_BLEND_OPERATION, true) -- a flag inert under
			// D3D11, hence set freely all over typical engine content (lens-flare-style
			// billboards in particular) -- would end up rendered entirely black, in the
			// process overwriting the correct blend inherited from its base E_MATERIAL_TYPE (see
			// registerUserShaderMaterial(), which already includes the lens flares' additive blend).
			//
			// Without real factors, nothing is touched and the base blend above is kept.
			SMaterialBlend blend;
			if (blend.read(material, 0))
			{
				key.BlendMode = SPSOKey::EBlendMode::Custom;
				key.CustomBlendOp = getD3D12BlendOp(blend.ColorOp);
				key.CustomBlendOpAlpha = getD3D12BlendOp(blend.AlphaOp);
				key.CustomSrcBlend = getD3D12BlendFactor(blend.SrcColor, false);
				key.CustomDestBlend = getD3D12BlendFactor(blend.DstColor, false);
				key.CustomSrcBlendAlpha = getD3D12BlendFactor(blend.SrcAlpha, true);
				key.CustomDestBlendAlpha = getD3D12BlendFactor(blend.DstAlpha, true);
			}
			// Minimum and maximum ignore the factors; the debug layer warns about any other than ONE.
			if (key.CustomBlendOp >= D3D12_BLEND_OP_MIN)
				key.CustomSrcBlend = key.CustomDestBlend = D3D12_BLEND_ONE;
			if (key.CustomBlendOpAlpha >= D3D12_BLEND_OP_MIN)
				key.CustomSrcBlendAlpha = key.CustomDestBlendAlpha = D3D12_BLEND_ONE;

			// DepthEnable/StencilEnable set to TRUE with DSVFormat==UNKNOWN (see below) is
			// rejected by D3D12 (CreateGraphicsPipelineState) -- a material that requests the depth
			// test must fall back to no test at all if the current scene has no DSV bound,
			// not just have its DSVFormat set to UNKNOWN independently.
			key.DepthTestEnable = CurrentSceneHasDepthStencil && (material.ZBuffer != ECFN_DISABLED);
			// Same gate as CD3D11Driver::setBasicRenderStates(); a foreign renderer counts as opaque.
			key.DepthWriteEnable = material.ZWriteEnable && key.DepthTestEnable &&
				(AllowZWriteOnTransparent || (!material.isTransparent() && !(renderer && renderer->isTransparent())));
			key.DepthFunc = getD3D12DepthFunc(static_cast<E_COMPARISON_FUNC>(material.ZBuffer));

			key.CullMode = material.BackfaceCulling ?
				(material.FrontfaceCulling ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_BACK) :
				(material.FrontfaceCulling ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_NONE);
			// Both flags set: front wins, exactly as CD3D11Driver::setBasicRenderStates().

			key.FillMode = material.Wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;

			// SMaterial::ColorMask, same mapping as CD3D11Driver::setBasicRenderStates(): the
			// ECP_* bits (SMaterial.h) don't numerically correspond to the D3D12_COLOR_WRITE_ENABLE_*
			// bits, an explicit mapping is required.
			key.RenderTargetWriteMask =
				((material.ColorMask & ECP_RED)   ? D3D12_COLOR_WRITE_ENABLE_RED   : 0) |
				((material.ColorMask & ECP_GREEN) ? D3D12_COLOR_WRITE_ENABLE_GREEN : 0) |
				((material.ColorMask & ECP_BLUE)  ? D3D12_COLOR_WRITE_ENABLE_BLUE  : 0) |
				((material.ColorMask & ECP_ALPHA) ? D3D12_COLOR_WRITE_ENABLE_ALPHA : 0);

			if (queryFeature(EVDF_POLYGON_OFFSET))
			{
				const SPolygonOffset offset = getPolygonOffset(material);
				key.DepthBias = core::round32(offset.Bias);
				key.SlopeScaledDepthBias = offset.Slope;
				key.DepthBiasClamp = offset.Clamp;
			}
			key.DepthClamp = material.DepthClamp && queryFeature(EVDF_DEPTH_CLAMP);
			// Milestone C: don't overwrite the PATCH set above when renderer->HS is present -- a
			// PSO with HS/DS bound only accepts PATCH regardless of the caller's native
			// topology (drawMeshBuffer() then converts each triangle to a 3-point patch, see
			// its own comment). Otherwise: the PSO must have the same
			// D3D12_PRIMITIVE_TOPOLOGY_TYPE as the one actually submitted to IASetPrimitiveTopology --
			// a GS that declares a point/line input primitive (see CD3D12MaterialRenderer::GS,
			// stream-output) requires a PSO of the same type, otherwise it doesn't execute.
			if (key.TopologyType != D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH)
			{
				// Must stay the exact counterpart of mapMeshPrimitiveTypeToTopology(): D3D12 requires
				// the PSO's D3D12_PRIMITIVE_TOPOLOGY_TYPE to match the topology submitted to
				// IASetPrimitiveTopology(), otherwise the draw is rejected.
				switch (primitiveType)
				{
				case scene::EPT_POINT_SPRITES:
				case scene::EPT_POINTS:
					key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
					break;
				case scene::EPT_LINES:
				case scene::EPT_LINE_LOOP:
				case scene::EPT_LINE_STRIP:
				case scene::EPT_LINES_ADJACENCY:
				case scene::EPT_LINE_STRIP_ADJACENCY:
					key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
					break;
				case scene::EPT_CONTROL_POINT:
					key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
					break;
				default:
					key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
					break;
				}
				// SMaterial::PointCloud: neither D3D11 nor D3D12 have an equivalent to D3D8/D3D9's
				// D3DFILL_POINT (rasterizing only the vertices of a triangle topology as points,
				// without touching the index/vertex buffers) -- D3D12_FILL_MODE only has WIREFRAME/SOLID.
				// Approximated here by switching the topology to POINT (drawMeshBuffer() then submits
				// D3D_PRIMITIVE_TOPOLOGY_POINTLIST), which gives an equivalent render for a
				// non-shared, non-indexed mesh (each vertex drawn as a point) even though the number of points
				// emitted differs from native D3DFILL_POINT on an indexed mesh sharing vertices.
				if (material.PointCloud)
					key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
			}
			// NumRenderTargets/RTVFormats reflect the target(s) actually bound by
			// the last setRenderTarget() (see CurrentRTVCount/CurrentRTVFormats, updated by
			// setRenderTarget()/beginScene()) rather than a hardcoded DXGI_FORMAT_R8G8B8A8_UNORM
			// -- necessary for the PSO to exactly match what OMSetRenderTargets() has
			// actually bound (D3D12 requires NumRenderTargets/RTVFormats[] to be identical between the PSO
			// and the current binding), and therefore for MRT (2+ targets) to work at all.
			setTargetFormats(key);
			key.PassColorMask = combineColorMasks(key.PassColorMask, material.TargetColorMask, CurrentRTVCount);
			// A PSO whose DSVFormat != UNKNOWN requires a DSV actually bound to the draw (see
			// CurrentSceneHasDepthStencil, updated by beginScene()) -- otherwise D3D12 rejects the
			// DrawIndexedInstanced/DrawInstanced ("A null depth stencil view may only be bound when
			// the pipeline state depth stencil format is UNKNOWN", found via the debug layer while
			// diagnosing VSGS_StreamOutput_ReadbackValidation, which calls
			// beginScene(backBuffer, false) -- no zBuffer for a pure stream-output pass).
			// CurrentDSVFormat, not DepthStencilFormat: the bound depth target isn't
			// necessarily the driver's depth buffer (see CurrentDSVFormat).
			key.DSVFormat = CurrentSceneHasDepthStencil ? CurrentDSVFormat : DXGI_FORMAT_UNKNOWN;
			key.DepthBounds = usesDepthBounds(material) && key.DSVFormat != DXGI_FORMAT_UNKNOWN;

			// Without a stencil plane the pipeline would be refused.
			if (material.Stencil.Enable && queryFeature(EVDF_STENCIL_STATE))
			{
				if (hasStencil(key.DSVFormat))
				{
					key.StencilEnable = true;
					key.StencilReadMask = material.Stencil.ReadMask;
					key.StencilWriteMask = material.Stencil.WriteMask;
					key.StencilFront = getD3D12StencilFace(material.Stencil.Front);
					key.StencilBack = getD3D12StencilFace(material.Stencil.Back);
				}
				else if (!WarnedNoStencilPlane)
				{
					os::Printer::log("CD3D12Driver: the bound depth buffer has no stencil plane, SMaterial::Stencil ignored", ELL_WARNING);
					WarnedNoStencilPlane = true;
				}
			}
			// SMaterial::AntiAliasing & EAAM_ALPHA_TO_COVERAGE, as CD3D11Driver::setBasicRenderStates().
			key.AlphaToCoverage = (material.AntiAliasing & EAAM_ALPHA_TO_COVERAGE) != 0;

			// Rasterizer multisample/line AA, same conditions as CD3D11Driver::setBasicRenderStates().
			if (FeatureEnabled[EVDF_TEXTURE_MULTISAMPLING])
				key.MultisampleEnable = 1;
			if (Params.AntiAlias)
			{
				key.MultisampleEnable = (material.AntiAliasing & (EAAM_SIMPLE | EAAM_QUALITY)) ? 1 : 0;
				key.AntialiasedLine = (material.AntiAliasing & EAAM_LINE_SMOOTH) != 0;
			}

			// The D3D11.x material state, each behind its capability (see doc/d3d11-feature-api.md).
			key.SampleMask = material.SampleMask;
			if (material.LogicOp != ELO_NONE)
			{
				if (!FeatureOptions.OutputMergerLogicOp)
				{
					if (!WarnedNoLogicOp)
						os::Printer::log("CD3D12Driver: SMaterial::LogicOp needs EVDF_LOGIC_OP, ignored", ELL_WARNING);
					WarnedNoLogicOp = true;
				}
				else if (!targetsSupportLogicOp(key.PassColorMask))
				{
					// The runtime refuses the PSO otherwise (UNORM targets on most hardware; see
					// getDriverAttributes() "LogicOpOnUnorm").
					if (!WarnedLogicOpFormat)
						os::Printer::log("CD3D12Driver: SMaterial::LogicOp ignored, it needs render targets of a format "
							"with logic ops (use an integer format), all with one color mask", ELL_WARNING);
					WarnedLogicOpFormat = true;
				}
				else
				{
					// E_LOGIC_OP minus ELO_NONE lists the D3D12_LOGIC_OP values in order.
					key.LogicOpEnable = true;
					key.LogicOp = static_cast<D3D12_LOGIC_OP>(material.LogicOp - 1);
				}
			}
			if (material.ConservativeRaster)
			{
				if (FeatureOptions.ConservativeRasterizationTier != D3D12_CONSERVATIVE_RASTERIZATION_TIER_NOT_SUPPORTED)
					key.ConservativeRaster = true;
				else if (!WarnedNoConservativeRaster)
				{
					os::Printer::log("CD3D12Driver: SMaterial::ConservativeRaster needs EVDF_CONSERVATIVE_RASTERIZATION, ignored", ELL_WARNING);
					WarnedNoConservativeRaster = true;
				}
			}

			// The IRenderTarget overrides of the bound MRT set, slots 1 and up.
			if (MrtBlend.Mask && CurrentRTVCount > 1)
			{
				key.TargetOverrideMask = MrtBlend.Mask & 0xFEu;
				for (UINT i = 1; i < 8; ++i)
				{
					if (!(key.TargetOverrideMask & (1u << i)))
						continue;
					key.TargetBlendEnable[i] = MrtBlend.Enable[i];
					key.TargetSrcBlend[i] = MrtBlend.Src[i];
					key.TargetDestBlend[i] = MrtBlend.Dest[i];
					key.TargetBlendOp[i] = key.TargetBlendOpAlpha[i] = D3D12_BLEND_OP_ADD;
					key.TargetSrcBlendAlpha[i] = MrtBlend.SrcAlpha[i];
					key.TargetDestBlendAlpha[i] = MrtBlend.DestAlpha[i];
					key.TargetWriteMask[i] = MrtBlend.Write[i];
				}
			}

			// The targets the material blends into in its own way. The logic operation and a second pixel shader
			// output don't go with blending per target.
			if (material.TargetBlendOperation && CurrentRTVCount > 1 && !key.LogicOpEnable &&
				!(blend.read(material, 0) && blend.usesSecondSource()))
			{
				for (UINT i = 1; i < CurrentRTVCount && i < 8; ++i)
				{
					if (!blend.read(material, i))
						continue;
					if (blend.BadSource)
						warnSecondSource();
					if (!(key.TargetOverrideMask & (1u << i)))
						key.TargetWriteMask[i] = key.RenderTargetWriteMask;
					key.TargetOverrideMask |= static_cast<UINT8>(1u << i);
					key.TargetBlendEnable[i] = TRUE;
					key.TargetBlendOp[i] = getD3D12BlendOp(blend.ColorOp);
					key.TargetBlendOpAlpha[i] = getD3D12BlendOp(blend.AlphaOp);
					const bool factors = key.TargetBlendOp[i] < D3D12_BLEND_OP_MIN, factorsAlpha = key.TargetBlendOpAlpha[i] < D3D12_BLEND_OP_MIN;
					key.TargetSrcBlend[i] = factors ? getD3D12BlendFactor(blend.SrcColor, false) : D3D12_BLEND_ONE;
					key.TargetDestBlend[i] = factors ? getD3D12BlendFactor(blend.DstColor, false) : D3D12_BLEND_ONE;
					key.TargetSrcBlendAlpha[i] = factorsAlpha ? getD3D12BlendFactor(blend.SrcAlpha, true) : D3D12_BLEND_ONE;
					key.TargetDestBlendAlpha[i] = factorsAlpha ? getD3D12BlendFactor(blend.DstAlpha, true) : D3D12_BLEND_ONE;
				}
			}

			return key;
		}

		ID3D12PipelineState* CD3D12Driver::getPSOForMaterial(const SMaterial& material, IVertexDescriptor* descriptor,
			scene::E_PRIMITIVE_TYPE primitiveType, D3D12_INDEX_BUFFER_STRIP_CUT_VALUE stripCut)
		{
			SPSOKey key = buildPSOKeyFromMaterial(material, descriptor, primitiveType);
			key.StripCut = stripCut;
			const CD3D12MaterialRenderer* renderer = getNativeMaterialRenderer(material);
			ID3DBlob* gs = (renderer && renderer->GS) ? renderer->GS.Get() : nullptr;
			ID3DBlob* hs = (renderer && renderer->HS) ? renderer->HS.Get() : nullptr;
			ID3DBlob* ds = (renderer && renderer->DS) ? renderer->DS.Get() : nullptr;

			// Milestone B: a stream-output GS (StreamOutputVertexType set) adds the
			// SO description to the PSO; built on every call rather than cached on the
			// renderer -- less lifetime to track, and getOrCreate() is already
			// behind a per-SPSOKey cache anyway (see its header comment).
			std::vector<D3D12_SO_DECLARATION_ENTRY> soEntries;
			std::vector<UINT> soStrides;
			bool hasStreamOutput = gs && renderer && renderer->StreamOutputVertexType &&
				buildStreamOutputDeclaration(renderer->StreamOutputVertexType, soEntries, soStrides);
			if (!hasStreamOutput && writesReadOnly(key.writesDepth(), key.writesStencil()))
				return nullptr;
			if (refusesViews(renderer && renderer->NamesSlice, gs != nullptr, hs != nullptr, hasStreamOutput, key.Mesh))
				return nullptr;

			// Same resolution as buildPSOKeyFromMaterial() above (kS3DVertexInputLayout
			// if descriptor is null) -- must stay the same layout as the one already hashed into key,
			// hence the shared resolveInputLayout() rather than two independent fallback paths.
			std::vector<D3D12_INPUT_ELEMENT_DESC> layoutStorage;
			const D3D12_INPUT_ELEMENT_DESC* layoutElements = nullptr;
			UINT layoutCount = 0;
			if (!key.Mesh)
				resolveInputLayout(descriptor, layoutStorage, layoutElements, layoutCount);

			// This material's OWN root signature (see CD3D12MaterialRenderer::RootSignature). Same
			// rootSignatureForRenderer() buildPSOKeyFromMaterial() hashed into key.RootSignatureHash
			// just above -- the cache would otherwise hand back a PSO built against another layout.
			SD3D12PipelineInputs inputs;
			inputs.RootSignature = rootSignatureForRenderer(renderer);
			inputs.VS = chooseVertexShaderForMaterial(material, descriptor);
			inputs.PS = choosePixelShaderForMaterial(material, descriptor);
			useDxilForViews(inputs);
			inputs.GS = gs;
			inputs.HS = hs;
			inputs.DS = ds;
			inputs.InputElements = layoutElements;
			inputs.InputElementCount = layoutCount;
			if (hasStreamOutput)
			{
				inputs.SOEntries = soEntries.data();
				inputs.SOEntryCount = static_cast<UINT>(soEntries.size());
				inputs.SOStrides = soStrides.data();
				inputs.SOStrideCount = static_cast<UINT>(soStrides.size());
				inputs.DisableRasterization = true;
			}
			return PSOCache.getOrCreate(ResourceOwner->PipelineLibrary, key, inputs);
		}

		namespace
		{
			// Milestone B: same table as CD3D11VertexDescriptor::getSemanticName() --
			// shared between buildStreamOutputDeclaration() (SO) and buildInputLayoutDescription()
			// (input layout) below, since D3D12_SO_DECLARATION_ENTRY::SemanticName and
			// D3D12_INPUT_ELEMENT_DESC::SemanticName use the same HLSL naming convention.
			const char* getStreamOutputSemanticName(E_VERTEX_ATTRIBUTE_SEMANTIC semantic)
			{
				switch (semantic)
				{
				case EVAS_POSITION: return "POSITION";
				case EVAS_NORMAL: return "NORMAL";
				case EVAS_COLOR: return "COLOR";
				case EVAS_TEXCOORD0: case EVAS_TEXCOORD1: case EVAS_TEXCOORD2: case EVAS_TEXCOORD3:
				case EVAS_TEXCOORD4: case EVAS_TEXCOORD5: case EVAS_TEXCOORD6: case EVAS_TEXCOORD7:
				case EVAS_TEXCOORD8: case EVAS_TEXCOORD9: case EVAS_TEXCOORD10: case EVAS_TEXCOORD11:
				case EVAS_TEXCOORD12: case EVAS_TEXCOORD13: case EVAS_TEXCOORD14: case EVAS_TEXCOORD15:
					return "TEXCOORD";
				case EVAS_TANGENT: return "TANGENT";
				case EVAS_BINORMAL: return "BINORMAL";
				case EVAS_BLEND_WEIGHTS: return "BLENDWEIGHT";
				case EVAS_BLEND_INDICES: return "BLENDINDICES";
				case EVAS_CUSTOM: return "CUSTOM";
				default: return "POSITION";
				}
			}
		}

		bool CD3D12Driver::buildStreamOutputDeclaration(IVertexDescriptor* descriptor,
			std::vector<D3D12_SO_DECLARATION_ENTRY>& outEntries, std::vector<UINT>& outStrides)
		{
			outEntries.clear();
			outStrides.clear();
			if (!descriptor)
				return false;

			u32 localIndex[EVAS_COUNT] = {};
			u32 maxBufferID = 0;
			const u32 count = descriptor->getAttributeCount();
			for (u32 i = 0; i < count; ++i)
			{
				IVertexAttribute* attr = descriptor->getAttribute(i);
				if (!attr)
					continue;

				D3D12_SO_DECLARATION_ENTRY entry = {};
				entry.Stream = descriptor->getOutputStream(attr->getBufferID());
				entry.SemanticName = getStreamOutputSemanticName(attr->getSemantic());

				E_VERTEX_ATTRIBUTE_SEMANTIC semantic = attr->getSemantic();
				entry.SemanticIndex = (semantic >= EVAS_TEXCOORD0 && semantic <= EVAS_TEXCOORD15) ?
					localIndex[EVAS_TEXCOORD0]++ : localIndex[semantic]++;
				entry.StartComponent = 0;
				// Number of 32-bit scalars captured -- computed from the attribute's byte
				// size rather than its raw element count, same reasoning as
				// CD3D11VertexDescriptor::rebuildOutput() (a packed format like EVAT_UBYTE*4
				// fits in 1 single component, not 4).
				u32 byteCount = attr->getTypeSize() * attr->getElementCount();
				entry.ComponentCount = static_cast<BYTE>(byteCount / 4 > 0 ? byteCount / 4 : 1);
				entry.OutputSlot = static_cast<BYTE>(attr->getBufferID());

				outEntries.push_back(entry);
				if (attr->getBufferID() > maxBufferID)
					maxBufferID = attr->getBufferID();
			}

			if (outEntries.empty())
				return false;

			outStrides.assign(static_cast<size_t>(maxBufferID) + 1, 0);
			for (UINT slot = 0; slot <= maxBufferID; ++slot)
				outStrides[slot] = descriptor->getVertexSize(slot);

			return true;
		}

		// D3D12 equivalent of CD3D11VertexDescriptor::rebuild(), but generic
		// (IVertexAttribute) rather than on a dedicated D3D12 subclass -- same reasoning as
		// buildStreamOutputDeclaration() above (D3D12_INPUT_ELEMENT_DESC[] is just a
		// description consumed by CreateGraphicsPipelineState(), not a persistent object like
		// ID3D11InputLayout, so nothing to cache on the descriptor itself -- rebuilt
		// on every potentially new PSO, already behind CD3D12PSOCache's per-SPSOKey
		// cache). AlignedByteOffset uses D3D12_APPEND_ALIGNED_ELEMENT (as
		// CD3D11VertexDescriptor::rebuild() uses the D3D11 equivalent): assumes the
		// attributes are registered in the same order as the vertex's members in memory
		// (verified for standard/2tcoords/tangents/standardcolorf against S3DVertex/
		// S3DVertex2TCoords/S3DVertexTangents, see createVertexDescriptors()).
		bool CD3D12Driver::buildInputLayoutDescription(IVertexDescriptor* descriptor,
			std::vector<D3D12_INPUT_ELEMENT_DESC>& outElements)
		{
			outElements.clear();
			if (!descriptor)
				return false;

			u32 localIndex[EVAS_COUNT] = {};
			const u32 count = descriptor->getAttributeCount();
			for (u32 i = 0; i < count; ++i)
			{
				IVertexAttribute* attr = descriptor->getAttribute(i);
				if (!attr)
					continue;

				D3D12_INPUT_ELEMENT_DESC desc = {};
				desc.SemanticName = getStreamOutputSemanticName(attr->getSemantic());

				E_VERTEX_ATTRIBUTE_SEMANTIC semantic = attr->getSemantic();
				desc.SemanticIndex = (semantic >= EVAS_TEXCOORD0 && semantic <= EVAS_TEXCOORD15) ?
					localIndex[EVAS_TEXCOORD0]++ : localIndex[semantic]++;
				// No B8G8R8A8 "correction" for EVAS_COLOR: getVertexDXGIFormat() returns
				// R8G8B8A8_UNORM for a UBYTE*4, as on D3D11,
				// and that's the (shifted) convention all of the engine's content is written against
				// -- the engine's shaders carry a ".bgra" on the vertex color to compensate
				// (see CD3D12DefaultShaders.h and IrrRocketRenderer's RmlUI shader), never on
				// textures. See also kS3DVertexInputLayout and getD3D12ColorFormat() (CD3D12Texture.cpp).
				desc.Format = getVertexDXGIFormat(attr->getType(), attr->getElementCount());
				desc.InputSlot = attr->getBufferID();
				desc.AlignedByteOffset = D3D12_APPEND_ALIGNED_ELEMENT;

				if (descriptor->getInstanceDataStepRate(attr->getBufferID()) == EIDSR_PER_VERTEX)
				{
					desc.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
					desc.InstanceDataStepRate = 0;
				}
				else
				{
					desc.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
					desc.InstanceDataStepRate = descriptor->getInstancesPerRecord(attr->getBufferID());
				}

				outElements.push_back(desc);
			}

			return !outElements.empty();
		}

		// Single point of resolution for "which input layout for this draw" -- used by
		// buildPSOKeyFromMaterial() (to hash the right layout into the key) and getPSOForMaterial()
		// (to build the PSO with); both must resolve to the same result for the same
		// descriptor, hence this shared helper rather than two copies of the same fallback logic.
		// A null descriptor (any caller without a scene::IMeshBuffer on hand: 2D/
		// immediate drawing, shadow volumes, occlusion queries -- see their respective comments) falls back
		// to kS3DVertexInputLayout, same behavior as before.
		void CD3D12Driver::resolveInputLayout(IVertexDescriptor* descriptor,
			std::vector<D3D12_INPUT_ELEMENT_DESC>& storage,
			const D3D12_INPUT_ELEMENT_DESC*& outElements, UINT& outCount) const
		{
			if (descriptor && buildInputLayoutDescription(descriptor, storage))
			{
				outElements = storage.data();
				outCount = static_cast<UINT>(storage.size());
			}
			else
			{
				outElements = kS3DVertexInputLayout;
				outCount = _countof(kS3DVertexInputLayout);
			}
		}

		// ================================ Phase 5: drawing ================================

		bool CD3D12Driver::createFrameDrawResources()
		{
			CBVSRVUAVDescriptorSize = Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

			D3D12_HEAP_PROPERTIES uploadHeapProps = {};
			uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

			D3D12_RESOURCE_DESC ringDesc = {};
			ringDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			ringDesc.Width = ConstantRingSizePerFrame;
			ringDesc.Height = 1;
			ringDesc.DepthOrArraySize = 1;
			ringDesc.MipLevels = 1;
			ringDesc.Format = DXGI_FORMAT_UNKNOWN;
			ringDesc.SampleDesc = { 1, 0 };
			ringDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ringDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			for (auto& frame : Frames)
			{
				HRESULT hr = Device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &ringDesc,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&frame.ConstantRing));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: CreateCommittedResource (anneau de constantes) a echoue", ELL_ERROR);
					return false;
				}

				D3D12_RANGE noRead = { 0, 0 };
				hr = frame.ConstantRing->Map(0, &noRead, &frame.ConstantRingMapped);
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: Map (anneau de constantes) a echoue", ELL_ERROR);
					return false;
				}

				D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc = {};
				srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
				srvHeapDesc.NumDescriptors = ShaderVisibleSRVCapacityPerFrame;
				srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
				hr = Device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&frame.ShaderVisibleSRVHeap));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: CreateDescriptorHeap (SRV shader-visible) a echoue", ELL_ERROR);
					return false;
				}
				frame.ShaderVisibleSRVHeapStartCPU = frame.ShaderVisibleSRVHeap->GetCPUDescriptorHandleForHeapStart();
				frame.ShaderVisibleSRVHeapStartGPU = frame.ShaderVisibleSRVHeap->GetGPUDescriptorHandleForHeapStart();

				D3D12_RESOURCE_DESC vbRingDesc = ringDesc;
				vbRingDesc.Width = VertexRingSizePerFrame;
				hr = Device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &vbRingDesc,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&frame.VertexRing));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: CreateCommittedResource (anneau de vertex) a echoue", ELL_ERROR);
					return false;
				}
				hr = frame.VertexRing->Map(0, &noRead, &frame.VertexRingMapped);
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12Driver: Map (anneau de vertex) a echoue", ELL_ERROR);
					return false;
				}
			}

			// PERSISTENT shader-visible sampler heap (a single one, not per frame -- see the
			// header comment on its declaration in CD3D12Driver.h).
			SamplerDescriptorSize = Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
			D3D12_DESCRIPTOR_HEAP_DESC samplerHeapDesc = {};
			samplerHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
			samplerHeapDesc.NumDescriptors = ShaderVisibleSamplerCapacity;
			samplerHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
			HRESULT samplerHr = Device->CreateDescriptorHeap(&samplerHeapDesc, IID_PPV_ARGS(&ShaderVisibleSamplerHeap));
			if (FAILED(samplerHr))
			{
				os::Printer::log("CD3D12Driver: CreateDescriptorHeap (sampler shader-visible) a echoue", ELL_ERROR);
				return false;
			}
			ShaderVisibleSamplerHeapStartCPU = ShaderVisibleSamplerHeap->GetCPUDescriptorHandleForHeapStart();
			ShaderVisibleSamplerHeapStartGPU = ShaderVisibleSamplerHeap->GetGPUDescriptorHandleForHeapStart();

			return addOcclusionQueryBlock() && createGpuTimerResources();
		}

		bool CD3D12Driver::createGpuTimerResources()
		{
			D3D12_QUERY_HEAP_DESC heapDesc = {};
			heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
			heapDesc.Count = GpuTimerQueryCount;
			HRESULT hr = Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&GpuTimerQueryHeap));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateQueryHeap (timestamp) a echoue", ELL_ERROR);
				return false;
			}

			D3D12_HEAP_PROPERTIES readbackHeapProps = {};
			readbackHeapProps.Type = D3D12_HEAP_TYPE_READBACK;

			D3D12_RESOURCE_DESC readbackDesc = {};
			readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			readbackDesc.Width = static_cast<UINT64>(GpuTimerQueryCount) * sizeof(UINT64);
			readbackDesc.Height = 1;
			readbackDesc.DepthOrArraySize = 1;
			readbackDesc.MipLevels = 1;
			readbackDesc.Format = DXGI_FORMAT_UNKNOWN;
			readbackDesc.SampleDesc = { 1, 0 };
			readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			hr = Device->CreateCommittedResource(&readbackHeapProps, D3D12_HEAP_FLAG_NONE, &readbackDesc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&GpuTimerReadback));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommittedResource (timer readback) a echoue", ELL_ERROR);
				return false;
			}

			// Mapped for the driver's lifetime, same scheme as the occlusion readback above.
			hr = GpuTimerReadback->Map(0, nullptr, &GpuTimerReadbackMapped);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: Map (timer readback) a echoue", ELL_ERROR);
				return false;
			}

			if (FAILED(DirectQueue->GetTimestampFrequency(&GpuTimerFrequency)))
			{
				os::Printer::log("CD3D12Driver: GetTimestampFrequency a echoue", ELL_ERROR);
				return false;
			}

			FreeGpuTimerSlots.clear();
			FreeGpuTimerSlots.reserve(GpuTimerNamedSlots);
			for (UINT i = 0; i < GpuTimerNamedSlots; ++i)
				FreeGpuTimerSlots.push_back(GpuTimerNamedSlots - 1 - i);
			for (UINT i = 0; i < EMCS_MAX_TIMER_QUERIES; ++i)
				IdTimers[i].Slot = GpuTimerNamedSlots + i;

			addGpuTimer(GPU_TIMER_WHOLE_FRAME);
			return true;
		}

		bool CD3D12Driver::addOcclusionQueryBlock()
		{
			SD3D12OcclusionBlock block;
			D3D12_QUERY_HEAP_DESC heapDesc = {};
			heapDesc.Type = D3D12_QUERY_HEAP_TYPE_OCCLUSION; // covers OCCLUSION and BINARY_OCCLUSION
			heapDesc.Count = OcclusionBlockSize;
			HRESULT hr = Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&block.Heap));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateQueryHeap (occlusion) a echoue", ELL_ERROR);
				return false;
			}

			D3D12_HEAP_PROPERTIES readbackHeapProps = {};
			readbackHeapProps.Type = D3D12_HEAP_TYPE_READBACK;

			D3D12_RESOURCE_DESC readbackDesc = {};
			readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			readbackDesc.Width = static_cast<UINT64>(OcclusionBlockSize) * sizeof(UINT64);
			readbackDesc.Height = 1;
			readbackDesc.DepthOrArraySize = 1;
			readbackDesc.MipLevels = 1;
			readbackDesc.Format = DXGI_FORMAT_UNKNOWN;
			readbackDesc.SampleDesc = { 1, 0 };
			readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			hr = Device->CreateCommittedResource(&readbackHeapProps, D3D12_HEAP_FLAG_NONE, &readbackDesc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&block.Readback));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommittedResource (occlusion readback) a echoue", ELL_ERROR);
				return false;
			}

			// Mapped for the entire lifetime of the driver: only read after confirming (via Fence)
			// that the ResolveQueryData which produced each slot has actually been executed by the GPU --
			// see updateOcclusionQuery(). No restricted read D3D12_RANGE here because
			// the valid interval changes dynamically per slot.
			void* mapped = nullptr;
			hr = block.Readback->Map(0, nullptr, &mapped);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: Map (occlusion readback) a echoue", ELL_ERROR);
				return false;
			}

			block.Results = static_cast<const UINT64*>(mapped);
			const UINT firstSlot = static_cast<UINT>(OcclusionBlocks.size()) * OcclusionBlockSize;
			OcclusionBlocks.push_back(block);
			for (UINT i = OcclusionBlockSize; i-- > 0;)
				FreeOcclusionSlots.push_back(firstSlot + i);

			return true;
		}

		bool CD3D12Driver::createNullTexture()
		{
			u32 whitePixel = 0xffffffff;
			CD3D12Texture* texture = new CD3D12Texture(ResourceOwner, core::dimension2d<u32>(1, 1), "NullTexture", ECF_A8R8G8B8, false);
			if (!texture->hasDeviceResource() || !texture->hasShaderResourceView())
			{
				texture->drop();
				return false;
			}

			void* mapped = texture->lock(ETLM_WRITE_ONLY);
			if (!mapped)
			{
				texture->drop();
				return false;
			}
			memcpy(mapped, &whitePixel, sizeof(whitePixel));
			texture->unlock();

			// CNullDriver's cache takes the reference; NullTexture is just a shortcut to
			// the object it owns (see its declaration).
			CNullDriver::addTexture(texture);
			texture->drop();
			NullTexture = texture;
			return true;
		}

		bool CD3D12Driver::createStreamOutputResources()
		{
			// StreamOutputCounterUpload: upload heap, mapped once for its entire lifetime
			// (same scheme as ConstantRing/VertexRing) -- permanently holds a UINT64 = 0 per target,
			// the source for the reset-to-zero copied in resetStreamOutputCounter().
			D3D12_HEAP_PROPERTIES uploadHeapProps = {};
			uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

			D3D12_RESOURCE_DESC counterDesc = {};
			counterDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			counterDesc.Width = D3D12_SO_BUFFER_SLOT_COUNT * sizeof(UINT64);
			counterDesc.Height = 1;
			counterDesc.DepthOrArraySize = 1;
			counterDesc.MipLevels = 1;
			counterDesc.Format = DXGI_FORMAT_UNKNOWN;
			counterDesc.SampleDesc = { 1, 0 };
			counterDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			HRESULT hr = Device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE,
				&counterDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&StreamOutputCounterUpload));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommittedResource (StreamOutputCounterUpload) a echoue", ELL_ERROR);
				return false;
			}

			void* mapped = nullptr;
			D3D12_RANGE noRead = { 0, 0 };
			hr = StreamOutputCounterUpload->Map(0, &noRead, &mapped);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: Map (StreamOutputCounterUpload) a echoue", ELL_ERROR);
				return false;
			}
			memset(mapped, 0, static_cast<size_t>(counterDesc.Width));
			StreamOutputCounterUpload->Unmap(0, nullptr); // coherent by construction, its content never varies afterward

			// StreamOutputCounter: default heap (VRAM), the only heap type that supports
			// transitioning to D3D12_RESOURCE_STATE_STREAM_OUT -- its initial content doesn't matter
			// (resetStreamOutputCounter() resets it to 0 before every real use), no need
			// for the beginUpload()/endUploadAndWait() path here.
			D3D12_HEAP_PROPERTIES defaultHeapProps = {};
			defaultHeapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

			// Buffers are always created in COMMON, whatever is asked for.
			hr = Device->CreateCommittedResource(&defaultHeapProps, D3D12_HEAP_FLAG_NONE,
				&counterDesc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&StreamOutputCounter));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: CreateCommittedResource (StreamOutputCounter) a echoue", ELL_ERROR);
				return false;
			}
			StreamOutputCounterState = D3D12_RESOURCE_STATE_COMMON;

			return true;
		}

		void CD3D12Driver::resetStreamOutputCounter()
		{
			if (!StreamOutputCounter || !StreamOutputCounterUpload || !CommandList)
				return;

			if (StreamOutputCounterState != D3D12_RESOURCE_STATE_COPY_DEST)
			{
				CD3DX12_RESOURCE_BARRIER toCopyDest = CD3DX12_RESOURCE_BARRIER::Transition(
					StreamOutputCounter.Get(), StreamOutputCounterState, D3D12_RESOURCE_STATE_COPY_DEST);
				CommandList->ResourceBarrier(1, &toCopyDest);
				StreamOutputCounterState = D3D12_RESOURCE_STATE_COPY_DEST;
			}

			CommandList->CopyBufferRegion(StreamOutputCounter.Get(), 0, StreamOutputCounterUpload.Get(), 0,
				D3D12_SO_BUFFER_SLOT_COUNT * sizeof(UINT64));

			CD3DX12_RESOURCE_BARRIER toStreamOut = CD3DX12_RESOURCE_BARRIER::Transition(
				StreamOutputCounter.Get(), StreamOutputCounterState, D3D12_RESOURCE_STATE_STREAM_OUT);
			CommandList->ResourceBarrier(1, &toStreamOut);
			StreamOutputCounterState = D3D12_RESOURCE_STATE_STREAM_OUT;
		}

		bool CD3D12Driver::setStreamOutputBuffer(scene::IVertexBuffer* buffer)
		{
			return bindStreamOutput(&buffer, buffer ? 1 : 0);
		}

		bool CD3D12Driver::bindStreamOutput(scene::IVertexBuffer* const* buffers, u32 count)
		{
			followScene();
			endStreamPiece();
			CountingStreamOutput = false;

			// The previous targets become readable again as vertex buffers. CommandList is closed outside a
			// scene (see initDriver()), and a caller may call this before beginScene(), which records the
			// targets then.
			for (u32 i = 0; SceneOpen && i < StreamOutputCount; ++i)
				StreamOutputBuffers[i]->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
			if (SceneOpen && StreamOutputCount && !count)
				CommandList->SOSetTargets(0, D3D12_SO_BUFFER_SLOT_COUNT, nullptr);
			StreamOutputCount = 0;
			if (!count)
				return true;

			// Only the buffer type decides (scene::EBT_STREAM), not the mapping hint: it is what puts the buffer
			// on the default heap, which STREAM_OUT needs. EHM_DYNAMIC suits one the CPU reads back.
			CD3D12HardwareBuffer* natives[D3D12_SO_BUFFER_SLOT_COUNT];
			for (u32 i = 0; i < count; ++i)
			{
				auto hwBuff = buffers[i]->getHardwareBuffer();
				if (!hwBuff)
				{
					createHardwareBuffer(buffers[i]);
					hwBuff = buffers[i]->getHardwareBuffer();
				}
				if (!hwBuff || hwBuff->getDriverType() != EDT_DIRECT3D12)
				{
					os::Printer::log("CD3D12Driver::setStreamOutputBuffer: buffer nul ou pas cree par ce driver", ELL_ERROR);
					return false;
				}
				if (hwBuff->getType() != EHBT_STREAM_OUTPUT)
				{
					os::Printer::log("CD3D12Driver::setStreamOutputBuffer: le buffer cible doit avoir ete "
						"declare avec setBufferType(scene::EBT_STREAM) avant sa premiere creation de "
						"ressource GPU (voir IVertexBuffer::setBufferType() / CD3D12HardwareBuffer)", ELL_ERROR);
					return false;
				}
				natives[i] = static_cast<CD3D12HardwareBuffer*>(hwBuff.get());
			}

			// The immediate driver has its counters from initDriver(), a deferred context from here.
			if (!StreamOutputCounter && !createStreamOutputResources())
				return false;

			std::copy(natives, natives + count, StreamOutputBuffers);
			StreamOutputCount = count;
			if (SceneOpen)
				recordStreamOutput(true);
			return true;
		}

		void CD3D12Driver::recordStreamOutput(bool restart)
		{
			D3D12_STREAM_OUTPUT_BUFFER_VIEW views[D3D12_SO_BUFFER_SLOT_COUNT] = {};
			for (u32 i = 0; i < StreamOutputCount; ++i)
			{
				StreamOutputBuffers[i]->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_STREAM_OUT);
				views[i].BufferLocation = StreamOutputBuffers[i]->getResource()->GetGPUVirtualAddress();
				views[i].SizeInBytes = StreamOutputBuffers[i]->getResource()->GetDesc().Width;
				views[i].BufferFilledSizeLocation = StreamOutputCounter->GetGPUVirtualAddress() + i * sizeof(UINT64);
			}
			if (restart)
				resetStreamOutputCounter();
			else
			{
				const CD3DX12_RESOURCE_BARRIER toStreamOut = CD3DX12_RESOURCE_BARRIER::Transition(
					StreamOutputCounter.Get(), StreamOutputCounterState, D3D12_RESOURCE_STATE_STREAM_OUT);
				CommandList->ResourceBarrier(1, &toStreamOut);
				StreamOutputCounterState = D3D12_RESOURCE_STATE_STREAM_OUT;
			}
			CommandList->SOSetTargets(0, D3D12_SO_BUFFER_SLOT_COUNT, views);
		}

		bool CD3D12Driver::setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers)
		{
			if (!resolveStreamOutput(buffers) || !bindStreamOutput(buffers.const_pointer(), buffers.size()))
			{
				bindStreamOutput(nullptr, 0);
				return false;
			}
			if (buffers.empty() || ResourceOwner != this || !createStreamCountResources())
				return true;

			readStreamCaptures(false);
			StreamCaptures.emplace_back();
			CountingStreamOutput = true;
			beginStreamPiece();
			return true;
		}

		void CD3D12Driver::beginStreamPiece()
		{
			if (!SceneOpen || !CountingStreamOutput || StreamPieceOpen)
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
			for (UINT i = 0; i < D3D12_SO_STREAM_COUNT; ++i)
				CommandList->BeginQuery(StreamCountHeap.Get(), D3D12_QUERY_TYPE(D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0 + i),
					capture.Pieces.back() * D3D12_SO_STREAM_COUNT + i);
			StreamPieceOpen = true;
		}

		void CD3D12Driver::endStreamPiece()
		{
			if (!StreamPieceOpen)
				return;
			StreamPieceOpen = false;
			SStreamCapture& capture = StreamCaptures.back();
			for (UINT i = 0; i < D3D12_SO_STREAM_COUNT; ++i)
			{
				const D3D12_QUERY_TYPE type = D3D12_QUERY_TYPE(D3D12_QUERY_TYPE_SO_STATISTICS_STREAM0 + i);
				const UINT index = capture.Pieces.back() * D3D12_SO_STREAM_COUNT + i;
				CommandList->EndQuery(StreamCountHeap.Get(), type, index);
				CommandList->ResolveQueryData(StreamCountHeap.Get(), type, index, 1, StreamCountReadback.Get(),
					index * sizeof(D3D12_QUERY_DATA_SO_STATISTICS));
			}
			capture.FenceValue = FenceValue + 1; // of the submission this list goes with
		}

		void CD3D12Driver::readStreamCaptures(bool wait)
		{
			while (StreamCaptures.size() > (CountingStreamOutput ? 1u : 0u))
			{
				const SStreamCapture& capture = StreamCaptures.front();
				if (Fence->GetCompletedValue() < capture.FenceValue)
				{
					if (!wait)
						return;
					if (capture.FenceValue > FenceValue)
					{
						followScene();
						if (!canSplitScene())
							return;
						flushCommandList(false);
					}
					Fence->SetEventOnCompletion(capture.FenceValue, FenceEvent);
					::WaitForSingleObject(FenceEvent, INFINITE);
				}
				for (u32 stream = 0; stream < 4; ++stream)
				{
					StreamCounts[stream] = SStreamOutputResult();
					for (UINT piece : capture.Pieces)
					{
						const D3D12_QUERY_DATA_SO_STATISTICS& counted = StreamCountResults[piece * D3D12_SO_STREAM_COUNT + stream];
						StreamCounts[stream].PrimitivesWritten += counted.NumPrimitivesWritten;
						StreamCounts[stream].PrimitivesNeeded += counted.PrimitivesStorageNeeded;
					}
				}
				HasStreamCounts = true;
				FreeStreamPieces.insert(FreeStreamPieces.end(), capture.Pieces.begin(), capture.Pieces.end());
				StreamCaptures.pop_front();
			}
		}

		bool CD3D12Driver::getStreamOutputResult(SStreamOutputResult& out, u32 stream, bool wait)
		{
			const c8* const call = "getStreamOutputResult";
			if (stream >= 4)
				return refuse(call, "no such stream");
			if (ResourceOwner != this)
				return refuse(call, "a deferred context has no results");

			readStreamCaptures(wait);
			if (HasStreamCounts)
				out = StreamCounts[stream];
			return HasStreamCounts;
		}

		// All the functions below follow the same pattern: create a bigger resource, put it in
		// place (Map()/GetXxxDescriptorHandleForHeapStart()), then retireResource() the old one
		// instead of destroying it immediately -- GPU handles already recorded into the current
		// command list for earlier allocations in THIS frame still point into the old resource,
		// kept alive until the GPU has actually moved past it (see retireResource()'s own
		// comment). No content is copied: these resources are linear allocators reset every
		// frame (except the persistent sampler heap, see growShaderVisibleSamplerHeap()), so
		// there's nothing to preserve beyond what the GPU is already reading from the old one.

		void CD3D12Driver::rebindShaderVisibleHeaps()
		{
			// A heap can grow while no scene is open (dispatchComputeShader() reserves/allocates
			// through this same path from its own UploadScope, see its comment) -- CommandList is
			// closed until the first beginScene() (see initDriver()), so rebinding onto it here
			// would crash. Target whichever command list is actually open and recording:
			// CommandList during a scene, UploadCommandList during an UploadScope (UploadInProgress
			// is true for exactly its duration, see beginUpload()/endUploadAndWait()).
			ID3D12GraphicsCommandList* target = SceneOpen ? CommandList.Get() :
				(UploadInProgress ? UploadCommandList.Get() : nullptr);
			if (!target)
				return;

			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			ID3D12DescriptorHeap* shaderVisibleHeaps[] = { frame.ShaderVisibleSRVHeap.Get(), ShaderVisibleSamplerHeap.Get() };
			target->SetDescriptorHeaps(2, shaderVisibleHeaps);
		}

		bool CD3D12Driver::growConstantRing(SD3D12FrameContext& frame, UINT64 minCapacity)
		{
			// minCapacity is the size of the single allocation that just didn't fit, not the
			// frame's total consumption (the ring is a linear allocator whose offset restarts at
			// zero in the new resource, see below). The doubling must therefore be
			// UNCONDITIONAL: looping only "while newCapacity < minCapacity" left the capacity
			// unchanged whenever the requested allocation was smaller than the ring, so a
			// same-size block got recreated on every saturation. On a dense scene (a
			// CTerrainSceneNode up close) that meant hundreds of 1 MB CreateCommittedResource
			// calls per frame, all kept alive by retireResource() until the GPU passed the frame
			// -- memory exploded and CreateCommittedResource eventually failed. Doubling
			// converges the capacity to what the scene actually needs within a few frames, after
			// which no further growth happens.
			UINT64 newCapacity = frame.ConstantRingCapacity ? frame.ConstantRingCapacity : ConstantRingSizePerFrame;
			newCapacity *= 2;
			while (newCapacity < minCapacity)
				newCapacity *= 2;

			D3D12_HEAP_PROPERTIES uploadHeapProps = {};
			uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

			D3D12_RESOURCE_DESC ringDesc = {};
			ringDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			ringDesc.Width = newCapacity;
			ringDesc.Height = 1;
			ringDesc.DepthOrArraySize = 1;
			ringDesc.MipLevels = 1;
			ringDesc.Format = DXGI_FORMAT_UNKNOWN;
			ringDesc.SampleDesc = { 1, 0 };
			ringDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ringDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			ComPtr<ID3D12Resource> newRing;
			HRESULT hr = Device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &ringDesc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&newRing));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: growing the constant ring failed"
					" (CreateCommittedResource)", ELL_ERROR);
				return false;
			}

			void* newMapped = nullptr;
			D3D12_RANGE noRead = { 0, 0 };
			hr = newRing->Map(0, &noRead, &newMapped);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: growing the constant ring failed (Map)", ELL_ERROR);
				return false;
			}

			frame.Keep.push_back(std::move(frame.ConstantRing));
			frame.ConstantRing = std::move(newRing);
			frame.ConstantRingMapped = newMapped;
			frame.ConstantRingCapacity = newCapacity;
			frame.ConstantRingOffset = 0;

			os::Printer::log("CD3D12Driver: constant ring grown for this frame", ELL_INFORMATION);
			return true;
		}

		bool CD3D12Driver::growVertexRing(SD3D12FrameContext& frame, UINT64 minCapacity)
		{
			// Unconditional doubling, same reason as growConstantRing() -- allocateVertices() also
			// passes the size of the single allocation that just failed, not the frame's total.
			UINT64 newCapacity = frame.VertexRingCapacity ? frame.VertexRingCapacity : VertexRingSizePerFrame;
			newCapacity *= 2;
			while (newCapacity < minCapacity)
				newCapacity *= 2;

			D3D12_HEAP_PROPERTIES uploadHeapProps = {};
			uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

			D3D12_RESOURCE_DESC ringDesc = {};
			ringDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			ringDesc.Width = newCapacity;
			ringDesc.Height = 1;
			ringDesc.DepthOrArraySize = 1;
			ringDesc.MipLevels = 1;
			ringDesc.Format = DXGI_FORMAT_UNKNOWN;
			ringDesc.SampleDesc = { 1, 0 };
			ringDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ringDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			ComPtr<ID3D12Resource> newRing;
			HRESULT hr = Device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &ringDesc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&newRing));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: growing the vertex ring failed"
					" (CreateCommittedResource)", ELL_ERROR);
				return false;
			}

			void* newMapped = nullptr;
			D3D12_RANGE noRead = { 0, 0 };
			hr = newRing->Map(0, &noRead, &newMapped);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: growing the vertex ring failed (Map)", ELL_ERROR);
				return false;
			}

			frame.Keep.push_back(std::move(frame.VertexRing));
			frame.VertexRing = std::move(newRing);
			frame.VertexRingMapped = newMapped;
			frame.VertexRingCapacity = newCapacity;
			frame.VertexRingOffset = 0;

			os::Printer::log("CD3D12Driver: vertex ring grown for this frame", ELL_INFORMATION);
			return true;
		}

		bool CD3D12Driver::growShaderVisibleSRVHeap(SD3D12FrameContext& frame, UINT minCapacity)
		{
			UINT newCapacity = frame.ShaderVisibleSRVCapacity ? frame.ShaderVisibleSRVCapacity : ShaderVisibleSRVCapacityPerFrame;
			while (newCapacity < minCapacity)
				newCapacity *= 2;

			D3D12_DESCRIPTOR_HEAP_DESC desc = {};
			desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
			desc.NumDescriptors = newCapacity;
			desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

			ComPtr<ID3D12DescriptorHeap> newHeap;
			HRESULT hr = Device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&newHeap));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: growing the shader-visible SRV heap failed", ELL_ERROR);
				return false;
			}

			frame.Keep.push_back(std::move(frame.ShaderVisibleSRVHeap));
			frame.ShaderVisibleSRVHeap = std::move(newHeap);
			frame.ShaderVisibleSRVHeapStartCPU = frame.ShaderVisibleSRVHeap->GetCPUDescriptorHandleForHeapStart();
			frame.ShaderVisibleSRVHeapStartGPU = frame.ShaderVisibleSRVHeap->GetGPUDescriptorHandleForHeapStart();
			frame.ShaderVisibleSRVCapacity = newCapacity;
			frame.ShaderVisibleSRVNext = 0;

			// The new heap must be bound to the current command list so that subsequent
			// SetGraphicsRootDescriptorTable() calls (within this same frame) resolve their GPU
			// handles into it -- see rebindShaderVisibleHeaps().
			rebindShaderVisibleHeaps();

			os::Printer::log("CD3D12Driver: shader-visible SRV heap grown for this frame", ELL_INFORMATION);
			return true;
		}

		bool CD3D12Driver::reserveShaderVisibleSRVDescriptors(SD3D12FrameContext& frame, UINT count)
		{
			if (frame.ShaderVisibleSRVNext + count <= frame.ShaderVisibleSRVCapacity)
				return true;
			return growShaderVisibleSRVHeap(frame, frame.ShaderVisibleSRVNext + count);
		}

		bool CD3D12Driver::growShaderVisibleSamplerHeap(UINT minCapacity)
		{
			UINT newCapacity = ShaderVisibleSamplerHeapCapacity ? ShaderVisibleSamplerHeapCapacity : ShaderVisibleSamplerCapacity;
			while (newCapacity < minCapacity)
				newCapacity *= 2;

			D3D12_DESCRIPTOR_HEAP_DESC desc = {};
			desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
			desc.NumDescriptors = newCapacity;
			desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

			ComPtr<ID3D12DescriptorHeap> newHeap;
			HRESULT hr = Device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&newHeap));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver: growing the shader-visible sampler heap failed", ELL_ERROR);
				return false;
			}

			D3D12_CPU_DESCRIPTOR_HANDLE newStartCPU = newHeap->GetCPUDescriptorHandleForHeapStart();
			// Unlike ConstantRing/ShaderVisibleSRVHeap, this heap is PERSISTENT (not reset every
			// frame): SamplerCombinationCache references its existing entries by slot INDEX,
			// valid across frames -- so they must be copied into the new heap to keep those
			// indices valid, rather than starting over from scratch.
			if (ShaderVisibleSamplerCount > 0)
			{
				Device->CopyDescriptorsSimple(ShaderVisibleSamplerCount, newStartCPU, ShaderVisibleSamplerHeapStartCPU,
					D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
			}

			retireResource(std::move(ShaderVisibleSamplerHeap));
			ShaderVisibleSamplerHeap = std::move(newHeap);
			ShaderVisibleSamplerHeapStartCPU = newStartCPU;
			ShaderVisibleSamplerHeapStartGPU = ShaderVisibleSamplerHeap->GetGPUDescriptorHandleForHeapStart();
			ShaderVisibleSamplerHeapCapacity = newCapacity;
			// ShaderVisibleSamplerCount is NOT reset: the slots already assigned remain valid
			// (just copied above) and SamplerCombinationCache keeps referencing them by the same
			// indices.

			rebindShaderVisibleHeaps();

			os::Printer::log("CD3D12Driver: shader-visible sampler heap grown", ELL_INFORMATION);
			return true;
		}

		D3D12_GPU_VIRTUAL_ADDRESS CD3D12Driver::allocateConstant(const void* data, size_t sizeBytes)
		{
			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];

			const UINT64 alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT; // 256 bytes
			const UINT64 alignedSize = (static_cast<UINT64>(sizeBytes) + alignment - 1) & ~(alignment - 1);

			if (frame.ConstantRingOffset + alignedSize > frame.ConstantRingCapacity)
			{
				if (!growConstantRing(frame, alignedSize))
				{
					os::Printer::log("CD3D12Driver: constant ring full for this frame and growing"
						" it failed (see ConstantRingSizePerFrame)", ELL_WARNING);
					return 0;
				}
			}

			memcpy(static_cast<u8*>(frame.ConstantRingMapped) + frame.ConstantRingOffset, data, sizeBytes);
			D3D12_GPU_VIRTUAL_ADDRESS address = frame.ConstantRing->GetGPUVirtualAddress() + frame.ConstantRingOffset;
			frame.ConstantRingOffset += alignedSize;
			return address;
		}

		namespace
		{
			/**
			 * @brief A null SRV description of the given dimension, for CreateShaderResourceView(nullptr, ...).
			 * @param dimension dimension the shader declares at the register.
			 * @return the typed description; reads as zero.
			 */
			D3D12_SHADER_RESOURCE_VIEW_DESC makeNullSRVDesc(D3D12_SRV_DIMENSION dimension)
			{
				D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
				desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				desc.ViewDimension = dimension;
				desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
				switch (dimension)
				{
				case D3D12_SRV_DIMENSION_BUFFER: desc.Format = DXGI_FORMAT_R32_UINT; desc.Buffer.NumElements = 1; break;
				case D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE: desc.Format = DXGI_FORMAT_UNKNOWN; break;
				case D3D12_SRV_DIMENSION_TEXTURE1D: desc.Texture1D.MipLevels = 1; break;
				case D3D12_SRV_DIMENSION_TEXTURE1DARRAY: desc.Texture1DArray.MipLevels = 1; desc.Texture1DArray.ArraySize = 1; break;
				case D3D12_SRV_DIMENSION_TEXTURE2DARRAY: desc.Texture2DArray.MipLevels = 1; desc.Texture2DArray.ArraySize = 1; break;
				case D3D12_SRV_DIMENSION_TEXTURE2DMS: break;
				case D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY: desc.Texture2DMSArray.ArraySize = 1; break;
				case D3D12_SRV_DIMENSION_TEXTURE3D: desc.Texture3D.MipLevels = 1; break;
				case D3D12_SRV_DIMENSION_TEXTURECUBE: desc.TextureCube.MipLevels = 1; break;
				case D3D12_SRV_DIMENSION_TEXTURECUBEARRAY: desc.TextureCubeArray.MipLevels = 1; desc.TextureCubeArray.NumCubes = 1; break;
				default:
					desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
					desc.Texture2D.MipLevels = 1;
					break;
				}
				return desc;
			}

			//! The same for a UAV: writes go nowhere. A register that is no texture gets a buffer view.
			D3D12_UNORDERED_ACCESS_VIEW_DESC makeNullUAVDesc(D3D12_UAV_DIMENSION dimension)
			{
				D3D12_UNORDERED_ACCESS_VIEW_DESC desc = {};
				desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				desc.ViewDimension = dimension;
				switch (dimension)
				{
				case D3D12_UAV_DIMENSION_UNKNOWN:
				case D3D12_UAV_DIMENSION_BUFFER:
					desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
					desc.Format = DXGI_FORMAT_R32_UINT;
					desc.Buffer.NumElements = 1;
					break;
				case D3D12_UAV_DIMENSION_TEXTURE1DARRAY: desc.Texture1DArray.ArraySize = 1; break;
				case D3D12_UAV_DIMENSION_TEXTURE2DARRAY: desc.Texture2DArray.ArraySize = 1; break;
				case D3D12_UAV_DIMENSION_TEXTURE3D: desc.Texture3D.WSize = 1; break;
				default: break;
				}
				return desc;
			}
		}

		//! Whether a shader declares Texture2DMS for a texture without samples to read, or the reverse.
		static bool hasMultisampleMismatch(const CD3D12Texture* texture, D3D12_SRV_DIMENSION declared)
		{
			return declared > D3D12_SRV_DIMENSION_BUFFER && (texture->getNumMultiSamples() != 0) !=
				(declared == D3D12_SRV_DIMENSION_TEXTURE2DMS || declared == D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY);
		}

		D3D12_GPU_DESCRIPTOR_HANDLE CD3D12Driver::allocateSRVTableSlot(const std::array<CD3D12Texture*, MaxUserShaderTextureSlots>& texturesIn,
			const CD3D12MaterialRenderer* renderer)
		{
			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];

			// Any null/SRV-less register falls back to NullTexture -- the normal case for any
			// register beyond the number of layers actually used by the material (see
			// SMaterial::TextureLayer[]) whose shader doesn't even declare/read that register, see
			// CD3D12DefaultShaders.h -- the table must still stay valid (MaxUserShaderTextureSlots
			// descriptors) regardless. A register the shader declares as a non-2D dimension gets a
			// typed null descriptor instead: a 2D descriptor there is a dimension mismatch (device fault).
			std::array<CD3D12Texture*, MaxUserShaderTextureSlots> textures = texturesIn;
			std::array<D3D12_SRV_DIMENSION, MaxUserShaderTextureSlots> typedNull = {};
			const u32 buffersUsed = renderer ? renderer->BuffersUsed : 0;
			for (UINT i = 0; i < MaxUserShaderTextureSlots; ++i)
			{
				CD3D12Texture*& tex = textures[i];
				if (buffersUsed & (1u << i))
				{
					// The shader decides: a buffer slot, whatever the material layer holds.
					typedNull[i] = D3D12_SRV_DIMENSION_BUFFER;
					tex = nullptr;
					continue;
				}
				if (renderer && renderer->TextureDimensions[i] == D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE)
				{
					typedNull[i] = renderer->TextureDimensions[i];
					tex = nullptr;
					continue;
				}
				if (tex && tex->hasShaderResourceView())
				{
					// The built-in materials declare Texture2D.
					const D3D12_SRV_DIMENSION declared = renderer ? renderer->TextureDimensions[i] : D3D12_SRV_DIMENSION_TEXTURE2D;
					const bool mismatch = hasMultisampleMismatch(tex, declared);
					if (mismatch)
						warnMultisampleMismatch(tex->getName().getPath());
					if (!mismatch && !isBoundForOutput(tex))
						continue;
					// Bound for output: reads zero, as D3D11 does by unbinding the view.
					typedNull[i] = (declared == D3D12_SRV_DIMENSION_UNKNOWN || declared == D3D12_SRV_DIMENSION_BUFFER) ?
						D3D12_SRV_DIMENSION_TEXTURE2D : declared;
					tex = nullptr;
					continue;
				}
				tex = nullptr;
				if (renderer)
				{
					const D3D12_SRV_DIMENSION declared = renderer->TextureDimensions[i];
					if (declared != D3D12_SRV_DIMENSION_UNKNOWN && declared != D3D12_SRV_DIMENSION_TEXTURE2D &&
						declared != D3D12_SRV_DIMENSION_BUFFER)
					{
						typedNull[i] = declared;
						continue;
					}
				}
				tex = static_cast<CD3D12Texture*>(NullTexture);
			}

			D3D12_GPU_DESCRIPTOR_HANDLE nullHandle = {};
			bool needsFallback = false;
			for (UINT i = 0; i < MaxUserShaderTextureSlots; ++i)
				needsFallback = needsFallback || (typedNull[i] == D3D12_SRV_DIMENSION_UNKNOWN &&
					(!textures[i] || !textures[i]->hasShaderResourceView()));
			if (needsFallback)
			{
				os::Printer::log("CD3D12Driver: pas de texture a binder et NullTexture indisponible", ELL_WARNING);
				return nullHandle;
			}
			if (frame.ShaderVisibleSRVNext + MaxUserShaderTextureSlots > frame.ShaderVisibleSRVCapacity)
			{
				if (!growShaderVisibleSRVHeap(frame, frame.ShaderVisibleSRVNext + MaxUserShaderTextureSlots))
				{
					os::Printer::log("CD3D12Driver: heap SRV shader-visible plein pour cette frame et son"
						" agrandissement a echoue (voir ShaderVisibleSRVCapacityPerFrame)", ELL_WARNING);
					return nullHandle;
				}
			}

			// The MaxUserShaderTextureSlots (9) registers must land in CONTIGUOUS
			// slots -- the root signature's table covers all of them together (see
			// createRootSignature()).
			UINT slot = frame.ShaderVisibleSRVNext;
			frame.ShaderVisibleSRVNext += MaxUserShaderTextureSlots;
			if (profile::on())
				profile::add(profile::Counters.SrvTables, 1);
			D3D12_GPU_DESCRIPTOR_HANDLE destGPU = frame.ShaderVisibleSRVHeapStartGPU;
			destGPU.ptr += static_cast<UINT64>(slot) * CBVSRVUAVDescriptorSize;

			for (UINT i = 0; i < MaxUserShaderTextureSlots; ++i)
			{
				if (typedNull[i] != D3D12_SRV_DIMENSION_UNKNOWN)
				{
					D3D12_CPU_DESCRIPTOR_HANDLE nullDest = frame.ShaderVisibleSRVHeapStartCPU;
					nullDest.ptr += static_cast<SIZE_T>(slot + i) * CBVSRVUAVDescriptorSize;
					if (CD3D12HardwareBuffer* const buffer = (buffersUsed & (1u << i)) ? getGraphicsBuffer(i, *renderer) : nullptr)
					{
						buffer->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
							D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
						Device->CopyDescriptorsSimple(1, nullDest, buffer->getShaderResourceView(),
							D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
						continue;
					}
					D3D12_SHADER_RESOURCE_VIEW_DESC nullDesc = makeNullSRVDesc(typedNull[i]);
					if (typedNull[i] == D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE)
						nullDesc.RaytracingAccelerationStructure.Location = useRayScene(i, CommandList.Get());
					Device->CreateShaderResourceView(nullptr, &nullDesc, nullDest);
					continue;
				}

				if (ResourceOwner == this)
					checkTransientUse(textures[i]->getTransientBlock(), textures[i]->getOwner());

				// An MSAA render-target-texture carries its SRV on ResolvedResource (see
				// CD3D12Texture::createResolveResource()), never up to date until resolveIfNeeded()
				// has copied the multisampled content into it since the last time it was used
				// as a render target -- done here, just before the SRV descriptor (already
				// valid, it has pointed to ResolvedResource since creation) is copied into this
				// frame's shader-visible heap. No-op for any non-MSAA texture (SampleCount == 1).
				textures[i]->resolveIfNeeded(CommandList.Get());

				// A texture that just served as a render target (e.g. prevLum/finalLum
				// ping-ponging in a post-process) stays in the RENDER_TARGET state until something
				// explicitly transitions it: reading its SRV without this barrier violates D3D12
				// rules and produces undefined content. transitionTo() is a no-op if the
				// current state already matches.
				// The shared SRV table is ShaderVisibility ALL (see createRootSignature() --
				// needed for vertex texture fetch, e.g. terrain heightmaps):
				// PIXEL_SHADER_RESOURCE alone only covers PS-side access. Without the
				// NON_PIXEL_SHADER_RESOURCE bit, a VS reading this same texture does so from a
				// layout that doesn't allow it -- undetected by the standard debug layer, but
				// flagged by GPU-Based Validation (GPU_BASED_VALIDATION_INCOMPATIBLE_TEXTURE_LAYOUT)
				// and a source of DEVICE_REMOVED/DRIVER_INTERNAL_ERROR on some drivers.
				textures[i]->transitionTo(CommandList.Get(), textures[i]->getSampledState(), textures[i]->getSampledRange());

				D3D12_CPU_DESCRIPTOR_HANDLE destCPU = frame.ShaderVisibleSRVHeapStartCPU;
				destCPU.ptr += static_cast<SIZE_T>(slot + i) * CBVSRVUAVDescriptorSize;
				Device->CopyDescriptorsSimple(1, destCPU, textures[i]->getShaderResourceView(),
					D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			}

			return destGPU;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE CD3D12Driver::allocateUserCBVTable(const std::vector<SD3D12UserShaderCBuffer>& buffers, UINT space)
		{
			D3D12_GPU_DESCRIPTOR_HANDLE nullHandle = {};

			// An empty `buffers` is NOT a case to bail out on: the loop below then produces a
			// table of 8 null CBVs, perfectly valid (same as for a register not declared by the
			// shader, see its comment). Returning a null handle here made bindDrawState() skip
			// the corresponding SetGraphicsRootDescriptorTable() call, and the root argument
			// then kept the PREVIOUS draw's handle -- see the comment over there.

			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			if (frame.ShaderVisibleSRVNext + MaxUserShaderCBVSlotsPerStage > frame.ShaderVisibleSRVCapacity)
			{
				if (!growShaderVisibleSRVHeap(frame, frame.ShaderVisibleSRVNext + MaxUserShaderCBVSlotsPerStage))
				{
					os::Printer::log("CD3D12Driver: heap CBV/SRV shader-visible plein pour cette frame et son"
						" agrandissement a echoue (voir ShaderVisibleSRVCapacityPerFrame)", ELL_WARNING);
					return nullHandle;
				}
			}

			UINT baseSlot = frame.ShaderVisibleSRVNext;
			frame.ShaderVisibleSRVNext += MaxUserShaderCBVSlotsPerStage;

			D3D12_GPU_DESCRIPTOR_HANDLE tableStart = frame.ShaderVisibleSRVHeapStartGPU;
			tableStart.ptr += static_cast<UINT64>(baseSlot) * CBVSRVUAVDescriptorSize;

			for (UINT slot = 0; slot < MaxUserShaderCBVSlotsPerStage; ++slot)
			{
				D3D12_CPU_DESCRIPTOR_HANDLE destCPU = frame.ShaderVisibleSRVHeapStartCPU;
				destCPU.ptr += static_cast<SIZE_T>(baseSlot + slot) * CBVSRVUAVDescriptorSize;

				const SD3D12UserShaderCBuffer* match = nullptr;
				for (const SD3D12UserShaderCBuffer& buf : buffers)
				{
					if (buf.BindPoint == slot && buf.Space == space)
					{
						match = &buf;
						break;
					}
				}

				D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc = {};
				if (match && match->Size)
				{
					const std::vector<u8>& constants = getConstants(*match);
					D3D12_GPU_VIRTUAL_ADDRESS va = allocateConstant(constants.data(), constants.size());
					const UINT64 alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
					cbvDesc.BufferLocation = va;
					cbvDesc.SizeInBytes = static_cast<UINT>((constants.size() + alignment - 1) & ~(alignment - 1));
				}
				// match == nullptr (register not declared by this shader): cbvDesc stays {0, 0},
				// a valid null CBV (see D3D12_CONSTANT_BUFFER_VIEW_DESC) -- the entire table must
				// stay valid even when the shader only reads a subset of the 8 registers.
				Device->CreateConstantBufferView(&cbvDesc, destCPU);
			}

			return tableStart;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE CD3D12Driver::allocateDescriptorTableSlot(D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle)
		{
			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			D3D12_GPU_DESCRIPTOR_HANDLE nullHandle = {};
			if (frame.ShaderVisibleSRVNext >= ShaderVisibleSRVCapacityPerFrame)
			{
				os::Printer::log("CD3D12Driver: heap CBV/SRV/UAV shader-visible plein pour cette frame"
					" (voir ShaderVisibleSRVCapacityPerFrame)", ELL_WARNING);
				return nullHandle;
			}

			UINT slot = frame.ShaderVisibleSRVNext++;
			D3D12_CPU_DESCRIPTOR_HANDLE destCPU = frame.ShaderVisibleSRVHeapStartCPU;
			destCPU.ptr += static_cast<SIZE_T>(slot) * CBVSRVUAVDescriptorSize;
			D3D12_GPU_DESCRIPTOR_HANDLE destGPU = frame.ShaderVisibleSRVHeapStartGPU;
			destGPU.ptr += static_cast<UINT64>(slot) * CBVSRVUAVDescriptorSize;

			Device->CopyDescriptorsSimple(1, destCPU, cpuHandle, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			return destGPU;
		}

		// Identical to CD3D11Driver::getTextureWrapMode() (CD3D11Driver.cpp) -- the
		// D3D11_TEXTURE_ADDRESS_MODE/D3D12_TEXTURE_ADDRESS_MODE values are numerically
		// identical, only the type name changes between the two APIs.
		D3D12_TEXTURE_ADDRESS_MODE CD3D12Driver::getD3D12TextureWrapMode(u8 clamp)
		{
			switch (clamp)
			{
			case ETC_REPEAT:
				return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
			case ETC_CLAMP:
			case ETC_CLAMP_TO_EDGE:
				return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			case ETC_MIRROR:
				return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
			case ETC_CLAMP_TO_BORDER:
				return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
			case ETC_MIRROR_CLAMP:
			case ETC_MIRROR_CLAMP_TO_EDGE:
			case ETC_MIRROR_CLAMP_TO_BORDER:
				return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
			default:
				return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
			}
		}

		//! Builds the D3D12_SAMPLER_DESC for layer + its 64-bit dedup key -- factored
		//! out of allocateSamplerTableSlot() since it's now needed twice (layer0
		//! for s0, layer1 for s1), see its comment in CD3D12Driver.h.
		//! useMipMaps (SMaterial::UseMipMaps, not an SMaterialLayer field -- see its caller):
		//! when false, clamps MaxLOD to 0 to force mip 0 regardless of the LOD computed by the
		//! hardware, same semantics as D3DTEXF_NONE on D3D8/D3D9 (D3D11 doesn't read it either,
		//! same debt this driver had before this change).
		static D3D12_SAMPLER_DESC buildD3D12SamplerDesc(const SMaterialLayer& layer, D3D12_TEXTURE_ADDRESS_MODE wrapU,
			D3D12_TEXTURE_ADDRESS_MODE wrapV, D3D12_TEXTURE_ADDRESS_MODE wrapW, bool useMipMaps, u8 anisotropyLimit, D3D12_COMPARISON_FUNC compareFunc,
			std::pair<UINT64, UINT64>& outKey)
		{
			D3D12_SAMPLER_DESC desc = {};
			desc.AddressU = wrapU;
			desc.AddressV = wrapV;
			desc.AddressW = wrapW;
			desc.ComparisonFunc = compareFunc;
			const SColorf border(layer.BorderColor);
			desc.BorderColor[0] = border.r;
			desc.BorderColor[1] = border.g;
			desc.BorderColor[2] = border.b;
			desc.BorderColor[3] = border.a;
			desc.MipLODBias = layer.LODBias * 0.125f; // same factor as CD3D11Driver::setBasicRenderStates()

			// Same priority order as CD3D11Driver::setBasicRenderStates() (CD3D11CallBridge.h):
			// bilinear > trilinear > anisotropic. The default SMaterialLayer (AnisotropicFilter=16,
			// Bilinear/Trilinear=false) therefore falls back to ANISOTROPIC -- consistent with CD3D11Driver.
			if (layer.BilinearFilter)
			{
				desc.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
				desc.MaxAnisotropy = 1;
			}
			else if (layer.TrilinearFilter || (layer.AnisotropicFilter > 1 && anisotropyLimit <= 1))
			{
				desc.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
				desc.MaxAnisotropy = 1;
			}
			else if (layer.AnisotropicFilter)
			{
				desc.Filter = D3D12_FILTER_ANISOTROPIC;
				desc.MaxAnisotropy = core::min_(layer.AnisotropicFilter, anisotropyLimit);
			}
			else
			{
				desc.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
				desc.MaxAnisotropy = 1;
			}

			// Min/max reduction (SMaterialLayer::MinMaxFilter): the reduction type sits in bits 7..8
			// of D3D12_FILTER on top of the base filter. Every D3D12 device supports it.
			if (layer.CompareFunc)
				desc.Filter = static_cast<D3D12_FILTER>(desc.Filter | (D3D12_FILTER_REDUCTION_TYPE_COMPARISON << D3D12_FILTER_REDUCTION_TYPE_SHIFT));
			else if (layer.MinMaxFilter == ETMINF_MINIMUM)
				desc.Filter = static_cast<D3D12_FILTER>(desc.Filter | (D3D12_FILTER_REDUCTION_TYPE_MINIMUM << D3D12_FILTER_REDUCTION_TYPE_SHIFT));
			else if (layer.MinMaxFilter == ETMINF_MAXIMUM)
				desc.Filter = static_cast<D3D12_FILTER>(desc.Filter | (D3D12_FILTER_REDUCTION_TYPE_MAXIMUM << D3D12_FILTER_REDUCTION_TYPE_SHIFT));
			// SMaterialLayer::MinLod: the finest mip the sampler may reach.
			desc.MinLOD = layer.MinLod > 0.f ? layer.MinLod : 0.f;
			// SMaterialLayer::MaxLod in eighths, as in the key; never below MinLOD, which is invalid.
			const UINT64 maxLodEighths = static_cast<UINT64>(core::clamp(core::max_(layer.MaxLod, desc.MinLOD) * 8.f, 0.f, 8000.f));
			desc.MaxLOD = maxLodEighths >= 8000 ? D3D12_FLOAT32_MAX : core::max_(maxLodEighths * 0.125f, desc.MinLOD);
			if (!useMipMaps)
				desc.MinLOD = desc.MaxLOD = 0.f;

			// Dedup key: the only fields that vary here (Filter/AddressU/AddressV/
			// MaxAnisotropy/truncated MipLODBias/useMipMaps) fit in 64 bits -- no need to hash
			// the whole struct like CD3D11's SamplerMap (core::map<SD3D11_SAMPLER_DESC, ...>). Bit
			// 48 (beyond Filter's range, which occupies bit 32 and above) for useMipMaps, bits 49..55
			// for MinLOD in eighths of a level (the reduction type is part of Filter already), 56 and up
			// for the comparison, 44..46 for AddressW. The second half has the border colour and MaxLOD.
			const UINT64 minLodEighths = static_cast<UINT64>(core::min_(desc.MinLOD * 8.f, 127.f));
			outKey.second = layer.BorderColor.color | (useMipMaps ? maxLodEighths << 32 : 0);
			outKey.first = (static_cast<UINT64>(desc.Filter) << 32) |
				(static_cast<UINT64>(desc.AddressW) << 44) |
				(static_cast<UINT64>(desc.AddressU) << 24) |
				(static_cast<UINT64>(desc.AddressV) << 16) |
				(static_cast<UINT64>(desc.MaxAnisotropy) << 8) |
				(useMipMaps ? (UINT64(1) << 48) : 0) |
				(minLodEighths << 49) |
				(static_cast<UINT64>(layer.CompareFunc) << 56) |
				static_cast<UINT64>(static_cast<u8>(layer.LODBias));
			return desc;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE CD3D12Driver::allocateSamplerTableSlot(const std::array<SMaterialLayer, MaxUserShaderTextureSlots>& layers, bool useMipMaps)
		{
			std::array<D3D12_SAMPLER_DESC, MaxUserShaderTextureSlots> descs;
			std::array<std::pair<UINT64, UINT64>, MaxUserShaderTextureSlots> keys;
			const u8 anisotropyLimit = getAnisotropyLimit();
			for (UINT i = 0; i < MaxUserShaderTextureSlots; ++i)
			{
				descs[i] = buildD3D12SamplerDesc(layers[i],
					getD3D12TextureWrapMode(layers[i].TextureWrapU), getD3D12TextureWrapMode(layers[i].TextureWrapV),
					getD3D12TextureWrapMode(layers[i].TextureWrapW), useMipMaps, anisotropyLimit,
					layers[i].CompareFunc ? getD3D12DepthFunc((E_COMPARISON_FUNC)layers[i].CompareFunc) : D3D12_COMPARISON_FUNC_NEVER, keys[i]);
			}

			D3D12_GPU_DESCRIPTOR_HANDLE nullHandle = {};
			// Deduplicates the COMBINATION of the MaxUserShaderTextureSlots (9) layers, not
			// each layer independently -- the sampler table covers CONTIGUOUS s0..s8 (see
			// createRootSignature()), so all slots must be reserved/created together,
			// as a single cache unit (std::array has a lexicographic operator<, usable
			// directly as a std::map key).
			auto found = SamplerCombinationCache.find(keys);
			UINT slot;
			if (found != SamplerCombinationCache.end())
			{
				slot = found->second;
			}
			else
			{
				if (ShaderVisibleSamplerCount + MaxUserShaderTextureSlots > ShaderVisibleSamplerHeapCapacity)
				{
					if (!growShaderVisibleSamplerHeap(ShaderVisibleSamplerCount + MaxUserShaderTextureSlots))
					{
						os::Printer::log("CD3D12Driver: shader-visible sampler heap full and growing"
							" it failed (see ShaderVisibleSamplerCapacity)", ELL_WARNING);
						return nullHandle;
					}
				}
				slot = ShaderVisibleSamplerCount;
				ShaderVisibleSamplerCount += MaxUserShaderTextureSlots;
				for (UINT i = 0; i < MaxUserShaderTextureSlots; ++i)
				{
					D3D12_CPU_DESCRIPTOR_HANDLE destCPU = ShaderVisibleSamplerHeapStartCPU;
					destCPU.ptr += static_cast<SIZE_T>(slot + i) * SamplerDescriptorSize;
					Device->CreateSampler(&descs[i], destCPU);
				}
				SamplerCombinationCache[keys] = slot;
			}

			D3D12_GPU_DESCRIPTOR_HANDLE destGPU = ShaderVisibleSamplerHeapStartGPU;
			destGPU.ptr += static_cast<UINT64>(slot) * SamplerDescriptorSize;
			return destGPU;
		}

		D3D12_VERTEX_BUFFER_VIEW CD3D12Driver::allocateVertices(const void* data, u32 vertexCount, u32 stride)
		{
			D3D12_VERTEX_BUFFER_VIEW view = {};
			if (!vertexCount || !stride)
				return view;

			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			const UINT64 sizeBytes = static_cast<UINT64>(vertexCount) * stride;
			if (frame.VertexRingOffset + sizeBytes > frame.VertexRingCapacity)
			{
				if (!growVertexRing(frame, sizeBytes))
				{
					os::Printer::log("CD3D12Driver: anneau de vertex plein pour cette frame et son"
						" agrandissement a echoue (voir VertexRingSizePerFrame)", ELL_WARNING);
					return view;
				}
			}

			memcpy(static_cast<u8*>(frame.VertexRingMapped) + frame.VertexRingOffset, data, sizeBytes);
			view.BufferLocation = frame.VertexRing->GetGPUVirtualAddress() + frame.VertexRingOffset;
			view.SizeInBytes = static_cast<UINT>(sizeBytes);
			view.StrideInBytes = stride;
			frame.VertexRingOffset += sizeBytes;
			return view;
		}

		void CD3D12Driver::bindTransformsAndTexture(const core::matrix4& world, const core::matrix4& view,
			const core::matrix4& proj, video::ITexture* texture, const SMaterialLayer& layer,
			video::ITexture* texture2, const SMaterialLayer& layer2,
			video::ITexture* const* extraTextures, const SMaterialLayer* extraLayers, UINT extraCount,
			bool useMipMaps, const CD3D12MaterialRenderer* renderer)
		{
			// Transpose before upload: core::matrix4 is row-major/row-vector (v' = v*M, see
			// matrix4.h) whereas an HLSL float4x4 not annotated "row_major" is packed
			// column-major; transposing before upload makes mul(vector, M) on the shader
			// side reproduce v*M -- same convention as CD3D11FixedPipelineRenderer (see also
			// the analysis in CD3D12DefaultShaders.h).
			core::matrix4 worldT = world.getTransposed();
			D3D12_GPU_VIRTUAL_ADDRESS worldAddr = allocateConstant(worldT.pointer(), sizeof(f32) * 16);
			if (worldAddr)
				CommandList->SetGraphicsRootConstantBufferView(0, worldAddr);

			struct SPerFrameConstants
			{
				core::matrix4 View;
				core::matrix4 Proj;
				// See the comment on CameraPosWorld in the PerFrame cbuffer
				// (D3D12DefaultShaderHLSL, CD3D12DefaultShaders.h) -- added at the end of the struct,
				// doesn't affect any existing shader that only reads View/Proj from this CBV.
				f32 CameraPosWorld[4];
			} perFrame;
			perFrame.View = view.getTransposed();
			perFrame.Proj = proj.getTransposed();
			// World-space camera position -- same technique as
			// CD3D9ParallaxMapRenderer::OnSetConstants() (CD3D9ParallaxMapRenderer.cpp): the origin
			// of view space (0,0,0,1) transformed by the inverse of the view matrix.
			{
				core::matrix4 viewInv = view;
				viewInv.makeInverse();
				f32 originPoint[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
				viewInv.multiplyWith1x4Matrix(originPoint);
				perFrame.CameraPosWorld[0] = originPoint[0];
				perFrame.CameraPosWorld[1] = originPoint[1];
				perFrame.CameraPosWorld[2] = originPoint[2];
				perFrame.CameraPosWorld[3] = 0.0f;
			}
			D3D12_GPU_VIRTUAL_ADDRESS frameAddr = allocateConstant(&perFrame, sizeof(perFrame));
			if (frameAddr)
				CommandList->SetGraphicsRootConstantBufferView(1, frameAddr);

			// Assembles the MaxUserShaderTextureSlots (9) textures/layers -- slots 0/1 from
			// texture/texture2 (compat with all existing callers), slots 2..8 from
			// extraTextures/extraLayers (only bindDrawState() fills these in, from
			// SMaterial::TextureLayer[2..8] -- see its comment). Any slot beyond extraCount
			// stays nullptr/default SMaterialLayer(), which allocateSRVTableSlot()/
			// allocateSamplerTableSlot() already fall back to the default NullTexture/sampler for.
			std::array<CD3D12Texture*, MaxUserShaderTextureSlots> textures{};
			std::array<SMaterialLayer, MaxUserShaderTextureSlots> layers{};
			textures[0] = static_cast<CD3D12Texture*>(texture);
			layers[0] = layer;
			textures[1] = static_cast<CD3D12Texture*>(texture2);
			layers[1] = layer2;
			for (UINT i = 0; i < extraCount && (2 + i) < MaxUserShaderTextureSlots; ++i)
			{
				textures[2 + i] = static_cast<CD3D12Texture*>(extraTextures[i]);
				layers[2 + i] = extraLayers[i];
			}

			D3D12_GPU_DESCRIPTOR_HANDLE srvTable = allocateSRVTableSlot(textures, renderer);
			if (srvTable.ptr != 0)
				CommandList->SetGraphicsRootDescriptorTable(2, srvTable);

			// Sampler table s0..s8 -- filter/addressing settings of the current layers.
			// useMipMaps (SMaterial::UseMipMaps) applies uniformly to all 9 slots -- it isn't a
			// SMaterialLayer field, see buildD3D12SamplerDesc().
			D3D12_GPU_DESCRIPTOR_HANDLE samplerTable = allocateSamplerTableSlot(layers, useMipMaps);
			if (samplerTable.ptr != 0)
				CommandList->SetGraphicsRootDescriptorTable(3, samplerTable);

			// CBV b2 -- user clip planes, evaluated on the pixel shader side (see
			// CD3D12DefaultShaders.h). A disabled plane is encoded as (0,0,0,1): the shader
			// always computes dot(WorldPos.xyz1, plane), so a "neutral" plane must always
			// give a positive result (never clipped) regardless of WorldPos -- (0,0,0,1) does
			// exactly that (dot = 1 > 0 for every point).
			struct SFloat4 { f32 X, Y, Z, W; };
			struct SClipPlaneConstants
			{
				SFloat4 Planes[3];
			} clipConstants;
			for (u32 i = 0; i < 3; ++i)
			{
				if (ClipPlaneEnabled[i])
					clipConstants.Planes[i] = { ClipPlanes[i].Normal.X,
						ClipPlanes[i].Normal.Y, ClipPlanes[i].Normal.Z, ClipPlanes[i].D };
				else
					clipConstants.Planes[i] = { 0.0f, 0.0f, 0.0f, 1.0f };
			}
			D3D12_GPU_VIRTUAL_ADDRESS clipAddr = allocateConstant(&clipConstants, sizeof(clipConstants));
			if (clipAddr)
				CommandList->SetGraphicsRootConstantBufferView(4, clipAddr);
		}

		namespace
		{
			// EXACT C++ mirror layout of the LightingCB block (D3D12DefaultShaderHLSL,
			// CD3D12DefaultShaders.h) -- no reflection here, like PerObject/PerFrame/
			// ClipPlanesCB (see bindTransformsAndTexture() above), so any change on one
			// side must be mirrored exactly on the other. Each "float[4]" is an
			// HLSL float4 (16 bytes, already aligned); the trailing 4 ints (LightCount/EnableLighting/
			// ColorMaterialMode/NormalizeNormalsFlag) fit together in a single 16-byte
			// register, no padding needed.
			struct SD3D12ShaderLight
			{
				f32 Position[4]; // xyz = world position, w = 0 (see vector3df::getAs4Values())
				f32 Diffuse[4];
				f32 Specular[4];
				f32 Ambient[4];
				f32 Atten[4];    // x=constant, y=linear, z=quadratic, w = 0 (same)
			};

			struct SD3D12ShaderLightMaterial
			{
				f32 Ambient[4];
				f32 Diffuse[4];
				f32 Specular[4];
				f32 Emissive[4];
			};

			struct SD3D12LightingConstants
			{
				SD3D12ShaderLight Lights[8]; // MAX_LIGHTS on the HLSL side -- see getMaximalDynamicLightAmount()
				SD3D12ShaderLightMaterial Material;
				s32 LightCount;
				s32 EnableLighting;
				s32 ColorMaterialMode;
				s32 NormalizeNormalsFlag;
			};

			void writeShaderColor(f32* dst, const video::SColorf& c)
			{
				dst[0] = c.r; dst[1] = c.g; dst[2] = c.b; dst[3] = c.a;
			}

			// EXACT C++ mirror layout of the FogCB block (D3D12DefaultShaderHLSL,
			// CD3D12DefaultShaders.h) -- same absence of reflection as SD3D12LightingConstants
			// above. Color is an HLSL float4 (16 bytes); Mode/Start/End/Density fit
			// together in the next 16-byte register; EnableFog starts a third
			// register. ParallaxHeightScale occupies the padding byte that follows EnableFog
			// in that same register (now actually declared on the HLSL side, see FogCB); Pad[2]
			// fills up to the 48-byte rounding the HLSL compiler applies (unchanged).
			struct SD3D12FogConstants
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
		}

		// CBV b3 -- dynamic lighting. Same split of responsibilities as
		// CD3D11FixedPipelineRenderer::OnSetConstants() (CD3D11FixedPipelineRenderer.cpp): reads
		// SMaterial::Lighting/AmbientColor/DiffuseColor/SpecularColor/EmissiveColor/ColorMaterial/
		// NormalizeNormals and, if Lighting is active, the dynamic light list
		// (getDynamicLightCount()/getDynamicLight(), now the real CNullDriver
		// implementations since CD3D12Driver.h no longer has the -1/0 stubs -- see its comment).
		// The lighting computation itself stays entirely in VSMain (calcLighting(),
		// D3D12DefaultShaderHLSL): this cbuffer is just a data carrier, same VS/PS split
		// as the D3D11 renderer (per-vertex computation, not per-pixel).
		void CD3D12Driver::bindLighting(const SMaterial& material)
		{
			SD3D12LightingConstants constants;
			ZeroMemory(&constants, sizeof(constants));

			constants.EnableLighting = material.Lighting ? 1 : 0;
			constants.ColorMaterialMode = static_cast<s32>(material.ColorMaterial);
			constants.NormalizeNormalsFlag = material.NormalizeNormals ? 1 : 0;

			// Material term always filled in (even if Lighting==false) -- harmless, VSMain only
			// reads it in the EnableLighting!=0 branch (see CD3D12DefaultShaders.h).
			writeShaderColor(constants.Material.Ambient, material.AmbientColor);
			writeShaderColor(constants.Material.Diffuse, material.DiffuseColor);
			writeShaderColor(constants.Material.Specular, material.SpecularColor);
			writeShaderColor(constants.Material.Emissive, material.EmissiveColor);

			if (material.Lighting)
			{
				u32 count = getDynamicLightCount();
				if (count > 8)
					count = 8; // MAX_LIGHTS on the HLSL side -- same bound as calcLighting()'s min(MAX_LIGHTS, LightCount)
				constants.LightCount = static_cast<s32>(count);

				for (u32 i = 0; i < count; ++i)
				{
					const SLight& dl = getDynamicLight(i);
					SD3D12ShaderLight& l = constants.Lights[i];
					l.Position[0] = dl.Position.X;
					l.Position[1] = dl.Position.Y;
					l.Position[2] = dl.Position.Z;
					l.Position[3] = 0.0f;
					writeShaderColor(l.Diffuse, dl.DiffuseColor);
					writeShaderColor(l.Specular, dl.SpecularColor);
					writeShaderColor(l.Ambient, dl.AmbientColor);
					l.Atten[0] = dl.Attenuation.X;
					l.Atten[1] = dl.Attenuation.Y;
					l.Atten[2] = dl.Attenuation.Z;
					l.Atten[3] = 0.0f;
				}
			}

			D3D12_GPU_VIRTUAL_ADDRESS addr = allocateConstant(&constants, sizeof(constants));
			if (addr)
				CommandList->SetGraphicsRootConstantBufferView(LightingConstantSlot, addr);
		}

		// CBV b4 -- fog. Same split of responsibilities as
		// CD3D11FixedPipelineRenderer::OnSetConstants() (CD3D11FixedPipelineRenderer.cpp): reads
		// SMaterial::FogEnable and the global parameters set by setFog()/getFog(). FAITHFULLY
		// reproduces a quirk of the D3D11 renderer rather than "fixing" it here (bit-for-bit
		// parity is required for this driver, same principle as the specular hardcoded to 64 in
		// calcLighting()): cbPerTechnique.fogMode is assigned DIRECTLY from
		// video::E_FOG_TYPE (EFT_FOG_EXP=0/EFT_FOG_LINEAR=1/EFT_FOG_EXP2=2), which does NOT correspond
		// to the FOGMODE_* constants expected by calcFogFactor() (NONE=0/LINEAR=1/EXP=2/EXP2=3) --
		// EFT_FOG_EXP(0) therefore falls back to FOGMODE_NONE (no switch case matches, fogCoeff
		// stays at 1.0), EFT_FOG_LINEAR(1) actually matches FOGMODE_LINEAR, and EFT_FOG_EXP2(2)
		// matches FOGMODE_EXP (not EXP2, which is in fact never reachable from
		// E_FOG_TYPE). Only EFT_FOG_LINEAR therefore produces visually correct fog on
		// D3D11 as well as here -- see CD3D12DriverTests.cpp for the type chosen in the tests.
		void CD3D12Driver::bindFog(const SMaterial& material)
		{
			SD3D12FogConstants constants;
			ZeroMemory(&constants, sizeof(constants));

			constants.EnableFog = material.FogEnable ? 1 : 0;
			writeShaderColor(constants.Color, video::SColorf(FogColor));
			constants.Mode = static_cast<s32>(FogType);
			constants.Start = FogStart;
			constants.End = FogEnd;
			constants.Density = FogDensity;
			// See EMT_PARALLAX_MAP_SOLID (EMaterialTypes.h) -- "If set to zero, the
			// default value (0.02f) will be applied", same fallback as
			// CD3D9ParallaxMapRenderer::OnSetConstants(). Filled in unconditionally (like the
			// rest of this cbuffer); only PSMainParallaxMap*/*(CD3D12DefaultShaders.h) reads it.
			constants.ParallaxHeightScale = (material.MaterialTypeParam != 0.0f) ? material.MaterialTypeParam : 0.02f;

			D3D12_GPU_VIRTUAL_ADDRESS addr = allocateConstant(&constants, sizeof(constants));
			if (addr)
				CommandList->SetGraphicsRootConstantBufferView(FogConstantSlot, addr);
		}


		bool CD3D12Driver::bindDrawState(const SMaterial& material, const core::matrix4& world,
			const core::matrix4& view, const core::matrix4& proj, IVertexDescriptor* descriptor,
			scene::E_PRIMITIVE_TYPE primitiveType, D3D12_INDEX_BUFFER_STRIP_CUT_VALUE stripCut, bool meshDraw)
		{
			followScene();
			profile::SScopedNs profileScope(profile::Counters.BindDrawStateNs, profile::Counters.Draws);
			// Outside a scene, CommandList is closed: anything recorded onto it would be purely and
			// simply lost (the debug layer flags it, the release driver doesn't). D3D11's
			// immediate context is always recording and absorbs this caller error, hence engine
			// code that draws outside beginScene()/endScene() without it being noticeable -- here we refuse
			// and say so, once.
			if (!SceneOpen)
			{
				if (!WarnedDrawOutsideScene)
				{
					os::Printer::log("CD3D12Driver: draw hors beginScene()/endScene() -- ignore."
						" Une command list D3D12 fermee n'enregistre rien (contrairement au contexte"
						" immediat D3D11) : ce draw serait perdu silencieusement.", ELL_WARNING);
					WarnedDrawOutsideScene = true;
				}
				return false;
			}
			if (usesDepthBounds(material) && material.DepthBoundsMin > material.DepthBoundsMax)
				return false; // nothing would pass, and the runtime refuses such limits
			const CD3D12MaterialRenderer* const chosen = getNativeMaterialRenderer(material);
			if (!isRightMaterial(chosen && chosen->Mesh, meshDraw))
				return false;
			const SSceneSplitLock splitLock(SceneSplitLocks);
			prepareOutputs();

			ID3D12PipelineState* pso = getPSOForMaterial(material, descriptor, primitiveType, stripCut);
			if (!pso)
				return false;

			// Active material -- see getNativeMaterialRenderer()/SD3D12MaterialRendererEntry.
			// ActiveMaterialRendererIndex conditions setVertexShaderConstant()/
			// getVertexShaderConstantID() etc. (IMaterialRendererServices, see further below in this
			// file) during the call to OnSetConstants() below. Equals material.MaterialType
			// both for a built-in type and for a user shader (unified registry); only a
			// user shader has a CallBack/non-empty cbuffers (see
			// createBuiltInMaterialRenderers()), so the blocks below are a no-op for a
			// built-in material without needing to distinguish them explicitly here.
			// Bound against the owner's (ResourceOwner) registry, not ours: a deferred context
			// has an empty MaterialRenderers and delegates everything to the immediate driver.
			//
			// Resolved BEFORE the reservation and the root signature bind below: both now depend on
			// WHICH material is being drawn (its own root signature, and how many CBV tables that
			// signature declares) instead of on one driver-wide layout. Same renderer
			// getPSOForMaterial() resolved just above via getNativeMaterialRenderer(), which is
			// getNativeRenderer(material.MaterialType).
			ActiveMaterialRendererIndex = -1;
			if (material.MaterialType >= 0 && static_cast<u32>(material.MaterialType) < getMaterialRendererCount())
				ActiveMaterialRendererIndex = material.MaterialType;

			CD3D12MaterialRenderer* activeRenderer = getNativeRenderer(ActiveMaterialRendererIndex);

			// Reserves ALL of the descriptors this draw can consume in one shot (the SRV table plus
			// one CBV table per entry in UserCBVTables): if the heap needs to grow, it grows HERE,
			// before the least root argument is set. Without this reservation, growth used to
			// happen in the middle of a draw -- allocateSRVTableSlot() would place the SRV table in the
			// current heap, then allocateUserCBVTable() would overflow, create a NEW heap and bind it, and the
			// draw would end up with an SRV table pointing into the old (no longer bound) heap: wrong
			// descriptors, hence wrong textures, varying from frame to frame depending on when the
			// overflow happened. See reserveShaderVisibleSRVDescriptors().
			//
			// Sized from THIS material rather than from the worst case
			// (MaxShaderVisibleSRVDescriptorsPerDraw): now that a material only declares the CBV
			// tables its shaders actually use, a built-in material reserves MaxUserShaderTextureSlots
			// descriptors instead of that plus the 5*MaxUserShaderRegisterSpaces*
			// MaxUserShaderCBVSlotsPerStage it would never touch. Must stay >= what the
			// allocateUserCBVTable() loop at the end of this function consumes -- it is derived from
			// the same UserCBVTables vector that loop walks, so the two cannot drift.
			const UINT drawDescriptorCount = MaxUserShaderTextureSlots +
				static_cast<UINT>(activeRenderer ? activeRenderer->UserCBVTables.size() : 0) *
				MaxUserShaderCBVSlotsPerStage +
				(activeRenderer && activeRenderer->UsesPixelUAVs ? MaxPixelUAVSlots : 0);

			SD3D12FrameContext& drawFrame = Frames[CurrentFrameIndex];
			if (!reserveShaderVisibleSRVDescriptors(drawFrame, drawDescriptorCount))
				return false;

			// This material's OWN root signature, which is the one getPSOForMaterial() built `pso`
			// against -- D3D12 requires the root signature bound at draw time to be the PSO's, hence
			// the shared rootSignatureForRenderer() rather than a third copy of the same choice.
			CommandList->SetGraphicsRootSignature(rootSignatureForRenderer(activeRenderer));
			CommandList->SetPipelineState(pso);
			if (material.Stencil.Enable)
				CommandList->OMSetStencilRef(material.Stencil.Ref);
			if (usesBlendConstant(material, activeRenderer))
			{
				const FLOAT constant[4] = { material.BlendConstant.r, material.BlendConstant.g,
					material.BlendConstant.b, material.BlendConstant.a };
				CommandList->OMSetBlendFactor(constant);
			}
			if (usesDepthBounds(material))
				CommandList5->OMSetDepthBounds(core::clamp(material.DepthBoundsMin, 0.f, 1.f),
					core::clamp(material.DepthBoundsMax, 0.f, 1.f));
			setShadingRate(getShadingRate(material, ShadingRates));

			if (activeRenderer && activeRenderer->CallBack)
			{
				activeRenderer->CallBack->OnSetMaterial(material);
				activeRenderer->CallBack->OnSetConstants(this, activeRenderer->UserData);
			}

			// Behind the callback, which may ask for an index, and ahead of the first table: the heap can grow.
			const bool bindless = activeRenderer && activeRenderer->UsesBindless;
			if (bindless && !prepareBindless(drawDescriptorCount))
				return false;

			// Registers t2..t8/s2..s8 -- beyond the 2 layers that used to be hardcoded, for
			// user shaders with N textures (addHighLevelShaderMaterial*). No
			// effect on built-in materials (whose shader never declares/reads beyond t1).
			video::ITexture* extraTextures[MaxUserShaderTextureSlots - 2];
			SMaterialLayer extraLayers[MaxUserShaderTextureSlots - 2];
			for (UINT i = 0; i < MaxUserShaderTextureSlots - 2; ++i)
			{
				extraTextures[i] = material.getTexture(2 + i);
				extraLayers[i] = material.TextureLayer[2 + i];
			}

			bindTransformsAndTexture(world, view, proj, material.getTexture(0), material.TextureLayer[0],
				material.getTexture(1), material.TextureLayer[1],
				extraTextures, extraLayers, MaxUserShaderTextureSlots - 2, material.UseMipMaps, activeRenderer);

			// CBV b3 -- dynamic lighting (see bindLighting() for the details). Independent
			// of the OnSetConstants()/activeRenderer block above: the ~24 built-in materials (including
			// EMT_SOLID) have no CallBack (see createBuiltInMaterialRenderers()), so nothing
			// else would fill this cbuffer for them if bindDrawState() didn't call it
			// explicitly here.
			bindLighting(material);

			// CBV b4 -- fog (see bindFog() for the details). Same reasoning for
			// independence from OnSetConstants()/activeRenderer as bindLighting()
			// just above.
			bindFog(material);

			// Upload + bind of the CBV b0..b7 tables -- after bindTransformsAndTexture() since the
			// content was just written into the scratch buffers by OnSetConstants() above
			// (setVertexShaderConstant() etc. memcpy into getConstants(), see further below).
			//
			// EXACTLY the tables this material's root signature declares, no more: UserCBVTables holds
			// one entry per (stage, register space) pair its shaders reflect a cbuffer at, in root
			// parameter order (see buildMaterialRootSignature()). A built-in material has none and
			// binds nothing here -- where the old driver-wide root signature forced all
			// 5*MaxUserShaderRegisterSpaces (20) tables on EVERY draw, 2D/GUI blits included, each one
			// costing a SetGraphicsRootDescriptorTable() plus MaxUserShaderCBVSlotsPerStage (8)
			// CreateConstantBufferView() calls writing null CBVs into 8 freshly burned descriptors.
			//
			// Binding fewer tables is safe here in a way it was NOT under the shared signature. The
			// hazard there was that a TABLE-type root argument a draw doesn't reset keeps the PREVIOUS
			// draw's handle (rebinding the same root signature does not invalidate root arguments),
			// so once growShaderVisibleSRVHeap() swapped the heap that stale handle pointed into an
			// unbound one -- EXECUTION ERROR #554 SET_DESCRIPTOR_HEAP_INVALID, wrong textures on all
			// 2D/GUI drawing as soon as the frame's heap grew. That cannot recur:
			//   - a draw whose material has a DIFFERENT root signature invalidates every root argument
			//     by definition (SetGraphicsRootSignature with a different object), and
			//   - a draw whose material has the SAME root signature has, by construction, the same
			//     UserCBVTables -- so this loop rewrites every table that signature declares.
			// Either way no table in the bound signature can survive a draw un-rewritten.
			if (activeRenderer)
			{
				for (const SD3D12UserCBVTable& table : activeRenderer->UserCBVTables)
				{
					const std::vector<SD3D12UserShaderCBuffer>* buffers = activeRenderer->getStageBuffers(table.Stage);
					if (!buffers)
						continue;
					CommandList->SetGraphicsRootDescriptorTable(table.RootSlot,
						allocateUserCBVTable(*buffers, table.Space));
				}
				if (activeRenderer->UsesPixelUAVs)
					CommandList->SetGraphicsRootDescriptorTable(activeRenderer->PixelUAVRootSlot,
						allocatePixelUAVTable(*activeRenderer));
				for (UINT kind = 0; bindless && kind < BindlessKinds; ++kind)
					CommandList->SetGraphicsRootDescriptorTable(activeRenderer->BindlessRootSlot + kind, BindlessTable.GPU[kind]);
			}

			return true;
		}

		void CD3D12Driver::setShadingRate(u8 rate)
		{
			static const D3D12_SHADING_RATE rates[] = { D3D12_SHADING_RATE_1X1, D3D12_SHADING_RATE_1X2, D3D12_SHADING_RATE_2X1,
				D3D12_SHADING_RATE_2X2, D3D12_SHADING_RATE_2X4, D3D12_SHADING_RATE_4X2, D3D12_SHADING_RATE_4X4 };
			if (rate == CurrentShadingRate)
				return;
			// With the rate of the primitive, which there is none of, and then with that of the image.
			static const D3D12_SHADING_RATE_COMBINER coarser[] = { D3D12_SHADING_RATE_COMBINER_PASSTHROUGH, D3D12_SHADING_RATE_COMBINER_MAX };
			CommandList5->RSSetShadingRate(rates[rate], RateImage ? coarser : nullptr);
			CurrentShadingRate = rate;
		}

		void CD3D12Driver::recordPassState()
		{
			if (!SceneOpen)
				return;
			if (ViewMask)
				CommandList5->SetViewInstanceMask(ViewMask);
			if (RateImage || RateImageRecorded)
			{
				CommandList5->RSSetShadingRateImage(RateImage ? RateImage->getResource() : nullptr);
				RateImageRecorded = RateImage != nullptr;
				CurrentShadingRate = 0xff; // the combiners change with it
			}
		}

		void CD3D12Driver::useSamplePositions(const SSamplePositions& positions)
		{
			if (positions == CurrentSamplePositions)
				return;
			recordSamplePositions(CommandList.Get(), positions);
			CurrentSamplePositions = positions;
		}

		void CD3D12Driver::forgetListState()
		{
			CurrentShadingRate = ESR_1X1;
			RateImageRecorded = false;
			if (CurrentSamplePositions.Count)
				recordSamplePositions(CommandList.Get(), SSamplePositions()); // for what is kept outside of the list itself
			CurrentSamplePositions = SSamplePositions();
		}

		void CD3D12Driver::bindDepth(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE view, DXGI_FORMAT format,
			SSamplePositions* ofDepth, D3D12_CLEAR_FLAGS clear)
		{
			CurrentDSVHandle = view;
			// The PSO's format must match this buffer, which need not have the driver's DepthStencilFormat.
			CurrentDSVFormat = format;
			// Other positions are for a buffer that keeps nothing, neither depth nor stencil.
			const bool clearsAll = (clear & D3D12_CLEAR_FLAG_DEPTH) && ((clear & D3D12_CLEAR_FLAG_STENCIL) || !hasStencil(format));
			const SSamplePositions positions = pickSamplePositions(CurrentRTVSampleCount, ofDepth, clearsAll);
			if (cmd == CommandList.Get())
				useSamplePositions(positions);
			else
				CurrentSamplePositions = positions; // the next Reset() drops it, a clearZBuffer() before needs it
			if (ofDepth && clear)
				clearDepthPlanes(cmd, clear);
		}

		SPSOKey CD3D12Driver::buildShadowVolumeStencilKey(D3D12_CULL_MODE cullMode, D3D12_STENCIL_OP op, bool useDepthFailOp) const
		{
			SPSOKey key;
			key.VSHash = std::hash<void*>()(getSolidVertexShader());
			key.PSHash = std::hash<void*>()(getSolidPixelShader());
			key.InputLayoutHash = hashInputLayout(kS3DVertexInputLayout, _countof(kS3DVertexInputLayout));
			key.BlendMode = SPSOKey::EBlendMode::None;
			key.DepthTestEnable = true;
			key.DepthWriteEnable = false; // stencil marking must never modify the depth buffer
			// Same comparison as CD3D11Driver::setRenderStatesStencilShadowMode()
			// (D3D11_COMPARISON_GREATER), used for both zpass and zfail, consistent with
			// this fork's inverted depth convention rather than with the drawn material's
			// SMaterial::ZBuffer.
			key.DepthFunc = D3D12_COMPARISON_FUNC_GREATER;
			key.CullMode = cullMode;
			key.FillMode = D3D12_FILL_MODE_SOLID;
			key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			// Stencil marking, always against the currently bound target (see
			// CurrentRTVFormats) -- so far always the back buffer in practice (no intent
			// to draw shadow volumes into an RTT), but stays consistent with the
			// real target rather than assuming a hardcoded R8G8B8A8_UNORM.
			setTargetFormats(key);
			key.DSVFormat = CurrentDSVFormat; // same reason as buildPSOKeyFromMaterial(), see CurrentDSVFormat
			key.StencilEnable = true;
			// zpass fires op on depth-test success (StencilPassOp); zfail fires it on depth-test
			// failure (StencilDepthFailOp) -- the field not selected stays KEEP. Both faces alike,
			// one of them is culled.
			(useDepthFailOp ? key.StencilFront.StencilDepthFailOp : key.StencilFront.StencilPassOp) = op;
			key.StencilBack = key.StencilFront;
			key.RenderTargetWriteMask = 0; // stencil marking only, no color writes
			return key;
		}

		namespace
		{
			//! Reciprocal of mapMeshPrimitiveTypeToTopology() (further below): the PSO must declare the
			//! D3D12_PRIMITIVE_TOPOLOGY_TYPE matching the topology actually submitted to
			//! IASetPrimitiveTopology(), otherwise D3D12 rejects the draw. drawImmediate() used to let
			//! bindDrawState() default to EPT_TRIANGLES while submitting a LINELIST:
			//! no line ever came out (draw3DLine/draw2DLine, bounding boxes, the graph
			//! scenenode...).
			scene::E_PRIMITIVE_TYPE mapTopologyToMeshPrimitiveType(D3D_PRIMITIVE_TOPOLOGY topology)
			{
				switch (topology)
				{
				case D3D_PRIMITIVE_TOPOLOGY_POINTLIST:     return scene::EPT_POINTS;
				case D3D_PRIMITIVE_TOPOLOGY_LINELIST:      return scene::EPT_LINES;
				case D3D_PRIMITIVE_TOPOLOGY_LINESTRIP:     return scene::EPT_LINE_STRIP;
				case D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP: return scene::EPT_TRIANGLE_STRIP;
				default:                                   return scene::EPT_TRIANGLES;
				}
			}
		}

		void CD3D12Driver::drawImmediate(const S3DVertex* vertices, u32 vertexCount, D3D_PRIMITIVE_TOPOLOGY topology,
			const SMaterial& material, const core::matrix4& world, const core::matrix4& view, const core::matrix4& proj)
		{
			followScene();
			if (!vertexCount)
				return;

			if (GraphicsBufferMask)
				prepareGraphicsBuffers(material);
			D3D12_VERTEX_BUFFER_VIEW vbView = allocateVertices(vertices, vertexCount, sizeof(S3DVertex));
			if (vbView.SizeInBytes == 0)
				return;

			if (!bindDrawState(material, world, view, proj, nullptr, mapTopologyToMeshPrimitiveType(topology)))
				return;

			CommandList->IASetPrimitiveTopology(topology);
			CommandList->IASetVertexBuffers(0, 1, &vbView);
			const SPredicatedDraw predicated(*this);
			CommandList->DrawInstanced(vertexCount, 1, 0, 0);
		}

		core::matrix4 CD3D12Driver::build2DProjection() const
		{
			// Same formula as CD3D11Driver::draw2DImage (region "if (CurrentRenderMode !=
			// ERM_2D..."): negative height to flip the Y axis (screen downward, NDC
			// upward), then a translation to re-anchor onto [-1,1].
			core::matrix4 m;
			m.buildProjectionMatrixOrthoLH(f32(CurrentRenderTargetSize.Width),
				f32(-static_cast<s32>(CurrentRenderTargetSize.Height)), -1.0f, 1.0f);
			m.setTranslation(core::vector3df(-1, 1, 0));
			return m;
		}

		SMaterial CD3D12Driver::build2DMaterial(bool alphaBlend, video::ITexture* texture) const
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

		void CD3D12Driver::setViewPort(const core::rect<s32>& area)
		{
			SViewport viewport;
			viewport.Area = area;
			applyViewPorts(&viewport, 1);
		}

		const core::rect<s32>& CD3D12Driver::getViewPort() const
		{
			return ViewPort;
		}

		void CD3D12Driver::setViewPorts(const core::array<core::rect<s32> >& areas)
		{
			core::array<SViewport> viewports;
			for (u32 i = 0; i < areas.size(); ++i)
			{
				viewports.push_back(SViewport());
				viewports[i].Area = areas[i];
			}
			applyViewPorts(viewports.const_pointer(), viewports.size());
		}

		bool CD3D12Driver::setViewPortRanges(const core::array<SViewport>& viewports)
		{
			return queryFeature(EVDF_SCISSOR) && areViewPortRangesValid(viewports) &&
				applyViewPorts(viewports.const_pointer(), viewports.size());
		}

		bool CD3D12Driver::setScissorRects(const core::array<core::rect<s32> >& rects)
		{
			if (!queryFeature(EVDF_SCISSOR) || rects.size() > _countof(Viewports))
				return false;
			ScissorRects = rects;
			setScissorFromClip(nullptr);
			return true;
		}

		bool CD3D12Driver::applyViewPorts(const SViewport* viewports, u32 count)
		{
			const core::dimension2du size = getCurrentRenderTargetSize();
			const core::rect<s32> bounds(0, 0, static_cast<s32>(size.Width), static_cast<s32>(size.Height));
			UINT used = 0;
			for (u32 i = 0; i < count && used < _countof(Viewports); ++i)
			{
				core::rect<s32> vp = viewports[i].Area;
				vp.clipAgainst(bounds);
				if (vp.getWidth() <= 0 || vp.getHeight() <= 0)
					continue; // D3D12 draws nothing with it, and ViewPort would be left unusable
				if (!used)
					ViewPort = vp;
				Viewports[used++] = { static_cast<float>(vp.UpperLeftCorner.X), static_cast<float>(vp.UpperLeftCorner.Y),
					static_cast<float>(vp.getWidth()), static_cast<float>(vp.getHeight()), viewports[i].MinDepth, viewports[i].MaxDepth };
			}
			if (!used)
				return false;
			ViewportCount = used;
			ScissorRects.clear();
			// Outside a scene the list is closed (see SceneOpen): keep the state, record nothing.
			if (SceneOpen)
				recordViewports();
			setScissorFromClip(nullptr);
			return true;
		}

		void CD3D12Driver::resetViewports(const core::dimension2du& size)
		{
			ViewPort = core::rect<s32>(0, 0, static_cast<s32>(size.Width), static_cast<s32>(size.Height));
			Viewports[0] = { 0.0f, 0.0f, static_cast<float>(size.Width), static_cast<float>(size.Height), 0.0f, 1.0f };
			ViewportCount = 1;
			ScissorRects.clear();
		}

		void CD3D12Driver::recordViewports()
		{
			CommandList->RSSetViewports(ViewportCount, Viewports);
		}

		void CD3D12Driver::setScissorFromClip(const core::rect<s32>* clip)
		{
			if (SceneOpen) // else the list is closed; beginScene() resets the scissor to full frame
				recordScissors(clip);
		}

		void CD3D12Driver::recordScissors(const core::rect<s32>* clip)
		{
			D3D12_RECT rects[_countof(Viewports)];
			for (UINT i = 0; i < ViewportCount; ++i)
			{
				core::rect<s32> area(0, 0, static_cast<s32>(CurrentRenderTargetSize.Width), static_cast<s32>(CurrentRenderTargetSize.Height));
				if (ViewportCount > 1)
					area = core::rect<s32>(static_cast<s32>(Viewports[i].TopLeftX), static_cast<s32>(Viewports[i].TopLeftY),
						static_cast<s32>(Viewports[i].TopLeftX + Viewports[i].Width), static_cast<s32>(Viewports[i].TopLeftY + Viewports[i].Height));
				area = getScissor(ScissorRects, i, area);
				if (clip)
					area.clipAgainst(*clip);
				rects[i] = { area.UpperLeftCorner.X, area.UpperLeftCorner.Y, area.LowerRightCorner.X, area.LowerRightCorner.Y };
			}
			CommandList->RSSetScissorRects(ViewportCount, rects);
		}

		ID3D12PipelineState* CD3D12Driver::getOrCreateAuxPSO(const SPSOKey& key)
		{
			if (writesReadOnly(key.writesDepth(), key.writesStencil()))
				return nullptr;
			// Auxiliary PSOs always draw with the built-in solid shaders, hence always against the
			// DEFAULT root signature -- forced here rather than trusted from the caller, since some
			// keys reaching this function come from buildPSOKeyFromMaterial() (see the occlusion query
			// path in runOcclusionQuery()), which hashes the ROLE MATERIAL's root signature. That is
			// the same object for an EMT_SOLID occlusion material today, but nothing guarantees the
			// caller passes such a material, and a mismatch here would silently cache the PSO under a
			// key that no longer describes it.
			SPSOKey auxKey = key;
			auxKey.RootSignatureHash = std::hash<void*>()(RootSignature.Get());

			SD3D12PipelineInputs inputs;
			inputs.RootSignature = RootSignature.Get();
			inputs.VS = getSolidVertexShader();
			inputs.PS = getSolidPixelShader();
			useDxilForViews(inputs);
			inputs.InputElements = kS3DVertexInputLayout;
			inputs.InputElementCount = _countof(kS3DVertexInputLayout);
			return PSOCache.getOrCreate(ResourceOwner->PipelineLibrary, auxKey, inputs);
		}

		void CD3D12Driver::useDxilForViews(SD3D12PipelineInputs& inputs) const
		{
			if (!ViewMask)
				return;
			inputs.VS = CD3D12MaterialRenderer::getBuiltInDxil(ResourceOwner->ShaderCache, inputs.VS, ResourceOwner->Dxil);
			inputs.PS = CD3D12MaterialRenderer::getBuiltInDxil(ResourceOwner->ShaderCache, inputs.PS, ResourceOwner->Dxil);
		}

		void CD3D12Driver::setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat)
		{
			Matrices[state] = mat;
		}

		const core::matrix4& CD3D12Driver::getTransform(E_TRANSFORMATION_STATE state) const
		{
			return Matrices[state];
		}

		void CD3D12Driver::setMaterial(const SMaterial& material)
		{
			Material = material;
			OverrideMaterial.apply(Material);
		}

		// See the header comment on the declaration (CD3D12Driver.h) -- same
		// contract as CD3D11Driver::setClipPlane()/enableClipPlane()/getClipPlane().
		bool CD3D12Driver::setClipPlane(u32 index, const core::plane3df& plane, bool enable)
		{
			if (index > 2)
				return false;

			ClipPlanes[index] = plane;
			enableClipPlane(index, enable);
			return true;
		}

		void CD3D12Driver::enableClipPlane(u32 index, bool enable)
		{
			if (index > 2)
				return;
			ClipPlaneEnabled[index] = enable;
		}

		namespace
		{
			// Same set of topologies as draw2DVertexPrimitiveList() (POINTS/LINES/
			// LINE_STRIP/TRIANGLES/TRIANGLE_STRIP) -- the others (fans/quads/loops/polygon/point
			// sprites) have no 1:1 D3D12 equivalent and would require a CPU expansion of the
			// index/vertex buffers, out of scope here. Returns D3D_PRIMITIVE_TOPOLOGY_UNDEFINED for
			// everything else, leaving it to the caller to refuse drawing in that case rather than force
			// an incorrect topology (see drawMeshBuffer()).
			//! Strict parity with CD3D11Driver::getTopology(). The four types beyond the
			//! five "obvious" ones were missing and fell back to UNDEFINED, which made
			//! drawMeshBuffer() bail out BEFORE the draw: the mesh wasn't drawn at all (as opposed to
			//! being drawn incorrectly). Any scenenode built on one of them -- billboards/point
			//! sprites, halos and lens flares, triangle fans -- therefore vanished
			//! purely and simply under D3D12 while it rendered fine under D3D11.
			D3D_PRIMITIVE_TOPOLOGY mapMeshPrimitiveTypeToTopology(scene::E_PRIMITIVE_TYPE primitiveType)
			{
				switch (primitiveType)
				{
				case scene::EPT_POINT_SPRITES:  return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
				case scene::EPT_POINTS:         return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
				case scene::EPT_LINE_STRIP:     return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
				case scene::EPT_LINE_LOOP:      return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
				case scene::EPT_LINES:          return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
				case scene::EPT_TRIANGLE_STRIP: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
				case scene::EPT_TRIANGLES:      return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
				// D3D10+ no longer has a triangle-fan: CD3D11Driver renders it as TRIANGLESTRIP, so we do
				// the same (exact parity -- the geometry isn't identical to a real fan, but
				// it's the behavior the rest of the engine has come to expect from the D3D11 driver).
				case scene::EPT_TRIANGLE_FAN:   return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
				case scene::EPT_LINES_ADJACENCY:          return D3D_PRIMITIVE_TOPOLOGY_LINELIST_ADJ;
				case scene::EPT_LINE_STRIP_ADJACENCY:     return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ;
				case scene::EPT_TRIANGLES_ADJACENCY:      return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST_ADJ;
				case scene::EPT_TRIANGLE_STRIP_ADJACENCY: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ;
				default:
					if (const u32 points = scene::getPatchControlPoints(primitiveType))
						return D3D_PRIMITIVE_TOPOLOGY(D3D_PRIMITIVE_TOPOLOGY_1_CONTROL_POINT_PATCHLIST + points - 1);
					return D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
				}
			}
		}

		CD3D12HardwareBuffer* CD3D12Driver::updateMeshBuffer(scene::IVertexBuffer* buffer)
		{
			auto hardware = buffer->getHardwareBuffer();
			if (!hardware || hardware->getDriverType() != EDT_DIRECT3D12)
				hardware = createHardwareBuffer(buffer);
			else if (hardware->isRequiredUpdate())
				hardware->update(buffer->getHardwareMappingHint(),
					buffer->getVertexCount() * buffer->getVertexSize(), buffer->getVertices());
			CD3D12HardwareBuffer* const native = static_cast<CD3D12HardwareBuffer*>(hardware.get());
			return native && native->getResource() ? native : nullptr;
		}

		CD3D12HardwareBuffer* CD3D12Driver::updateMeshBuffer(scene::IIndexBuffer* buffer)
		{
			auto hardware = buffer->getHardwareBuffer();
			if (!hardware || hardware->getDriverType() != EDT_DIRECT3D12)
				hardware = createHardwareBuffer(buffer);
			else if (hardware->isRequiredUpdate())
				hardware->update(buffer->getHardwareMappingHint(),
					buffer->getIndexCount() * (buffer->getType() == EIT_32BIT ? 4 : 2), buffer->getIndices());
			CD3D12HardwareBuffer* const native = static_cast<CD3D12HardwareBuffer*>(hardware.get());
			return native && native->getResource() ? native : nullptr;
		}

		bool CD3D12Driver::bindMeshBuffer(const scene::IMeshBuffer* mb, const D3D12_VERTEX_BUFFER_VIEW* instances)
		{
			followScene();
			const u32 vbCount = mb->getVertexBufferCount();
			if (vbCount > D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT)
				return refuse("draw", "more vertex buffers than the input assembler has slots");
			if (GraphicsBufferMask)
				prepareGraphicsBuffers(Material);

			// Every upload comes before bindDrawState(): one may submit the list, which forgets what is bound.
			IVertexDescriptor* descriptor = mb->getVertexDescriptor();
			D3D12_VERTEX_BUFFER_VIEW vbViews[D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT] = {};
			for (u32 i = 0; i < vbCount; ++i)
			{
				if (instances && descriptor->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE)
				{
					vbViews[i] = *instances;
					continue;
				}
				scene::IVertexBuffer* streamVb = mb->getVertexBuffer(i);
				if (!streamVb || streamVb->getVertexCount() == 0)
					continue; // an indirect draw whose shader makes the vertices

				CD3D12HardwareBuffer* const streamHardware = updateMeshBuffer(streamVb);
				if (!streamHardware)
					return false;
				vbViews[i] = streamHardware->getVertexBufferView(this);
			}

			D3D12_INDEX_BUFFER_VIEW ibView = {};
			if (isIndexed(mb))
			{
				CD3D12HardwareBuffer* const ibHardware = updateMeshBuffer(mb->getIndexBuffer());
				if (!ibHardware)
					return false;
				ibView = ibHardware->getIndexBufferView(this);
			}

			// A material with HS *and* DS draws patches, of 3 control points unless the type says otherwise:
			// EPT_TRIANGLES become one patch each. The PSO has the same condition, see buildPSOKeyFromMaterial().
			const scene::E_PRIMITIVE_TYPE type = mb->getPrimitiveType();
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(Material.MaterialType);
			const bool tessellated = renderer && renderer->HS && renderer->DS;
			if (type >= scene::EPT_PATCHES_1 && !tessellated)
				return refuse("draw", "patches need a hull and a domain shader");
			D3D_PRIMITIVE_TOPOLOGY topology = mapMeshPrimitiveTypeToTopology(type);
			if (tessellated && !scene::getPatchControlPoints(type))
				topology = D3D_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST;
			// SMaterial::PointCloud: buildPSOKeyFromMaterial() has switched the PSO to points too.
			else if (Material.PointCloud && !tessellated)
				topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
			if (topology == D3D_PRIMITIVE_TOPOLOGY_UNDEFINED)
				return refuse("draw", "unsupported E_PRIMITIVE_TYPE");
			D3D12_INDEX_BUFFER_STRIP_CUT_VALUE stripCut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
			if (isIndexed(mb) && (topology == D3D_PRIMITIVE_TOPOLOGY_LINESTRIP || topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP ||
				topology == D3D_PRIMITIVE_TOPOLOGY_LINESTRIP_ADJ || topology == D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP_ADJ))
				stripCut = mb->getIndexBuffer()->getType() == EIT_32BIT ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF :
					D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF;

			if (!bindDrawState(Material, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION], descriptor, type, stripCut))
				return false;

			CommandList->IASetPrimitiveTopology(topology);
			if (vbCount)
				CommandList->IASetVertexBuffers(0, vbCount, vbViews);
			if (isIndexed(mb))
				CommandList->IASetIndexBuffer(&ibView);
			return true;
		}

		void CD3D12Driver::drawMeshBuffer(const scene::IMeshBuffer* mb)
		{
			if (!mb || mb->getVertexBufferCount() == 0)
				return;

			CNullDriver::drawMeshBuffer(mb); // counts the primitives

			// As CD3D11Driver::drawMeshBuffer(): the per-vertex buffers give the vertex count, the per-instance
			// ones the instance count. Without any the draw has one instance.
			IVertexDescriptor* descriptor = mb->getVertexDescriptor();
			u32 vertexCount = 0;
			u32 instanceCount = 1;
			for (u32 i = 0; i < mb->getVertexBufferCount(); ++i)
			{
				const u32 count = mb->getVertexBuffer(i) ? mb->getVertexBuffer(i)->getVertexCount() : 0;
				if (!count)
					return;
				if (descriptor && descriptor->getInstanceDataStepRate(i) == EIDSR_PER_INSTANCE)
					instanceCount = count * descriptor->getInstancesPerRecord(i);
				else
					vertexCount = count;
			}

			if (!bindMeshBuffer(mb))
				return;
			const SPredicatedDraw predicated(*this);
			if (isIndexed(mb))
				CommandList->DrawIndexedInstanced(mb->getIndexBuffer()->getIndexCount(), instanceCount, 0, 0, 0);
			else
				CommandList->DrawInstanced(vertexCount, instanceCount, 0, 0);
		}

		bool CD3D12Driver::drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range)
		{
			SDrawRange draw = range;
			if (!resolveDrawRange(mb, draw) || !bindMeshBuffer(mb))
				return false;

			countPrimitives(mb, draw);
			const SPredicatedDraw predicated(*this);
			if (isIndexed(mb))
				CommandList->DrawIndexedInstanced(draw.ElementCount, draw.InstanceCount, draw.FirstElement, draw.BaseVertex, draw.FirstInstance);
			else
				CommandList->DrawInstanced(draw.ElementCount, draw.InstanceCount, draw.FirstElement, draw.FirstInstance);
			return true;
		}

		bool CD3D12Driver::bindMeshDispatch()
		{
			if (StreamOutputCount)
				return refuse("dispatchMesh", "a mesh shader writes no stream output");
			if (GraphicsBufferMask)
				prepareGraphicsBuffers(Material);
			return bindDrawState(Material, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION],
				nullptr, scene::EPT_TRIANGLES, D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED, true);
		}

		bool CD3D12Driver::dispatchMesh(const core::vector3d<u32>& groupCount)
		{
			if (!resolveMeshDispatch(groupCount) || !bindMeshDispatch())
				return false;
			const SPredicatedDraw predicated(*this);
			if (groupCount.X && groupCount.Y && groupCount.Z) // or the debug layer warns
				CommandList6->DispatchMesh(groupCount.X, groupCount.Y, groupCount.Z);
			return true;
		}

		bool CD3D12Driver::dispatchMeshIndirect(const SIndirectDraw& draw)
		{
			SIndirectDraw resolved = draw;
			return resolveIndirectMeshDispatch(resolved) && drawIndirect(nullptr, resolved);
		}

		void CD3D12Driver::drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length, SColor color)
		{
			if (!mb || mb->getVertexBufferCount() == 0)
				return;
			scene::IVertexBuffer* vb = mb->getVertexBuffer(0);
			if (!vb || vb->getVertexCount() == 0)
				return;

			// Same reduced scope as drawMeshBuffer(): assumes EVT_STANDARD/S3DVertex.
			const S3DVertex* src = static_cast<const S3DVertex*>(vb->getVertices());
			std::vector<S3DVertex> lines;
			lines.reserve(static_cast<size_t>(vb->getVertexCount()) * 2);
			for (u32 i = 0; i < vb->getVertexCount(); ++i)
			{
				const core::vector3df& p = src[i].Pos;
				core::vector3df n = p + src[i].Normal * length;
				lines.push_back(S3DVertex(p.X, p.Y, p.Z, 0, 0, 0, color, 0, 0));
				lines.push_back(S3DVertex(n.X, n.Y, n.Z, 0, 0, 0, color, 0, 0));
			}

			SMaterial m; // default: Lighting/texture/etc. not relevant, ZBuffer is still tested normally
			m.Lighting = false;
			m.setTexture(0, nullptr);
			drawImmediate(lines.data(), static_cast<u32>(lines.size()), D3D_PRIMITIVE_TOPOLOGY_LINELIST,
				m, Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		void CD3D12Driver::draw3DLine(const core::vector3df& start, const core::vector3df& end, SColor color)
		{
			S3DVertex verts[2] = {
				S3DVertex(start.X, start.Y, start.Z, 0, 0, 0, color, 0, 0),
				S3DVertex(end.X, end.Y, end.Z, 0, 0, 0, color, 0, 0)
			};
			// Contract documented in IVideoDriver.h: draws with the CURRENT material/transform
			// (the caller is expected to have set them before the call).
			drawImmediate(verts, 2, D3D_PRIMITIVE_TOPOLOGY_LINELIST, Material,
				Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		void CD3D12Driver::draw3DTriangle(const core::triangle3df& triangle, SColor color)
		{
			S3DVertex verts[3] = {
				S3DVertex(triangle.pointA.X, triangle.pointA.Y, triangle.pointA.Z, 0, 0, 0, color, 0, 0),
				S3DVertex(triangle.pointB.X, triangle.pointB.Y, triangle.pointB.Z, 0, 0, 0, color, 0, 0),
				S3DVertex(triangle.pointC.X, triangle.pointC.Y, triangle.pointC.Z, 0, 0, 0, color, 0, 0)
			};
			drawImmediate(verts, 3, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, Material,
				Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		void CD3D12Driver::draw3DBox(const core::aabbox3d<f32>& box, SColor color)
		{
			const core::vector3df& mn = box.MinEdge;
			const core::vector3df& mx = box.MaxEdge;
			const core::vector3df v[8] = {
				core::vector3df(mn.X, mn.Y, mn.Z), core::vector3df(mx.X, mn.Y, mn.Z),
				core::vector3df(mx.X, mx.Y, mn.Z), core::vector3df(mn.X, mx.Y, mn.Z),
				core::vector3df(mn.X, mn.Y, mx.Z), core::vector3df(mx.X, mn.Y, mx.Z),
				core::vector3df(mx.X, mx.Y, mx.Z), core::vector3df(mn.X, mx.Y, mx.Z)
			};
			static const u32 edges[12][2] = {
				{0,1},{1,2},{2,3},{3,0}, // Z=min face
				{4,5},{5,6},{6,7},{7,4}, // Z=max face
				{0,4},{1,5},{2,6},{3,7}  // vertical edges connecting the two faces
			};
			S3DVertex verts[24];
			for (u32 i = 0; i < 12; ++i)
			{
				const core::vector3df& a = v[edges[i][0]];
				const core::vector3df& b = v[edges[i][1]];
				verts[i * 2]     = S3DVertex(a.X, a.Y, a.Z, 0, 0, 0, color, 0, 0);
				verts[i * 2 + 1] = S3DVertex(b.X, b.Y, b.Z, 0, 0, 0, color, 0, 0);
			}
			drawImmediate(verts, 24, D3D_PRIMITIVE_TOPOLOGY_LINELIST, Material,
				Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION]);
		}

		// ============================ Phase 5: render target management ============================

		bool CD3D12Driver::queryTextureFormat(ECOLOR_FORMAT format, u32 usage) const
		{
			if (format >= ECF_UNKNOWN || !Device)
				return false;
			const DXGI_FORMAT dxgi = getDXGIFormat(format);
			auto query = [this](DXGI_FORMAT queried)
			{
				D3D12_FEATURE_DATA_FORMAT_SUPPORT data = { queried };
				return SUCCEEDED(Device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &data, sizeof(data))) ?
					static_cast<UINT>(data.Support1) : 0u;
			};
			UINT support;
			if (IImage::isDepthFormat(format))
			{
				if (usage & (EFU_BLEND | EFU_UNORDERED_ACCESS))
					return false;
				support = (query(dxgi) & D3D12_FORMAT_SUPPORT1_DEPTH_STENCIL ? D3D12_FORMAT_SUPPORT1_RENDER_TARGET : 0) |
					(query(getDepthViewDXGIFormat(format)) & (D3D12_FORMAT_SUPPORT1_TEXTURE2D |
						D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE));
			}
			else // only render targets are R8G8B8A8, see CD3D12Texture
				support = query((usage & (EFU_RENDER_TARGET | EFU_BLEND)) ? dxgi : getSampledDXGIFormat(dxgi));

			auto lacks = [&](u32 asked, UINT needed) { return (usage & asked) && (support & needed) != needed; };
			return !(lacks(EFU_SAMPLE, D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_LOAD) ||
				lacks(EFU_FILTER, D3D12_FORMAT_SUPPORT1_TEXTURE2D | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE) ||
				lacks(EFU_RENDER_TARGET, D3D12_FORMAT_SUPPORT1_RENDER_TARGET) ||
				lacks(EFU_BLEND, D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_BLENDABLE) ||
				lacks(EFU_UNORDERED_ACCESS, D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW));
		}

		u32 CD3D12Driver::queryMultisampleLevels(ECOLOR_FORMAT format, u32 numSamples) const
		{
			// Same contract as CD3D11Driver::queryMultisampleLevels() -- 0 if numSamples
			// isn't supported for this format (getD3D12ColorFormat() already returns UNKNOWN for an
			// uncovered ECOLOR_FORMAT, and CheckFeatureSupport then fails cleanly on it).
			D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels = {};
			levels.Format = getD3D12ColorFormat(format);
			levels.SampleCount = numSamples;
			levels.Flags = D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE;

			if (!Device)
				return 0;

			HRESULT hr = Device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
				&levels, sizeof(levels));
			if (FAILED(hr) || levels.NumQualityLevels == 0)
				return 0;

			return levels.NumQualityLevels;
		}

		namespace
		{
			HRESULT createBuffer(ID3D12Device* device, D3D12_HEAP_TYPE heap, UINT64 bytes, D3D12_RESOURCE_STATES state,
				ComPtr<ID3D12Resource>& out)
			{
				D3D12_HEAP_PROPERTIES heapProps = {};
				heapProps.Type = heap;
				D3D12_RESOURCE_DESC desc = {};
				desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
				desc.Width = bytes;
				desc.Height = 1;
				desc.DepthOrArraySize = 1;
				desc.MipLevels = 1;
				desc.SampleDesc = { 1, 0 };
				desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
				return device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
					IID_PPV_ARGS(out.ReleaseAndGetAddressOf()));
			}
		}

		bool CD3D12Driver::copyTexture(ITexture* dest, ITexture* source, u32 destSlice)
		{
			if (!dest || !source || dest == source)
				return false;

			if (dest->getSize() != source->getSize() ||
				dest->getColorFormat() != source->getColorFormat() || dest->getNumMultiSamples() != source->getNumMultiSamples())
			{
				os::Printer::log("copyTexture needs matching size, format and samples.", ELL_ERROR);
				return false;
			}

			CD3D12Texture* d = static_cast<CD3D12Texture*>(dest);
			CD3D12Texture* s = static_cast<CD3D12Texture*>(source);
			if (!d->getResource() || !s->getResource() || !CommandList)
				return false;
			if (d->getOwner() != d || s->getOwner() != s)
			{
				os::Printer::log("copyTexture: not for a texture view", ELL_ERROR);
				return false;
			}

			if (destSlice >= d->getArraySliceCount())
			{
				os::Printer::log("copyTexture: destination slice out of range.", ELL_ERROR);
				return false;
			}

			StateRecorder recorder(this);
			ID3D12GraphicsCommandList* cmd = recorder.commandList();
			if (!cmd)
				return false;

			// Unlike D3D11 the copy states must be requested explicitly; transitionTo()
			// is a no-op when the resource already rests in the state asked for.
			d->transitionTo(cmd, D3D12_RESOURCE_STATE_COPY_DEST);
			s->transitionTo(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE);
			const SD3D12SamplePositionScope scope(cmd, s->getSamplePositions());
			d->getSamplePositions() = s->getSamplePositions(); // a depth copy takes them along
			if (destSlice == 0 && d->getArraySliceCount() == 1)
			{
				cmd->CopyResource(d->getResource(), s->getResource());
			}
			else
			{
				// Whole mip 0 of the source into one slice of the destination, as CD3D11Driver::copyTexture().
				const UINT mipLevels = d->getMipLevelCount() ? d->getMipLevelCount() : 1;
				D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
				dstLoc.pResource = d->getResource();
				dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
				dstLoc.SubresourceIndex = destSlice * mipLevels; // mip 0 of the slice
				D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
				srcLoc.pResource = s->getResource();
				srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
				srcLoc.SubresourceIndex = 0;
				cmd->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
			}
			return true;
		}

		void CD3D12Driver::clearDepthPlanes(ID3D12GraphicsCommandList* cmd, D3D12_CLEAR_FLAGS planes)
		{
			// A clear wants both planes writable, the one it leaves alone as well.
			auto each = [&](const std::function<void(const SOutput&)>& f)
			{
				for (u32 i = 0; (ReadOnlyDepth || ReadOnlyStencil) && i < OutputCount; ++i)
					if (Outputs[i].Texture->isDeptStencil())
						f(Outputs[i]);
			};
			each([&](const SOutput& plane) { plane.Texture->transitionTo(cmd, D3D12_RESOURCE_STATE_DEPTH_WRITE, plane.Range); });
			{
				const SD3D12SamplePositionScope scope(cmd, CurrentSamplePositions);
				if (CurrentDepthClearViews.empty())
					cmd->ClearDepthStencilView(CurrentDSVHandle, planes, 0.0f, 0, 0, nullptr);
				for (const D3D12_CPU_DESCRIPTOR_HANDLE& slice : CurrentDepthClearViews)
					cmd->ClearDepthStencilView(slice, planes, 0.0f, 0, 0, nullptr);
			}
			each([&](const SOutput& plane) { plane.Texture->transitionTo(cmd, plane.State, plane.Range); });
		}

		CD3D12Texture* CD3D12Driver::checkRegionTexture(ITexture* texture, const c8* caller)
		{
			CD3D12Texture* const own = (texture && texture->getDriverType() == EDT_DIRECT3D12) ? static_cast<CD3D12Texture*>(texture) : nullptr;
			if (own && own->getResource() && own->getOwner() == own)
				return own;
			os::Printer::log(caller, (own && own->getOwner() != own) ? "not for a texture view" : "not a texture of this driver", ELL_ERROR);
			return nullptr;
		}

		namespace
		{
			D3D12_TEXTURE_COPY_LOCATION subresourceLocation(ID3D12Resource* resource, const STextureShape& shape, const STextureRegion& region)
			{
				D3D12_TEXTURE_COPY_LOCATION location = {};
				location.pResource = resource;
				location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
				location.SubresourceIndex = region.MipLevel + region.ArraySlice * shape.MipLevels;
				return location;
			}

			//! What a copy from or to a region touches.
			SSubresourceRange regionRange(const STextureRegion& region)
			{
				return SSubresourceRange(region.MipLevel, 1, region.ArraySlice, 1);
			}

			//! The texels of a region in a buffer, rows on the alignment a copy needs.
			D3D12_TEXTURE_COPY_LOCATION bufferLocation(ID3D12Resource* buffer, UINT64 offset, const STextureShape& shape, const STextureRegion& region)
			{
				D3D12_TEXTURE_COPY_LOCATION location = {};
				location.pResource = buffer;
				location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
				location.PlacedFootprint.Offset = offset;
				D3D12_SUBRESOURCE_FOOTPRINT& footprint = location.PlacedFootprint.Footprint;
				footprint.Format = static_cast<DXGI_FORMAT>(shape.NativeFormat);
				footprint.Width = shape.alignToBlocks(region.Width);
				footprint.Height = shape.alignToBlocks(region.Height);
				footprint.Depth = region.Depth;
				const UINT alignment = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;
				footprint.RowPitch = (shape.getLayout(region).RowBytes + alignment - 1) & ~(alignment - 1);
				return location;
			}

			UINT64 bufferBytes(const D3D12_TEXTURE_COPY_LOCATION& location, const STextureRegionLayout& layout)
			{
				return static_cast<UINT64>(location.PlacedFootprint.Footprint.RowPitch) * layout.Rows * layout.Slices;
			}

			D3D12_BOX regionBox(const STextureShape& shape, const STextureRegion& region)
			{
				const D3D12_BOX box = { region.X, region.Y, region.Z, region.X + shape.alignToBlocks(region.Width),
					region.Y + shape.alignToBlocks(region.Height), region.Z + region.Depth };
				return box;
			}
		}

		bool CD3D12Driver::updateTextureRegion(ITexture* texture, const STextureRegion& where, const void* data,
			u32 rowPitch, u32 slicePitch)
		{
			const c8* const caller = "CD3D12Driver::updateTextureRegion";
			CD3D12Texture* const target = checkRegionTexture(texture, caller);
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

			StateRecorder recorder(this);
			ID3D12GraphicsCommandList* const cmd = recorder.commandList();
			D3D12_TEXTURE_COPY_LOCATION from = bufferLocation(nullptr, 0, shape, region);
			u8* mapped = nullptr;
			if (!cmd || !recorder.allocateUpload(bufferBytes(from, layout), from.pResource, from.PlacedFootprint.Offset, mapped))
				return false;
			const UINT pitch = from.PlacedFootprint.Footprint.RowPitch;
			layout.copy(mapped, pitch, static_cast<size_t>(pitch) * layout.Rows, data, rowPitch, slicePitch);

			target->transitionTo(cmd, D3D12_RESOURCE_STATE_COPY_DEST, regionRange(region));
			const D3D12_TEXTURE_COPY_LOCATION to = subresourceLocation(target->getResource(), shape, region);
			cmd->CopyTextureRegion(&to, region.X, region.Y, region.Z, &from, nullptr);
			return true;
		}

		bool CD3D12Driver::copyTextureRegion(ITexture* dst, const STextureRegion& dstWhere, ITexture* src,
			const STextureRegion& srcWhere)
		{
			const c8* const caller = "CD3D12Driver::copyTextureRegion";
			CD3D12Texture* const target = checkRegionTexture(dst, caller);
			CD3D12Texture* const source = checkRegionTexture(src, caller);
			if (!target || !source)
				return false;
			const STextureShape dstShape = target->getShape(), srcShape = source->getShape();
			STextureRegion dstRegion = dstWhere, srcRegion = srcWhere;
			if (!resolveTextureCopy(dstShape, dstRegion, srcShape, srcRegion, caller))
				return false;

			const D3D12_TEXTURE_COPY_LOCATION to = subresourceLocation(target->getResource(), dstShape, dstRegion);
			D3D12_TEXTURE_COPY_LOCATION from = subresourceLocation(source->getResource(), srcShape, srcRegion);
			D3D12_BOX box = regionBox(srcShape, srcRegion);
			ComPtr<ID3D12Resource> between;
			if (target == source && to.SubresourceIndex == from.SubresourceIndex)
			{
				// It is in one state, so it can't be read and written at once.
				from = bufferLocation(nullptr, 0, srcShape, srcRegion);
				const HRESULT hr = createBuffer(Device.Get(), D3D12_HEAP_TYPE_DEFAULT, bufferBytes(from, srcShape.getLayout(srcRegion)),
					D3D12_RESOURCE_STATE_COMMON, between);
				if (FAILED(hr))
				{
					logD3D12Failure(caller, hr, Device.Get());
					return false;
				}
				from.pResource = between.Get();
			}

			StateRecorder recorder(this);
			ID3D12GraphicsCommandList* const cmd = recorder.commandList();
			if (!cmd)
				return false;
			source->transitionTo(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE, regionRange(srcRegion));
			if (between)
			{
				const D3D12_TEXTURE_COPY_LOCATION first = subresourceLocation(source->getResource(), srcShape, srcRegion);
				cmd->CopyTextureRegion(&from, 0, 0, 0, &first, &box);
				// It got here from COMMON by itself, as buffers do.
				const CD3DX12_RESOURCE_BARRIER written = CD3DX12_RESOURCE_BARRIER::Transition(between.Get(),
					D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
				cmd->ResourceBarrier(1, &written);
				recorder.keep(std::move(between));
			}
			target->transitionTo(cmd, D3D12_RESOURCE_STATE_COPY_DEST, regionRange(dstRegion));
			cmd->CopyTextureRegion(&to, dstRegion.X, dstRegion.Y, dstRegion.Z, &from,
				from.Type == D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX ? &box : nullptr);
			return true;
		}

		//! The fence lives as long as the memory: a signal or wait may still be queued when the texture goes.
		static void attachSharedFence(CD3D12Texture::SSharedMemory& shared)
		{
			static const GUID fenceId = { 0x5d1c2f6e, 0x91b7, 0x4c0a, { 0x9e, 0x33, 0x27, 0x6a, 0x48, 0x15, 0xd0, 0x8b } };
			shared.Memory->SetPrivateDataInterface(fenceId, shared.Fence.Get());
		}

		ITexture* CD3D12Driver::addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, SSharedTexture& out)
		{
			const c8* const caller = "CD3D12Driver::addSharedTexture";
			if (!isSharableFormat(format, caller))
				return nullptr;
			CD3D12Texture* const texture = static_cast<CD3D12Texture*>(addRenderTargetTexture(size, name, format));
			if (!texture)
				return nullptr;

			auto shared = std::make_unique<CD3D12Texture::SSharedMemory>();
			D3D12_RESOURCE_DESC desc = texture->getResource()->GetDesc();
			desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
			D3D12_HEAP_PROPERTIES heap = {};
			heap.Type = D3D12_HEAP_TYPE_DEFAULT;
			HRESULT hr = Device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON,
				nullptr, IID_PPV_ARGS(&shared->Memory));
			if (SUCCEEDED(hr))
				hr = Device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&shared->Fence));
			if (SUCCEEDED(hr))
				hr = Device->CreateSharedHandle(shared->Memory.Get(), nullptr, GENERIC_ALL, nullptr, &shared->Handles.Memory);
			if (SUCCEEDED(hr))
				hr = Device->CreateSharedHandle(shared->Fence.Get(), nullptr, GENERIC_ALL, nullptr, &shared->Handles.Fence);
			if (FAILED(hr))
			{
				logD3D12Failure(caller, hr, Device.Get());
				removeTexture(texture);
				return nullptr;
			}
			attachSharedFence(*shared);
			describeSharedTexture(EDT_DIRECT3D12, texture, shared->Handles, out);
			texture->Shared = std::move(shared);
			return texture;
		}

		ITexture* CD3D12Driver::openSharedTexture(const SSharedTexture& source, const io::path& name)
		{
			const c8* const caller = "CD3D12Driver::openSharedTexture";
			if ((source.Driver != EDT_DIRECT3D11 && source.Driver != EDT_DIRECT3D12) || !source.Memory || !source.Fence)
			{
				os::Printer::log(caller, "not a texture shared by a Direct3D driver", ELL_ERROR);
				return nullptr;
			}
			auto shared = std::make_unique<CD3D12Texture::SSharedMemory>();
			HRESULT hr = Device->OpenSharedHandle(source.Memory, IID_PPV_ARGS(&shared->Memory));
			if (SUCCEEDED(hr))
				hr = Device->OpenSharedHandle(source.Fence, IID_PPV_ARGS(&shared->Fence));
			if (FAILED(hr))
			{
				logD3D12Failure(caller, hr, Device.Get());
				return nullptr;
			}
			CD3D12Texture* const texture = static_cast<CD3D12Texture*>(addRenderTargetTexture(source.Size, name, source.Format));
			if (!texture)
				return nullptr;
			const D3D12_RESOURCE_DESC theirs = shared->Memory->GetDesc(), ours = texture->getResource()->GetDesc();
			if (theirs.Width != ours.Width || theirs.Height != ours.Height || theirs.Format != ours.Format ||
				!(theirs.Flags & D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS))
			{
				os::Printer::log(caller, "the memory does not fit the size and format", ELL_ERROR);
				removeTexture(texture);
				return nullptr;
			}
			attachSharedFence(*shared);
			texture->Shared = std::move(shared);
			return texture;
		}

		u64 CD3D12Driver::copySharedTexture(ITexture* texture, u64 after, bool send)
		{
			const c8* const caller = send ? "CD3D12Driver::sendSharedTexture" : "CD3D12Driver::receiveSharedTexture";
			CD3D12Texture* const own = checkRegionTexture(texture, caller);
			if (!own || !own->Shared || SceneOpen)
			{
				os::Printer::log(caller, "needs a shared texture, between two scenes", ELL_ERROR);
				return 0;
			}
			CD3D12Texture::SSharedMemory& shared = *own->Shared;
			// Only the copy waits for the other device, not what was drawn before.
			flushPendingCompute();
			if (after)
				DirectQueue->Wait(shared.Fence.Get(), after);
			{
				PendingComputeScope pending(this);
				ID3D12GraphicsCommandList* const cmd = pending.commandList();
				if (!cmd)
					return 0;
				const D3D12_RESOURCE_STATES before = own->getCurrentState(SSubresourceRange());
				own->transitionTo(cmd, send ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_COPY_DEST);
				if (send)
					cmd->CopyResource(shared.Memory.Get(), own->getResource());
				else
					cmd->CopyResource(own->getResource(), shared.Memory.Get());
				own->transitionTo(cmd, before);
			}
			flushPendingCompute();
			const u64 ticket = nextSharedTicket(shared.Last, after);
			const HRESULT hr = DirectQueue->Signal(shared.Fence.Get(), ticket);
			if (FAILED(hr))
			{
				logD3D12Failure(caller, hr, Device.Get());
				return 0;
			}
			return ticket;
		}

		bool CD3D12Driver::beginTextureReadback(ITexture* texture, const STextureRegion& where, u32 slot)
		{
			const c8* const caller = "CD3D12Driver::beginTextureReadback";
			CD3D12Texture* const source = checkRegionTexture(texture, caller);
			if (!source)
				return false;
			const STextureShape shape = source->getShape();
			STextureRegion region = where;
			if (slot >= EMCS_MAX_READBACK_SLOTS || !shape.resolve(region, caller))
				return false;

			CD3D12Texture::SReadbackSlot& readback = source->Readbacks[slot];
			readback.Started = false;
			readback.Layout = shape.getLayout(region);
			D3D12_TEXTURE_COPY_LOCATION to = bufferLocation(nullptr, 0, shape, region);
			readback.RowPitch = to.PlacedFootprint.Footprint.RowPitch;
			const UINT64 bytes = bufferBytes(to, readback.Layout);
			if (readback.Capacity < bytes)
			{
				// Copies on their way to the old buffer keep it alive themselves.
				readback.Capacity = 0;
				const HRESULT hr = createBuffer(Device.Get(), D3D12_HEAP_TYPE_READBACK, bytes, D3D12_RESOURCE_STATE_COPY_DEST, readback.Buffer);
				if (FAILED(hr))
				{
					logD3D12Failure(caller, hr, Device.Get());
					return false;
				}
				readback.Capacity = bytes;
			}
			to.pResource = readback.Buffer.Get();

			StateRecorder recorder(this);
			ID3D12GraphicsCommandList* const cmd = recorder.commandList();
			if (!cmd)
				return false;
			source->transitionTo(cmd, D3D12_RESOURCE_STATE_COPY_SOURCE, regionRange(region));
			const D3D12_TEXTURE_COPY_LOCATION from = subresourceLocation(source->getResource(), shape, region);
			const D3D12_BOX box = regionBox(shape, region);
			cmd->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
			recorder.keep(readback.Buffer);
			recorder.stamp(readback);
			if (profile::on())
				profile::add(profile::Counters.AsyncReadbacks, 1);
			return true;
		}

		bool CD3D12Driver::tryReadTexture(ITexture* texture, u32 slot, void* dst, u32 bytes, bool wait)
		{
			const c8* const caller = "CD3D12Driver::tryReadTexture";
			CD3D12Texture* const source = checkRegionTexture(texture, caller);
			if (!source || slot >= EMCS_MAX_READBACK_SLOTS || !dst)
				return false;
			CD3D12Texture::SReadbackSlot& readback = source->Readbacks[slot];
			if (!readback.Started)
				return false;
			const STextureRegionLayout& layout = readback.Layout;
			if (bytes < layout.getTotalBytes())
			{
				os::Printer::log(caller, "the destination is smaller than the region", ELL_ERROR);
				return false;
			}

			if (readback.OnUploadFence)
			{
				if (!reachUploadFence(readback.Value, wait))
					return false;
			}
			else
			{
				const UINT64 value = readback.Recording ? readback.Recording->load() : readback.Value;
				if (!value)
					return false; // its recording has not been executed
				if (readback.Fence->GetCompletedValue() < value)
				{
					if (!wait)
						return false;
					if (!readback.Recording && value > FenceValue)
					{
						// Still in the open scene.
						followScene();
						if (!canSplitScene())
							return false;
						flushCommandList(false);
					}
					const u64 start = profile::on() ? profile::nowNs() : 0;
					// A null event blocks in the call.
					if (FAILED(readback.Fence->SetEventOnCompletion(value, nullptr)))
						return false;
					if (start)
						profile::syncWait(EDSS_ASYNC_WAIT, profile::nowNs() - start);
				}
			}

			const D3D12_RANGE read = { 0, static_cast<SIZE_T>(readback.RowPitch) * layout.Rows * layout.Slices };
			void* mapped = nullptr;
			if (FAILED(readback.Buffer->Map(0, &read, &mapped)) || !mapped)
				return false;
			layout.copy(dst, layout.RowBytes, static_cast<size_t>(layout.RowBytes) * layout.Rows,
				mapped, readback.RowPitch, static_cast<size_t>(readback.RowPitch) * layout.Rows);
			const D3D12_RANGE noWrite = { 0, 0 };
			readback.Buffer->Unmap(0, &noWrite);
			return true;
		}

		void CD3D12Driver::clearZBuffer()
		{
			followScene();
			// Targets the DSV actually bound by the last setRenderTarget() (back buffer or
			// a render-target-texture's dedicated depth buffer), not always DSVHandle (back buffer).
			// Clears to 0.0f (not 1.0f): this fork uses an inverted depth convention
			// (CMatrix4::buildProjectionMatrixPerspectiveFovLH maps the near plane to ~1 and the far
			// plane to ~0, default SMaterial::ZBuffer=ECFN_GREATER) -- same value as
			// CD3D11Driver::clearZBuffer(), which already clears to 0.0f.
			if (CurrentDSVHandle.ptr == 0)
				return;
			if (SceneOpen)
				prepareOutputs();
			D3D12_CLEAR_FLAGS planes = {};
			if (!writesReadOnly(true, false))
				planes |= D3D12_CLEAR_FLAG_DEPTH;
			if (!writesReadOnly(false, true))
				planes |= D3D12_CLEAR_FLAG_STENCIL;
			if (!planes)
				return;
			StateRecorder recorder(this);
			if (ID3D12GraphicsCommandList* cmd = recorder.commandList())
				clearDepthPlanes(cmd, planes);
		}

		bool CD3D12Driver::attachPart(SD3D12Attachment& attachment, CD3D12Texture* texture, u32 mip, u32 firstSlice, u32 sliceCount,
			u32 readOnly, u32 viewMask)
		{
			attachment.Texture = texture;
			attachment.Range = texture->getTargetRange(mip, firstSlice, sliceCount);
			attachment.View = texture->getTargetView(mip, firstSlice, sliceCount, readOnly);
			attachment.Format = texture->getDxgiFormat();
			attachment.SamplePositions = &texture->getSamplePositions();
			bool complete = attachment.View.ptr != 0;
			const u32 views = getViewCount(viewMask);
			const bool leavesOut = views < sliceCount || (viewMask & (viewMask + 1)); // the bits are not 1 to the last slice
			for (u32 i = 0; leavesOut && i < views; ++i)
				if (viewMask & (1u << i))
				{
					attachment.ClearViews.push_back(texture->getTargetView(mip, firstSlice + i, 1, readOnly));
					complete = complete && attachment.ClearViews.back().ptr;
				}
			return complete;
		}

		// The depth buffer that comes with a target set without one of its own: the texture the caller
		// passed, or one of the pool, which has a single slice and so does not go with a layered target.
		// It takes as many slices as the target has.
		void CD3D12Driver::attachDepth(SD3D12Pass& pass, video::ITexture* depthStencil, u32 slices)
		{
			CD3D12Texture* const texture = static_cast<CD3D12Texture*>(depthStencil);
			if (texture && texture->hasDepthStencilView())
			{
				if (texture->getArraySliceCount() >= slices)
					attachPart(pass.Depth, texture, 0, 0, slices);
				return;
			}
			if (texture && !WarnedDepthStencilWithoutDSV)
			{
				os::Printer::log("CD3D12Driver::setRenderTarget: la texture depthStencil fournie"
					" n'a pas de DSV (creee avec un format non-profondeur ?), repli sur le depth"
					" buffer auto-gere", ELL_WARNING);
				WarnedDepthStencilWithoutDSV = true;
			}
			if (SD3D12RTTDepthBuffer* pooled = slices > 1 ? nullptr : checkRTTDepthBuffer(pass.Size, pass.SampleCount))
			{
				pass.Depth.View = pooled->DSVHandle;
				pass.Depth.Format = DepthStencilFormat; // the pool is always created in this format
				pass.Depth.SamplePositions = &pooled->SamplePositions;
			}
		}

		bool CD3D12Driver::bindPass(const SD3D12Pass& pass)
		{
			// Outside a scene only the clears and barriers record (pending list); beginScene() re-binds.
			StateRecorder recorder(this);
			ID3D12GraphicsCommandList* cmd = recorder.commandList();
			if (!cmd)
				return false;

			BackBufferBound = pass.BackBuffer;
			CurrentRenderTargetSize = pass.Size;
			CurrentRTVCount = pass.ColorCount;
			CurrentRTVSampleCount = pass.SampleCount;
			PassColorMask = pass.ColorMask;
			ViewMask = pass.ViewMask;
			MrtBlend.reset(); // per-target overrides belong to an IRenderTarget set only
			clearOutputs();
			for (u32 i = 0; i < pass.ColorCount; ++i)
			{
				CurrentRTVFormats[i] = pass.Color[i].Format;
				CurrentRTVHandles[i] = pass.Color[i].View; // to re-bind after a flushCommandList()
				addOutput(pass.Color[i].Texture, pass.Color[i].Range, D3D12_RESOURCE_STATE_RENDER_TARGET);
			}
			// The pipelines declare the format of the depth buffer that is bound, and none without one.
			CurrentSceneHasDepthStencil = pass.Depth.View.ptr != 0;
			ReadOnlyDepth = pass.ReadOnlyDepth;
			ReadOnlyStencil = pass.ReadOnlyStencil;
			if (!ReadOnlyDepth && !ReadOnlyStencil)
				addOutput(pass.Depth.Texture, pass.Depth.Range, D3D12_RESOURCE_STATE_DEPTH_WRITE);
			else
			{
				SSubresourceRange plane = pass.Depth.Range;
				plane.PlaneCount = 1;
				addOutput(pass.Depth.Texture, plane, ReadOnlyDepth ? pass.Depth.Texture->getSampledState() : D3D12_RESOURCE_STATE_DEPTH_WRITE);
				plane.FirstPlane = 1; // nothing when there is no stencil
				addOutput(pass.Depth.Texture, plane, ReadOnlyStencil ? D3D12_RESOURCE_STATE_DEPTH_READ : D3D12_RESOURCE_STATE_DEPTH_WRITE);
			}
			RateImage = pass.RateImage;
			if (RateImage)
				addOutput(RateImage, RateImage->getOwnerRange(), D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE);
			for (u32 i = 0; i < OutputCount; ++i)
			{
				if (ResourceOwner == this)
					checkTransientUse(Outputs[i].Texture->getTransientBlock(), Outputs[i].Texture->getOwner());
				Outputs[i].Texture->transitionTo(cmd, Outputs[i].State, Outputs[i].Range);
			}

			// The back buffer rests in PRESENT outside a scene, so only a texture target can be cleared there.
			for (u32 i = 0; i < pass.ColorCount; ++i)
				if (pass.Color[i].Clear && (!pass.BackBuffer || SceneOpen))
				{
					if (pass.Color[i].ClearViews.empty())
						cmd->ClearRenderTargetView(pass.Color[i].View, pass.Color[i].ClearColor, 0, nullptr);
					for (const D3D12_CPU_DESCRIPTOR_HANDLE& slice : pass.Color[i].ClearViews)
						cmd->ClearRenderTargetView(slice, pass.Color[i].ClearColor, 0, nullptr);
				}
			CurrentDepthClearViews = pass.Depth.ClearViews;
			// Behind the barriers, which want the positions the buffer has so far.
			bindDepth(cmd, pass.Depth.View, pass.Depth.Format, pass.Depth.SamplePositions, pass.ClearDepth);

			if (SceneOpen)
				cmd->OMSetRenderTargets(CurrentRTVCount, CurrentRTVHandles, FALSE,
					CurrentSceneHasDepthStencil ? &CurrentDSVHandle : nullptr);
			recordPassState();
			// Other targets reset the viewport to all of them, as getViewPort() says from here on.
			resetViewports(CurrentRenderTargetSize);
			if (SceneOpen)
				recordViewports();
			setScissorFromClip(nullptr);
			return true;
		}

		bool CD3D12Driver::setRenderTarget(video::ITexture* texture, bool clearBackBuffer,
			bool clearZBufferFlag, SColor color, video::ITexture* depthStencil)
		{
			SD3D12Pass pass;
			pass.ColorCount = 1;
			if (clearZBufferFlag)
				pass.ClearDepth = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;
			if (!texture)
			{
				// Always back to the back buffer, see BackBufferBound.
				pass.BackBuffer = true;
				pass.Size = WindowSize;
				pass.SampleCount = BackBufferSamples;
				pass.Color[0].View = getBackBufferRTV();
				pass.Color[0].Format = getSwapchainViewFormat(SwapchainColorSpace);
				if (HasDepthStencilBuffer)
				{
					pass.Depth.View = DSVHandle;
					pass.Depth.SamplePositions = &DepthSamplePositions;
				}
				pass.Depth.Format = DepthStencilFormat;
			}
			else
			{
				if (texture->getDriverType() != EDT_DIRECT3D12)
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: texture non D3D12", ELL_ERROR);
					return false;
				}
				CD3D12Texture* d3dTex = static_cast<CD3D12Texture*>(texture);
				if (!d3dTex->hasRenderTargetView())
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: texture sans RTV"
						" (pas creee via addRenderTargetTexture())", ELL_ERROR);
					return false;
				}
				pass.Size = texture->getSize();
				pass.SampleCount = d3dTex->getSampleCount();
				attachPart(pass.Color[0], d3dTex, 0, 0, d3dTex->getArraySliceCount());
				attachDepth(pass, depthStencil, d3dTex->getArraySliceCount());
			}
			if (clearBackBuffer)
				pass.Color[0].clear(getTargetClearColor(texture, color, false));
			return bindPass(pass);
		}

		bool CD3D12Driver::setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
			bool clearTarget, SColor color)
		{
			if (!texture || texture->getDriverType() != EDT_DIRECT3D12 || !texture->isRenderTarget())
			{
				os::Printer::log("CD3D12Driver::setRenderTargetSlice: not a D3D12 render target", ELL_ERROR);
				return false;
			}
			CD3D12Texture* d3dTex = static_cast<CD3D12Texture*>(texture);
			if (!d3dTex->hasRenderTargetView())
			{
				os::Printer::log("CD3D12Driver::setRenderTargetSlice: texture without RTV", ELL_ERROR);
				return false;
			}
			if (arraySlice >= d3dTex->getArraySliceCount())
			{
				os::Printer::log("CD3D12Driver::setRenderTargetSlice: slice out of range", ELL_ERROR);
				return false;
			}

			// No depth: a slice is written by a full-screen blit.
			SD3D12Pass pass;
			pass.ColorCount = 1;
			pass.Size = texture->getSize();
			pass.SampleCount = d3dTex->getSampleCount();
			attachPart(pass.Color[0], d3dTex, 0, arraySlice, 1);
			if (!pass.Color[0].View.ptr)
				return false; // already logged
			if (clearTarget)
				pass.Color[0].clear(getTargetClearColor(texture, color, false));
			return bindPass(pass);
		}

		CNullDriver::STextureInfo CD3D12Driver::getTextureInfo(const ITexture* texture) const
		{
			STextureInfo shape;
			const CD3D12Texture* const d3dTex = static_cast<const CD3D12Texture*>(texture);
			if (!d3dTex->hasDeviceResource())
				return shape;
			shape.IsTarget = d3dTex->hasRenderTargetView() || d3dTex->hasDepthStencilView();
			shape.MipLevels = d3dTex->getMipLevelCount();
			shape.Slices = d3dTex->getArraySliceCount();
			shape.Samples = d3dTex->getSampleCount();
			shape.IsTiled = d3dTex->getTiledRecord() != nullptr;
			shape.Owner = d3dTex->getOwner();
			shape.FirstMip = d3dTex->getOwnerRange().FirstMip;
			shape.FirstSlice = d3dTex->getOwnerRange().FirstSlice;
			return shape;
		}

		ITexture* CD3D12Driver::createTextureView(ITexture* texture, const STextureViewDesc& wanted)
		{
			STextureViewDesc desc = wanted;
			if (!checkTextureView(texture, desc))
				return nullptr;
			if (desc.Format != texture->getColorFormat() && !FeatureOptions3.CastingFullyTypedFormatSupported)
			{
				os::Printer::log("CD3D12Driver::createTextureView: the device reads a texture in its own format only", ELL_ERROR);
				return nullptr;
			}
			CD3D12Texture* const view = new CD3D12Texture(static_cast<CD3D12Texture*>(texture), desc);
			if (view->hasShaderResourceView())
				return view;
			view->drop();
			return nullptr;
		}

		bool CD3D12Driver::addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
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

			const std::shared_ptr<SD3D12TransientBlock> block = std::make_shared<SD3D12TransientBlock>();
			std::vector<CD3D12Texture*> textures;
			bool made = true;
			for (u32 i = 0; i < checked.size() && made; ++i)
			{
				STransientTarget& w = checked[i];
				made = w.SampleCount > 1 ? checkMultisampleTexture(w.Format, queryMultisampleLevels(w.Format, w.SampleCount), w.Name) :
					checkRenderTargetFormat(w.Format, w.SampleCount, w.MipLevels, w.Name);
				if (made)
					textures.push_back(new CD3D12Texture(ResourceOwner, w.Size, w.Name, w.Format, true, w.SampleCount, 0,
						w.ArraySlices, false, ETT_2D, w.MipLevels, w.SampleCount > 1, block));
			}
			if (made)
			{
				D3D12_HEAP_DESC heap = {};
				heap.SizeInBytes = block->Size.Bytes;
				heap.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
				heap.Alignment = block->Alignment;	// 4 MB with a multisampled target
				heap.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES;	// a tier 1 heap has these apart from other textures
				const HRESULT hr = Device->CreateHeap(&heap, IID_PPV_ARGS(&block->Heap));
				made = SUCCEEDED(hr);
				if (!made)
					logD3D12Failure("addTransientTargets", hr, Device.Get());
			}
			for (size_t i = 0; i < textures.size() && made; ++i)
				made = textures[i]->placeInBlock();
			for (CD3D12Texture* texture : textures)
			{
				if (made)
				{
					CNullDriver::addTexture(texture);
					targets.push_back(texture);
				}
				texture->drop();
			}
			if (made && memory)
				*memory = block->Size;
			return made;
		}

		bool CD3D12Driver::startTransientTarget(ITexture* target)
		{
			if (!CNullDriver::startTransientTarget(target))
				return false;
			CD3D12Texture* const texture = const_cast<CD3D12Texture*>(static_cast<CD3D12Texture*>(target)->getOwner());
			SD3D12TransientBlock* const block = texture->getTransientBlock();
			if (!block)
				return true;
			// A bound target that loses its memory: prepareOutputs() must not touch it any more.
			for (u32 i = OutputCount; i-- > 0;)
				if (Outputs[i].Texture->getOwner() != texture && Outputs[i].Texture->getTransientBlock() == block)
				{
					Outputs[i].Texture->drop();
					Outputs[i] = Outputs[--OutputCount];
				}
			StateRecorder recorder(this);
			ID3D12GraphicsCommandList* const cmd = recorder.commandList();
			if (!cmd)
				return false;
			texture->startTransient(cmd);
			block->start(texture, ResourceOwner != this);
			return true;
		}

		bool CD3D12Driver::setRenderPass(const SRenderPassDesc& wanted)
		{
			if (!SceneOpen)
			{
				os::Printer::log("CD3D12Driver::setRenderPass: only valid between beginScene() and endScene()", ELL_ERROR);
				return false;
			}
			SRenderPassDesc desc = wanted;
			SD3D12Pass pass;
			u32 slices;
			if (!checkRenderPass(desc, pass.Size, pass.SampleCount, slices))
				return false;

			pass.ColorCount = desc.Color.size();
			pass.ColorMask = packColorMasks(desc.Color);
			pass.ViewMask = desc.ViewMask;
			pass.RateImage = static_cast<CD3D12Texture*>(desc.ShadingRateImage);
			for (u32 i = 0; i < pass.ColorCount; ++i)
			{
				const SRenderPassTarget& target = desc.Color[i];
				if (!attachPart(pass.Color[i], static_cast<CD3D12Texture*>(target.Texture), target.MipLevel, target.FirstSlice, target.SliceCount,
					0, pass.ViewMask))
					return false; // already logged
				if (target.Clear)
					pass.Color[i].clear(target.ClearColor);
			}
			if (desc.DepthStencil.Texture)
			{
				CD3D12Texture* const depth = static_cast<CD3D12Texture*>(desc.DepthStencil.Texture);
				const bool hasStencil = depth->getOwner()->getStates().whole().PlaneCount > 1;
				pass.ReadOnlyDepth = desc.ReadOnlyDepth;
				pass.ReadOnlyStencil = desc.ReadOnlyStencil && hasStencil;
				if (!attachPart(pass.Depth, depth, desc.DepthStencil.MipLevel, desc.DepthStencil.FirstSlice, desc.DepthStencil.SliceCount,
					(pass.ReadOnlyDepth ? D3D12_DSV_FLAG_READ_ONLY_DEPTH : 0) | (pass.ReadOnlyStencil ? D3D12_DSV_FLAG_READ_ONLY_STENCIL : 0),
					pass.ViewMask))
					return false;
				if (desc.ClearDepth)
					pass.ClearDepth |= D3D12_CLEAR_FLAG_DEPTH;
				if (desc.ClearStencil && hasStencil)
					pass.ClearDepth |= D3D12_CLEAR_FLAG_STENCIL;
			}
			return bindPass(pass);
		}

		bool CD3D12Driver::setRenderTarget(const core::array<video::IRenderTarget>& targets,
			const core::array<bool>& clearBackBuffer, bool clearZBufferFlag, SColor color,
			video::ITexture* depthStencil)
		{
			// No target: restores the back buffer, same contract as the single-target overload
			// (see CD3D11Driver::setRenderTarget(array<IRenderTarget>&, ...), which delegates the same way).
			if (targets.empty())
				return setRenderTarget(static_cast<video::ITexture*>(nullptr), true, clearZBufferFlag, color, depthStencil);

			// Real MRT -- up to D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT (8) simultaneous
			// targets, same limit as D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT on the CD3D11Driver side.
			// Validation identical to CD3D11Driver::setRenderTarget() (type/driver/RTV/size against
			// the first entry), truncated at the first problem encountered rather than
			// rejecting everything -- an app that requests 4 targets but only has 3 valid ones still gets
			// MRT with 3 rather than a total failure.
			u32 count = core::min_((u32)D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT, targets.size());
			for (u32 i = 0; i < count; ++i)
			{
				if (targets[i].TargetType != ERT_RENDER_TEXTURE || !targets[i].RenderTexture)
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: texture manquante pour le MRT", ELL_WARNING);
					count = i;
					break;
				}
				if (targets[i].RenderTexture->getDriverType() != EDT_DIRECT3D12)
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: texture non D3D12 dans le MRT", ELL_WARNING);
					count = i;
					break;
				}
				CD3D12Texture* d3dTex = static_cast<CD3D12Texture*>(targets[i].RenderTexture);
				if (!d3dTex->hasRenderTargetView())
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: texture sans RTV dans le MRT"
						" (pas creee via addRenderTargetTexture())", ELL_WARNING);
					count = i;
					break;
				}
				if (targets[0].RenderTexture->getSize() != targets[i].RenderTexture->getSize())
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: taille incoherente dans le MRT", ELL_WARNING);
					count = i;
					break;
				}
				// All simultaneous targets must share the same SampleDesc.Count
				// (D3D12 requires this just as much as the size above, and the shared depth buffer
				// chosen further below via checkRTTDepthBuffer() can in any case only match
				// one).
				if (static_cast<CD3D12Texture*>(targets[0].RenderTexture)->getSampleCount() != d3dTex->getSampleCount())
				{
					os::Printer::log("CD3D12Driver::setRenderTarget: SampleCount incoherent dans le MRT", ELL_WARNING);
					count = i;
					break;
				}
			}
			if (count == 0)
			{
				os::Printer::log("CD3D12Driver::setRenderTarget: aucune cible MRT valide", ELL_ERROR);
				return false;
			}

			SD3D12Pass pass;
			pass.ColorCount = count;
			pass.Size = targets[0].RenderTexture->getSize();
			pass.SampleCount = static_cast<CD3D12Texture*>(targets[0].RenderTexture)->getSampleCount();
			if (clearZBufferFlag)
				pass.ClearDepth = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;
			u32 slices = 1;
			for (u32 i = 0; i < count; ++i)
			{
				CD3D12Texture* d3dTex = static_cast<CD3D12Texture*>(targets[i].RenderTexture);
				attachPart(pass.Color[i], d3dTex, 0, 0, d3dTex->getArraySliceCount());
				if (clearBackBuffer.empty() || clearBackBuffer[core::min_(i, clearBackBuffer.size() - 1)])
					pass.Color[i].clear(getTargetClearColor(d3dTex, color, false));
				slices = core::max_(slices, d3dTex->getArraySliceCount());
			}
			attachDepth(pass, depthStencil, slices);
			if (!bindPass(pass))
				return false;

			// The per-target blend and colour mask of the IRenderTarget entries, slots 1 and up,
			// baked into the PSOs drawn while this set is bound (see buildPSOKeyFromMaterial). Slot 0
			// follows the material, as CD3D11Driver::setBasicRenderStates() rewrites RenderTarget[0].
			// Opt-in (setPerTargetBlend()): by default every target follows the material, as on D3D11.
			for (UINT i = 1; PerTargetBlend && i < count && i < 8; ++i)
			{
				const video::IRenderTarget& target = targets[i];
				MrtBlend.Mask |= static_cast<UINT8>(1u << i);
				MrtBlend.Enable[i] = (target.BlendOp != EBO_NONE) ? TRUE : FALSE;
				// The dual-source factors exist on slot 0 only.
				auto slotFactor = [&](E_BLEND_FACTOR factor) -> E_BLEND_FACTOR
				{
					MrtBlend.Constant |= SMaterialBlend::isConstant(factor);
					if (!SMaterialBlend::isSecondSource(factor))
						return factor;
					warnSecondSource();
					return EBF_ONE;
				};
				const E_BLEND_FACTOR source = slotFactor(target.BlendFuncSrc), destination = slotFactor(target.BlendFuncDst);
				MrtBlend.Src[i] = getD3D12BlendFactor(source, false);
				MrtBlend.Dest[i] = getD3D12BlendFactor(destination, false);
				MrtBlend.SrcAlpha[i] = getD3D12BlendFactor(source, true);
				MrtBlend.DestAlpha[i] = getD3D12BlendFactor(destination, true);
				MrtBlend.Write[i] =
					((target.ColorMask & ECP_RED) ? D3D12_COLOR_WRITE_ENABLE_RED : 0) |
					((target.ColorMask & ECP_GREEN) ? D3D12_COLOR_WRITE_ENABLE_GREEN : 0) |
					((target.ColorMask & ECP_BLUE) ? D3D12_COLOR_WRITE_ENABLE_BLUE : 0) |
					((target.ColorMask & ECP_ALPHA) ? D3D12_COLOR_WRITE_ENABLE_ALPHA : 0);
			}

			return true;
		}

		bool CD3D12Driver::setRenderTarget(E_RENDER_TARGET target, bool clearTarget,
			bool clearZBufferFlag, SColor color)
		{
			if (target == ERT_FRAME_BUFFER)
				return setRenderTarget(static_cast<video::ITexture*>(nullptr), clearTarget, clearZBufferFlag, color);

			os::Printer::log("CD3D12Driver::setRenderTarget: seul ERT_FRAME_BUFFER est supporte"
				" dans cette passe (pas de stereo/aux buffers)", ELL_WARNING);
			return false;
		}

		// ================================ Phase 5: 2D drawing ================================

		//! Builds the 6 vertices (2 triangles) of a screen quad, corners colored/textured
		//! independently (order: top-left, top-right, bottom-left, bottom-right).
		static void buildQuadVertices(S3DVertex out[6], const core::rect<s32>& destRect,
			const core::rect<f32>& uvRect, SColor colorUL, SColor colorUR, SColor colorLL, SColor colorLR)
		{
			const f32 x0 = f32(destRect.UpperLeftCorner.X), y0 = f32(destRect.UpperLeftCorner.Y);
			const f32 x1 = f32(destRect.LowerRightCorner.X), y1 = f32(destRect.LowerRightCorner.Y);
			out[0] = S3DVertex(x0, y0, 0, 0, 0, 0, colorUL, uvRect.UpperLeftCorner.X, uvRect.UpperLeftCorner.Y);
			out[1] = S3DVertex(x1, y0, 0, 0, 0, 0, colorUR, uvRect.LowerRightCorner.X, uvRect.UpperLeftCorner.Y);
			out[2] = S3DVertex(x0, y1, 0, 0, 0, 0, colorLL, uvRect.UpperLeftCorner.X, uvRect.LowerRightCorner.Y);
			out[3] = out[1];
			out[4] = S3DVertex(x1, y1, 0, 0, 0, 0, colorLR, uvRect.LowerRightCorner.X, uvRect.LowerRightCorner.Y);
			out[5] = out[2];
		}

		//! Converts a rectangle in texture pixels (sourceRect) into normalized UV coordinates.
		static core::rect<f32> toUVRect(const core::rect<s32>& sourceRect, const core::dimension2d<u32>& texSize)
		{
			if (texSize.Width == 0 || texSize.Height == 0)
				return core::rect<f32>(0, 0, 1, 1);
			return core::rect<f32>(
				f32(sourceRect.UpperLeftCorner.X) / texSize.Width,
				f32(sourceRect.UpperLeftCorner.Y) / texSize.Height,
				f32(sourceRect.LowerRightCorner.X) / texSize.Width,
				f32(sourceRect.LowerRightCorner.Y) / texSize.Height);
		}

		void CD3D12Driver::draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos)
		{
			if (!texture)
				return;
			core::dimension2d<u32> size = texture->getSize();
			core::rect<s32> destRect(destPos.X, destPos.Y,
				destPos.X + static_cast<s32>(size.Width), destPos.Y + static_cast<s32>(size.Height));
			S3DVertex verts[6];
			buildQuadVertices(verts, destRect, core::rect<f32>(0, 0, 1, 1),
				SColor(255, 255, 255, 255), SColor(255, 255, 255, 255),
				SColor(255, 255, 255, 255), SColor(255, 255, 255, 255));
			SMaterial m = build2DMaterial(false, const_cast<video::ITexture*>(texture));
			setScissorFromClip(nullptr);
			drawImmediate(verts, 6, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
		}

		void CD3D12Driver::draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
			const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect,
			SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;
			core::rect<s32> destRect(destPos.X, destPos.Y,
				destPos.X + sourceRect.getWidth(), destPos.Y + sourceRect.getHeight());
			core::rect<f32> uv = toUVRect(sourceRect, texture->getSize());
			S3DVertex verts[6];
			buildQuadVertices(verts, destRect, uv, color, color, color, color);
			bool alphaBlend = useAlphaChannelOfTexture || color.getAlpha() < 255;
			SMaterial m = build2DMaterial(alphaBlend, const_cast<video::ITexture*>(texture));
			setScissorFromClip(clipRect);
			drawImmediate(verts, 6, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
			if (clipRect)
				setScissorFromClip(nullptr);
		}

		void CD3D12Driver::draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
			const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect,
			const video::SColor* const colors, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;
			core::rect<f32> uv = toUVRect(sourceRect, texture->getSize());
			SColor cUL = colors ? colors[0] : SColor(255, 255, 255, 255);
			SColor cUR = colors ? colors[1] : SColor(255, 255, 255, 255);
			SColor cLL = colors ? colors[2] : SColor(255, 255, 255, 255);
			SColor cLR = colors ? colors[3] : SColor(255, 255, 255, 255);
			S3DVertex verts[6];
			buildQuadVertices(verts, destRect, uv, cUL, cUR, cLL, cLR);
			bool alphaBlend = useAlphaChannelOfTexture ||
				cUL.getAlpha() < 255 || cUR.getAlpha() < 255 || cLL.getAlpha() < 255 || cLR.getAlpha() < 255;
			SMaterial m = build2DMaterial(alphaBlend, const_cast<video::ITexture*>(texture));
			setScissorFromClip(clipRect);
			drawImmediate(verts, 6, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
			if (clipRect)
				setScissorFromClip(nullptr);
		}

		void CD3D12Driver::draw2DImageBatch(const video::ITexture* texture,
			const core::position2d<s32>& pos, const core::array<core::rect<s32> >& sourceRects,
			const core::array<s32>& indices, s32 kerningWidth, const core::rect<s32>* clipRect,
			SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;
			core::array<core::position2d<s32> > positions;
			core::array<core::rect<s32> > rects;
			core::position2d<s32> targetPos = pos;
			for (u32 i = 0; i < indices.size(); ++i)
			{
				s32 idx = indices[i];
				if (idx < 0 || static_cast<u32>(idx) >= sourceRects.size())
					continue;
				const core::rect<s32>& src = sourceRects[idx];
				positions.push_back(targetPos);
				rects.push_back(src);
				targetPos.X += src.getWidth() + kerningWidth;
			}
			draw2DImageBatch(texture, positions, rects, clipRect, color, useAlphaChannelOfTexture);
		}

		void CD3D12Driver::draw2DImageBatch(const video::ITexture* texture,
			const core::array<core::position2d<s32> >& positions, const core::array<core::rect<s32> >& sourceRects,
			const core::rect<s32>* clipRect, SColor color, bool useAlphaChannelOfTexture)
		{
			if (!texture)
				return;
			// One vertex upload and one draw for the whole batch, as D3D11; the scissor does the clipping.
			const u32 count = positions.size() < sourceRects.size() ? positions.size() : sourceRects.size();
			std::vector<S3DVertex> verts;
			verts.reserve(static_cast<size_t>(count) * 6);
			for (u32 i = 0; i < count; ++i)
			{
				const core::rect<s32>& src = sourceRects[i];
				if (!src.isValid())
					continue;
				const core::rect<s32> destRect(positions[i].X, positions[i].Y,
					positions[i].X + src.getWidth(), positions[i].Y + src.getHeight());
				S3DVertex quad[6];
				buildQuadVertices(quad, destRect, toUVRect(src, texture->getSize()), color, color, color, color);
				verts.insert(verts.end(), quad, quad + 6);
			}
			if (verts.empty())
				return;

			SMaterial m = build2DMaterial(useAlphaChannelOfTexture || color.getAlpha() < 255,
				const_cast<video::ITexture*>(texture));
			setScissorFromClip(clipRect);
			drawImmediate(verts.data(), static_cast<u32>(verts.size()), D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
			if (clipRect)
				setScissorFromClip(nullptr);
		}

		void CD3D12Driver::draw2DRectangle(SColor color, const core::rect<s32>& pos, const core::rect<s32>* clip)
		{
			S3DVertex verts[6];
			buildQuadVertices(verts, pos, core::rect<f32>(0, 0, 1, 1), color, color, color, color);
			SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			setScissorFromClip(clip);
			drawImmediate(verts, 6, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
			if (clip)
				setScissorFromClip(nullptr);
		}

		void CD3D12Driver::draw2DRectangle(const core::rect<s32>& pos, SColor colorLeftUp, SColor colorRightUp,
			SColor colorLeftDown, SColor colorRightDown, const core::rect<s32>* clip)
		{
			S3DVertex verts[6];
			buildQuadVertices(verts, pos, core::rect<f32>(0, 0, 1, 1), colorLeftUp, colorRightUp, colorLeftDown, colorRightDown);
			bool alphaBlend = colorLeftUp.getAlpha() < 255 || colorRightUp.getAlpha() < 255 ||
				colorLeftDown.getAlpha() < 255 || colorRightDown.getAlpha() < 255;
			SMaterial m = build2DMaterial(alphaBlend, nullptr);
			setScissorFromClip(clip);
			drawImmediate(verts, 6, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
			if (clip)
				setScissorFromClip(nullptr);
		}

		void CD3D12Driver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			const irr::core::array<SColor>& color, const irr::core::array<core::rect<s32>>* clip)
		{
			const u32 count = pos.size();
			for (u32 i = 0; i < count; ++i)
			{
				SColor c = i < color.size() ? color[i] : SColor(255, 255, 255, 255);
				const core::rect<s32>* c2 = (clip && i < clip->size()) ? &(*clip)[i] : nullptr;
				draw2DRectangle(c, pos[i], c2);
			}
		}

		void CD3D12Driver::batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
			irr::core::array<SColor>& colorLeftUp, irr::core::array<SColor>& colorRightUp,
			irr::core::array<SColor>& colorLeftDown, irr::core::array<SColor>& colorRightDown,
			const irr::core::array<core::rect<s32>>* clip)
		{
			const u32 count = pos.size();
			for (u32 i = 0; i < count; ++i)
			{
				SColor cul = i < colorLeftUp.size() ? colorLeftUp[i] : SColor(255, 255, 255, 255);
				SColor cru = i < colorRightUp.size() ? colorRightUp[i] : SColor(255, 255, 255, 255);
				SColor cld = i < colorLeftDown.size() ? colorLeftDown[i] : SColor(255, 255, 255, 255);
				SColor crd = i < colorRightDown.size() ? colorRightDown[i] : SColor(255, 255, 255, 255);
				const core::rect<s32>* c2 = (clip && i < clip->size()) ? &(*clip)[i] : nullptr;
				draw2DRectangle(pos[i], cul, cru, cld, crd, c2);
			}
		}

		void CD3D12Driver::draw2DRectangleOutline(const core::recti& pos, SColor color)
		{
			const f32 x0 = f32(pos.UpperLeftCorner.X), y0 = f32(pos.UpperLeftCorner.Y);
			const f32 x1 = f32(pos.LowerRightCorner.X), y1 = f32(pos.LowerRightCorner.Y);
			S3DVertex verts[8] = {
				S3DVertex(x0, y0, 0, 0, 0, 0, color, 0, 0), S3DVertex(x1, y0, 0, 0, 0, 0, color, 0, 0),
				S3DVertex(x1, y0, 0, 0, 0, 0, color, 0, 0), S3DVertex(x1, y1, 0, 0, 0, 0, color, 0, 0),
				S3DVertex(x1, y1, 0, 0, 0, 0, color, 0, 0), S3DVertex(x0, y1, 0, 0, 0, 0, color, 0, 0),
				S3DVertex(x0, y1, 0, 0, 0, 0, color, 0, 0), S3DVertex(x0, y0, 0, 0, 0, 0, color, 0, 0)
			};
			SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			setScissorFromClip(nullptr);
			drawImmediate(verts, 8, D3D_PRIMITIVE_TOPOLOGY_LINELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
		}

		void CD3D12Driver::draw2DLine(const core::position2d<s32>& start, const core::position2d<s32>& end, SColor color)
		{
			S3DVertex verts[2] = {
				S3DVertex(f32(start.X), f32(start.Y), 0, 0, 0, 0, color, 0, 0),
				S3DVertex(f32(end.X), f32(end.Y), 0, 0, 0, 0, color, 0, 0)
			};
			SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			setScissorFromClip(nullptr);
			drawImmediate(verts, 2, D3D_PRIMITIVE_TOPOLOGY_LINELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
		}

		void CD3D12Driver::drawPixel(u32 x, u32 y, const SColor& color)
		{
			core::rect<s32> r(static_cast<s32>(x), static_cast<s32>(y), static_cast<s32>(x) + 1, static_cast<s32>(y) + 1);
			S3DVertex verts[6];
			buildQuadVertices(verts, r, core::rect<f32>(0, 0, 1, 1), color, color, color, color);
			SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			setScissorFromClip(nullptr);
			drawImmediate(verts, 6, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
		}

		void CD3D12Driver::draw2DPolygon(core::position2d<s32> center, f32 radius, video::SColor color, s32 vertexCount)
		{
			if (vertexCount < 2)
				return;
			std::vector<S3DVertex> verts;
			verts.reserve(static_cast<size_t>(vertexCount) * 2);
			for (s32 i = 0; i < vertexCount; ++i)
			{
				f32 a0 = (2.0f * core::PI * i) / vertexCount;
				f32 a1 = (2.0f * core::PI * ((i + 1) % vertexCount)) / vertexCount;
				verts.push_back(S3DVertex(center.X + radius * cosf(a0), center.Y + radius * sinf(a0), 0, 0, 0, 0, color, 0, 0));
				verts.push_back(S3DVertex(center.X + radius * cosf(a1), center.Y + radius * sinf(a1), 0, 0, 0, 0, color, 0, 0));
			}
			SMaterial m = build2DMaterial(color.getAlpha() < 255, nullptr);
			setScissorFromClip(nullptr);
			drawImmediate(verts.data(), static_cast<u32>(verts.size()), D3D_PRIMITIVE_TOPOLOGY_LINELIST, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
		}

		void CD3D12Driver::draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
			const void* indexList, u32 primCount, E_VERTEX_TYPE vType, scene::E_PRIMITIVE_TYPE pType, E_INDEX_TYPE iType)
		{
			CNullDriver::draw2DVertexPrimitiveList(vertices, vertexCount, indexList, primCount, vType, pType, iType);

			core::array<S3DVertex> stream;
			scene::E_PRIMITIVE_TYPE type = pType;
			if (!build2DPrimitiveList(stream, type, vertices, vertexCount, indexList, primCount, vType, pType, iType, false))
				return;

			D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
			switch (type)
			{
			case scene::EPT_POINTS:         topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST; break;
			case scene::EPT_LINE_STRIP:     topology = D3D_PRIMITIVE_TOPOLOGY_LINESTRIP; break;
			case scene::EPT_LINES:          topology = D3D_PRIMITIVE_TOPOLOGY_LINELIST; break;
			case scene::EPT_TRIANGLE_STRIP: topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP; break;
			default: break;
			}

			const SMaterial m = build2DMaterial(is2DBlendMaterial(Material.MaterialType), Material.getTexture(0));
			setScissorFromClip(nullptr);
			drawImmediate(stream.const_pointer(), stream.size(), topology, m,
				core::IdentityMatrix, core::IdentityMatrix, build2DProjection());
		}

		// ========================== Phase 5: stencil shadow volumes ==========================
		// Two passes draw the shadow volume into the stencil without writing color or depth
		// (RenderTargetWriteMask=0, DepthWriteEnable=false); the area where stencil != 0 is in
		// shadow (see drawStencilShadow()). zpass (see buildShadowVolumeStencilKey()) increments
		// on the standard depth test passing: front faces (cull back) increment, back faces
		// (cull front) decrement. zpass under/over-marks the stencil when the volume isn't fully
		// capped or the camera/near-clip-plane intersects it. zfail avoids that by incrementing
		// on depth-test FAILURE instead, with cull modes swapped relative to zpass (matching
		// CD3D11Driver::drawStencilShadowVolume()): cull front increments, cull back decrements.

		void CD3D12Driver::drawStencilShadowVolume(const core::array<core::vector3df>& triangles, bool zfail, u32 debugDataVisible)
		{
			followScene();
			const u32 count = triangles.size();
			if (!count || !SceneOpen)
				return; // records straight onto CommandList, closed outside a scene
			prepareOutputs();

			std::vector<S3DVertex> verts(count);
			for (u32 i = 0; i < count; ++i)
				verts[i] = S3DVertex(triangles[i].X, triangles[i].Y, triangles[i].Z,
					0, 0, 0, SColor(255, 255, 255, 255), 0, 0);

			D3D12_VERTEX_BUFFER_VIEW vbView = allocateVertices(verts.data(), count, sizeof(S3DVertex));
			if (vbView.SizeInBytes == 0)
				return;

			SPSOKey keyIncr = zfail
				? buildShadowVolumeStencilKey(D3D12_CULL_MODE_FRONT, D3D12_STENCIL_OP_INCR, true)
				: buildShadowVolumeStencilKey(D3D12_CULL_MODE_BACK, D3D12_STENCIL_OP_INCR, false);
			ID3D12PipelineState* psoIncr = getOrCreateAuxPSO(keyIncr);
			if (psoIncr)
			{
				CommandList->SetGraphicsRootSignature(RootSignature.Get());
				CommandList->SetPipelineState(psoIncr);
				CommandList->OMSetStencilRef(0);
				setShadingRate(ESR_1X1);
				bindTransformsAndTexture(Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION], nullptr);
				CommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
				CommandList->IASetVertexBuffers(0, 1, &vbView);
				const SPredicatedDraw predicated(*this);
				CommandList->DrawInstanced(count, 1, 0, 0);
			}

			SPSOKey keyDecr = zfail
				? buildShadowVolumeStencilKey(D3D12_CULL_MODE_BACK, D3D12_STENCIL_OP_DECR, true)
				: buildShadowVolumeStencilKey(D3D12_CULL_MODE_FRONT, D3D12_STENCIL_OP_DECR, false);
			ID3D12PipelineState* psoDecr = getOrCreateAuxPSO(keyDecr);
			if (psoDecr)
			{
				CommandList->SetGraphicsRootSignature(RootSignature.Get());
				CommandList->SetPipelineState(psoDecr);
				CommandList->OMSetStencilRef(0);
				setShadingRate(ESR_1X1);
				bindTransformsAndTexture(Matrices[ETS_WORLD], Matrices[ETS_VIEW], Matrices[ETS_PROJECTION], nullptr);
				CommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
				CommandList->IASetVertexBuffers(0, 1, &vbView);
				const SPredicatedDraw predicated(*this);
				CommandList->DrawInstanced(count, 1, 0, 0);
			}
		}

		void CD3D12Driver::drawStencilShadow(bool clearStencilBuffer, video::SColor leftUpEdge,
			video::SColor rightUpEdge, video::SColor leftDownEdge, video::SColor rightDownEdge)
		{
			followScene();
			if (!SceneOpen)
				return; // records straight onto CommandList, closed outside a scene
			prepareOutputs();
			core::rect<s32> full(0, 0, static_cast<s32>(CurrentRenderTargetSize.Width), static_cast<s32>(CurrentRenderTargetSize.Height));
			S3DVertex verts[6];
			buildQuadVertices(verts, full, core::rect<f32>(0, 0, 1, 1), leftUpEdge, rightUpEdge, leftDownEdge, rightDownEdge);

			D3D12_VERTEX_BUFFER_VIEW vbView = allocateVertices(verts, 6, sizeof(S3DVertex));
			if (vbView.SizeInBytes != 0)
			{
				SPSOKey key;
				key.VSHash = std::hash<void*>()(getSolidVertexShader());
				key.PSHash = std::hash<void*>()(getSolidPixelShader());
				key.InputLayoutHash = hashInputLayout(kS3DVertexInputLayout, _countof(kS3DVertexInputLayout));
				key.BlendMode = SPSOKey::EBlendMode::AlphaBlend; // alpha of the 4 corners = shadow transparency (see IVideoDriver.h docs)
				key.CustomSrcBlendAlpha = D3D12_BLEND_ONE; // as the other drivers
				key.CustomDestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
				key.DepthTestEnable = false;
				key.DepthWriteEnable = false;
				key.CullMode = D3D12_CULL_MODE_NONE;
				key.FillMode = D3D12_FILL_MODE_SOLID;
				key.TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
				setTargetFormats(key);
				key.DSVFormat = CurrentDSVFormat; // same reason as buildPSOKeyFromMaterial(), see CurrentDSVFormat
				key.StencilEnable = true;
				// Only where the volume has marked the stencil (!= 0), which this pass leaves as it is.
				key.StencilFront.StencilFunc = key.StencilBack.StencilFunc = D3D12_COMPARISON_FUNC_NOT_EQUAL;
				key.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

				ID3D12PipelineState* pso = getOrCreateAuxPSO(key);
				if (pso)
				{
					CommandList->SetGraphicsRootSignature(RootSignature.Get());
					CommandList->SetPipelineState(pso);
					CommandList->OMSetStencilRef(0);
					setShadingRate(ESR_1X1);
					bindTransformsAndTexture(core::IdentityMatrix, core::IdentityMatrix, build2DProjection(), NullTexture);
					// Or the lights and the fog of the last draw color the shadow.
					SMaterial plain;
					plain.Lighting = false;
					bindLighting(plain);
					bindFog(plain);
					setScissorFromClip(nullptr);
					CommandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
					CommandList->IASetVertexBuffers(0, 1, &vbView);
					const SPredicatedDraw predicated(*this);
					CommandList->DrawInstanced(6, 1, 0, 0);
				}
			}

			if (clearStencilBuffer && CurrentSceneHasDepthStencil && !writesReadOnly(false, true))
				clearDepthPlanes(CommandList.Get(), D3D12_CLEAR_FLAG_STENCIL);
		}

		// ============================ Phase 5: occlusion queries ============================

		void CD3D12Driver::addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, const scene::IMesh* mesh)
		{
			if (!node)
				return;
			// The base resolves a null mesh from the node, holds the mesh and flags the node EAC_OCC_QUERY, as D3D11 does.
			CNullDriver::addOcclusionQuery(node, mesh);
			if (CNullDriver::OcclusionQueries.linear_search(SOccQuery(node)) == -1)
				return;
			if (OcclusionQueries.find(node) != OcclusionQueries.end())
				return; // already registered

			if (FreeOcclusionSlots.empty() && !addOcclusionQueryBlock())
			{
				CNullDriver::removeOcclusionQuery(node);
				return;
			}

			SD3D12OcclusionQuery query;
			query.Slot = FreeOcclusionSlots.back();
			FreeOcclusionSlots.pop_back();
			OcclusionQueries[node] = std::move(query);
		}

		void CD3D12Driver::removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node)
		{
			auto it = OcclusionQueries.find(node);
			if (it != OcclusionQueries.end())
			{
				FreeOcclusionSlots.push_back(it->second.Slot);
				OcclusionQueries.erase(it);
			}
			CNullDriver::removeOcclusionQuery(node);
		}

		void CD3D12Driver::removeAllOcclusionQueries()
		{
			CNullDriver::removeAllOcclusionQueries(); // calls removeOcclusionQuery() per node
			for (auto& kv : OcclusionQueries)
				FreeOcclusionSlots.push_back(kv.second.Slot);
			OcclusionQueries.clear();
		}

		void CD3D12Driver::runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible)
		{
			followScene();
			if (!node || !SceneOpen)
				return;
			if (ViewMask)
			{
				refuse("runOcclusionQuery", "not in a pass with a ViewMask");
				return;
			}
			auto it = OcclusionQueries.find(node);
			if (it == OcclusionQueries.end())
				return;
			SD3D12OcclusionQuery& q = it->second;
			const s32 baseIndex = CNullDriver::OcclusionQueries.linear_search(SOccQuery(node));
			if (baseIndex == -1)
				return;
			const scene::IMesh* mesh = CNullDriver::OcclusionQueries[baseIndex].Mesh;
			if (!mesh || mesh->getMeshBufferCount() == 0)
				return;

			// A fresh material, never the driver's current one: a lens-flare node's ECFN_ALWAYS would let every pixel pass.
			// ECFN_GREATEREQUAL, not the strict default: the node has usually drawn its own depth already, as in CNullDriver.
			SMaterial occlusionMaterial;
			occlusionMaterial.Lighting = false;
			occlusionMaterial.AntiAliasing = 0;
			occlusionMaterial.ColorMask = ECP_NONE;
			occlusionMaterial.GouraudShading = false;
			occlusionMaterial.ZWriteEnable = false;
			occlusionMaterial.ZBuffer = ECFN_GREATEREQUAL;

			// Same sequence as CNullDriver::runOcclusionQuery() through the ordinary draw path: each buffer draws
			// with its own material when visible, and the driver state it touches is restored afterwards.
			const SMaterial savedMaterial = Material;
			const core::matrix4 savedWorld = Matrices[ETS_WORLD];
			Matrices[ETS_WORLD] = node->getAbsoluteTransformation();

			// OCCLUSION, not BINARY_OCCLUSION: callers scale an intensity by the visible pixel count.
			const SD3D12OcclusionBlock& block = OcclusionBlocks[q.Slot / OcclusionBlockSize];
			const UINT query = q.Slot % OcclusionBlockSize;
			++SceneSplitLocks; // begin and end have to be on one list
			CommandList->BeginQuery(block.Heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, query);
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
			CommandList->EndQuery(block.Heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, query);
			--SceneSplitLocks;
			Material = savedMaterial;
			Matrices[ETS_WORLD] = savedWorld;
			CommandList->ResolveQueryData(block.Heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, query, 1,
				block.Readback.Get(), static_cast<UINT64>(query) * sizeof(UINT64));

			// Only valid once THIS frame (the one containing this ResolveQueryData) has been
			// executed by the GPU -- the current frame's endScene() will signal Fence with this
			// value (FenceValue+1, same calculation as frame.FenceValue = signalFence() in
			// endScene()). No mid-frame flush/wait here, see updateOcclusionQuery().
			q.PendingFenceValue = FenceValue + 1;
			q.HasRun = true;
		}

		void CD3D12Driver::runAllOcclusionQueries(bool visible)
		{
			for (auto& kv : OcclusionQueries)
				runOcclusionQuery(kv.first, visible);
		}

		void CD3D12Driver::updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block)
		{
			if (!node)
				return;
			auto it = OcclusionQueries.find(node);
			if (it == OcclusionQueries.end())
				return;
			SD3D12OcclusionQuery& q = it->second;
			if (q.PendingFenceValue == 0)
				return; // never launched (runOcclusionQuery() not called yet)

			if (Fence->GetCompletedValue() < q.PendingFenceValue)
			{
				if (!block)
					return; // "Update might not occur in this case" -- documented in IVideoDriver.h
				if (q.PendingFenceValue > FenceValue)
				{
					// Run in the scene still being recorded: submit it first, as GetData() does on D3D11.
					// A deferred context cannot, its recording belongs to execute().
					followScene();
					if (!canSplitScene())
						return;
					flushCommandList(false);
				}
				Fence->SetEventOnCompletion(q.PendingFenceValue, FenceEvent);
				::WaitForSingleObject(FenceEvent, INFINITE);
			}

			q.LastResult = static_cast<u32>(OcclusionBlocks[q.Slot / OcclusionBlockSize].Results[q.Slot % OcclusionBlockSize]);
			q.PendingFenceValue = 0;
		}

		void CD3D12Driver::updateAllOcclusionQueries(bool block)
		{
			for (auto& kv : OcclusionQueries)
				updateOcclusionQuery(kv.first, block);
		}

		u32 CD3D12Driver::getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const
		{
			auto it = OcclusionQueries.find(node);
			if (it == OcclusionQueries.end())
				return ~0u; // "no query for this node", NOT "zero pixels visible" -- see CD3D9Driver
			return it->second.LastResult;
		}

		//! Create a named GPU timer.
		void CD3D12Driver::addGpuTimer(const core::stringc& name)
		{
			if (!queryFeature(EVDF_GPU_TIMER) || FreeGpuTimerSlots.empty())
				return;

			CNullDriver::addGpuTimer(name);
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if ((index == -1) || GpuTimers[index].PID)
				return;
			SD3D12GpuTimer* data = new SD3D12GpuTimer();
			data->Slot = FreeGpuTimerSlots.back();
			FreeGpuTimerSlots.pop_back();
			GpuTimers[index].PID = data;
		}

		//! Remove a GPU timer.
		void CD3D12Driver::removeGpuTimer(const core::stringc& name)
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SD3D12GpuTimer* data = reinterpret_cast<SD3D12GpuTimer*>(GpuTimers[index].PID);
			if (data)
			{
				FreeGpuTimerSlots.push_back(data->Slot);
				delete data;
			}
			CNullDriver::removeGpuTimer(name);
		}

		//! Remove all GPU timers.
		void CD3D12Driver::removeAllGpuTimers()
		{
			for (s32 i = GpuTimers.size() - 1; i >= 0; --i)
				removeGpuTimer(GpuTimers[i].Name);
		}

		//! Issue a timer's begin timestamp. Caller checks the scene is open; see the header.
		void CD3D12Driver::stampGpuTimerBegin(const core::stringc& name)
		{
			if (!GpuTimerQueryHeap)
				return;
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SD3D12GpuTimer* data = reinterpret_cast<SD3D12GpuTimer*>(GpuTimers[index].PID);
			if (data)
				stampGpuTimerBegin(*data);
		}

		void CD3D12Driver::stampGpuTimerBegin(SD3D12GpuTimer& timer)
		{
			CommandList->EndQuery(GpuTimerQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
				gpuTimerQueryIndex(GpuTimerWriteSlot, timer.Slot));
			TimerSegment = SceneSegment;
			timer.BeginIssued[GpuTimerWriteSlot] = true;
			timer.EndIssued[GpuTimerWriteSlot] = false;
		}

		void CD3D12Driver::stampGpuTimerEnd(SD3D12GpuTimer& timer)
		{
			const UINT base = gpuTimerQueryIndex(GpuTimerWriteSlot, timer.Slot);
			CommandList->EndQuery(GpuTimerQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base + 1);
			CommandList->ResolveQueryData(GpuTimerQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, base, 2,
				GpuTimerReadback.Get(), static_cast<UINT64>(base) * sizeof(UINT64));
			TimerSegment = SceneSegment;
			timer.EndIssued[GpuTimerWriteSlot] = true;
		}

		bool CD3D12Driver::takeGpuTimerPair(SD3D12GpuTimer& timer, UINT ring, UINT64& start, UINT64& end)
		{
			const bool paired = timer.BeginIssued[ring] && timer.EndIssued[ring];
			timer.BeginIssued[ring] = timer.EndIssued[ring] = false;
			if (!paired)
				return false;
			const UINT64* const pair = static_cast<const UINT64*>(GpuTimerReadbackMapped) + gpuTimerQueryIndex(ring, timer.Slot);
			start = pair[0];
			end = pair[1];
			return end >= start && GpuTimerFrequency;
		}

		//! Start timing name. D3D12_QUERY_TYPE_TIMESTAMP is an EndQuery-only query type.
		void CD3D12Driver::beginGpuTimer(const core::stringc& name)
		{
			followScene();
			if (!SceneOpen || !queryFeature(EVDF_GPU_TIMER))
				return;
			stampGpuTimerBegin(name);
		}

		//! Stop timing name, and resolve this frame's pair into the readback ring.
		void CD3D12Driver::endGpuTimer(const core::stringc& name)
		{
			followScene();
			if (!SceneOpen || !GpuTimerQueryHeap)
				return;
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SD3D12GpuTimer* data = reinterpret_cast<SD3D12GpuTimer*>(GpuTimers[index].PID);
			if (!data || !data->BeginIssued[GpuTimerWriteSlot])
				return;
			stampGpuTimerEnd(*data);
		}

		//! Read back every timer's pair and the statistics of one ring, dropping a begin that was never ended.
		void CD3D12Driver::drainGpuTimerSlot(UINT ring, bool block)
		{
			if (!GpuTimerReadbackMapped || GpuTimerSlotFence[ring] == 0)
				return;

			if (Fence->GetCompletedValue() < GpuTimerSlotFence[ring])
			{
				if (!block)
					return; // "Update might not occur in this case" -- documented in IVideoDriver.h
				Fence->SetEventOnCompletion(GpuTimerSlotFence[ring], FenceEvent);
				::WaitForSingleObject(FenceEvent, INFINITE);
			}

			UINT64 start = 0, end = 0;
			for (u32 i = 0; i < GpuTimers.size(); ++i)
			{
				SD3D12GpuTimer* data = reinterpret_cast<SD3D12GpuTimer*>(GpuTimers[i].PID);
				if (data && takeGpuTimerPair(*data, ring, start, end))
				{
					GpuTimers[i].Result = static_cast<f32>((end - start) * 1000.0 / static_cast<double>(GpuTimerFrequency));
					// Every ring counts here; Result alone keeps only the last ring drained.
					if (profile::on() && GpuTimers[i].Name == GPU_TIMER_WHOLE_FRAME)
					{
						const u64 ns = static_cast<u64>(static_cast<double>(end - start) * 1e9 / static_cast<double>(GpuTimerFrequency));
						profile::add(profile::Counters.FrameGpuTimed, 1);
						profile::add(profile::Counters.FrameGpuNs, ns);
						profile::raiseMax(profile::Counters.FrameGpuMaxNs, ns);
					}
				}
			}
			for (u32 id = 0; id < EMCS_MAX_TIMER_QUERIES; ++id)
			{
				if (!takeGpuTimerPair(IdTimers[id], ring, start, end))
					continue;
				IdTimerResults[id] = static_cast<u64>(static_cast<double>(end - start) * 1e9 / static_cast<double>(GpuTimerFrequency));
				IdTimerValid[id] = true;
			}

			if (StatsPieces[ring])
			{
				SPipelineStatistics sum;
				for (UINT piece = 0; piece < StatsPieces[ring]; ++piece)
				{
					const D3D12_QUERY_DATA_PIPELINE_STATISTICS& stats = StatsResults[statisticsIndex(ring, piece)];
					sum.VerticesIn += stats.IAVertices;
					sum.PrimitivesIn += stats.IAPrimitives;
					sum.VertexShaderInvocations += stats.VSInvocations;
					sum.GeometryShaderInvocations += stats.GSInvocations;
					sum.GeometryShaderPrimitives += stats.GSPrimitives;
					sum.RasterizedPrimitives += stats.CPrimitives;
					sum.PixelShaderInvocations += stats.PSInvocations;
				}
				// Dispatches run on the pending lists, along with driver work that is no part of the frame.
				for (UINT piece = 0; piece < StatsComputePieces[ring]; ++piece)
					sum.ComputeShaderInvocations += StatsResults[statisticsIndex(ring, StatisticsPieces + piece)].CSInvocations;
				LastStats = sum;
				StatsValid = true;
				StatsPieces[ring] = StatsComputePieces[ring] = 0;
			}
			GpuTimerSlotFence[ring] = 0;
		}

		//! Update timer. Retrieves its result from the GPU.
		void CD3D12Driver::updateGpuTimer(const core::stringc& name, bool block)
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			if (index == -1)
				return;
			SD3D12GpuTimer* data = reinterpret_cast<SD3D12GpuTimer*>(GpuTimers[index].PID);
			if (!data)
				return;
			// Oldest ring first, so Result ends on the newest frame read.
			for (UINT n = 1; n <= GpuTimerRingSize; ++n)
			{
				const UINT ring = (GpuTimerWriteSlot + n) % GpuTimerRingSize;
				if (data->BeginIssued[ring] && data->EndIssued[ring])
					drainGpuTimerSlot(ring, block);
			}
		}

		//! Update all GPU timers, retrieving results from GPU.
		void CD3D12Driver::updateAllGpuTimers(bool block)
		{
			for (UINT n = 1; n <= GpuTimerRingSize; ++n)
				drainGpuTimerSlot((GpuTimerWriteSlot + n) % GpuTimerRingSize, block);
		}

		//! Return timer result, in milliseconds of GPU time.
		f32 CD3D12Driver::getGpuTimerResult(const core::stringc& name) const
		{
			const s32 index = GpuTimers.linear_search(SGpuTimer(name));
			return index != -1 ? GpuTimers[index].Result : 0.f;
		}

		// ================== Timers by id, pipeline statistics, predication ==================

		void CD3D12Driver::beginTimer(u32 id)
		{
			followScene();
			if (!SceneOpen || id >= EMCS_MAX_TIMER_QUERIES || !queryFeature(EVDF_TIMER_QUERY))
				return;
			if (IdTimers[id].BeginIssued[GpuTimerWriteSlot])
			{
				if (!WarnedTimerReuse)
					os::Printer::log("CD3D12Driver::beginTimer: a timer id was begun twice in one frame, "
						"the second pair is ignored", ELL_WARNING);
				WarnedTimerReuse = true;
				return;
			}
			stampGpuTimerBegin(IdTimers[id]);
		}

		void CD3D12Driver::endTimer(u32 id)
		{
			followScene();
			if (SceneOpen && id < EMCS_MAX_TIMER_QUERIES && IdTimers[id].BeginIssued[GpuTimerWriteSlot] &&
				!IdTimers[id].EndIssued[GpuTimerWriteSlot])
				stampGpuTimerEnd(IdTimers[id]);
		}

		bool CD3D12Driver::getTimerResult(u32 id, u64& nanoseconds) const
		{
			if (id >= EMCS_MAX_TIMER_QUERIES || !IdTimerValid[id])
				return false;
			nanoseconds = IdTimerResults[id];
			return true;
		}

		bool CD3D12Driver::getPipelineStatistics(SPipelineStatistics& out) const
		{
			StatsArmed = true; // from the next beginScene() on
			if (!StatsValid)
				return false;
			out = LastStats;
			return true;
		}

		bool CD3D12Driver::createStatisticsResources()
		{
			if (StatsQueryHeap || StatsFailed)
				return !StatsFailed;
			StatsFailed = true;

			D3D12_QUERY_HEAP_DESC heapDesc = {};
			heapDesc.Type = D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS;
			heapDesc.Count = GpuTimerRingSize * 2 * StatisticsPieces;
			ComPtr<ID3D12QueryHeap> heap;
			HRESULT hr = Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&heap));
			void* mapped = nullptr;
			if (SUCCEEDED(hr))
				hr = createBuffer(Device.Get(), D3D12_HEAP_TYPE_READBACK,
					static_cast<UINT64>(heapDesc.Count) * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS),
					D3D12_RESOURCE_STATE_COPY_DEST, StatsReadback);
			if (SUCCEEDED(hr))
				hr = StatsReadback->Map(0, nullptr, &mapped);
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12Driver: pipeline statistics queries", hr, Device.Get());
				return false;
			}
			StatsResults = static_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(mapped);
			StatsQueryHeap = heap;
			StatsFailed = false;
			return true;
		}

		bool CD3D12Driver::createStreamCountResources()
		{
			if (StreamCountHeap || StreamCountsFailed)
				return !StreamCountsFailed;
			StreamCountsFailed = true;

			D3D12_QUERY_HEAP_DESC heapDesc = {};
			heapDesc.Type = D3D12_QUERY_HEAP_TYPE_SO_STATISTICS;
			heapDesc.Count = MaxStreamPieces * D3D12_SO_STREAM_COUNT;
			ComPtr<ID3D12QueryHeap> heap;
			void* mapped = nullptr;
			HRESULT hr = Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&heap));
			if (SUCCEEDED(hr))
				hr = createBuffer(Device.Get(), D3D12_HEAP_TYPE_READBACK, heapDesc.Count * sizeof(D3D12_QUERY_DATA_SO_STATISTICS),
					D3D12_RESOURCE_STATE_COPY_DEST, StreamCountReadback);
			if (SUCCEEDED(hr))
				hr = StreamCountReadback->Map(0, nullptr, &mapped);
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12Driver: stream output statistics", hr, Device.Get());
				return false;
			}
			StreamCountResults = static_cast<const D3D12_QUERY_DATA_SO_STATISTICS*>(mapped);
			StreamCountHeap = heap;
			for (UINT i = 0; i < MaxStreamPieces; ++i)
				FreeStreamPieces.push_back(i);
			StreamCountsFailed = false;
			return true;
		}

		void CD3D12Driver::beginStatistics()
		{
			// Only in a scene that opened with them: its first part would be missing otherwise.
			if (StatsComputeRing == StatisticsNone || StatsOpen || StatsPieces[GpuTimerWriteSlot] >= StatisticsPieces)
				return;
			CommandList->BeginQuery(StatsQueryHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS,
				statisticsIndex(GpuTimerWriteSlot, StatsPieces[GpuTimerWriteSlot]++));
			StatsOpen = true;
		}

		void CD3D12Driver::endStatistics()
		{
			if (!StatsOpen)
				return;
			const UINT index = statisticsIndex(GpuTimerWriteSlot, StatsPieces[GpuTimerWriteSlot] - 1);
			CommandList->EndQuery(StatsQueryHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, index);
			CommandList->ResolveQueryData(StatsQueryHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, index, 1,
				StatsReadback.Get(), static_cast<UINT64>(index) * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
			StatsOpen = false;
		}

		void CD3D12Driver::setComputeStatisticsRing(UINT ring)
		{
			std::unique_lock<std::mutex> lock(UploadMutex, std::defer_lock);
			profile::lockTimed(lock);
			flushPendingComputeLocked();
			// A list opened from here on is submitted by signalFence() at the latest, so the ring's fence
			// covers every list that counts in it.
			StatsComputeRing = ring;
		}

		void CD3D12Driver::beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node)
		{
			followScene();
			if (PredicationActive || !SceneOpen || !node || !queryFeature(EVDF_PREDICATION))
				return;
			// A node whose query never ran draws normally: there is no result to decide on.
			const auto it = OcclusionQueries.find(node);
			if (it == OcclusionQueries.end() || !it->second.HasRun)
				return;

			if (!PredicationBuffer)
			{
				const HRESULT hr = createBuffer(Device.Get(), D3D12_HEAP_TYPE_DEFAULT, OcclusionBlockSize * sizeof(UINT64),
					D3D12_RESOURCE_STATE_COMMON, PredicationBuffer);
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12Driver: predication buffer", hr, Device.Get());
					return;
				}
			}

			// Slots of different blocks share a value: the barriers keep their uses in order. Between two
			// predicated passes the buffer is in COPY_DEST, or in COMMON on a new list, which promotes.
			const UINT query = it->second.Slot % OcclusionBlockSize;
			PredicationOffset = static_cast<UINT64>(query) * sizeof(UINT64);
			CommandList->ResolveQueryData(OcclusionBlocks[it->second.Slot / OcclusionBlockSize].Heap.Get(),
				D3D12_QUERY_TYPE_OCCLUSION, query, 1, PredicationBuffer.Get(), PredicationOffset);
			const CD3DX12_RESOURCE_BARRIER toPredication = CD3DX12_RESOURCE_BARRIER::Transition(PredicationBuffer.Get(),
				D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PREDICATION);
			CommandList->ResourceBarrier(1, &toPredication);
			PredicationActive = true;
		}

		void CD3D12Driver::endPredicatedDraws()
		{
			followScene();
			if (!PredicationActive || !SceneOpen)
				return;
			const CD3DX12_RESOURCE_BARRIER toCopy = CD3DX12_RESOURCE_BARRIER::Transition(PredicationBuffer.Get(),
				D3D12_RESOURCE_STATE_PREDICATION, D3D12_RESOURCE_STATE_COPY_DEST);
			CommandList->ResourceBarrier(1, &toCopy);
			PredicationActive = false;
		}

		// ================================ Pixel-stage UAVs ================================

		bool CD3D12Driver::setPixelUAV(u32 slot, scene::IComputeBuffer* buffer, ITexture* texture, const c8* caller)
		{
			if (slot >= MaxPixelUAVSlots)
			{
				os::Printer::log(caller, "slot out of range", ELL_ERROR);
				return false;
			}
			// D3D11 shares one slot space between render targets and pixel-stage UAVs.
			if ((buffer || texture) && slot < CurrentRTVCount)
			{
				os::Printer::log(caller, "the slot must be at or above the number of bound render targets", ELL_ERROR);
				return false;
			}

			finishPixelUAVs();
			PixelUAV[slot].set(buffer, texture);
			return true;
		}

		bool CD3D12Driver::bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer)
		{
			const c8* const caller = "CD3D12Driver::bindPixelShaderBuffer";
			if (buffer)
			{
				CD3D12HardwareBuffer* hardware = prepareComputeBuffer(buffer);
				if (!hardware || !hardware->hasUnorderedAccessView())
				{
					os::Printer::log(caller, "the buffer has no unordered access view", ELL_ERROR);
					return false;
				}
			}
			return setPixelUAV(slot, buffer, nullptr, caller);
		}

		bool CD3D12Driver::bindPixelShaderTexture(u32 slot, ITexture* texture)
		{
			const c8* const caller = "CD3D12Driver::bindPixelShaderTexture";
			if (texture && (texture->getDriverType() != EDT_DIRECT3D12 || !static_cast<CD3D12Texture*>(texture)->hasUnorderedAccessView()))
			{
				os::Printer::log(caller, "not an addUAVTexture() texture", ELL_ERROR);
				return false;
			}
			return setPixelUAV(slot, nullptr, texture, caller);
		}

		// The states follow by themselves: whatever uses these resources next asks for its own.
		void CD3D12Driver::unbindPixelShaderResources()
		{
			for (u32 i = 0; i < MaxPixelUAVSlots; ++i)
				setPixelUAV(i, nullptr, nullptr, "");
		}

		void CD3D12Driver::finishPixelUAVs()
		{
			if (PixelUAVWritten && SceneOpen)
			{
				const CD3DX12_RESOURCE_BARRIER everyUAV = CD3DX12_RESOURCE_BARRIER::UAV(nullptr);
				CommandList->ResourceBarrier(1, &everyUAV);
			}
			PixelUAVWritten = false;
		}

		D3D12_GPU_DESCRIPTOR_HANDLE CD3D12Driver::allocatePixelUAVTable(const CD3D12MaterialRenderer& renderer)
		{
			finishPixelUAVs(); // D3D11 orders the UAV accesses of one draw before those of the next

			// bindDrawState() reserved the room.
			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			D3D12_CPU_DESCRIPTOR_HANDLE cpu = frame.ShaderVisibleSRVHeapStartCPU;
			cpu.ptr += static_cast<SIZE_T>(frame.ShaderVisibleSRVNext) * CBVSRVUAVDescriptorSize;
			D3D12_GPU_DESCRIPTOR_HANDLE gpu = frame.ShaderVisibleSRVHeapStartGPU;
			gpu.ptr += static_cast<UINT64>(frame.ShaderVisibleSRVNext) * CBVSRVUAVDescriptorSize;
			frame.ShaderVisibleSRVNext += MaxPixelUAVSlots;

			for (u32 i = 0; i < MaxPixelUAVSlots; ++i, cpu.ptr += CBVSRVUAVDescriptorSize)
			{
				const SD3D12ComputeSlot& uav = PixelUAV[i];
				D3D12_CPU_DESCRIPTOR_HANDLE view = {};
				if ((uav.Buffer || uav.Texture) && i < CurrentRTVCount)
				{
					// The target count grew past this slot since it was bound.
					if (!WarnedPixelUAVSlot)
						os::Printer::log("CD3D12Driver: a pixel-stage UAV slot overlaps the bound render "
							"targets and is left unbound", ELL_WARNING);
					WarnedPixelUAVSlot = true;
				}
				else if (uav.Texture && uav.Texture->getDriverType() == EDT_DIRECT3D12)
				{
					CD3D12Texture* const texture = static_cast<CD3D12Texture*>(uav.Texture);
					texture->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
					view = texture->getUnorderedAccessView();
				}
				else if (uav.Buffer && uav.Buffer->getHardwareBuffer() &&
					uav.Buffer->getHardwareBuffer()->getDriverType() == EDT_DIRECT3D12)
				{
					// Asked for again each time: an update of the buffer may have replaced its view.
					CD3D12HardwareBuffer* const buffer = static_cast<CD3D12HardwareBuffer*>(uav.Buffer->getHardwareBuffer().get());
					if (buffer->hasUnorderedAccessView())
					{
						buffer->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
						buffer->transitionCounterTo(CommandList.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
						view = buffer->getUnorderedAccessView();
					}
				}

				if (view.ptr)
				{
					Device->CopyDescriptorsSimple(1, cpu, view, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					PixelUAVWritten = true;
				}
				else
				{
					const D3D12_UNORDERED_ACCESS_VIEW_DESC nullDesc = makeNullUAVDesc(renderer.UAVTextureDimensions[i]);
					Device->CreateUnorderedAccessView(nullptr, nullptr, &nullDesc, cpu);
				}
			}
			return gpu;
		}

		// ================================ Tiled resources ================================

		//! A tile pool as chunks of ID3D12Heap: a heap cannot grow, so resize() appends one, and
		//! releases the last ones once they are past the new size. The application may keep the pool
		//! past the end of its driver, hence the device object.
		class CD3D12TilePool : public CTilePoolBase, public IDeviceObject
		{
		public:
			CD3D12TilePool(CD3D12Driver* driver, D3D12_HEAP_FLAGS flags) : Driver(driver), Flags(flags) {}

			virtual ~CD3D12TilePool()
			{
				if (Link.leave())
					CD3D12TilePool::releaseDeviceObjects();
			}

			virtual void releaseDeviceObjects() _IRR_OVERRIDE_
			{
				for (SChunk& chunk : Chunks)
					Driver->retireResource(std::move(chunk.Heap));
				Chunks.clear();
				Driver = nullptr;
			}

			virtual bool resize(u32 tileCount) _IRR_OVERRIDE_
			{
				if (tileCount == 0 || !Driver)
					return false;
				if (tileCount < TileCount && !canShrinkTo(tileCount))
				{
					os::Printer::log("ITilePool::resize: a tile past the new size is still mapped", ELL_ERROR);
					return false;
				}
				const u32 capacity = Chunks.empty() ? 0 : Chunks.back().FirstTile + Chunks.back().TileCount;
				if (tileCount > capacity)
				{
					D3D12_HEAP_DESC desc = {};
					desc.SizeInBytes = static_cast<UINT64>(tileCount - capacity) * TILED_RESOURCE_TILE_BYTES;
					desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
					desc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
					desc.Flags = Flags;
					SChunk chunk;
					chunk.FirstTile = capacity;
					chunk.TileCount = tileCount - capacity;
					const HRESULT hr = Driver->getDevice()->CreateHeap(&desc, IID_PPV_ARGS(&chunk.Heap));
					if (FAILED(hr))
					{
						logD3D12Failure("CD3D12Driver: tile pool heap", hr, Driver->getDevice());
						return false;
					}
					Chunks.push_back(chunk);
				}
				while (Chunks.back().FirstTile >= tileCount)
				{
					Driver->retireResource(std::move(Chunks.back().Heap));
					Chunks.pop_back();
				}
				TileCount = tileCount;
				MappedCount.resize(tileCount, 0);
				return true;
			}

			//! The heap holding pool tile `tile` (below getTileCount()), its offset in that heap, and
			//! how many tiles from it on stay in the same heap.
			ID3D12Heap* locate(u32 tile, u32& offsetInHeap, u32& runInHeap) const
			{
				size_t i = 0;
				while (tile >= Chunks[i].FirstTile + Chunks[i].TileCount)
					++i;
				offsetInHeap = tile - Chunks[i].FirstTile;
				runInHeap = Chunks[i].TileCount - offsetInHeap;
				return Chunks[i].Heap.Get();
			}

		private:
			struct SChunk
			{
				ComPtr<ID3D12Heap> Heap;
				u32 FirstTile = 0;
				u32 TileCount = 0;
			};
			std::vector<SChunk> Chunks;
			CD3D12Driver* Driver;
			const D3D12_HEAP_FLAGS Flags;
			CLiveDeviceObjects::CLink Link{ getLiveObjects(Driver), *this };
		};

		ITilePool* CD3D12Driver::createTilePool(u32 tileCount)
		{
			if (!queryFeature(EVDF_TILED_RESOURCES) || tileCount == 0)
			{
				os::Printer::log("CD3D12Driver::createTilePool: tiled resources unavailable or empty pool", ELL_ERROR);
				return nullptr;
			}
			// Heap tier 1 keeps render targets apart from other textures: the pool then backs the latter only.
			const D3D12_HEAP_FLAGS flags = FeatureOptions.ResourceHeapTier >= D3D12_RESOURCE_HEAP_TIER_2 ?
				D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES : D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
			CD3D12TilePool* pool = new CD3D12TilePool(ResourceOwner, flags);
			if (!pool->resize(tileCount))
			{
				pool->drop();
				return nullptr;
			}
			return pool;
		}

		bool CD3D12Driver::queryTileShape(CD3D12Texture* texture) const
		{
			UINT tileCount = 0;
			D3D12_PACKED_MIP_INFO packed = {};
			D3D12_TILE_SHAPE shape = {};
			UINT subresourceCount = 0; // the layout of each one is not needed
			Device->GetResourceTiling(texture->getResource(), &tileCount, &packed, &shape, &subresourceCount, 0, nullptr);
			if (tileCount == 0)
			{
				os::Printer::log("CD3D12Driver::addTiledTexture: GetResourceTiling reported no tiles", ELL_ERROR);
				return false;
			}
			STiledTextureRecord& out = *texture->getTiledRecord();
			out.Size = texture->getSize();
			out.MipLevels = texture->getMipLevelCount();
			out.ArraySlices = texture->getArraySliceCount();
			out.Shape.TexelsWide = shape.WidthInTexels;
			out.Shape.TexelsHigh = shape.HeightInTexels;
			out.Shape.TexelsDeep = shape.DepthInTexels;
			out.Shape.TilesWide = out.tilesWide(0);
			out.Shape.TilesHigh = out.tilesHigh(0);
			out.Shape.TilesDeep = 1;
			out.Shape.MipTailStart = packed.NumStandardMips;
			out.Shape.MipTailTiles = packed.NumTilesForPackedMips;
			out.Shape.TotalTiles = tileCount;
			return true;
		}

		ITexture* CD3D12Driver::addTiledTexture(const core::dimension2d<u32>& size, const io::path& name,
			ECOLOR_FORMAT format, u32 mipLevels, u32 arraySlices, bool isRenderTarget)
		{
			if (!queryFeature(EVDF_TILED_RESOURCES) || IImage::isDepthFormat(format))
			{
				os::Printer::log("CD3D12Driver::addTiledTexture: no tiled resources, or a depth format", name, ELL_ERROR);
				return nullptr;
			}
			if (isRenderTarget && FeatureOptions.ResourceHeapTier < D3D12_RESOURCE_HEAP_TIER_2)
			{
				os::Printer::log("CD3D12Driver::addTiledTexture: this device cannot back a render target with a tile pool", name, ELL_ERROR);
				return nullptr;
			}
			CD3D12Texture* texture = new CD3D12Texture(ResourceOwner, size, name, format, mipLevels, arraySlices,
				isRenderTarget, STiledTextureTag());
			if (!texture->hasDeviceResource() || !texture->hasShaderResourceView() || !queryTileShape(texture))
			{
				texture->drop();
				return nullptr;
			}
			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		STiledTextureRecord* CD3D12Driver::getTiledRecord(const ITexture* texture, const c8* caller) const
		{
			STiledTextureRecord* const record = texture && texture->getDriverType() == EDT_DIRECT3D12 ?
				static_cast<const CD3D12Texture*>(texture)->getTiledRecord() : nullptr;
			if (!record)
				os::Printer::log(caller, "not a tiled texture of this driver", ELL_ERROR);
			return record;
		}

		bool CD3D12Driver::getTileShape(const ITexture* texture, STileShape& out) const
		{
			const STiledTextureRecord* const record = getTiledRecord(texture, "CD3D12Driver::getTileShape");
			if (record)
				out = record->Shape;
			return record != nullptr;
		}

		bool CD3D12Driver::updateTileMappings(ITexture* texture, const STileRegion* regions, u32 regionCount,
			ITilePool* pool, const u32* poolTileIndices)
		{
			followScene();
			const c8* const caller = "CD3D12Driver::updateTileMappings";
			STiledTextureRecord* const record = getTiledRecord(texture, caller);
			CD3D12TilePool* const d3dPool = static_cast<CD3D12TilePool*>(pool);
			if (!record || !record->validate(regions, regionCount, d3dPool, poolTileIndices, caller))
				return false;

			// The queue applies a mapping between the lists around it.
			if (canSplitScene())
				flushCommandList(false);
			else
				flushPendingCompute();
			wantAllAsync();
			waitForAsync();

			ID3D12Resource* const resource = static_cast<CD3D12Texture*>(texture)->getResource();
			std::vector<D3D12_TILED_RESOURCE_COORDINATE> tiles;
			for (u32 i = 0; i < regionCount; ++i)
			{
				// Tile by tile, so that a run of pool tiles can be cut where it changes heap.
				const STileRegion& region = regions[i];
				D3D12_TILED_RESOURCE_COORDINATE tile = {};
				tile.Subresource = region.MipLevel + region.ArraySlice * record->MipLevels;
				tiles.clear();
				for (tile.Z = region.Z; tile.Z < region.Z + region.Depth; ++tile.Z)
					for (tile.Y = region.Y; tile.Y < region.Y + region.Height; ++tile.Y)
						for (tile.X = region.X; tile.X < region.X + region.Width; ++tile.X)
							tiles.push_back(tile);

				u32 run = 0;
				for (u32 n = 0; n < tiles.size(); n += run)
				{
					u32 offset = 0;
					run = static_cast<u32>(tiles.size()) - n;
					u32 runInHeap = run;
					ID3D12Heap* const heap = pool ? d3dPool->locate(poolTileIndices[i] + n, offset, runInHeap) : nullptr;
					run = core::min_(run, runInHeap);
					const D3D12_TILE_RANGE_FLAGS flags = pool ? D3D12_TILE_RANGE_FLAG_NONE : D3D12_TILE_RANGE_FLAG_NULL;
					// Without region sizes, every coordinate is one tile.
					DirectQueue->UpdateTileMappings(resource, run, &tiles[n], nullptr, heap, 1, &flags,
						pool ? &offset : nullptr, &run, D3D12_TILE_MAPPING_FLAG_NONE);
				}
				for (u32 n = 0; n < tiles.size(); ++n)
					record->account(STiledTextureRecord::tileKey(tiles[n].Subresource, tiles[n].X, tiles[n].Y, tiles[n].Z),
						d3dPool, pool ? poolTileIndices[i] + n : 0);
			}

			if (pool)
			{
				// The pool tiles may have been written through another texture.
				PendingComputeScope pending(this);
				const CD3DX12_RESOURCE_BARRIER aliasing = CD3DX12_RESOURCE_BARRIER::Aliasing(nullptr, nullptr);
				if (pending.commandList())
					pending.commandList()->ResourceBarrier(1, &aliasing);
			}
			return true;
		}

		bool CD3D12Driver::updateTiles(ITexture* texture, const STileRegion& region, const void* data)
		{
			const c8* const caller = "CD3D12Driver::updateTiles";
			const STiledTextureRecord* const record = getTiledRecord(texture, caller);
			if (!record || !data || !record->validate(&region, 1, nullptr, nullptr, caller))
				return false;
			if (record->isMipTail(region.MipLevel))
			{
				os::Printer::log(caller, "packed mips have no per-tile layout; write them through lock()", ELL_ERROR);
				return false;
			}

			const UINT64 bytes = static_cast<UINT64>(region.getTileCount()) * TILED_RESOURCE_TILE_BYTES;
			ComPtr<ID3D12Resource> upload;
			HRESULT hr = createBuffer(Device.Get(), D3D12_HEAP_TYPE_UPLOAD, bytes, D3D12_RESOURCE_STATE_GENERIC_READ, upload);
			void* mapped = nullptr;
			const D3D12_RANGE noRead = { 0, 0 };
			if (SUCCEEDED(hr))
				hr = upload->Map(0, &noRead, &mapped);
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12Driver::updateTiles: upload buffer", hr, Device.Get());
				return false;
			}
			memcpy(mapped, data, static_cast<size_t>(bytes));
			upload->Unmap(0, nullptr);

			CD3D12Texture* const d3dTexture = static_cast<CD3D12Texture*>(texture);
			d3dTexture->orderAfterScene(D3D12_RESOURCE_STATE_COPY_DEST);
			PendingComputeScope pending(this);
			ID3D12GraphicsCommandList* const cmdList = pending.commandList();
			if (!cmdList)
				return false;
			const SSubresourceRange level(region.MipLevel, 1, region.ArraySlice, 1);
			const D3D12_RESOURCE_STATES before = d3dTexture->getCurrentState(level);
			d3dTexture->transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_DEST, level);

			D3D12_TILED_RESOURCE_COORDINATE coordinate = {};
			coordinate.X = region.X;
			coordinate.Y = region.Y;
			coordinate.Z = region.Z;
			coordinate.Subresource = region.MipLevel + region.ArraySlice * record->MipLevels;
			D3D12_TILE_REGION_SIZE size = {};
			size.NumTiles = region.getTileCount();
			size.UseBox = TRUE;
			size.Width = region.Width;
			size.Height = static_cast<UINT16>(region.Height);
			size.Depth = static_cast<UINT16>(region.Depth);
			cmdList->CopyTiles(d3dTexture->getResource(), &coordinate, &size, upload.Get(), 0,
				D3D12_TILE_COPY_FLAG_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
			d3dTexture->transitionTo(cmdList, before, level);
			pending.keep(std::move(upload));
			return true;
		}

		void CD3D12Driver::beginDebugEvent(const core::stringc& name)
		{
			// Recording into a closed list removes the device, same rule as every draw.
			if (!SceneOpen || !CommandList)
				return;
			// Metadata 0 = a plain UTF-16 string, the form PIX and RenderDoc both decode.
			const core::stringw wide(name.c_str());
			CommandList->BeginEvent(0, wide.c_str(), (UINT)((wide.size() + 1) * sizeof(wchar_t)));
		}

		void CD3D12Driver::endDebugEvent()
		{
			if (!SceneOpen || !CommandList)
				return;
			CommandList->EndEvent();
		}

		bool CD3D12Driver::areDebugEventsActive() const
		{
			return DebugEventsActive;
		}

		// Point de branchement unique des textures sur CNullDriver (voir CD3D12Driver.h) : la
		// base a deja lu le fichier / prepare l'IImage et gere le cache refcounte autour de cet
		// appel -- il ne reste qu'a fabriquer la ressource GPU. Retourne nullptr (plutot qu'une
		// CD3D12Texture a moitie construite) si D3D12 n'a pas pu creer la ressource : la base
		// propage alors l'echec a l'appelant au lieu de le mettre en cache.
		ITexture* CD3D12Driver::createDeviceDependentTexture(IImage* surface, const io::path& name, void* mipmapData)
		{
			if (!surface)
				return nullptr;

			CD3D12Texture* texture = new CD3D12Texture(surface, ResourceOwner, TextureCreationFlags, name);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CD3D12Driver::createDeviceDependentTexture: creation de la ressource D3D12 impossible", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			return texture;
		}

		ITexture* CD3D12Driver::createDeviceDependentTexture(const core::array<ITexture*>& surfaces,
			const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData)
		{
			const u32 nslices = surfaces.size();

			// CD3D12Texture(const array<ITexture*>&, ...) trusts the caller on the
			// face count -- validate here, the only place both paths go through
			// (the base's getTexture(files[], Type) and a direct call).
			if (Type == ETT_CUBE && nslices != 6)
			{
				os::Printer::log("CD3D12Driver::createDeviceDependentTexture: ETT_CUBE necessite exactement 6 faces", ELL_ERROR);
				return nullptr;
			}
			if (Type == ETT_CUBE_ARRAY && (nslices == 0 || (nslices % 6) != 0))
			{
				os::Printer::log("CD3D12Driver::createDeviceDependentTexture: ETT_CUBE_ARRAY necessite un multiple de 6 faces", ELL_ERROR);
				return nullptr;
			}
			for (u32 i = 0; i < nslices; ++i)
			{
				if (!surfaces[i])
				{
					os::Printer::log("CD3D12Driver::createDeviceDependentTexture: slice nulle dans le tableau", ELL_ERROR);
					return nullptr;
				}
			}

			CD3D12Texture* texture = new CD3D12Texture(surfaces, ResourceOwner, Type, name);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CD3D12Driver::createDeviceDependentTexture: creation de la ressource D3D12 tableau impossible", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			return texture;
		}

		// ================== Destruction differee des ressources GPU ==================
		// Voir le long commentaire sur retireResource() dans CD3D12Driver.h pour le POURQUOI.

		void CD3D12Driver::retireResource(ComPtr<ID3D12Resource>&& resource)
		{
			if (!resource)
				return;

			// Toujours sur le proprietaire : c'est sa DirectQueue/Fence qui ordonne le travail GPU,
			// y compris celui enregistre par ses contextes differes (meme queue => execution dans
			// l'ordre de soumission, donc un Signal ulterieur sur cette fence couvre bien tout ce
			// qui a ete soumis avant).
			if (ResourceOwner != this)
			{
				ResourceOwner->retireResource(std::move(resource));
				return;
			}

			std::lock_guard<std::mutex> lock(OwnedRetireMutex);
			SRetiredResource retired;
			// FenceValue + 1 = la PROCHAINE valeur que signalFence() emettra. La ressource peut
			// encore etre referencee par la command list en cours d'enregistrement (pas encore
			// soumise, donc pas couverte par la valeur courante) : attendre la prochaine borne
			// couvre a la fois le deja-soumis et l'en-cours.
			retired.FenceValue = FenceValue + 1;
			retired.AsyncValue = AsyncRecorded;
			retired.Resource = std::move(resource);
			OwnedRetiredResources.push_back(std::move(retired));
		}

		void CD3D12Driver::retireResource(ComPtr<ID3D12DescriptorHeap>&& heap)
		{
			if (!heap)
				return;

			if (ResourceOwner != this)
			{
				ResourceOwner->retireResource(std::move(heap));
				return;
			}

			std::lock_guard<std::mutex> lock(OwnedRetireMutex);
			SRetiredResource retired;
			retired.FenceValue = FenceValue + 1;
			retired.AsyncValue = AsyncRecorded;
			retired.DescriptorHeapResource = std::move(heap);
			OwnedRetiredResources.push_back(std::move(retired));
		}

		void CD3D12Driver::retireResource(ComPtr<ID3D12Heap>&& heap)
		{
			if (!heap)
				return;
			if (ResourceOwner != this)
			{
				ResourceOwner->retireResource(std::move(heap));
				return;
			}

			std::lock_guard<std::mutex> lock(OwnedRetireMutex);
			SRetiredResource retired;
			retired.FenceValue = FenceValue + 1;
			retired.AsyncValue = AsyncRecorded;
			retired.TileHeap = std::move(heap);
			OwnedRetiredResources.push_back(std::move(retired));
		}

		void CD3D12Driver::retireDescriptor(CD3D12DescriptorHeapAllocator& heap, UINT index)
		{
			if (ResourceOwner != this)
			{
				ResourceOwner->retireDescriptor(heap, index);
				return;
			}

			std::lock_guard<std::mutex> lock(OwnedRetireMutex);
			SRetiredResource retired;
			retired.FenceValue = FenceValue + 1;
			retired.AsyncValue = AsyncRecorded;
			retired.Heap = &heap;
			retired.DescriptorIndex = index;
			OwnedRetiredResources.push_back(std::move(retired));
		}

		void CD3D12Driver::drainRetiredResources(bool force)
		{
			if (ResourceOwner != this)
				return; // le proprietaire draine pour tout le monde

			const UINT64 completed = (Fence && !force) ? Fence->GetCompletedValue() : 0;
			const UINT64 asyncCompleted = (ComputeFence && !force) ? ComputeFence->GetCompletedValue() : 0;

			std::lock_guard<std::mutex> lock(OwnedRetireMutex);
			for (size_t i = 0; i < OwnedRetiredResources.size(); )
			{
				SRetiredResource& retired = OwnedRetiredResources[i];
				if (!force && (retired.FenceValue > completed || retired.AsyncValue > asyncCompleted))
				{
					++i;
					continue;
				}

				// Le GPU a depasse cette borne : plus aucune command list en vol ne peut referencer
				// cette ressource / ce slot.
				if (retired.Heap)
					retired.Heap->free(retired.DescriptorIndex);
				// (la ComPtr relache la ressource en sortant du vecteur)

				retired = std::move(OwnedRetiredResources.back());
				OwnedRetiredResources.pop_back();
			}
		}

		UINT64 CD3D12Driver::signalFence()
		{
			// Retired resources are stamped with this value; pending compute may still read them.
			// Numbered first: what another thread retires from here on waits for the next value.
			UINT64 value;
			{
				std::lock_guard<std::mutex> lock(OwnedRetireMutex);
				value = ++FenceValue;
			}
			flushPendingCompute();
			DirectQueue->Signal(Fence.Get(), value);
			return value;
		}

		bool CD3D12Driver::createComputeQueue()
		{
			if (Async.Queue || ComputeQueueFailed)
				return !ComputeQueueFailed;
			D3D12_COMMAND_QUEUE_DESC desc = {};
			desc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
			HRESULT hr = Device->CreateCommandQueue(&desc, IID_PPV_ARGS(&ComputeQueue));
			if (SUCCEEDED(hr))
				hr = Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&OrderFence));
			if (SUCCEEDED(hr))
				hr = Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&ComputeFence));
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12Driver: compute queue, its work goes to the graphics queue", hr, Device.Get());
				ComputeQueueFailed = true;
				return false;
			}
			Async.Type = desc.Type;
			Async.Fence = ComputeFence.Get();
			Async.FenceValue = &ComputeFenceValue;
			Async.Queue = ComputeQueue.Get();
			return true;
		}

		bool CD3D12Driver::beginQueue(E_GPU_QUEUE queue)
		{
			followScene();
			if (!openQueue(true))
				return false;
			if (queue == EGQ_COMPUTE && createComputeQueue())
				ComputeThread = ::GetCurrentThreadId();
			return true;
		}

		u64 CD3D12Driver::endQueue()
		{
			followScene();
			if (!openQueue(false))
				return 0;
			if (!ComputeThread.exchange(0))
				return insertFence();
			// Also without a dispatch, or with one that had to go to the direct queue: the compute queue
			// runs behind that one, so its ticket stands for both.
			std::unique_lock<std::mutex> lock(UploadMutex, std::defer_lock);
			profile::lockTimed(lock);
			if (!beginPendingComputeLocked(Async))
				return 0;
			flushStreamLocked(Async);
			return ComputeFenceValue << 1 | 1;
		}

		void CD3D12Driver::wantAsync(UINT64 value)
		{
			UINT64 wanted = AsyncWanted.load();
			while (wanted < value && !AsyncWanted.compare_exchange_weak(wanted, value));
		}

		void CD3D12Driver::wantAllAsync()
		{
			wantAsync(ResourceOwner->AsyncRecorded.load());
		}

		void CD3D12Driver::waitForAsync()
		{
			CD3D12Driver& owner = *ResourceOwner;
			if (!owner.Async.Queue)
				return;
			// What is not submitted yet would never be reached: it waits for the direct queue in turn.
			std::lock_guard<std::mutex> lock(owner.AsyncWaitMutex);
			const UINT64 value = core::min_(owner.AsyncWanted.load(), owner.AsyncSubmitted.load());
			if (value <= owner.AsyncWaited)
				return;
			owner.AsyncWaited = value;
			if (owner.ComputeFence->GetCompletedValue() < value)
				DirectQueue->Wait(owner.ComputeFence.Get(), value);
		}

		u64 CD3D12Driver::insertFence()
		{
			followScene();
			return (SceneOpen ? FenceValue + 1 : signalFence()) << 1;
		}

		bool CD3D12Driver::reachTicket(u64 ticket, bool wait)
		{
			const bool async = ticket & 1;
			ticket >>= 1;
			if (async)
				return ComputeFence && reachUploadFence(ticket, wait, true);
			// ~0 once the device is lost.
			if (Fence->GetCompletedValue() >= ticket)
				return true;
			if (wait)
				followScene();
			if (ticket > FenceValue && canSplitScene())
				flushCommandList(false);
			if (!wait || ticket > FenceValue)
				return false;
			const u64 t0 = profile::on() ? profile::nowNs() : 0;
			const bool reached = SUCCEEDED(Fence->SetEventOnCompletion(ticket, nullptr)); // a null event blocks in the call
			if (t0)
				profile::syncWait(EDSS_ASYNC_WAIT, profile::nowNs() - t0);
			return reached;
		}

		/**
		 * @brief Completed value of the fence registered under `slot` (owner registry).
		 * @param slot 0 for the immediate driver, otherwise a deferred context's slot.
		 * @return The completed value, or UINT64 max when the slot has no fence.
		 */
		UINT64 CD3D12Driver::getRecorderFenceCompleted(UINT slot) const
		{
			if (ResourceOwner != this)
				return ResourceOwner->getRecorderFenceCompleted(slot);
			ID3D12Fence* fence = (slot == 0) ? Fence.Get() : (slot < MaxRecorderSlots ? RecorderFences[slot].Get() : nullptr);
			return fence ? fence->GetCompletedValue() : ~0ull;
		}

		/**
		 * @brief Hands a deferred context a free registry slot (owner only).
		 * @param slot Receives the slot index.
		 * @param fence Receives the slot's fence, created on first use.
		 * @param value Receives the last value the slot's previous holder signaled.
		 * @return False when every slot is taken or the fence cannot be created.
		 */
		bool CD3D12Driver::acquireRecorderSlot(UINT& slot, ComPtr<ID3D12Fence>& fence, UINT64& value)
		{
			std::lock_guard<std::mutex> lock(RecorderSlotMutex);
			for (UINT i = 1; i < MaxRecorderSlots; ++i)
			{
				if (RecorderSlotBusy[i])
					continue;
				if (!RecorderFences[i] && (!Device ||
					FAILED(Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&RecorderFences[i])))))
				{
					RecorderFences[i].Reset();
					return false;
				}
				RecorderSlotBusy[i] = true;
				slot = i;
				fence = RecorderFences[i];
				value = RecorderFenceLast[i];
				return true;
			}
			return false;
		}

		/**
		 * @brief Returns a slot taken by acquireRecorderSlot() once its holder's GPU work is done (owner only).
		 * @param slot Slot to free; 0 or out of range is ignored.
		 * @param value The holder's last signaled value, where the next holder continues.
		 */
		void CD3D12Driver::releaseRecorderSlot(UINT slot, UINT64 value)
		{
			if (slot == 0 || slot >= MaxRecorderSlots)
				return;
			std::lock_guard<std::mutex> lock(RecorderSlotMutex);
			RecorderFenceLast[slot] = value;
			RecorderSlotBusy[slot] = false;
			if (RecordedStates[slot].List.exchange(nullptr))
				--RecordedListCount;
			closeRecordedStates(slot, false);
		}

		CD3D12Driver::SRecordedStates* CD3D12Driver::findRecordedStates(ID3D12GraphicsCommandList* list) const
		{
			CD3D12Driver& owner = *ResourceOwner;
			for (UINT slot = 1; owner.RecordedListCount.load() && slot < MaxRecorderSlots; ++slot)
				if (owner.RecordedStates[slot].List.load() == list)
					return &owner.RecordedStates[slot];
			return nullptr;
		}

		bool CD3D12Driver::changeState(ID3D12GraphicsCommandList* list, const void* buffer, D3D12_RESOURCE_STATES state,
			D3D12_RESOURCE_STATES& current, D3D12_RESOURCE_STATES& before)
		{
			if (SRecordedStates* recorded = findRecordedStates(list))
			{
				std::lock_guard<std::mutex> lock(recorded->Mutex);
				const auto found = recorded->Buffers.emplace(buffer, state);
				if (found.second || found.first->second == state)
					return false;
				before = found.first->second;
				found.first->second = state;
				return true;
			}
			if (!needsTransition(current, state))
				return false;
			before = current;
			current = state;
			return true;
		}

		bool CD3D12Driver::needsTransition(D3D12_RESOURCE_STATES current, D3D12_RESOURCE_STATES state)
		{
			// Several read states at once hold each of them; a write state never comes with another.
			return current != state && (state == D3D12_RESOURCE_STATE_COMMON || (current & state) != state);
		}

		void CD3D12Driver::openRecordedStates(UINT slot, ID3D12GraphicsCommandList* list)
		{
			if (slot >= MaxRecorderSlots || !list)
				return;
			std::lock_guard<std::mutex> lock(RecordedStates[slot].Mutex);
			for (const auto& entry : RecordedStates[slot].Textures)
				entry.second.First.forEach(SSubresourceRange(), [&](D3D12_RESOURCE_STATES state, const SSubresourceRange& part)
				{
					if (state != SRecordedStates::Untouched)
						entry.first->transitionTo(list, state, part, &entry.second.SamplePositions);
				});
		}

		void CD3D12Driver::closeRecordedStates(UINT slot, bool submitted)
		{
			if (slot >= MaxRecorderSlots)
				return;
			std::lock_guard<std::recursive_mutex> bindless(BindlessMutex); // always the first of the two
			std::lock_guard<std::mutex> lock(RecordedStates[slot].Mutex);
			SRecordedStates& recorded = RecordedStates[slot];
			for (const auto& entry : recorded.Textures)
			{
				entry.second.Last.forEach(SSubresourceRange(), [&](D3D12_RESOURCE_STATES state, const SSubresourceRange& part)
				{
					if (submitted && state != SRecordedStates::Untouched)
						entry.first->setSubmittedState(state, part);
				});
				if (submitted && entry.first->getSceneUse().Indexed)
					noteBindlessState(nullptr, entry.first, entry.first->isBindlessReady(entry.first->getStates()));
			}
			recorded.Textures.clear();
			recorded.Buffers.clear();
			recorded.UnreadyTextures.clear();
			recorded.UnreadyBuffers.clear();
			recorded.BindlessSerial = 0;
		}

		void CD3D12Driver::forgetRecordedStates(const void* resource)
		{
			CD3D12Driver& owner = *ResourceOwner;
			for (UINT slot = 1; owner.RecordedListCount.load() && slot < MaxRecorderSlots; ++slot)
			{
				if (!owner.RecordedStates[slot].List.load())
					continue;
				std::lock_guard<std::mutex> lock(owner.RecordedStates[slot].Mutex);
				owner.RecordedStates[slot].Buffers.erase(resource);
				owner.RecordedStates[slot].Textures.erase(static_cast<CD3D12Texture*>(const_cast<void*>(resource)));
			}
		}

		void CD3D12Driver::waitForFrame(UINT frameIndex)
		{
			UINT64 target = Frames[frameIndex].FenceValue;
			if (target != 0 && Fence->GetCompletedValue() < target)
			{
				const u64 t0 = profile::on() ? profile::nowNs() : 0;
				Fence->SetEventOnCompletion(target, FenceEvent);
				::WaitForSingleObject(FenceEvent, INFINITE);
				if (t0)
				{
					const u64 dt = profile::nowNs() - t0;
					profile::add(profile::Counters.FrameWaits, 1);
					profile::add(profile::Counters.FrameWaitNs, dt);
					profile::addThreadBlocked(dt);
				}
			}
		}

		// Voir le commentaire de declaration dans CD3D12Driver.h pour le POURQUOI (relecture CPU d'un
		// rendu encore non soumis). Ici, le COMMENT : une command list resetee ne retient RIEN de ce
		// que la precedente avait lie (heaps shader-visibles, render targets, viewport, scissor,
		// stream-output), il faut donc tout reposer -- exactement les memes bindings que beginScene()
		// pose en debut de frame.
		void CD3D12Driver::flushCommandList(bool wait)
		{
			if (!SceneOpen)
				return; // command list fermee : rien d'enregistre, rien a soumettre

			endStatistics();
			endStreamPiece();
			finishPixelUAVs();
			flushPendingCompute();
			CommandList->Close();
			ID3D12CommandList* lists[] = { CommandList.Get() };
			waitForAsync();
			DirectQueue->ExecuteCommandLists(1, lists);

			++SceneSegment;

			const UINT64 target = signalFence();
			const u64 t0 = (wait && profile::on()) ? profile::nowNs() : 0;
			if (wait && Fence->GetCompletedValue() < target)
			{
				Fence->SetEventOnCompletion(target, FenceEvent);
				::WaitForSingleObject(FenceEvent, INFINITE);
			}
			if (t0)
				profile::syncWait(EDSS_FRAME_FLUSH, profile::nowNs() - t0);

			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			// L'allocateur n'est PAS reset : il contient encore la memoire des commandes qu'on vient
			// d'executer, et la frame n'est pas finie -- il continue simplement d'accumuler. Seule la
			// command list est rouverte. (Reset de l'allocateur = beginScene(), une fois par frame.)
			CommandList->Reset(frame.CommandAllocator.Get(), nullptr);
			const SSamplePositions samplePositions = CurrentSamplePositions;
			forgetListState();
			useSamplePositions(samplePositions);
			beginStatistics();
			if (PredicationActive)
			{
				// The submission sent the buffer back to COMMON.
				const CD3DX12_RESOURCE_BARRIER toPredication = CD3DX12_RESOURCE_BARRIER::Transition(PredicationBuffer.Get(),
					D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PREDICATION);
				CommandList->ResourceBarrier(1, &toPredication);
			}

			// Les anneaux (constantes/vertex) et le heap SRV de la frame ne sont PAS remis a zero non
			// plus : leurs curseurs continuent la ou ils en etaient. On pourrait les recycler puisque
			// le GPU a tout consomme, mais un flush est rare (relecture) et repartir de zero
			// invaliderait les descripteurs deja poses pour cette frame.
			ID3D12DescriptorHeap* shaderVisibleHeaps[] = { frame.ShaderVisibleSRVHeap.Get(), ShaderVisibleSamplerHeap.Get() };
			CommandList->SetDescriptorHeaps(2, shaderVisibleHeaps);

			D3D12_CPU_DESCRIPTOR_HANDLE* dsvPtr = CurrentSceneHasDepthStencil ? &CurrentDSVHandle : nullptr;
			CommandList->OMSetRenderTargets(CurrentRTVCount, CurrentRTVHandles, FALSE, dsvPtr);
			recordPassState();

			// The viewports and scissors in force, not the full frame.
			recordViewports();
			setScissorFromClip(nullptr);

			// Meme raison qu'apres le Reset() de beginScene() : SOSetTargets ne survit pas au reset.
			StreamOutputCounterState = D3D12_RESOURCE_STATE_COMMON;
			if (StreamOutputCount)
				recordStreamOutput(false);
			beginStreamPiece();
		}

		bool CD3D12Driver::beginScene(bool backBuffer, bool zBuffer, SColor color,
			const SExposedVideoData& videoData, core::rect<s32>* sourceRect)
		{
			waitForNextFrame();
			// CNullDriver::beginScene() se contente d'incrementer FPSCounter/PrimitivesDrawn ; on
			// garde le compteur a jour maintenant qu'il existe reellement (getFPS()/
			// getPrimitiveCountDrawn() sont herites).
			CNullDriver::beginScene(backBuffer, zBuffer, color, videoData, sourceRect);

			DebugEventsActive = GetModuleHandleW(L"WinPixGpuCapturer.dll") || GetModuleHandleW(L"renderdoc.dll");

			flushPendingCompute();
			waitForFrame(CurrentFrameIndex);
			++SceneSegment;
			SceneThread = ::GetCurrentThreadId();
			clearOutputs();

			// La frame qui vient de se terminer sur le GPU libere ses ressources retirees. C'est le
			// seul endroit ou une ID3D12Resource/un slot de descripteur est reellement relache --
			// voir retireResource().
			drainRetiredResources();

			// une nouvelle frame reprend toujours sur le back buffer (voir
			// l'OMSetRenderTargets(frame.RTVHandle, ...) plus bas), meme si l'appelant a oublie de
			// restaurer la cible precedente (setRenderTarget(0)) avant endScene() — sans ce reset,
			// CurrentRenderTargetSize/CurrentRTVCount/CurrentRTVFormats resteraient ceux de la
			// derniere render-target-texture liee, faussant a la fois le viewport de cette
			// fonction (rtSize, juste plus bas) et les PSO construits pendant la frame
			// (buildPSOKeyFromMaterial() lit CurrentRTVCount/CurrentRTVFormats).
			BackBufferBound = true;
			PassColorMask = 0xffffffff;
			ReadOnlyDepth = ReadOnlyStencil = false;
			ViewMask = 0;
			RateImage = nullptr;
			CurrentDepthClearViews.clear();
			CurrentRenderTargetSize = WindowSize;
			CurrentRTVCount = 1;
			CurrentRTVFormats[0] = getSwapchainViewFormat(SwapchainColorSpace);
			CurrentRTVSampleCount = BackBufferSamples;

			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			frame.CommandAllocator->Reset();
			frame.Keep.clear();
			CommandList->Reset(frame.CommandAllocator.Get(), nullptr);
			forgetListState();

			// Stamped ahead of the clears, as CD3D11Driver does. The ring is longer than the frames in
			// flight, so waitForFrame() already retired this slot and the call does not block.
			GpuTimerWriteSlot = (GpuTimerWriteSlot + 1) % GpuTimerRingSize;
			drainGpuTimerSlot(GpuTimerWriteSlot, true);
			stampGpuTimerBegin(GPU_TIMER_WHOLE_FRAME);
			PredicationActive = false;
			if (StatsArmed && createStatisticsResources())
			{
				setComputeStatisticsRing(GpuTimerWriteSlot);
				beginStatistics();
			}

			// Phase 5 : remet a zero les curseurs des anneaux par frame (voir
			// SD3D12FrameContext) — leur contenu de la frame precedente qui utilisait ce meme
			// slot est deja garanti consomme par le GPU (waitForFrame() ci-dessus) avant qu'on
			// commence a y ecrire par-dessus. Le heap SRV shader-visible doit etre lie une fois
			// par command list (ici, pas par draw) pour que SetGraphicsRootDescriptorTable()
			// dans drawMeshBuffer() puisse resoudre ses handles GPU.
			frame.ConstantRingOffset = 0;
			frame.ShaderVisibleSRVNext = 0;
			BindlessTable.Heap = nullptr;
			frame.VertexRingOffset = 0;
			// le heap sampler shader-visible est persistant (pas remis a zero par
			// frame, voir sa declaration dans CD3D12Driver.h) mais doit tout de meme etre lie a
			// chaque command list au meme titre que le heap SRV — un ID3D12GraphicsCommandList
			// ne retient pas les heaps lies par la command list precedente apres Reset().
			ID3D12DescriptorHeap* shaderVisibleHeaps[] = { frame.ShaderVisibleSRVHeap.Get(), ShaderVisibleSamplerHeap.Get() };
			CommandList->SetDescriptorHeaps(2, shaderVisibleHeaps);

			// Phase 5 : viewport/scissor n'etaient jamais fixes avant cette passe — sans ca,
			// D3D12 ne rasterise rien (contrairement a D3D11, pas de valeur par defaut
			// derivee du render target). Scissor plein cadre par defaut ; setScissorFromClip()
			// le retrecit ponctuellement pour le dessin 2D avec clipRect.
			resetViewports(CurrentRenderTargetSize);
			recordViewports();
			recordScissors(nullptr);

			D3D12_CPU_DESCRIPTOR_HANDLE* dsvPtr = nullptr;
			CurrentSceneHasDepthStencil = zBuffer && HasDepthStencilBuffer;
			// une frame reprend sur le depth buffer du back buffer
			bindDepth(CommandList.Get(), DSVHandle, DepthStencilFormat, HasDepthStencilBuffer ? &DepthSamplePositions : nullptr,
				zBuffer ? D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL : D3D12_CLEAR_FLAGS());
			if (CurrentSceneHasDepthStencil)
			{
				dsvPtr = &CurrentDSVHandle;
			}

			CurrentSceneHasBackBuffer = backBuffer;
			if (backBuffer)
			{
				if (!MultisampledBackBuffer) // which stays in RENDER_TARGET, the back buffer in PRESENT until endScene()
				{
					CD3DX12_RESOURCE_BARRIER toRT = CD3DX12_RESOURCE_BARRIER::Transition(
						frame.BackBuffer.Get(),
						D3D12_RESOURCE_STATE_PRESENT,
						D3D12_RESOURCE_STATE_RENDER_TARGET);
					CommandList->ResourceBarrier(1, &toRT);
				}

				FLOAT clearColor[4] = {
					color.getRed() / 255.0f, color.getGreen() / 255.0f,
					color.getBlue() / 255.0f, color.getAlpha() / 255.0f
				};
				const D3D12_CPU_DESCRIPTOR_HANDLE rtv = getBackBufferRTV();
				CommandList->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
				CommandList->OMSetRenderTargets(1, &rtv, FALSE, dsvPtr);
				CurrentRTVHandles[0] = rtv; // pour re-lier apres un flushCommandList()
			}
			else if (dsvPtr)
			{
				// zBuffer demande sans backBuffer : bind quand meme le depth buffer seul,
				// pour un pass qui n'ecrit que la profondeur (shadow map sur render target
				// externe, etc.) — cas rare mais l'interface IVideoDriver l'autorise.
				CommandList->OMSetRenderTargets(0, nullptr, FALSE, dsvPtr);
			}

			// SOSetTargets()/le barrier vers STREAM_OUT poses par un setStreamOutputBuffer()
			// precedent ne survivent pas au Reset() plus haut — une command list resetee ne
			// retient ni l'etat SOSetTargets ni les barriers enregistres-mais-jamais-soumis via
			// ExecuteCommandLists, au meme titre que les heaps shader-visibles/viewport/scissor
			// re-etablis ci-dessus. Cas concret : un appelant qui fait
			// setStreamOutputBuffer(buffer) PUIS beginScene() (ordre valide et symetrique a
			// D3D11, dont le contexte immediat n'a pas cette contrainte — voir
			// VSGS_StreamOutput_ReadbackValidation) verrait sinon son GS ecrire dans le vide
			// silencieusement, sans qu'aucun barrier D3D12 n'echoue. CurrentState du buffer ment
			// aussi a ce stade (mis a STREAM_OUT par le transitionTo() jete avec l'ancienne
			// command list) — resyncCurrentState() le recale d'abord sur son seul etat de repos
			// possible (VERTEX_AND_CONSTANT_BUFFER, voir setStreamOutputBuffer()) pour que le
			// transitionTo() qui suit emette un vrai barrier plutot que de le sauter en pensant
			// que le buffer y est deja. Le compteur, lui, est retombe en COMMON a la soumission.
			StreamOutputCounterState = D3D12_RESOURCE_STATE_COMMON;
			for (u32 i = 0; i < StreamOutputCount; ++i)
				StreamOutputBuffers[i]->resyncCurrentState(D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
			if (StreamOutputCount)
				recordStreamOutput(true);

			SceneOpen = true;
			beginStreamPiece();
			return true;
		}

		bool CD3D12Driver::endScene()
		{
			followScene();
			// Sans scene ouverte, CommandList est fermee : Close() echouerait, et
			// ExecuteCommandLists() sur une liste dans cet etat retire le device
			// (DXGI_ERROR_INVALID_CALL) -- ce qui fait ensuite echouer TOUTE creation de PSO et de
			// ressource jusqu'a la fin du processus. On refuse donc l'appel plutot que de laisser un
			// appelant mal apparie (endScene() sans beginScene()) detruire le driver. Rien a
			// presenter de toute facon : une liste fermee n'a rien enregistre.
			if (!SceneOpen)
			{
				os::Printer::log("CD3D12Driver::endScene: appele sans beginScene() correspondant"
					" (aucune scene ouverte) -- ignore", ELL_WARNING);
				return false;
			}
			endGpuTimer(GPU_TIMER_WHOLE_FRAME);
			endStreamPiece();
			SceneOpen = false;

			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];

			// Only transition back if this scene's beginScene(backBuffer, ...) actually put the
			// back buffer into RENDER_TARGET (see CurrentSceneHasBackBuffer) -- a backBuffer=false
			// scene (e.g. a pure stream-output pass) never left PRESENT, and transitioning
			// "from RENDER_TARGET" here would be a barrier from a state the resource isn't
			// actually in.
			if (CurrentSceneHasBackBuffer && MultisampledBackBuffer)
			{
				const CD3DX12_RESOURCE_BARRIER before[2] = {
					CD3DX12_RESOURCE_BARRIER::Transition(MultisampledBackBuffer.Get(),
						D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
					CD3DX12_RESOURCE_BARRIER::Transition(frame.BackBuffer.Get(),
						D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RESOLVE_DEST) };
				const CD3DX12_RESOURCE_BARRIER after[2] = {
					CD3DX12_RESOURCE_BARRIER::Transition(MultisampledBackBuffer.Get(),
						D3D12_RESOURCE_STATE_RESOLVE_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
					CD3DX12_RESOURCE_BARRIER::Transition(frame.BackBuffer.Get(),
						D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_PRESENT) };
				CommandList->ResourceBarrier(2, before);
				CommandList->ResolveSubresource(frame.BackBuffer.Get(), 0, MultisampledBackBuffer.Get(), 0,
					getSwapchainBufferFormat(SwapchainColorSpace));
				CommandList->ResourceBarrier(2, after);
			}
			else if (CurrentSceneHasBackBuffer)
			{
				CD3DX12_RESOURCE_BARRIER toPresent = CD3DX12_RESOURCE_BARRIER::Transition(
					frame.BackBuffer.Get(),
					D3D12_RESOURCE_STATE_RENDER_TARGET,
					D3D12_RESOURCE_STATE_PRESENT);
				CommandList->ResourceBarrier(1, &toPresent);
			}

			endStatistics();
			finishPixelUAVs();
			// This frame's draws read what its compute wrote.
			if (StatsComputeRing != StatisticsNone)
				setComputeStatisticsRing(StatisticsNone);
			else
				flushPendingCompute();
			CommandList->Close();
			ID3D12CommandList* lists[] = { CommandList.Get() };
			waitForAsync();
			DirectQueue->ExecuteCommandLists(1, lists);

			UINT presentFlags = (TearingSupported && !Params.Vsync) ? DXGI_PRESENT_ALLOW_TEARING : 0;
			const HRESULT presented = SwapChain ? presentProfiled(Params.Vsync ? 1 : 0, presentFlags) : E_FAIL;
			FrameLatency.presented();

			frame.FenceValue = signalFence();
			// This frame's ResolveQueryData calls are readable once that value is reached.
			GpuTimerSlotFence[GpuTimerWriteSlot] = frame.FenceValue;

			// The list was submitted either way, so the fence above still guards its allocator.
			if (FAILED(presented))
			{
				logD3D12Failure("CD3D12Driver::endScene: Present", presented, Device.Get());
				return false;
			}

			// memorise QUEL frame context vient d'etre presente avant que
			// CurrentFrameIndex n'avance vers le prochain back buffer a dessiner —
			// createScreenShot() lit ce frame-la, pas CurrentFrameIndex.
			LastPresentedFrameIndex = CurrentFrameIndex;
			HasPresentedFrame = true;

			CurrentFrameIndex = SwapChain->GetCurrentBackBufferIndex();

			// Ce que fait CNullDriver::endScene(), moins updateAllOcclusionQueries() : ce driver a
			// sa propre implementation des occlusion queries et les met deja a jour lui-meme --
			// chainer sur la base les traiterait deux fois. getFPS() (herite) fonctionne desormais
			// reellement.
			FPSCounter.registerFrame(os::Timer::getRealTime(), PrimitivesDrawn);
			updateAllGpuTimers(false);

			if (ResizePending)
			{
				ResizePending = false;
				applyResize(PendingResize, SwapchainColorSpace);
			}
			if (ColorSpacePending)
			{
				ColorSpacePending = false;
				setSwapchainColorSpace(PendingColorSpace);
			}
			if (PendingFrameLatency >= 0)
				setMaxFrameLatency(PendingFrameLatency);

			// La frame a ete presentee avec succes, c'est ce que ce retour signifie par convention
			// IVideoDriver::endScene().
			return true;
		}

		bool CD3D12Driver::queryFeature(E_VIDEO_DRIVER_FEATURE feature) const
		{
			// disableFeature() has to win, as on the other drivers.
			if (feature < 0 || feature >= EVDF_COUNT || !FeatureEnabled[feature])
				return false;

			switch (feature)
			{
			case EVDF_RENDER_TO_TARGET:
				return true; // addRenderTargetTexture()/setRenderTarget() work, see above
			case EVDF_STENCIL_BUFFER:
				return true; // DepthStencilFormat = D24_UNORM_S8_UINT
			case EVDF_OCCLUSION_QUERY:
				return true;
			case EVDF_GPU_TIMER:
				return GpuTimerQueryHeap != nullptr;
			case EVDF_MIP_MAP:
				return true; // generated via a pixel-shader blit, see createMipGenPipeline()
			case EVDF_POLYGON_OFFSET:
			case EVDF_STENCIL_STATE:
			case EVDF_DEPTH_CLAMP:
			case EVDF_SCISSOR:
			case EVDF_GRAPHICS_BUFFERS:
			case EVDF_TYPED_BUFFERS:
			case EVDF_TEXTURE_REGIONS:
			case EVDF_VIDEO_MEMORY_INFO:
			case EVDF_FENCES:
			case EVDF_ASYNC_COMPUTE: // every device has the queue
				return true;
			case EVDF_SHARED_TEXTURES:
				return ResourceOwner == this;
			case EVDF_RENDER_PASS:
			case EVDF_READ_ONLY_DEPTH:
			case EVDF_TEXTURE_VIEWS:
			case EVDF_MULTISAMPLE_TEXTURES:
			case EVDF_TRANSIENT_TARGETS:
			case EVDF_LAYERED_RENDERING:
				return true;
			case EVDF_LAYER_FROM_VERTEX_SHADER:
				return FeatureOptions.VPAndRTArrayIndexFromAnyShaderFeedingRasterizerSupportedWithoutGSEmulation != FALSE;
			case EVDF_BINDLESS:
				return FeatureOptions.ResourceBindingTier >= D3D12_RESOURCE_BINDING_TIER_2;
			// Always there on a feature level 11 device: setRenderTarget(array) with per-target
			// IRenderTarget blend/mask (IndependentBlendEnable), AlphaToCoverageEnable, multisampled
			// render target textures with an explicit resolve, geometry shaders.
			case EVDF_MULTIPLE_RENDER_TARGETS:
			case EVDF_MRT_BLEND:
			case EVDF_MRT_COLOR_MASK:
			case EVDF_MRT_BLEND_FUNC:
			case EVDF_ALPHA_TO_COVERAGE:
			case EVDF_TEXTURE_MULTISAMPLING:
			case EVDF_COLOR_MASK:
			case EVDF_BLEND_OPERATIONS:
			case EVDF_BLEND_SEPARATE:
			case EVDF_MIP_MAP_AUTO_UPDATE:	// regenerateMipMapLevels()
			case EVDF_TEXTURE_ARRAY:
			case EVDF_TEXTURE_NPOT:
			case EVDF_TEXTURE_NSQUARE:
			case EVDF_MULTITEXTURE:
			case EVDF_BILINEAR_FILTER:
			case EVDF_HARDWARE_TL:
			case EVDF_VERTEX_BUFFER_OBJECT:
			case EVDF_FRAMEBUFFER_OBJECT:
			case EVDF_HLSL:
			case EVDF_GEOMETRY_SHADER:
			case EVDF_GEOMETRY_SHADER_4_0:
			case EVDF_GEOMETRY_SHADER_4_1:
			case EVDF_GEOMETRY_SHADER_5_0:
			// Targets below 4.0 are compiled as 5.0.
			case EVDF_VERTEX_SHADER_1_1:
			case EVDF_VERTEX_SHADER_2_0:
			case EVDF_VERTEX_SHADER_3_0:
			case EVDF_PIXEL_SHADER_1_1:
			case EVDF_PIXEL_SHADER_1_2:
			case EVDF_PIXEL_SHADER_1_3:
			case EVDF_PIXEL_SHADER_1_4:
			case EVDF_PIXEL_SHADER_2_0:
			case EVDF_PIXEL_SHADER_3_0:
			case EVDF_VERTEX_SHADER_4_0:
			case EVDF_VERTEX_SHADER_4_1:
			case EVDF_VERTEX_SHADER_5_0:
			case EVDF_PIXEL_SHADER_4_0:
			case EVDF_PIXEL_SHADER_4_1:
			case EVDF_PIXEL_SHADER_5_0:
			case EVDF_TEXTURE_COMPRESSED_DXT:
				return true;
			case EVDF_COMPUTING_SHADER_4_0:	// compiled as 5.0
			case EVDF_COMPUTING_SHADER_4_1:
			case EVDF_COMPUTING_SHADER_5_0:
			case EVDF_BOUND_COMPUTE_PIPELINE:
				return ComputeRootSignature != nullptr; // see createComputeRootSignature()

			// --- The D3D11.x additions, see doc/d3d11-feature-api.md ---
			case EVDF_DUAL_SOURCE_BLEND:
				return true;
			case EVDF_LOGIC_OP:
				return FeatureOptions.OutputMergerLogicOp != 0;
			case EVDF_CONSERVATIVE_RASTERIZATION:
				return FeatureOptions.ConservativeRasterizationTier != D3D12_CONSERVATIVE_RASTERIZATION_TIER_NOT_SUPPORTED;
			case EVDF_PIXEL_SHADER_STENCIL_REF:
				return FeatureOptions.PSSpecifiedStencilRefSupported != 0;
			case EVDF_SAMPLE_POSITIONS:
				return SamplePositionCounts != 0;
			case EVDF_VARIABLE_RATE_SHADING:
				return ShadingRates != 0 && CommandList5;
			case EVDF_DEPTH_BOUNDS:
				return FeatureOptions2.DepthBoundsTestSupported != 0 && CommandList5;
			case EVDF_RASTERIZER_ORDERED_VIEWS:
				return FeatureOptions.ROVsSupported != 0 && queryFeature(EVDF_PIXEL_SHADER_UAV);
			case EVDF_FRAME_LATENCY:
			case EVDF_HDR_METADATA:
				return SwapChain != nullptr;
			case EVDF_TIMER_QUERY:
				return ResourceOwner == this && GpuTimerQueryHeap != nullptr; // a deferred context has no scene to time
			case EVDF_TILED_RESOURCES:
				return FeatureOptions.TiledResourcesTier != D3D12_TILED_RESOURCES_TIER_NOT_SUPPORTED;
			case EVDF_SHADER_MODEL_6:
				return Dxil.isEnabled();
			case EVDF_MESH_SHADER:
				return HasMeshShaders && CommandList6;
			case EVDF_RAY_QUERY:
			case EVDF_RAY_TRACING_PIPELINE:
				return HasRayQuery;
			case EVDF_SHADER_16BIT_TYPES:
				return Dxil.Native16Bit;
			case EVDF_MULTIVIEW:
				return ViewSupport.MaxViews != 0 && CommandList5;
			case EVDF_SHADING_RATE_IMAGE:
				return ShadingRateTileSize != 0;
			case EVDF_PIXEL_SHADER_UAV:
			case EVDF_PREDICATION:
			case EVDF_NATIVE_DEFERRED_CONTEXT:
			case EVDF_MULTIPLE_VIEWPORTS:	// SV_ViewportArrayIndex from a geometry shader, always on FL 11
			case EVDF_DRAW_RANGE:
			case EVDF_INSTANCE_STEP_RATE:
			case EVDF_TESSELLATION:
			case EVDF_STREAM_OUTPUT_BUFFERS:
			case EVDF_MULTI_DRAW_INDIRECT:
			case EVDF_INDIRECT_COUNT:
			case EVDF_MINMAX_FILTER:		// D3D12_FILTER_REDUCTION_TYPE_MINIMUM/MAXIMUM, required of every D3D12 device
				return true;
			default:
				return false;
			}
		}

		IImage* CD3D12Driver::createScreenShot(video::ECOLOR_FORMAT format, video::E_RENDER_TARGET target)
		{
			if (target != video::ERT_FRAME_BUFFER)
			{
				os::Printer::log("CD3D12Driver::createScreenShot: only ERT_FRAME_BUFFER is supported", ELL_WARNING);
				return nullptr;
			}

			if (format == video::ECF_UNKNOWN)
				format = video::ECF_A8R8G8B8;

			if (!HasPresentedFrame)
			{
				os::Printer::log("CD3D12Driver::createScreenShot: no frame presented yet (call after endScene())", ELL_WARNING);
				return nullptr;
			}

			// Ensures the GPU has finished rendering AND presenting this frame before we read its
			// content -- same fence that already guards this back buffer's reuse in beginScene()
			// (see waitForFrame()).
			waitForFrame(LastPresentedFrameIndex);

			ID3D12Resource* backBuffer = Frames[LastPresentedFrameIndex].BackBuffer.Get();
			const u32 width = WindowSize.Width;
			const u32 height = WindowSize.Height;

			D3D12_RESOURCE_DESC destDesc = backBuffer->GetDesc();
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
			UINT numRows = 0;
			UINT64 rowSizeBytes = 0;
			UINT64 totalBytes = 0;
			Device->GetCopyableFootprints(&destDesc, 0, 1, 0, &footprint, &numRows, &rowSizeBytes, &totalBytes);

			// Same scheme as CD3D12Texture::lock(ETLM_READ_ONLY): a D3D12_HEAP_TYPE_READBACK
			// resource sized/laid out via GetCopyableFootprints, copied into with CopyTextureRegion,
			// then Map()'d directly for the caller to read (no extra CPU-side copy).
			D3D12_HEAP_PROPERTIES readbackHeapProps = {};
			readbackHeapProps.Type = D3D12_HEAP_TYPE_READBACK;

			D3D12_RESOURCE_DESC stagingDesc = {};
			stagingDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			stagingDesc.Width = totalBytes;
			stagingDesc.Height = 1;
			stagingDesc.DepthOrArraySize = 1;
			stagingDesc.MipLevels = 1;
			stagingDesc.Format = DXGI_FORMAT_UNKNOWN;
			stagingDesc.SampleDesc = { 1, 0 };
			stagingDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			stagingDesc.Flags = D3D12_RESOURCE_FLAG_NONE;

			ComPtr<ID3D12Resource> staging;
			HRESULT hr = Device->CreateCommittedResource(&readbackHeapProps, D3D12_HEAP_FLAG_NONE, &stagingDesc,
				D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging));
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver::createScreenShot: CreateCommittedResource (readback) failed", ELL_ERROR);
				return nullptr;
			}

			UploadScope upload(this, EDSS_SCREENSHOT);
			ID3D12GraphicsCommandList* cmdList = upload.commandList();
			if (!cmdList)
				return nullptr;

			// The back buffer was just presented: it's in D3D12_RESOURCE_STATE_PRESENT (see
			// endScene()). No "CurrentState" tracked for it (unlike CD3D12Texture) -- PRESENT is
			// the only possible state here, outside of an in-progress beginScene()/endScene().
			CD3DX12_RESOURCE_BARRIER toSource = CD3DX12_RESOURCE_BARRIER::Transition(
				backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
			cmdList->ResourceBarrier(1, &toSource);

			D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
			srcLoc.pResource = backBuffer;
			srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			srcLoc.SubresourceIndex = 0;
			D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
			dstLoc.pResource = staging.Get();
			dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			dstLoc.PlacedFootprint = footprint;
			cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);

			CD3DX12_RESOURCE_BARRIER toPresent = CD3DX12_RESOURCE_BARRIER::Transition(
				backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
			cmdList->ResourceBarrier(1, &toPresent);

			upload.endAndWait();

			void* mapped = nullptr;
			D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(totalBytes) };
			hr = staging->Map(0, &readRange, &mapped);
			if (FAILED(hr))
			{
				os::Printer::log("CD3D12Driver::createScreenShot: Map (readback) failed", ELL_ERROR);
				return nullptr;
			}

			core::dimension2d<u32> size(width, height);
			IImage* image = new CImage(format, size);

			u8* dst = static_cast<u8*>(image->lock());
			const u8* src = static_cast<const u8*>(mapped);
			const u32 dstPitch = image->getPitch();

			// Back buffer = DXGI_FORMAT_R8G8B8A8_UNORM (R,G,B,A in memory -- see createSwapChain()),
			// while ECF_A8R8G8B8 is a u32 0xAARRGGBB, i.e. B,G,R,A in memory. Same pixel size (4
			// bytes), but R and B are swapped, hence the channel swap below rather than a plain
			// memcpy. CD3D11Driver::createScreenShot() does the exact same swap.
			// Any other format goes through an A8R8G8B8 row, then convertColor() (as CD3D11Driver).
			// An HDR back buffer is converted to SDR, except scRGB asked for as 16-bit float: copied raw.
			const bool hdrBuffer = isHDRColorSpace(SwapchainColorSpace);
			const bool rawFloat = SwapchainColorSpace == ESCS_SCRGB_LINEAR && format == video::ECF_A16B16G16R16F;
			SDisplayColorInfo display;
			if (hdrBuffer && !rawFloat)
				getDisplayColorInfo(display);
			std::vector<u8> argbRow;
			if (format != video::ECF_A8R8G8B8)
				argbRow.resize(static_cast<size_t>(width) * 4);
			for (UINT y = 0; y < numRows; ++y)
			{
				const u8* srcRow = src + y * footprint.Footprint.RowPitch;
				if (rawFloat)
				{
					memcpy(dst + y * dstPitch, srcRow, static_cast<size_t>(width) * 8);
					continue;
				}
				u8* dstRow = format == video::ECF_A8R8G8B8 ? dst + y * dstPitch : argbRow.data();
				if (hdrBuffer)
					hdr::convertRowToA8R8G8B8(srcRow, SwapchainColorSpace, width, display.SdrWhiteLuminance, dstRow);
				else for (UINT x = 0; x < width; ++x)
				{
					dstRow[x * 4 + 0] = srcRow[x * 4 + 2]; // B <- R
					dstRow[x * 4 + 1] = srcRow[x * 4 + 1]; // G <- G
					dstRow[x * 4 + 2] = srcRow[x * 4 + 0]; // R <- B
					dstRow[x * 4 + 3] = srcRow[x * 4 + 3]; // A <- A
				}
				if (format != video::ECF_A8R8G8B8)
					convertColor(argbRow.data(), video::ECF_A8R8G8B8, static_cast<s32>(width), dst + y * dstPitch, format);
			}

			image->unlock();

			D3D12_RANGE emptyWrite = { 0, 0 };
			staging->Unmap(0, &emptyWrite);

			return image;
		}

		void CD3D12Driver::OnResize(const core::dimension2d<u32>& size)
		{
			if (!SwapChain)
				return;

			// The open CommandList already transitioned the current back buffer; resizing now would
			// orphan that barrier. Reached from IrrlichtDevice::run() with the game's scene open.
			if (SceneOpen)
			{
				PendingResize = size;
				ResizePending = true;
				return;
			}
			applyResize(size, SwapchainColorSpace);
		}

		void CD3D12Driver::applyResize(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space, s32 newFrameLatency)
		{
			if (!SwapChain || (size == WindowSize && space == SwapchainColorSpace && newFrameLatency < 0))
				return;

			UINT64 finalValue = signalFence();
			if (Fence->GetCompletedValue() < finalValue)
			{
				Fence->SetEventOnCompletion(finalValue, FenceEvent);
				::WaitForSingleObject(FenceEvent, INFINITE);
			}
			for (auto& frame : Frames)
				frame.BackBuffer.Reset();
			// The presented back buffer createScreenShot() reads is gone with the old buffers.
			HasPresentedFrame = false;

			// The back buffers held it as well.
			if (newFrameLatency >= 0 && CDXGIFrameLatency::canReplace(SwapChain.Get()))
			{
				FrameLatency.setFrames(newFrameLatency);
				SwapChain.Reset();
				if (!createSwapChain(static_cast<HWND>(ExposedData.D3D12.HWnd), size, space))
					return;
			}
			else
				resizeBackBuffers(size, space);
			if (BackBufferBound)
				CurrentRTVFormats[0] = getSwapchainViewFormat(SwapchainColorSpace);
			DXGI_SWAP_CHAIN_DESC1 actual = {};
			SwapChain->GetDesc1(&actual);
			const core::dimension2d<u32> applied(actual.Width, actual.Height);
			WindowSize = applied;
			// A bound render-target texture keeps its own size.
			if (BackBufferBound)
				CurrentRenderTargetSize = applied;
			CNullDriver::OnResize(applied);
			CurrentFrameIndex = SwapChain->GetCurrentBackBufferIndex();
			updateRenderTargetViews();

			if (!createDepthStencilBuffer(applied.Width, applied.Height))
				os::Printer::log("CD3D12Driver::OnResize: createDepthStencilBuffer a echoue", ELL_WARNING);
		}

		// ============================ Phase 2 : buffers vertex/index ============================

		std::shared_ptr<video::IHardwareBuffer> CD3D12Driver::createHardwareBuffer(scene::IIndexBuffer* indexBuffer)
		{
			if (!indexBuffer)
				return nullptr;

			auto existing = indexBuffer->getHardwareBuffer();
			if (existing && existing->getDriverType() == EDT_DIRECT3D12 && !existing->isRequiredUpdate())
				return existing;

			// The owner, never a deferred context that may die first: draws name their recorder at bind time.
			auto buffer = std::make_shared<CD3D12HardwareBuffer>(indexBuffer, ResourceOwner);
			indexBuffer->setHardwareBuffer(buffer);
			return buffer;
		}

		std::shared_ptr<video::IHardwareBuffer> CD3D12Driver::createHardwareBuffer(scene::IVertexBuffer* vertexBuffer)
		{
			if (!vertexBuffer)
				return nullptr;

			auto existing = vertexBuffer->getHardwareBuffer();
			if (existing && existing->getDriverType() == EDT_DIRECT3D12 && !existing->isRequiredUpdate())
				return existing;

			auto buffer = std::make_shared<CD3D12HardwareBuffer>(vertexBuffer, ResourceOwner);
			vertexBuffer->setHardwareBuffer(buffer);
			return buffer;
		}

		// ======================== Phase 2 (suite) : buffers de compute ========================

		std::shared_ptr<video::IHardwareBuffer> CD3D12Driver::createHardwareBuffer(scene::IComputeBuffer* computeBuffer)
		{
			if (!computeBuffer)
				return nullptr;

			auto existing = computeBuffer->getHardwareBuffer();
			if (existing && existing->getDriverType() == EDT_DIRECT3D12 && !existing->isRequiredUpdate())
				return existing;

			auto buffer = std::make_shared<CD3D12HardwareBuffer>(computeBuffer, ResourceOwner);
			computeBuffer->setHardwareBuffer(buffer);
			return buffer;
		}

		// The two legacy entry points are the slot-based path with Src on t0 and Dst on u0, the
		// same reading CD3D11Driver::dispatchComputeShader() gives them. The caller's own slot
		// bindings are set aside for the call and restored after it.
		void CD3D12Driver::dispatchComputeShader(const core::vector3d<u32>& groupCount,
			scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst)
		{
			if (!Src || !Dst || Src->getStructureCount() == 0 || Dst->getStructureCount() == 0)
				return;

			const SD3D12ComputeSlot savedSRV0 = ComputeSRV[0];
			const SD3D12ComputeSlot savedUAV0 = ComputeUAV[0];
			ComputeSRV[0].set(Src, nullptr);
			ComputeUAV[0].set(Dst, nullptr);
			dispatchBoundResources(groupCount, nullptr, 0);
			ComputeSRV[0] = savedSRV0;
			ComputeUAV[0] = savedUAV0;
		}

		// Same with the UAV target a texture (created via addUAVTexture()) rather than a
		// structured buffer, so the result can be sampled afterward by ordinary Texture2D shader
		// code (e.g. an FFT displacement/normal map). dispatchBoundResources() leaves a UAV texture
		// in PIXEL_SHADER_RESOURCE, so the very next draw can sample it without more synchronisation.
		void CD3D12Driver::dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount,
			scene::IComputeBuffer* Src, ITexture* Dst)
		{
			if (!Src || !Dst || Src->getStructureCount() == 0)
				return;
			if (Dst->getDriverType() != EDT_DIRECT3D12 || !Dst->isUnorderedAccess())
			{
				os::Printer::log("CD3D12Driver::dispatchComputeShaderToTexture: Dst is not a UAV texture "
					"of this driver (see addUAVTexture())", ELL_ERROR);
				return;
			}

			const SD3D12ComputeSlot savedSRV0 = ComputeSRV[0];
			const SD3D12ComputeSlot savedUAV0 = ComputeUAV[0];
			ComputeSRV[0].set(Src, nullptr);
			ComputeUAV[0].set(nullptr, Dst);
			dispatchBoundResources(groupCount, nullptr, 0);
			ComputeSRV[0] = savedSRV0;
			ComputeUAV[0] = savedUAV0;
		}

		// ======================= the slot-based compute path (D3D11 family) =======================

		CD3D12HardwareBuffer* CD3D12Driver::prepareComputeBuffer(scene::IComputeBuffer* buffer)
		{
			followScene();
			return updateComputeBuffer(buffer);
		}

		CD3D12HardwareBuffer* CD3D12Driver::updateComputeBuffer(scene::IComputeBuffer* buffer)
		{
			if (!buffer || buffer->getStructureCount() == 0)
				return nullptr;

			// Same sequence as CD3D11Driver::prepareComputeBuffer(): created on first use, re-uploaded
			// when the CPU copy was marked dirty since.
			auto hardware = buffer->getHardwareBuffer();
			if (!hardware || hardware->getDriverType() != EDT_DIRECT3D12)
				hardware = createHardwareBuffer(buffer);
			else if (hardware->isRangedUpdate())
				hardware->updateRange(buffer->getHardwareMappingHint(),
					buffer->getStructureCount() * buffer->getStructureStride(), buffer->getBufferPointer());
			else if (hardware->isRequiredUpdate())
				hardware->update(buffer->getHardwareMappingHint(),
					buffer->getStructureCount() * buffer->getStructureStride(), buffer->getBufferPointer());
			if (!hardware)
				return nullptr;

			CD3D12HardwareBuffer* native = static_cast<CD3D12HardwareBuffer*>(hardware.get());
			return native->getResource() ? native : nullptr;
		}

		void CD3D12Driver::prepareGraphicsBuffers(const SMaterial& material)
		{
			const CD3D12MaterialRenderer* const renderer = getNativeRenderer(material.MaterialType);
			const u32 used = renderer ? renderer->BuffersUsed & GraphicsBufferMask : 0;
			for (u32 slot = 0; used >> slot; ++slot)
				if (used & (1u << slot))
					prepareComputeBuffer(GraphicsBuffers[slot]);
		}

		CD3D12HardwareBuffer* CD3D12Driver::getGraphicsBuffer(u32 slot, const CD3D12MaterialRenderer& renderer)
		{
			scene::IComputeBuffer* const bound = GraphicsBuffers[slot];
			if (!bound || !bound->getStructureCount() || !bound->getHardwareBuffer() ||
				bound->getHardwareBuffer()->getDriverType() != EDT_DIRECT3D12)
				return nullptr;
			// The pixel stage may write it in this draw, which is another state.
			for (u32 i = CurrentRTVCount; i < MaxPixelUAVSlots; ++i)
				if (PixelUAV[i].Buffer == bound)
					return nullptr;
			CD3D12HardwareBuffer* const buffer = static_cast<CD3D12HardwareBuffer*>(bound->getHardwareBuffer().get());
			if (buffer->isTyped() != (renderer.ResourceKinds[slot] == ESRK_TYPED_BUFFER))
			{
				warnBufferKind(slot);
				return nullptr;
			}
			return buffer->hasShaderResourceView() ? buffer : nullptr;
		}

		D3D12_RESOURCE_STATES CD3D12Driver::getGraphicsReadState(const scene::IComputeBuffer* buffer, const SMaterial& material)
		{
			const CD3D12MaterialRenderer* const renderer = getNativeRenderer(material.MaterialType);
			const u32 used = renderer ? renderer->BuffersUsed & GraphicsBufferMask : 0;
			if (renderer && renderer->UsesBindless && buffer &&
				static_cast<CD3D12HardwareBuffer*>(buffer->getHardwareBuffer().get())->getSceneUse().Indexed)
				return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
			for (u32 slot = 0; used >> slot; ++slot)
				if ((used & (1u << slot)) && GraphicsBuffers[slot] == buffer)
					return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
			return D3D12_RESOURCE_STATE_COMMON;
		}

		bool CD3D12Driver::ensureComputeDescriptorHeap(SD3D12ComputeStream& s)
		{
			if (s.Heap && HasNullBufferViews)
				return true;
			if (!Device)
				return false;

			if (!s.Heap)
			{
				D3D12_DESCRIPTOR_HEAP_DESC desc = {};
				desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
				desc.NumDescriptors = ComputeDescriptorsPerDispatch * ComputeDescriptorBlocks + s.Bindless.Capacity[0] + s.Bindless.Capacity[1];
				desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
				HRESULT hr = Device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&s.Heap));
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12Driver: CreateDescriptorHeap (compute)", hr, Device.Get());
					s.Heap.Reset();
					return false;
				}
				s.HeapCPU = s.Heap->GetCPUDescriptorHandleForHeapStart();
				s.HeapGPU = s.Heap->GetGPUDescriptorHandleForHeapStart();
				s.NextDescriptor = 0;
			}

			if (!HasNullBufferViews)
			{
				// Typed R32_UINT buffer views over no resource: reads give zeros, writes go nowhere,
				// whatever the shader declared at that register -- the D3D11 null-view semantics.
				if (!CBVSRVUAVHeap.allocate(NullBufferSRVIndex, NullBufferSRV) ||
					!CBVSRVUAVHeap.allocate(NullBufferUAVIndex, NullBufferUAV))
				{
					os::Printer::log("CD3D12Driver: CBV/SRV/UAV heap full (null compute views)", ELL_ERROR);
					return false;
				}

				D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
				srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
				srvDesc.Format = DXGI_FORMAT_R32_UINT;
				srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
				srvDesc.Buffer.NumElements = 1;
				Device->CreateShaderResourceView(nullptr, &srvDesc, NullBufferSRV);

				D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
				uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
				uavDesc.Format = DXGI_FORMAT_R32_UINT;
				uavDesc.Buffer.NumElements = 1;
				Device->CreateUnorderedAccessView(nullptr, nullptr, &uavDesc, NullBufferUAV);
				HasNullBufferViews = true;
			}
			return true;
		}

		bool CD3D12Driver::ensureCommandSignatures()
		{
			if (DispatchIndirectSignature)
				return true;
			if (!Device)
				return false;

			// It changes no root arguments, so no root signature is attached: the arguments are exactly
			// D3D12_DISPATCH_ARGUMENTS, the three u32 IVideoDriver.h documents. Same for getDrawSignature().
			if (!DispatchIndirectSignature)
			{
				D3D12_INDIRECT_ARGUMENT_DESC argument = {};
				argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
				D3D12_COMMAND_SIGNATURE_DESC desc = {};
				desc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
				desc.NumArgumentDescs = 1;
				desc.pArgumentDescs = &argument;
				HRESULT hr = Device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&DispatchIndirectSignature));
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12Driver: CreateCommandSignature (dispatch)", hr, Device.Get());
					DispatchIndirectSignature.Reset();
					return false;
				}
			}
			return true;
		}

		ID3D12CommandSignature* CD3D12Driver::getDrawSignature(D3D12_INDIRECT_ARGUMENT_TYPE type, u32 stride)
		{
			ComPtr<ID3D12CommandSignature>& signature = DrawSignatures[std::make_pair(type, stride)];
			if (signature || !Device)
				return signature.Get();

			D3D12_INDIRECT_ARGUMENT_DESC argument = {};
			argument.Type = type;
			D3D12_COMMAND_SIGNATURE_DESC desc = {};
			desc.ByteStride = stride;
			desc.NumArgumentDescs = 1;
			desc.pArgumentDescs = &argument;
			const HRESULT hr = Device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature));
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12Driver: CreateCommandSignature (draw)", hr, Device.Get());
				signature.Reset();
			}
			return signature.Get();
		}

		void CD3D12Driver::bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer, E_HARDWARE_BUFFER_TYPE binding)
		{
			const bool asUAV = (binding == EHBT_COMPUTE);
			const u32 maxSlot = asUAV ? (u32)EMCS_MAX_COMPUTE_UAV_SLOTS : (u32)EMCS_MAX_COMPUTE_SRV_SLOTS;
			if (slot >= maxSlot)
			{
				os::Printer::log("CD3D12Driver::bindComputeBuffer: slot out of range", ELL_ERROR);
				return;
			}

			(asUAV ? ComputeUAV : ComputeSRV)[slot].set(buffer, nullptr);
		}

		void CD3D12Driver::bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice)
		{
			const u32 maxSlot = asUAV ? (u32)EMCS_MAX_COMPUTE_UAV_SLOTS : (u32)EMCS_MAX_COMPUTE_SRV_SLOTS;
			if (slot >= maxSlot)
			{
				os::Printer::log("CD3D12Driver::bindComputeTexture: slot out of range", ELL_ERROR);
				return;
			}
			if (texture && texture->getDriverType() != EDT_DIRECT3D12)
			{
				os::Printer::log("CD3D12Driver::bindComputeTexture: texture is not a D3D12 one", ELL_ERROR);
				return;
			}
			if (asUAV && texture && !texture->isUnorderedAccess())
			{
				os::Printer::log("CD3D12Driver::bindComputeTexture: texture has no UAV - use addUAVTexture()", ELL_ERROR);
				return;
			}

			(asUAV ? ComputeUAV : ComputeSRV)[slot].set(nullptr, texture, mipSlice);
		}

		void CD3D12Driver::dispatchComputeShaderBound(const core::vector3d<u32>& groupCount)
		{
			dispatchBoundResources(groupCount, nullptr, 0);
		}

		void CD3D12Driver::dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset)
		{
			if (!argBuffer)
				return;

			CD3D12HardwareBuffer* args = prepareComputeBuffer(argBuffer);
			if (!args)
			{
				os::Printer::log("CD3D12Driver::dispatchComputeShaderIndirect: args buffer has no device "
					"buffer", ELL_ERROR);
				return;
			}
			if (!(args->getFlags() & EHBF_DRAW_INDIRECT_ARGS))
			{
				os::Printer::log("CD3D12Driver::dispatchComputeShaderIndirect: the args buffer needs "
					"EHBF_DRAW_INDIRECT_ARGS", ELL_ERROR);
				return;
			}
			if (byteOffset % 4 != 0 || byteOffset + sizeof(D3D12_DISPATCH_ARGUMENTS) > args->size())
			{
				os::Printer::log("CD3D12Driver::dispatchComputeShaderIndirect: byteOffset must be a "
					"multiple of 4 and leave room for three u32", ELL_ERROR);
				return;
			}

			dispatchBoundResources(core::vector3d<u32>(1, 1, 1), args, byteOffset);
		}

		bool CD3D12Driver::dispatchRays(const core::vector3d<u32>& size)
		{
			return resolveRayDispatch(size) && dispatchBoundResources(size, nullptr, 0, true);
		}

		bool CD3D12Driver::dispatchBoundResources(const core::vector3d<u32>& groupCount,
			CD3D12HardwareBuffer* indirectArgs, u32 indirectOffset, bool rays)
		{
			followScene();
			// getNativeRenderer() bounds-checks the index itself and returns null for a type that is
			// not a compute material.
			CD3D12MaterialRenderer* renderer = getNativeRenderer(Material.MaterialType);
			if (rays && (!renderer || !renderer->Rays))
				return refuse("dispatchRays", "the material is not one of addRayTracingMaterial()");
			if (!rays && (!renderer || !renderer->CS))
			{
				os::Printer::log("CD3D12Driver::dispatchComputeShaderBound: the active material has no "
					"compute shader", ELL_ERROR);
				return false;
			}
			const bool bindless = renderer->UsesBindless;
			ID3D12PipelineState* pso = rays ? nullptr : getOrCreateComputePSO(renderer->CS.Get(), bindless);
			{
				std::lock_guard<std::mutex> lock(UploadMutex);
				if ((!pso && !rays) || !ResourceOwner->ensureComputeDescriptorHeap(ResourceOwner->Direct))
					return false;
			}
			if (indirectArgs && !ensureCommandSignatures())
				return false;
			if (!indirectArgs && (groupCount.X == 0 || groupCount.Y == 0 || groupCount.Z == 0))
				return false;

			// Pass one, OUTSIDE the upload scope (creating a buffer opens one of its own): every
			// bound buffer brought up to date, every texture checked.
			CD3D12HardwareBuffer* srvBuffers[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			CD3D12Texture* srvTextures[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			CD3D12HardwareBuffer* uavBuffers[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			CD3D12Texture* uavTextures[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};

			u32 traces = 0; // a bit for each slot with a scene
			for (u32 s = 0; s < EMCS_MAX_COMPUTE_SRV_SLOTS; ++s)
			{
				if (renderer->TextureDimensions[s] == D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE)
					traces |= 1u << s;
				else if (ComputeSRV[s].Buffer)
				{
					srvBuffers[s] = prepareComputeBuffer(ComputeSRV[s].Buffer);
					if (!srvBuffers[s] || !srvBuffers[s]->hasShaderResourceView())
					{
						os::Printer::log("CD3D12Driver::dispatchComputeShaderBound: an SRV buffer has no "
							"device buffer", ELL_ERROR);
						return false;
					}
				}
				else if (ComputeSRV[s].Texture)
				{
					CD3D12Texture* texture = static_cast<CD3D12Texture*>(ComputeSRV[s].Texture);
					if (hasMultisampleMismatch(texture, renderer->TextureDimensions[s]))
						warnMultisampleMismatch(texture->getName().getPath());
					else if (texture->hasShaderResourceView())
						srvTextures[s] = texture;
				}
			}
			for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
			{
				if (ComputeUAV[u].Buffer)
				{
					uavBuffers[u] = prepareComputeBuffer(ComputeUAV[u].Buffer);
					if (!uavBuffers[u] || !uavBuffers[u]->hasUnorderedAccessView())
					{
						os::Printer::log("CD3D12Driver::dispatchComputeShaderBound: a UAV buffer has no "
							"device buffer", ELL_ERROR);
						return false;
					}
				}
				else if (ComputeUAV[u].Texture)
				{
					CD3D12Texture* texture = static_cast<CD3D12Texture*>(ComputeUAV[u].Texture);
					if (texture->hasUnorderedAccessView())
						uavTextures[u] = texture;
				}
			}

			if (rays && !areHitGroupsInside(traces, (u32)renderer->Rays->Shaders.HitGroups.size()))
				return false;

			// A deferred context records on its own list, with its frame's descriptors and constants.
			// The immediate driver records on the pending list, ahead of the scene's, so what the scene
			// did with these resources, or a timer it stamped, is submitted first.
			const bool onOwnList = ResourceOwner != this && SceneOpen;
			if (!onOwnList)
			{
				if (TimerSegment == SceneSegment && canSplitScene())
					flushCommandList(false);
				if (traces)
					orderAfterScene(RayUse, false, false);
				for (CD3D12HardwareBuffer* buffer : srvBuffers)
					if (buffer)
						buffer->orderAfterScene(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
				for (CD3D12Texture* texture : srvTextures)
					if (texture)
						texture->orderAfterScene(texture->getSampledState(), texture->getSampledRange());
				for (CD3D12HardwareBuffer* buffer : uavBuffers)
					if (buffer)
						buffer->orderAfterScene(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
				for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
					if (uavTextures[u])
						uavTextures[u]->orderAfterScene(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, uavTextures[u]->getUAVRange(ComputeUAV[u].Mip));
				if (indirectArgs)
					indirectArgs->orderAfterScene(D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
				if (bindless)
					ResourceOwner->orderAfterScene(ResourceOwner->BindlessWrites, ResourceOwner->hasUnreadyBindless(false), false);
			}

			// The compute queue can not resolve, nor name the states that drawing leaves a texture in: the
			// direct queue does that first, or the whole dispatch.
			bool async = !onOwnList && onComputeQueue();
			if (async)
			{
				bool prepare = bindless && ResourceOwner->hasUnreadyBindless(true);
				for (CD3D12Texture* texture : srvTextures)
				{
					async = async && !(texture && texture->getSampleCount() > 1);
					prepare = prepare || (texture && texture->needsTransition(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, texture->getSampledRange()));
				}
				for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
					prepare = prepare || (uavTextures[u] && uavTextures[u]->needsTransition(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, uavTextures[u]->getUAVRange(ComputeUAV[u].Mip)));
				if (async && prepare)
				{
					PendingComputeScope direct(this);
					if (!direct.commandList())
						return false;
					if (bindless)
						ResourceOwner->readyBindless(direct.commandList(), true, false, true);
					for (CD3D12Texture* texture : srvTextures)
						if (texture)
							texture->transitionTo(direct.commandList(), texture->getSampledState(), texture->getSampledRange());
					for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
						if (uavTextures[u])
							uavTextures[u]->transitionTo(direct.commandList(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, uavTextures[u]->getUAVRange(ComputeUAV[u].Mip));
				}
			}

			std::unique_ptr<PendingComputeScope> pending;
			ID3D12GraphicsCommandList* cmdList = nullptr;
			D3D12_CPU_DESCRIPTOR_HANDLE destCPU = {};
			D3D12_GPU_DESCRIPTOR_HANDLE srvTable = {};
			if (onOwnList)
			{
				if (!reserveShaderVisibleSRVDescriptors(Frames[CurrentFrameIndex], ComputeDescriptorsPerDispatch) ||
					(bindless && !prepareBindless(ComputeDescriptorsPerDispatch)))
					return false;
				SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
				destCPU = frame.ShaderVisibleSRVHeapStartCPU;
				destCPU.ptr += static_cast<SIZE_T>(frame.ShaderVisibleSRVNext) * CBVSRVUAVDescriptorSize;
				srvTable = frame.ShaderVisibleSRVHeapStartGPU;
				srvTable.ptr += static_cast<UINT64>(frame.ShaderVisibleSRVNext) * CBVSRVUAVDescriptorSize;
				frame.ShaderVisibleSRVNext += ComputeDescriptorsPerDispatch;
				cmdList = CommandList.Get();
			}
			else
			{
				pending.reset(new PendingComputeScope(this, async));
				if (!pending->allocateDescriptors(destCPU, srvTable, bindless))
					return false;
				cmdList = pending->commandList();
				if (bindless)
				{
					ResourceOwner->readyBindless(cmdList, !async, true, true);
					ResourceOwner->noteBindlessRead(cmdList);
				}
			}

			// States other recordings expect to find these in: restored below on a deferred context's
			// list, which runs later than it is recorded.
			D3D12_RESOURCE_STATES srvBufferStates[EMCS_MAX_COMPUTE_SRV_SLOTS] = {};
			D3D12_RESOURCE_STATES uavBufferStates[EMCS_MAX_COMPUTE_UAV_SLOTS] = {};
			for (u32 s = 0; s < EMCS_MAX_COMPUTE_SRV_SLOTS; ++s)
				if (srvBuffers[s])
					srvBufferStates[s] = srvBuffers[s]->getCurrentState();
			for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
				if (uavBuffers[u])
					uavBufferStates[u] = uavBuffers[u]->getCurrentState();
			const D3D12_RESOURCE_STATES argsState = indirectArgs ? indirectArgs->getCurrentState() : D3D12_RESOURCE_STATE_COMMON;

			D3D12_GPU_DESCRIPTOR_HANDLE uavTable = srvTable;
			uavTable.ptr += static_cast<UINT64>(EMCS_MAX_COMPUTE_SRV_SLOTS) * CBVSRVUAVDescriptorSize;
			D3D12_GPU_DESCRIPTOR_HANDLE cbvTable = uavTable;
			cbvTable.ptr += static_cast<UINT64>(EMCS_MAX_COMPUTE_UAV_SLOTS) * CBVSRVUAVDescriptorSize;

			// SRV slots: state, then descriptor (a null view for an empty slot).
			for (u32 s = 0; s < EMCS_MAX_COMPUTE_SRV_SLOTS; ++s)
			{
				D3D12_CPU_DESCRIPTOR_HANDLE source = ResourceOwner->NullBufferSRV;
				if (srvBuffers[s])
				{
					srvBuffers[s]->transitionTo(cmdList, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
					source = srvBuffers[s]->getShaderResourceView();
				}
				else if (srvTextures[s])
				{
					srvTextures[s]->resolveIfNeeded(cmdList);
					srvTextures[s]->transitionTo(cmdList, async ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE :
						srvTextures[s]->getSampledState(), srvTextures[s]->getSampledRange());
					source = srvTextures[s]->getShaderResourceView();
				}
				else if (s < renderer->TextureDimensions.size() &&
					renderer->TextureDimensions[s] > D3D12_SRV_DIMENSION_BUFFER)
				{
					D3D12_SHADER_RESOURCE_VIEW_DESC nullDesc = makeNullSRVDesc(renderer->TextureDimensions[s]);
					if (renderer->TextureDimensions[s] == D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE)
						nullDesc.RaytracingAccelerationStructure.Location = useRayScene(s, cmdList);
					Device->CreateShaderResourceView(nullptr, &nullDesc, destCPU);
					destCPU.ptr += CBVSRVUAVDescriptorSize;
					continue;
				}
				Device->CopyDescriptorsSimple(1, destCPU, source, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
				destCPU.ptr += CBVSRVUAVDescriptorSize;
			}

			// UAV slots, the append counters along with their buffers.
			for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
			{
				D3D12_CPU_DESCRIPTOR_HANDLE source = ResourceOwner->NullBufferUAV;
				if (uavBuffers[u])
				{
					uavBuffers[u]->transitionTo(cmdList, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
					uavBuffers[u]->transitionCounterTo(cmdList, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
					source = uavBuffers[u]->getUnorderedAccessView();
				}
				else if (uavTextures[u])
				{
					uavTextures[u]->transitionTo(cmdList, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, uavTextures[u]->getUAVRange(ComputeUAV[u].Mip));
					source = uavTextures[u]->getUnorderedAccessView(ComputeUAV[u].Mip);
				}
				else if (u < renderer->UAVTextureDimensions.size() &&
					renderer->UAVTextureDimensions[u] > D3D12_UAV_DIMENSION_BUFFER)
				{
					const D3D12_UNORDERED_ACCESS_VIEW_DESC nullDesc = makeNullUAVDesc(renderer->UAVTextureDimensions[u]);
					Device->CreateUnorderedAccessView(nullptr, nullptr, &nullDesc, destCPU);
					destCPU.ptr += CBVSRVUAVDescriptorSize;
					continue;
				}
				Device->CopyDescriptorsSimple(1, destCPU, source, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
				destCPU.ptr += CBVSRVUAVDescriptorSize;
			}

			if (indirectArgs)
				indirectArgs->transitionTo(cmdList, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);

			cmdList->SetComputeRootSignature((bindless ? ResourceOwner->ComputeBindlessRootSignature : ResourceOwner->ComputeRootSignature).Get());
			ComPtr<ID3D12GraphicsCommandList4> rayList;
			if (!rays)
				cmdList->SetPipelineState(pso);
			else if (SUCCEEDED(cmdList->QueryInterface(IID_PPV_ARGS(&rayList))))
				rayList->SetPipelineState1(renderer->Rays->Object.Get());

			// Same convention as bindDrawState(): ActiveMaterialRendererIndex is set before the
			// callback so getComputeShaderConstantID()/setComputeShaderConstant() (called from
			// OnSetConstants()) know which renderer is active -- and before the CBVs below are
			// filled from the scratch that callback writes.
			ActiveMaterialRendererIndex = Material.MaterialType;
			if (renderer->CallBack)
			{
				renderer->CallBack->OnSetMaterial(Material);
				renderer->CallBack->OnSetConstants(this, renderer->UserData);
			}

			// CBV b0..b7 of space0, the same table allocateUserCBVTable() builds, in this heap. A
			// register the shader does not declare gets a null CBV; the whole table must be valid.
			for (UINT slot = 0; slot < MaxUserShaderCBVSlotsPerStage; ++slot)
			{
				const SD3D12UserShaderCBuffer* match = nullptr;
				for (const SD3D12UserShaderCBuffer& buf : renderer->CSBuffers)
				{
					if (buf.BindPoint == slot && buf.Space == UserShaderRegisterSpace)
					{
						match = &buf;
						break;
					}
				}

				D3D12_CONSTANT_BUFFER_VIEW_DESC cbvDesc = {};
				if (match && match->Size)
				{
					const std::vector<u8>& constants = getConstants(*match);
					const UINT64 alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
					D3D12_GPU_VIRTUAL_ADDRESS va = 0;
					if (onOwnList)
						va = allocateConstant(constants.data(), constants.size());
					else
					{
						ID3D12Resource* ring = nullptr;
						UINT64 offset = 0;
						u8* mapped = nullptr;
						if (allocatePendingUploadLocked((constants.size() + alignment - 1) & ~(alignment - 1), ring, offset, mapped))
						{
							memcpy(mapped, constants.data(), constants.size());
							va = ring->GetGPUVirtualAddress() + offset;
						}
					}
					if (!va)
					{
						os::Printer::log("CD3D12Driver::dispatchComputeShaderBound: no memory for the constants", ELL_ERROR);
						ActiveMaterialRendererIndex = -1;
						return false;
					}
					cbvDesc.BufferLocation = va;
					cbvDesc.SizeInBytes = static_cast<UINT>((constants.size() + alignment - 1) & ~(alignment - 1));
				}
				Device->CreateConstantBufferView(&cbvDesc, destCPU);
				destCPU.ptr += CBVSRVUAVDescriptorSize;
			}

			cmdList->SetComputeRootDescriptorTable(0, srvTable);
			cmdList->SetComputeRootDescriptorTable(1, uavTable);
			cmdList->SetComputeRootDescriptorTable(2, cbvTable);
			if (bindless)
			{
				const SD3D12BindlessTable& table = onOwnList ? BindlessTable :
					(async ? ResourceOwner->Async : ResourceOwner->Direct).Bindless;
				for (UINT kind = 0; kind < BindlessKinds; ++kind)
					cmdList->SetComputeRootDescriptorTable(ComputeBindlessRootSlot + kind, table.GPU[kind]);
			}

			if (indirectArgs)
				cmdList->ExecuteIndirect(DispatchIndirectSignature.Get(), 1, indirectArgs->getResource(),
					indirectOffset, nullptr, 0);
			else if (rayList)
			{
				D3D12_DISPATCH_RAYS_DESC desc = renderer->Rays->Dispatch;
				desc.Width = groupCount.X;
				desc.Height = groupCount.Y;
				desc.Depth = groupCount.Z;
				rayList->DispatchRays(&desc);
			}
			else if (!rays)
				cmdList->Dispatch(groupCount.X, groupCount.Y, groupCount.Z);

			// UAV barriers after the dispatch, so a later dispatch or copy on this list sees the writes
			// whatever state it asks for next; a UAV texture goes back to being sampleable, and this
			// list reaches the queue ahead of the frame list that samples it.
			std::vector<D3D12_RESOURCE_BARRIER> barriers;
			for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
			{
				if (uavBuffers[u])
				{
					barriers.push_back(CD3DX12_RESOURCE_BARRIER::UAV(uavBuffers[u]->getResource()));
					if (uavBuffers[u]->hasCounterResource())
						barriers.push_back(CD3DX12_RESOURCE_BARRIER::UAV(uavBuffers[u]->getCounterResource()));
				}
				else if (uavTextures[u])
					barriers.push_back(CD3DX12_RESOURCE_BARRIER::UAV(uavTextures[u]->getResource()));
			}
			if (!barriers.empty())
				cmdList->ResourceBarrier(static_cast<UINT>(barriers.size()), barriers.data());
			for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
				if (uavTextures[u] && !async) // or the next use on the direct queue does it
					uavTextures[u]->transitionTo(cmdList, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

			if (onOwnList)
			{
				for (u32 s = 0; s < EMCS_MAX_COMPUTE_SRV_SLOTS; ++s)
					if (srvBuffers[s])
						srvBuffers[s]->transitionTo(cmdList, srvBufferStates[s]);
				for (u32 u = 0; u < EMCS_MAX_COMPUTE_UAV_SLOTS; ++u)
					if (uavBuffers[u])
						uavBuffers[u]->transitionTo(cmdList, uavBufferStates[u]);
				if (indirectArgs)
					indirectArgs->transitionTo(cmdList, argsState);
			}
			ActiveMaterialRendererIndex = -1;
			return !rays || rayList;
		}

		void CD3D12Driver::unbindComputeResources()
		{
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_SRV_SLOTS; ++i)
				ComputeSRV[i] = SD3D12ComputeSlot();
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_UAV_SLOTS; ++i)
				ComputeUAV[i] = SD3D12ComputeSlot();
		}

		// Every dispatch here records UAV barriers after itself, so there is no GPU hazard left to
		// order. What remains is the D3D11 meaning of the call: the buffer stops being a UAV, so the
		// next dispatch may read it through an SRV slot.
		void CD3D12Driver::computeBarrier(scene::IComputeBuffer* buffer)
		{
			if (!buffer)
				return;
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_UAV_SLOTS; ++i)
				if (ComputeUAV[i].Buffer == buffer)
					ComputeUAV[i] = SD3D12ComputeSlot();
		}

		void CD3D12Driver::computeBarrierAll()
		{
			for (u32 i = 0; i < EMCS_MAX_COMPUTE_UAV_SLOTS; ++i)
				ComputeUAV[i] = SD3D12ComputeSlot();
		}

		void CD3D12Driver::copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset,
			scene::IComputeBuffer* appendBuffer)
		{
			if (!dst || !appendBuffer)
				return;

			CD3D12HardwareBuffer* dstHardware = prepareComputeBuffer(dst);
			CD3D12HardwareBuffer* srcHardware = prepareComputeBuffer(appendBuffer);
			if (!dstHardware || !srcHardware)
			{
				os::Printer::log("CD3D12Driver::copyStructureCount: needs a real source and destination "
					"buffer", ELL_ERROR);
				return;
			}
			if (!srcHardware->hasCounterResource())
			{
				os::Printer::log("CD3D12Driver::copyStructureCount: source has no hidden counter - create "
					"it with EHBF_COMPUTE_APPEND/CONSUME", ELL_ERROR);
				return;
			}
			if (dstByteOffset + sizeof(u32) > dstHardware->size())
			{
				os::Printer::log("CD3D12Driver::copyStructureCount: dstByteOffset past the end of dst", ELL_ERROR);
				return;
			}

			srcHardware->orderAfterScene(D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			dstHardware->orderAfterScene(D3D12_RESOURCE_STATE_COPY_DEST);
			// Queue order puts it after every earlier dispatch and before any later reader, no wait.
			PendingComputeScope pending(this, true);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			if (!cmdList)
				return;

			const D3D12_RESOURCE_STATES dstPrevious = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
			srcHardware->transitionCounterTo(cmdList, D3D12_RESOURCE_STATE_COPY_SOURCE);
			dstHardware->transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_DEST);
			cmdList->CopyBufferRegion(dstHardware->getResource(), dstByteOffset,
				srcHardware->getCounterResource(), 0, sizeof(u32));
			// Both back to the resting state every dispatch expects to find them in.
			srcHardware->transitionCounterTo(cmdList, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			dstHardware->transitionTo(cmdList, dstPrevious);
		}

		// Applied at once rather than on the next bind as D3D11 does: recorded on the pending list
		// after every earlier dispatch, so nothing can still be counting into it.
		void CD3D12Driver::resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value)
		{
			if (!appendBuffer)
				return;

			CD3D12HardwareBuffer* hardware = prepareComputeBuffer(appendBuffer);
			if (!hardware)
			{
				os::Printer::log("CD3D12Driver::resetStructureCount: buffer has no device buffer", ELL_WARNING);
				return;
			}
			if (!hardware->hasCounterResource())
			{
				os::Printer::log("CD3D12Driver::resetStructureCount: buffer has no hidden counter - create "
					"it with EHBF_COMPUTE_APPEND/CONSUME", ELL_WARNING);
				return;
			}

			hardware->orderAfterScene(D3D12_RESOURCE_STATE_UNORDERED_ACCESS); // draws may count into it too
			PendingComputeScope pending(this, true);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			ID3D12Resource* source = nullptr;
			UINT64 sourceOffset = 0;
			u8* mapped = nullptr;
			if (!cmdList || !ResourceOwner->allocatePendingUploadLocked(sizeof(value), source, sourceOffset, mapped))
			{
				os::Printer::log("CD3D12Driver::resetStructureCount: pending compute list unavailable", ELL_WARNING);
				return;
			}
			memcpy(mapped, &value, sizeof(value));

			hardware->transitionCounterTo(cmdList, D3D12_RESOURCE_STATE_COPY_DEST);
			cmdList->CopyBufferRegion(hardware->getCounterResource(), 0, source, sourceOffset, sizeof(u32));
			hardware->transitionCounterTo(cmdList, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		}

		bool CD3D12Driver::beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot)
		{
			if (!buffer || slot >= EMCS_MAX_READBACK_SLOTS)
				return false;

			CD3D12HardwareBuffer* hardware = prepareComputeBuffer(buffer);
			if (!hardware)
				return false;
			return hardware->beginAsyncReadback(slot);
		}

		bool CD3D12Driver::tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst,
			u32 bytes, bool wait)
		{
			if (!buffer || slot >= EMCS_MAX_READBACK_SLOTS || !buffer->getHardwareBuffer())
				return false;
			if (buffer->getHardwareBuffer()->getDriverType() != EDT_DIRECT3D12)
				return false;

			// Not prepareComputeBuffer(): a poll must never trigger an upload of a dirty CPU copy.
			CD3D12HardwareBuffer* hardware = static_cast<CD3D12HardwareBuffer*>(buffer->getHardwareBuffer().get());
			return hardware->tryAsyncReadback(slot, dst, bytes, wait);
		}

		void CD3D12Driver::drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
			scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
			scene::IComputeBuffer* argBuffer, u32 byteOffset)
		{
			if (!mb || !instanceBuffer || !argBuffer || !instanceStride || !mb->getVertexDescriptor() || !mb->getVertexBufferCount())
				return;
			if (!isIndexed(mb))
			{
				os::Printer::log("CD3D12Driver::drawMeshBufferInstancedIndirect: an indexed mesh buffer "
					"is required", ELL_ERROR);
				return;
			}
			if (!(argBuffer->getBufferFlags() & EHBF_DRAW_INDIRECT_ARGS) || byteOffset % 4 != 0 ||
				byteOffset + sizeof(D3D12_DRAW_INDEXED_ARGUMENTS) > argBuffer->getBufferSize())
			{
				os::Printer::log("CD3D12Driver::drawMeshBufferInstancedIndirect: the args buffer needs "
					"EHBF_DRAW_INDIRECT_ARGS and five u32 at byteOffset", ELL_ERROR);
				return;
			}

			SIndirectDraw draw;
			draw.Arguments = argBuffer;
			draw.ArgumentOffset = byteOffset;
			draw.ArgumentStride = sizeof(D3D12_DRAW_INDEXED_ARGUMENTS);
			draw.InstanceBuffer = instanceBuffer;
			draw.InstanceStride = instanceStride;
			drawIndirect(mb, draw);
		}

		bool CD3D12Driver::drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw)
		{
			SIndirectDraw resolved = draw;
			return resolveIndirectDraw(mb, resolved) && drawIndirect(mb, resolved);
		}

		bool CD3D12Driver::drawIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw)
		{
			followScene();
			if (!SceneOpen)
				return false; // bindDrawState() would only warn; the command list is not recording

			// What the GPU reads in this draw. One buffer may have several of the roles.
			struct { scene::IComputeBuffer* Source; D3D12_RESOURCE_STATES State; CD3D12HardwareBuffer* Hardware; } reads[] = {
				{ draw.Arguments, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, nullptr },
				{ draw.Count, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, nullptr },
				{ draw.InstanceBuffer, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, nullptr } };
			for (auto& read : reads)
				if (read.Source && !(read.Hardware = prepareComputeBuffer(read.Source)))
					return refuse(mb ? "drawMeshBufferIndirect" : "dispatchMeshIndirect", "a compute buffer has no device buffer");
			ID3D12CommandSignature* const signature = getDrawSignature(!mb ? D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH_MESH :
				isIndexed(mb) ? D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED : D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, draw.ArgumentStride);
			if (!signature)
				return false;

			D3D12_VERTEX_BUFFER_VIEW instances = {};
			if (draw.InstanceBuffer)
			{
				instances.BufferLocation = reads[2].Hardware->getResource()->GetGPUVirtualAddress();
				instances.SizeInBytes = reads[2].Hardware->size();
				instances.StrideInBytes = draw.InstanceStride;
			}
			if (!(mb ? bindMeshBuffer(mb, draw.InstanceBuffer ? &instances : nullptr) : bindMeshDispatch()))
				return false;

			// Compute-written buffers step into their read state for this draw and are put
			// straight back, so their tracked resting state stays true for the dispatches recorded
			// on the upload list (which the GPU runs ahead of this frame's list).
			for (auto& read : reads)
			{
				D3D12_RESOURCE_STATES state = getGraphicsReadState(read.Source, Material);
				for (const auto& other : reads)
					if (other.Hardware == read.Hardware)
						state |= other.State;
				if (read.Hardware)
					read.Hardware->transitionTo(CommandList.Get(), state);
			}
			{
				const SPredicatedDraw predicated(*this);
				CommandList->ExecuteIndirect(signature, draw.MaxDrawCount, reads[0].Hardware->getResource(), draw.ArgumentOffset,
					draw.Count ? reads[1].Hardware->getResource() : nullptr, draw.CountOffset);
			}
			for (auto& read : reads)
				if (read.Hardware)
					read.Hardware->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			return true;
		}

		// ================================ Phase 2 : textures ================================

		// Le verrou est pris ici et relache par le destructeur : tout le bloc
		// Reset()/enregistrement/Close()/Execute()/attente est donc atomique vis-a-vis des autres
		// threads qui uploadent (voir le commentaire sur UploadScope dans CD3D12Driver.h).
		CD3D12Driver::UploadScope::UploadScope(CD3D12Driver* driver, u32 site)
			: Driver(driver)
			, Lock(driver->UploadMutex, std::defer_lock)
			, CmdList(nullptr)
			, Site(site)
		{
			profile::lockTimed(Lock);
			CmdList = driver->beginUpload();
		}

		CD3D12Driver::UploadScope::~UploadScope()
		{
			// Filet de securite pour les appelants qui sortent en plein enregistrement (echec de
			// CreateCommittedResource au milieu d'un upload de volume, par exemple) : sans ca,
			// UploadInProgress resterait vrai et tous les uploads suivants du driver echoueraient.
			// endUploadAndWait() est un no-op si l'appelant a deja appele endAndWait().
			endAndWait();
		}

		void CD3D12Driver::UploadScope::endAndWait()
		{
			if (!CmdList)
				return;
			Driver->endUploadAndWait(Site);
			CmdList = nullptr;
		}

		CD3D12Driver::StateRecorder::StateRecorder(CD3D12Driver* driver)
			: Driver(driver), List(nullptr)
		{
			if (driver->SceneOpen)
			{
				driver->followScene();
				List = driver->CommandList.Get();
				return;
			}
			Scope = std::make_unique<PendingComputeScope>(driver);
			List = Scope->commandList();
		}

		void CD3D12Driver::StateRecorder::keep(ComPtr<ID3D12Resource> resource)
		{
			if (Scope)
				Scope->keep(std::move(resource));
			else
				Driver->Frames[Driver->CurrentFrameIndex].Keep.push_back(resource);
		}

		bool CD3D12Driver::StateRecorder::allocateUpload(UINT64 bytes, ID3D12Resource*& resource, UINT64& offset, u8*& mapped)
		{
			const UINT64 alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
			if (bytes > (1 << 20))
			{
				ComPtr<ID3D12Resource> buffer;
				void* map = nullptr;
				const D3D12_RANGE noRead = { 0, 0 };
				HRESULT hr = createBuffer(Driver->Device.Get(), D3D12_HEAP_TYPE_UPLOAD, bytes, D3D12_RESOURCE_STATE_GENERIC_READ, buffer);
				if (SUCCEEDED(hr))
					hr = buffer->Map(0, &noRead, &map);
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12Driver: upload buffer", hr, Driver->Device.Get());
					return false;
				}
				resource = buffer.Get();
				offset = 0;
				mapped = static_cast<u8*>(map);
				keep(std::move(buffer));
				return true;
			}
			if (Scope)
				return Driver->allocatePendingUploadLocked(bytes, resource, offset, mapped);

			SD3D12FrameContext& frame = Driver->Frames[Driver->CurrentFrameIndex];
			offset = (frame.VertexRingOffset + alignment - 1) & ~(alignment - 1);
			if (offset + bytes > frame.VertexRingCapacity)
			{
				if (!Driver->growVertexRing(frame, bytes))
					return false;
				offset = 0;
			}
			resource = frame.VertexRing.Get();
			mapped = static_cast<u8*>(frame.VertexRingMapped) + offset;
			frame.VertexRingOffset = offset + bytes;
			return true;
		}

		void CD3D12Driver::StateRecorder::stamp(CD3D12Texture::SReadbackSlot& readback) const
		{
			readback.OnUploadFence = Scope != nullptr;
			readback.Fence = Scope ? Driver->UploadFence : Driver->Fence;
			readback.Value = Scope ? Driver->ResourceOwner->pendingComputeFenceLocked() : Driver->getRecordingFenceValue();
			readback.Recording = Scope ? nullptr : Driver->Recording;
			readback.Started = true;
		}

		ID3D12GraphicsCommandList* CD3D12Driver::beginUpload()
		{
			if (UploadInProgress)
			{
				os::Printer::log("CD3D12Driver: beginUpload() appele alors qu'un upload est deja en cours"
					" (endUploadAndWait() manquant ?)", ELL_ERROR);
				return nullptr;
			}
			// Compute recorded earlier must reach the queue first; the wait below then covers it too.
			ResourceOwner->flushPendingComputeLocked();
			UploadAllocator->Reset();
			UploadCommandList->Reset(UploadAllocator.Get(), nullptr);
			UploadInProgress = true;
			return UploadCommandList.Get();
		}

		void CD3D12Driver::endUploadAndWait(u32 site)
		{
			if (!UploadInProgress)
				return;

			UploadCommandList->Close();
			ID3D12CommandList* lists[] = { UploadCommandList.Get() };
			waitForAsync();
			DirectQueue->ExecuteCommandLists(1, lists);

			// Synchrone par design (voir commentaire dans le .h) : on attend que ce transfert
			// soit termine avant de continuer, pour garantir que la resource destination est
			// utilisable des le retour de cet appel. Fence dediee (UploadFence, pas Fence) --
			// voir sa declaration dans le .h : partagee entre driver immediat et
			// CD3D12DeferredContext, contrairement a Fence qui reste propre a chaque instance et
			// qu'on ne peut donc pas partager sans risquer une course sur ++FenceValue entre
			// plusieurs contextes qui dessinent en parallele.
			UINT64 value = ++UploadFenceValue;
			DirectQueue->Signal(UploadFence.Get(), value);
			const u64 t0 = profile::on() ? profile::nowNs() : 0;
			if (UploadFence->GetCompletedValue() < value)
			{
				UploadFence->SetEventOnCompletion(value, UploadFenceEvent);
				::WaitForSingleObject(UploadFenceEvent, INFINITE);
			}
			if (t0)
				profile::syncWait(site, profile::nowNs() - t0);
			UploadInProgress = false;
		}

		CD3D12Driver::PendingComputeScope::PendingComputeScope(CD3D12Driver* driver, bool onOpenQueue)
			: Owner(driver->ResourceOwner)
			, Lock(driver->ResourceOwner->UploadMutex, std::defer_lock)
			, CmdList(nullptr)
		{
			profile::lockTimed(Lock);
			if (onOpenQueue && Owner->onComputeQueue())
				Owner->ScopeStream = &Owner->Async;
			else
			{
				Owner->flushStreamLocked(Owner->Async); // recorded before what comes here
				Owner->ScopeStream = &Owner->Direct;
			}
			CmdList = Owner->beginPendingComputeLocked(*Owner->ScopeStream);
		}

		CD3D12Driver::PendingComputeScope::~PendingComputeScope()
		{
			SD3D12ComputeStream& stream = *Owner->ScopeStream;
			if (stream.Keeps[stream.Current].Bytes >= PendingKeepFlushBytes)
				Owner->flushStreamLocked(stream);
		}

		void CD3D12Driver::PendingComputeScope::keep(ComPtr<ID3D12Resource> resource)
		{
			Owner->keepForPendingLocked(*Owner->ScopeStream, std::move(resource));
		}

		bool CD3D12Driver::PendingComputeScope::allocateDescriptors(D3D12_CPU_DESCRIPTOR_HANDLE& cpu,
			D3D12_GPU_DESCRIPTOR_HANDLE& gpu, bool bindless)
		{
			if (!CmdList || !Owner->allocatePendingDescriptorsLocked(*Owner->ScopeStream, cpu, gpu, bindless))
				return false;
			CmdList = Owner->beginPendingComputeLocked(*Owner->ScopeStream);
			if (!CmdList)
				return false;
			ID3D12DescriptorHeap* heaps[] = { Owner->ScopeStream->Heap.Get() };
			CmdList->SetDescriptorHeaps(1, heaps);
			return true;
		}

		bool CD3D12Driver::allocatePendingDescriptorsLocked(SD3D12ComputeStream& s, D3D12_CPU_DESCRIPTOR_HANDLE& cpu, D3D12_GPU_DESCRIPTOR_HANDLE& gpu,
			bool bindless)
		{
			if (!ensureComputeDescriptorHeap(s) || (bindless && !prepareStreamBindlessLocked(s)))
				return false;
			// A block of the dedicated heap, reused only once its last reader has completed.
			if (s.NextDescriptor + ComputeDescriptorsPerDispatch > ComputeDescriptorsPerDispatch * ComputeDescriptorBlocks)
				s.NextDescriptor = 0;
			const UINT baseSlot = s.NextDescriptor;
			s.NextDescriptor += ComputeDescriptorsPerDispatch;
			const UINT block = baseSlot / ComputeDescriptorsPerDispatch;
			if (s.BlockFence[block] == PendingBlockFence)
				flushStreamLocked(s);
			waitStreamLocked(s, s.BlockFence[block]);
			s.BlockFence[block] = 0;
			if (!beginPendingComputeLocked(s))
				return false;
			s.BlockFence[block] = PendingBlockFence;
			s.Blocks.push_back(block);
			cpu = s.HeapCPU;
			cpu.ptr += static_cast<SIZE_T>(baseSlot) * CBVSRVUAVDescriptorSize;
			gpu = s.HeapGPU;
			gpu.ptr += static_cast<UINT64>(baseSlot) * CBVSRVUAVDescriptorSize;
			return true;
		}

		void CD3D12Driver::keepForPendingLocked(SD3D12ComputeStream& s, ComPtr<ID3D12Resource> resource)
		{
			if (!resource)
				return;
			SPendingKeep& keep = s.Keeps[s.Current];
			const D3D12_RESOURCE_DESC desc = resource->GetDesc();
			if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER)
				keep.Bytes += desc.Width;
			keep.Resources.push_back(std::move(resource));
		}

		void CD3D12Driver::releasePendingKeepsLocked(SD3D12ComputeStream& s)
		{
			UINT64 inFlight = 0;
			for (UINT i = 0; i < PendingComputeAllocatorCount; ++i)
				inFlight += s.Keeps[i].Bytes;
			// Oldest first: the slot after the current one was submitted the longest ago.
			for (UINT i = 1; i <= PendingComputeAllocatorCount; ++i)
			{
				const UINT slot = (s.Current + i) % PendingComputeAllocatorCount;
				SPendingKeep& keep = s.Keeps[slot];
				if (keep.Resources.empty() || (s.Open && slot == s.Current))
					continue;
				if (inFlight > PendingKeepMaxBytes)
					waitStreamLocked(s, s.AllocatorFence[slot]);
				if (s.Fence->GetCompletedValue() < s.AllocatorFence[slot])
					continue;
				inFlight -= keep.Bytes;
				keep.Resources.clear();
				keep.Bytes = 0;
			}
		}

		void CD3D12Driver::noteUse(SD3D12SceneUse& use, ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES state, bool transition)
		{
			const D3D12_RESOURCE_STATES writeStates = D3D12_RESOURCE_STATE_RENDER_TARGET | D3D12_RESOURCE_STATE_DEPTH_WRITE |
				D3D12_RESOURCE_STATE_UNORDERED_ACCESS | D3D12_RESOURCE_STATE_STREAM_OUT |
				D3D12_RESOURCE_STATE_COPY_DEST | D3D12_RESOURCE_STATE_RESOLVE_DEST;
			const bool writes = transition || (state & writeStates);
			if (Async.List && list == Async.List.Get())
			{
				use.AsyncUsed = ComputeFenceValue + 1;
				if (writes)
					use.AsyncWritten = use.AsyncUsed;
				if (writes && use.Indexed)
					BindlessWrites.AsyncUsed = BindlessWrites.AsyncWritten = use.AsyncUsed;
				return;
			}
			const bool scene = SceneOpen && list == CommandList.Get();
			if (scene)
			{
				use.Used = SceneSegment;
				if (writes)
					use.Written = SceneSegment;
				if (writes && use.Indexed)
					BindlessWrites.Used = BindlessWrites.Written = SceneSegment;
			}
			// A deferred context's list waits for all of the compute queue when it is executed.
			if (!scene && list != Direct.List.Get() && list != UploadCommandList.Get())
				return;
			if (use.AsyncUsed)
				wantAsync(writes ? use.AsyncUsed : use.AsyncWritten);
			if (writes && use.Indexed && BindlessReads.AsyncUsed)
				wantAsync(BindlessReads.AsyncUsed);
		}

		void CD3D12Driver::orderAfterScene(const SD3D12SceneUse& use, bool changesState, bool writes)
		{
			// A bindless draw may have read it.
			const bool read = use.Indexed && BindlessReads.Used == SceneSegment;
			if ((use.Used != SceneSegment && !read) || !canSplitScene())
				return;
			if (writes || changesState || use.Written == SceneSegment)
				flushCommandList(false);
		}

		void CD3D12Driver::addOutput(CD3D12Texture* texture, const SSubresourceRange& range, D3D12_RESOURCE_STATES state)
		{
			if (!texture || OutputCount >= Outputs.size())
				return;
			texture->grab();
			Outputs[OutputCount++] = { texture, range, state };
		}

		void CD3D12Driver::clearOutputs()
		{
			while (OutputCount)
				Outputs[--OutputCount].Texture->drop();
		}

		bool CD3D12Driver::isBoundForOutput(const CD3D12Texture* texture, const SSubresourceRange& range) const
		{
			const auto overlaps = [&](const CD3D12Texture* output, const SSubresourceRange& part)
			{
				return texture->getOwner() == output->getOwner() && texture->getOwnerRange(range).overlaps(output->getOwnerRange(part));
			};
			for (u32 i = 0; i < OutputCount; ++i)
				if (!(Outputs[i].State & D3D12_RESOURCE_STATE_DEPTH_READ) && Outputs[i].Range.FirstPlane == 0 &&
					overlaps(Outputs[i].Texture, Outputs[i].Range))
					return true;
			for (u32 i = CurrentRTVCount; i < MaxPixelUAVSlots; ++i)
				if (PixelUAV[i].Texture && overlaps(static_cast<CD3D12Texture*>(PixelUAV[i].Texture), SSubresourceRange()))
					return true;
			return false;
		}

		void CD3D12Driver::prepareOutputs()
		{
			for (u32 i = 0; i < OutputCount; ++i)
				Outputs[i].Texture->transitionTo(CommandList.Get(), Outputs[i].State, Outputs[i].Range);
			for (u32 i = 0; i < StreamOutputCount; ++i)
				StreamOutputBuffers[i]->transitionTo(CommandList.Get(), D3D12_RESOURCE_STATE_STREAM_OUT);
		}

		ID3D12GraphicsCommandList* CD3D12Driver::beginPendingComputeLocked(SD3D12ComputeStream& s)
		{
			if (s.Open)
				return s.List.Get();
			if (!Device || !s.Queue || !s.Fence)
				return nullptr;

			const UINT slot = s.Current;
			ComPtr<ID3D12CommandAllocator>& allocator = s.Allocators[slot];
			if (!allocator)
			{
				HRESULT hr = Device->CreateCommandAllocator(s.Type, IID_PPV_ARGS(&allocator));
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12Driver: CreateCommandAllocator (pending compute)", hr, Device.Get());
					allocator.Reset();
					return nullptr;
				}
			}
			waitStreamLocked(s, s.AllocatorFence[slot]);
			releasePendingKeepsLocked(s);
			allocator->Reset();
			s.Uploads[slot].Used = 0;

			if (!s.List)
			{
				HRESULT hr = Device->CreateCommandList(0, s.Type, allocator.Get(), nullptr,
					IID_PPV_ARGS(&s.List));
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12Driver: CreateCommandList (pending compute)", hr, Device.Get());
					s.List.Reset();
					return nullptr;
				}
			}
			else if (FAILED(s.List->Reset(allocator.Get(), nullptr)))
				return nullptr;

			s.Open = true;
			if (&s == &Async)
			{
				AsyncRecorded = *s.FenceValue + 1;
				return s.List.Get();
			}
			if (profile::on())
			{
				ProfComputeOpenPair = ProfComputeNone;
				drainProfComputePairsLocked();
				if (ensureProfComputeResources() && ProfComputePairFence[ProfComputeNext] == 0)
				{
					ProfComputeOpenPair = ProfComputeNext;
					s.List->EndQuery(ProfComputeQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, ProfComputeOpenPair * 2);
				}
				else
					profile::add(profile::Counters.ComputeGpuUntimed, 1);
			}
			if (StatsComputeRing != StatisticsNone && StatsComputePieces[StatsComputeRing] < StatisticsPieces)
			{
				StatsComputeOpen = statisticsIndex(StatsComputeRing, StatisticsPieces + StatsComputePieces[StatsComputeRing]++);
				s.List->BeginQuery(StatsQueryHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, StatsComputeOpen);
			}
			return s.List.Get();
		}

		bool CD3D12Driver::ensureProfComputeResources()
		{
			if (ProfComputeQueryHeap)
				return true;
			if (ProfComputeFailed || !Device || !GpuTimerFrequency)
				return false;
			ProfComputeFailed = true;
			D3D12_QUERY_HEAP_DESC heapDesc = {};
			heapDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
			heapDesc.Count = ProfComputePairs * 2;
			ComPtr<ID3D12QueryHeap> heap;
			if (FAILED(Device->CreateQueryHeap(&heapDesc, IID_PPV_ARGS(&heap))))
				return false;
			D3D12_HEAP_PROPERTIES props = {};
			props.Type = D3D12_HEAP_TYPE_READBACK;
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = static_cast<UINT64>(ProfComputePairs) * 2 * sizeof(UINT64);
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc = { 1, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ComPtr<ID3D12Resource> readback;
			void* mapped = nullptr;
			if (FAILED(Device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))
				|| FAILED(readback->Map(0, nullptr, &mapped)))
				return false;
			ProfComputeReadback = readback;
			ProfComputeReadbackMapped = mapped;
			ProfComputeQueryHeap = heap;
			ProfComputeFailed = false;
			return true;
		}

		void CD3D12Driver::drainProfComputePairsLocked()
		{
			if (!ProfComputeReadbackMapped || !UploadFence || !GpuTimerFrequency)
				return;
			const UINT64 done = UploadFence->GetCompletedValue();
			const UINT64* ticks = static_cast<const UINT64*>(ProfComputeReadbackMapped);
			for (UINT p = 0; p < ProfComputePairs; ++p)
			{
				if (ProfComputePairFence[p] == 0 || ProfComputePairFence[p] > done)
					continue;
				ProfComputePairFence[p] = 0;
				const UINT64 begin = ticks[p * 2];
				const UINT64 end = ticks[p * 2 + 1];
				if (end < begin)
					continue;
				const u64 ns = static_cast<u64>(static_cast<double>(end - begin) * 1e9 / static_cast<double>(GpuTimerFrequency));
				profile::add(profile::Counters.ComputeGpuLists, 1);
				profile::add(profile::Counters.ComputeGpuNs, ns);
				profile::raiseMax(profile::Counters.ComputeGpuMaxNs, ns);
				if (ns > PresentLongNsThreshold)
					profile::add(profile::Counters.ComputeGpuLongLists, 1);
			}
		}

		HRESULT CD3D12Driver::presentProfiled(UINT syncInterval, UINT flags)
		{
			if (!profile::on())
				return SwapChain->Present(syncInterval, flags);
			if (!ProfFrameFence)
				Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&ProfFrameFence));
			bool behind = false;
			UINT64 marker = 0;
			if (ProfFrameFence)
			{
				behind = ProfFrameFenceValue != 0 && ProfFrameFence->GetCompletedValue() < ProfFrameFenceValue;
				marker = ++ProfFrameFenceValue;
				DirectQueue->Signal(ProfFrameFence.Get(), marker);
			}
			const u64 t0 = profile::nowNs();
			const HRESULT presented = SwapChain->Present(syncInterval, flags);
			const u64 dt = profile::nowNs() - t0;
			profile::add(profile::Counters.PresentCalls, 1);
			profile::add(profile::Counters.PresentNs, dt);
			profile::raiseMax(profile::Counters.PresentMaxNs, dt);
			if (dt <= PresentLongNsThreshold)
				return presented;
			profile::add(profile::Counters.PresentLong, 1);
			profile::add(profile::Counters.PresentLongNs, dt);
			if (behind)
			{
				profile::add(profile::Counters.PresentLongGpuBehind, 1);
				profile::add(profile::Counters.PresentLongGpuBehindNs, dt);
			}
			if (marker && ProfFrameFence->GetCompletedValue() >= marker)
			{
				profile::add(profile::Counters.PresentLongGpuDone, 1);
				profile::add(profile::Counters.PresentLongGpuDoneNs, dt);
			}
			return presented;
		}

		void CD3D12Driver::flushStreamLocked(SD3D12ComputeStream& s)
		{
			if (!s.Open)
				return;
			s.Open = false;
			if (&s == &Async)
				flushStreamLocked(Direct);

			if (StatsComputeOpen != StatisticsNone)
			{
				s.List->EndQuery(StatsQueryHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, StatsComputeOpen);
				s.List->ResolveQueryData(StatsQueryHeap.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, StatsComputeOpen, 1,
					StatsReadback.Get(), static_cast<UINT64>(StatsComputeOpen) * sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
				StatsComputeOpen = StatisticsNone;
			}

			const UINT profPair = ProfComputeOpenPair;
			ProfComputeOpenPair = ProfComputeNone;
			if (profPair != ProfComputeNone)
			{
				s.List->EndQuery(ProfComputeQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, profPair * 2 + 1);
				s.List->ResolveQueryData(ProfComputeQueryHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, profPair * 2, 2,
					ProfComputeReadback.Get(), static_cast<UINT64>(profPair) * 2 * sizeof(UINT64));
			}

			if (FAILED(s.List->Close()))
			{
				os::Printer::log("CD3D12Driver: pending compute list failed to close, its work is dropped", ELL_ERROR);
				for (UINT block : s.Blocks)
					s.BlockFence[block] = 0;
				s.Blocks.clear();
				return;
			}
			if (&s == &Async)
			{
				// Behind everything the direct queue has, which may be what this list reads or overwrites.
				DirectQueue->Signal(OrderFence.Get(), ++OrderFenceValue);
				s.Queue->Wait(OrderFence.Get(), OrderFenceValue);
			}
			else
				waitForAsync();
			ID3D12CommandList* lists[] = { s.List.Get() };
			s.Queue->ExecuteCommandLists(1, lists);
			if (profile::on())
				profile::add(profile::Counters.PendingFlushes, 1);

			const UINT64 value = *s.FenceValue + 1;
			s.Queue->Signal(s.Fence, value);
			*s.FenceValue = value;
			if (&s == &Async)
				AsyncSubmitted = value;
			if (profPair != ProfComputeNone)
			{
				ProfComputePairFence[profPair] = value;
				ProfComputeNext = (profPair + 1) % ProfComputePairs;
			}
			s.AllocatorFence[s.Current] = value;
			s.Current = (s.Current + 1) % PendingComputeAllocatorCount;
			for (UINT block : s.Blocks)
				s.BlockFence[block] = value;
			s.Blocks.clear();
		}

		void CD3D12Driver::flushPendingComputeLocked()
		{
			flushStreamLocked(Async);
			flushStreamLocked(Direct);
		}

		bool CD3D12Driver::allocatePendingUploadLocked(UINT64 size, ID3D12Resource*& resource, UINT64& offset,
			u8*& mapped)
		{
			if (ResourceOwner != this)
				return ResourceOwner->allocatePendingUploadLocked(size, resource, offset, mapped);
			SD3D12ComputeStream& s = *ScopeStream;
			if (!s.Open || !Device || size == 0)
				return false;
			SPendingComputeUpload& ring = s.Uploads[s.Current];
			const UINT64 alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
			UINT64 start = (ring.Used + alignment - 1) & ~(alignment - 1);
			if (!ring.Buffer || start + size > ring.Size)
			{
				// The old buffer may still back copies on the open list: retired, not released.
				const UINT64 grown = core::max_(core::max_(ring.Size * 2, size), (UINT64)(1 << 20));
				D3D12_HEAP_PROPERTIES heapProps = {};
				heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
				D3D12_RESOURCE_DESC desc = {};
				desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
				desc.Width = grown;
				desc.Height = 1;
				desc.DepthOrArraySize = 1;
				desc.MipLevels = 1;
				desc.Format = DXGI_FORMAT_UNKNOWN;
				desc.SampleDesc = { 1, 0 };
				desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
				ComPtr<ID3D12Resource> buffer;
				void* map = nullptr;
				D3D12_RANGE noRead = { 0, 0 };
				if (FAILED(Device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer)))
					|| FAILED(buffer->Map(0, &noRead, &map)) || !map)
					return false;
				keepForPendingLocked(s, std::move(ring.Buffer));
				ring.Buffer = buffer;
				ring.Mapped = static_cast<u8*>(map);
				ring.Size = grown;
				start = 0;
			}
			resource = ring.Buffer.Get();
			offset = start;
			mapped = ring.Mapped + start;
			ring.Used = start + size;
			return true;
		}

		bool CD3D12Driver::reachUploadFence(UINT64 value, bool wait, bool async)
		{
			if (ResourceOwner != this)
				return ResourceOwner->reachUploadFence(value, wait, async);
			SD3D12ComputeStream& s = async ? Async : Direct;
			if (!s.Fence)
				return false;
			if (s.Fence->GetCompletedValue() >= value)
				return true;
			{
				std::unique_lock<std::mutex> lock(UploadMutex, std::defer_lock);
				profile::lockTimed(lock);
				if (value > *s.FenceValue)
					flushPendingComputeLocked();
				if (value > *s.FenceValue)
					return false;
			}
			if (s.Fence->GetCompletedValue() >= value)
				return true;
			if (!wait)
				return false;
			// A null event blocks in the call: no shared event, so no lock is needed while waiting.
			const u64 t0 = profile::on() ? profile::nowNs() : 0;
			const bool reached = SUCCEEDED(s.Fence->SetEventOnCompletion(value, nullptr));
			if (t0)
				profile::syncWait(EDSS_ASYNC_WAIT, profile::nowNs() - t0);
			return reached;
		}

		void CD3D12Driver::waitStreamLocked(SD3D12ComputeStream& s, UINT64 value)
		{
			if (value == 0 || !s.Fence || s.Fence->GetCompletedValue() >= value)
				return;
			const u64 t0 = profile::on() ? profile::nowNs() : 0;
			s.Fence->SetEventOnCompletion(value, UploadFenceEvent);
			::WaitForSingleObject(UploadFenceEvent, INFINITE);
			if (t0)
			{
				const u64 dt = profile::nowNs() - t0;
				profile::add(profile::Counters.ComputeFenceWaits, 1);
				profile::add(profile::Counters.ComputeFenceWaitNs, dt);
				profile::addThreadBlocked(dt);
			}
		}

		void CD3D12Driver::flushPendingCompute(bool wait)
		{
			if (ResourceOwner != this)
			{
				ResourceOwner->flushPendingCompute(wait);
				return;
			}
			std::unique_lock<std::mutex> lock(UploadMutex, std::defer_lock);
			profile::lockTimed(lock);
			const bool recorded = Direct.Open;
			flushPendingComputeLocked();
			if (wait && recorded)
				waitUploadFenceLocked(UploadFenceValue);
		}

		// addTexture(name, IImage*) n'est plus surcharge : CNullDriver l'implemente en appelant
		// createDeviceDependentTexture() ci-dessus et en gerant le cache (grab a l'insertion, drop
		// a la sortie) -- c'est aussi ce qui fait qu'un echec de creation remonte desormais en
		// nullptr a l'appelant au lieu d'une texture sans ressource GPU.

		ITexture* CD3D12Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format)
		{
			return addRenderTargetTexture(size, name, format, 1, 0, 1);
		}

		ITexture* CD3D12Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format,
			u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type)
		{
			return CD3D12Driver::addRenderTargetTexture(size, name, format, sampleCount, sampleQuality, arraySlices, type, 1);
		}

		ITexture* CD3D12Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format,
			u32 sampleCount, u32 sampleQuality, u32 arraySlices, E_TEXTURE_TYPE type, u32 mipLevels)
		{
			if (type == ETT_3D && (sampleCount > 1 || format == ECF_D16 || format == ECF_D32 || format == ECF_D24S8 || format == ECF_DF32S8))
			{
				os::Printer::log("CD3D12Driver::addRenderTargetTexture: a volume has a color format and one sample", name, ELL_ERROR);
				return nullptr;
			}
			checkMultisampleArray(sampleCount, arraySlices, name);
			if (!checkRenderTargetFormat(format, sampleCount, mipLevels, name))
				return nullptr;

			CD3D12Texture* texture = new CD3D12Texture(ResourceOwner, size, name, format, true, sampleCount, sampleQuality, arraySlices, false, type, mipLevels);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CD3D12Driver::addRenderTargetTexture: creation de la ressource D3D12 impossible", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			// Meme contrat que CNullDriver::addTexture(size, ...) : le cache prend sa reference
			// (grab), on rend la notre, l'appelant recoit une texture possedee par le driver.
			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		ITexture* CD3D12Driver::addRenderTargetTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap)
		{
			if (multiSamples <= 1)
				return addRenderTargetTexture(size, name, format, 1, 0, 1, ETT_2D, mipmap ? 0 : 1);
			if (!checkMultisampleTexture(format, queryMultisampleLevels(format, multiSamples), name))
				return nullptr;
			CD3D12Texture* texture = new CD3D12Texture(ResourceOwner, size, name, format, true, multiSamples, 0, 1, false, ETT_2D, 1, true);
			if (!texture->hasDeviceResource() || !texture->hasShaderResourceView())
			{
				os::Printer::log("addRenderTargetTexture: could not create the multisampled texture", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}
			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		ITexture* CD3D12Driver::addUAVTexture3D(const core::vector3d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format, u32 mipLevels)
		{
			if (!checkTextureFormat(format, EFU_UNORDERED_ACCESS, name))
				return nullptr;
			CD3D12Texture* texture = new CD3D12Texture(ResourceOwner, size, name, format, mipLevels);
			if (!texture->hasDeviceResource() || !texture->hasUnorderedAccessView())
			{
				os::Printer::log("CD3D12Driver::addUAVTexture3D: creation de la ressource D3D12 impossible", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		ITexture* CD3D12Driver::addUAVTexture(const core::dimension2d<u32>& size,
			const io::path& name, const ECOLOR_FORMAT format)
		{
			if (!checkTextureFormat(format, EFU_UNORDERED_ACCESS, name))
				return nullptr;
			CD3D12Texture* texture = new CD3D12Texture(ResourceOwner, size, name, format, false, 1, 0, 1, true);
			if (!texture->hasDeviceResource() || !texture->hasUnorderedAccessView())
			{
				os::Printer::log("CD3D12Driver::addUAVTexture: creation de la ressource D3D12 impossible", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		ITexture* CD3D12Driver::addTextureArray(const core::array<IImage*>& images, E_TEXTURE_TYPE type, const io::path& name)
		{
			if (images.size() == 0)
			{
				os::Printer::log("CD3D12Driver::addTextureArray: tableau d'images vide", ELL_ERROR);
				return nullptr;
			}
			if (type == ETT_CUBE && images.size() != 6)
			{
				os::Printer::log("CD3D12Driver::addTextureArray: ETT_CUBE necessite exactement 6 images (faces)", ELL_ERROR);
				return nullptr;
			}
			if (type == ETT_CUBE_ARRAY && (images.size() % 6) != 0)
			{
				os::Printer::log("CD3D12Driver::addTextureArray: ETT_CUBE_ARRAY necessite un multiple de 6 images", ELL_ERROR);
				return nullptr;
			}

			CD3D12Texture* texture = new CD3D12Texture(images, ResourceOwner, type, name);
			if (!texture->hasDeviceResource())
			{
				os::Printer::log("CD3D12Driver::addTextureArray: creation de la ressource D3D12 impossible", name, ELL_ERROR);
				texture->drop();
				return nullptr;
			}

			CNullDriver::addTexture(texture);
			texture->drop();
			return texture;
		}

		// removeTexture()/removeAllTextures() sont ceux de CNullDriver (drop sous
		// textureArrayLock). Le drop final n'est PAS une liberation immediate de la ressource
		// GPU : ~CD3D12Texture remet ses ComPtr/slots de heap a la file de retrait fencee du
		// driver (voir retireResource()/drainRetiredResources()), sans quoi liberer une texture
		// encore referencee par une command list en vol retire le device
		// (OBJECT_DELETED_WHILE_STILL_IN_USE).

		// ============================ Phase 6 : contexte differe ============================
		// Voir CD3D12DeferredContext.h/.cpp pour l'implementation elle-meme et le commentaire de
		// tete de CD3D12Driver::createDeferredContext() ci-dessous (h:~548) pour la decision
		// d'architecture (reutilisation de l'IDeferredContext generique).

		IVideoDriver* CD3D12Driver::createDeferredContext()
		{
			CD3D12DeferredContext* deferred = new CD3D12DeferredContext(this);

			// echec de construction (device/queue/allocator/command list) : ne pas rendre un
			// objet a moitie construit dont le premier appel planterait -- meme raisonnement que
			// CD3D11Driver::createDeferredContext() (voir Cd3d11deferredcontext.cpp).
			if (!deferred->getCommandList())
			{
				deferred->drop();
				return nullptr;
			}

			return deferred;
		}

		void CD3D12Driver::executeDeferredContext(IDeferredContext* context)
		{
			if (!context)
			{
				os::Printer::log("CD3D12Driver::executeDeferredContext: contexte nul", ELL_ERROR);
				return;
			}
			context->execute(this);
		}

		// ============================ registre de materiaux ============================
		// Registre unifie IMaterialRenderer (types integres + shaders utilisateur), voir le
		// commentaire sur
		// CD3D12MaterialRenderer/SD3D12MaterialRendererEntry (CD3D12Driver.h). Limitations
		// assumees pour le contenu shader (Option A) : HLSL uniquement, pas de geometry/hull/
		// domain shader, un seul cbuffer par etage (registres fixes b3/b4, voir
		// createRootSignature()), texture/sampler t0/s0 partages entre tous les materiaux.

		// L'enregistrement lui-meme (grab, nom par defaut depuis sBuiltInMaterialTypeNames, index
		// de retour = SMaterial::MaterialType) est celui de CNullDriver ; getMaterialRenderer()/
		// getMaterialRendererCount()/getMaterialRendererName()/setMaterialRendererName() aussi.
		// Ne reste ici que le maintien de NativeRenderers au meme index (voir sa declaration).
		s32 CD3D12Driver::addMaterialRenderer(IMaterialRenderer* renderer, const c8* name)
		{
			const s32 index = CNullDriver::addMaterialRenderer(renderer, name);
			if (index < 0)
				return index;

			// Un renderer "etranger" (pas construit par ce driver) laisse un trou nul : il reste
			// consultable via getMaterialRenderer(), mais getPSOForMaterial() ne peut rien en tirer.
			// Same lock as MaterialRenderers: user shaders register from several threads at once.
			CD3D12MaterialRenderer* const native = dynamic_cast<CD3D12MaterialRenderer*>(renderer);
			{
				std::lock_guard<std::shared_mutex> lck(shaderArrayLock);
				if (NativeRenderers.size() < MaterialRenderers.size())
					NativeRenderers.resize(MaterialRenderers.size(), nullptr);
				NativeRenderers[index] = native;
			}
			// Its pipelines of the earlier runs, ahead of the first draw.
			if (native && native->CS)
				PipelineLibrary.prepareCompute((native->UsesBindless ? ComputeBindlessRootSignature : ComputeRootSignature).Get(), native->CS.Get());
			else if (native && !native->Rays)
			{
				ID3DBlob* const hs = native->DS || native->Mesh ? native->HS.Get() : nullptr;
				PipelineLibrary.prepareGraphics(native->RootSignature.Get(), native->VS.Get(), native->PS.Get(),
					native->GS.Get(), hs, hs ? native->DS.Get() : nullptr);
				if (native->VS2TCoords && native->PS2TCoords)
					PipelineLibrary.prepareGraphics(native->RootSignature.Get(), native->VS2TCoords.Get(), native->PS2TCoords.Get());
			}
			return index;
		}

		bool CD3D12Driver::createBuiltInMaterialRenderers()
		{
			// Ordre = valeurs E_MATERIAL_TYPE (EMaterialTypes.h) : l'index d'enregistrement
			// (addMaterialRenderer() ci-dessus) doit coincider avec le MaterialType, meme
			// convention que CD3D11Driver::createMaterialRenderers()/CNullDriver::addMaterialRenderer().
			// Chaque materiau autre que ceux explicitement geres ci-dessous retombe sur
			// PSMain/BlendMode::None ("solid"), exactement le comportement du switch qu'il
			// remplace (voir buildPSOKeyFromMaterial()/choosePixelShaderForMaterial()).
			static const E_MATERIAL_TYPE order[] =
			{
				EMT_SOLID, EMT_SOLID_2_LAYER, EMT_LIGHTMAP, EMT_LIGHTMAP_ADD, EMT_LIGHTMAP_M2,
				EMT_LIGHTMAP_M4, EMT_LIGHTMAP_LIGHTING, EMT_LIGHTMAP_LIGHTING_M2, EMT_LIGHTMAP_LIGHTING_M4,
				EMT_DETAIL_MAP, EMT_SPHERE_MAP, EMT_REFLECTION_2_LAYER, EMT_TRANSPARENT_ADD_COLOR,
				EMT_TRANSPARENT_ALPHA_CHANNEL, EMT_TRANSPARENT_ALPHA_CHANNEL_REF, EMT_TRANSPARENT_VERTEX_ALPHA,
				EMT_TRANSPARENT_REFLECTION_2_LAYER, EMT_NORMAL_MAP_SOLID, EMT_NORMAL_MAP_TRANSPARENT_ADD_COLOR,
				EMT_NORMAL_MAP_TRANSPARENT_VERTEX_ALPHA, EMT_PARALLAX_MAP_SOLID,
				EMT_PARALLAX_MAP_TRANSPARENT_ADD_COLOR, EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA,
				EMT_ONETEXTURE_BLEND,
			};

			for (size_t i = 0; i < _countof(order); ++i)
			{
				CD3D12MaterialRenderer* renderer = new CD3D12MaterialRenderer();

				// Point d'entree vertex+pixel shader + mode de blend pour ce E_MATERIAL_TYPE — VSMain
				// est le VS commun aux ~18 types a texture unique/UV partagee ; les 6 types normal
				// map/parallax map ci-dessous passent a VSMainTangents
				// (EVT_TANGENTS -- voir son commentaire dans CD3D12DefaultShaders.h). Chaque renderer
				// compile sa propre copie via CD3D12MaterialRenderer::compileBuiltIn()
				// (CD3D12MaterialRenderer.cpp) : meme repartition des responsabilites que
				// CD3D11Driver::createMaterialRenderers()/CD3D11MaterialRenderer (le renderer
				// compile, le driver decide juste quel point d'entree/mode de blend va avec quel type).
				const c8* vsEntryPoint = "VSMain";
				const c8* psEntryPoint = "PSMain";
				// non nuls uniquement pour les 12 types multi-texture ci-dessous —
				// voir CD3D12MaterialRenderer::compileBuiltIn()/VS2TCoords/PS2TCoords.
				const c8* vsEntryPoint2T = nullptr;
				const c8* psEntryPointUV2 = nullptr;
				SPSOKey::EBlendMode blendMode = SPSOKey::EBlendMode::None;
				switch (order[i])
				{
				case EMT_TRANSPARENT_VERTEX_ALPHA:
					psEntryPoint = "PSMainVertexAlpha";
					blendMode = SPSOKey::EBlendMode::AlphaBlend;
					break;
				case EMT_TRANSPARENT_ALPHA_CHANNEL_REF:
					// Alpha-test (clip() a seuil fixe dans PSMainAlphaTest), PAS de blend — meme
					// choix que CD3D9MaterialRenderer_TRANSPARENT_ALPHA_CHANNEL_REF::isTransparent()
					// qui renvoie false (ce materiau n'est pas transparent, juste troue).
					psEntryPoint = "PSMainAlphaTest";
					blendMode = SPSOKey::EBlendMode::None;
					break;
				case EMT_TRANSPARENT_ADD_COLOR:
					blendMode = SPSOKey::EBlendMode::AddColor;
					break;
				case EMT_TRANSPARENT_ALPHA_CHANNEL:
					blendMode = SPSOKey::EBlendMode::AlphaBlend;
					break;
				case EMT_ONETEXTURE_BLEND:
					// Valeur de repli seulement : les vrais facteurs sont par-instance
					// (SMaterial::MaterialTypeParam), voir buildPSOKeyFromMaterial().
					blendMode = SPSOKey::EBlendMode::Custom;
					break;
				// les 12 types multi-texture ci-dessous — meme opaque/blend que leur
				// CD3D11MaterialRenderer_* respectif (CD3D11FixedPipelineRenderer.h) : tous
				// BlendEnable=FALSE sauf EMT_TRANSPARENT_REFLECTION_2_LAYER (SrcAlpha/InvSrcAlpha,
				// meme reglage que EMT_TRANSPARENT_ALPHA_CHANNEL/VERTEX_ALPHA ci-dessus).
				case EMT_SOLID_2_LAYER:
					psEntryPoint = "PSMainSolid2Layer";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainSolid2LayerUV2";
					break;
				case EMT_LIGHTMAP:
					psEntryPoint = "PSMainLightmap";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapUV2";
					break;
				case EMT_LIGHTMAP_ADD:
					psEntryPoint = "PSMainLightmapAdd";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapAddUV2";
					break;
				case EMT_LIGHTMAP_M2:
					psEntryPoint = "PSMainLightmapM2";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapM2UV2";
					break;
				case EMT_LIGHTMAP_M4:
					psEntryPoint = "PSMainLightmapM4";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapM4UV2";
					break;
				case EMT_LIGHTMAP_LIGHTING:
					psEntryPoint = "PSMainLightmapLighting";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapLightingUV2";
					break;
				case EMT_LIGHTMAP_LIGHTING_M2:
					psEntryPoint = "PSMainLightmapLightingM2";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapLightingM2UV2";
					break;
				case EMT_LIGHTMAP_LIGHTING_M4:
					psEntryPoint = "PSMainLightmapLightingM4";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainLightmapLightingM4UV2";
					break;
				case EMT_DETAIL_MAP:
					psEntryPoint = "PSMainDetailMap";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainDetailMapUV2";
					break;
				case EMT_SPHERE_MAP:
					psEntryPoint = "PSMainSphereMap";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainSphereMapUV2";
					break;
				case EMT_REFLECTION_2_LAYER:
					psEntryPoint = "PSMainReflection2Layer";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainReflection2LayerUV2";
					break;
				case EMT_TRANSPARENT_REFLECTION_2_LAYER:
					psEntryPoint = "PSMainTransparentReflection2Layer";
					vsEntryPoint2T = "VSMain2TCoords"; psEntryPointUV2 = "PSMainTransparentReflection2LayerUV2";
					blendMode = SPSOKey::EBlendMode::AlphaBlend;
					break;
				// Normal map/parallax map -- EVT_TANGENTS (VSMainTangents), eclairage
				// par-pixel (voir le commentaire de tete de PSMainNormalMap/PSMainParallaxMap,
				// CD3D12DefaultShaders.h). _TRANSPARENT_ADD_COLOR reutilise la formule "solide"
				// (meme motif que EMT_TRANSPARENT_ADD_COLOR/PSMain plus haut, seul le blend differe) ;
				// _TRANSPARENT_VERTEX_ALPHA a sa propre variante (alpha du vertex, pas de la
				// texture -- meme motif que PSMainVertexAlpha).
				case EMT_NORMAL_MAP_SOLID:
					vsEntryPoint = "VSMainTangents";
					psEntryPoint = "PSMainNormalMap";
					break;
				case EMT_NORMAL_MAP_TRANSPARENT_ADD_COLOR:
					vsEntryPoint = "VSMainTangents";
					psEntryPoint = "PSMainNormalMap";
					blendMode = SPSOKey::EBlendMode::AddColor;
					break;
				case EMT_NORMAL_MAP_TRANSPARENT_VERTEX_ALPHA:
					vsEntryPoint = "VSMainTangents";
					psEntryPoint = "PSMainNormalMapVertexAlpha";
					blendMode = SPSOKey::EBlendMode::AlphaBlend;
					break;
				case EMT_PARALLAX_MAP_SOLID:
					vsEntryPoint = "VSMainTangents";
					psEntryPoint = "PSMainParallaxMap";
					break;
				case EMT_PARALLAX_MAP_TRANSPARENT_ADD_COLOR:
					vsEntryPoint = "VSMainTangents";
					psEntryPoint = "PSMainParallaxMap";
					blendMode = SPSOKey::EBlendMode::AddColor;
					break;
				case EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA:
					vsEntryPoint = "VSMainTangents";
					psEntryPoint = "PSMainParallaxMapVertexAlpha";
					blendMode = SPSOKey::EBlendMode::AlphaBlend;
					break;
				default:
					break;
				}

				if (!renderer->compileBuiltIn(ShaderCache, D3D12DefaultShaderHLSL, vsEntryPoint, psEntryPoint, vsEntryPoint2T, psEntryPointUV2))
				{
					renderer->drop();
					os::Printer::log("CD3D12Driver: compilation d'un material renderer integre a echoue "
						"— createBuiltInMaterialRenderers() a echoue", ELL_ERROR);
					return false;
				}
				renderer->BlendMode = blendMode;
				// D3D11 leaves the alpha factors at ZERO/ZERO except for ALPHA_CHANNEL and TRANSPARENT_REFLECTION_2_LAYER (ONE/ZERO).
				if (blendMode == SPSOKey::EBlendMode::AddColor || order[i] == EMT_TRANSPARENT_VERTEX_ALPHA ||
					order[i] == EMT_NORMAL_MAP_TRANSPARENT_VERTEX_ALPHA || order[i] == EMT_PARALLAX_MAP_TRANSPARENT_VERTEX_ALPHA ||
					order[i] == EMT_ONETEXTURE_BLEND)
				{
					renderer->CustomSrcBlendAlpha = D3D12_BLEND_ZERO;
					renderer->CustomDestBlendAlpha = D3D12_BLEND_ZERO;
				}

				// Root signature de ce materiau. Un type integre ne reflechit aucun cbuffer et n'a
				// qu'un VS+PS, donc buildMaterialRootSignature() calcule ici exactement la meme cle de
				// layout que createRootSignature() : les 24 renderers recoivent le MEME objet, celui
				// pointe par RootSignature (voir getOrCreateRootSignature()).
				if (!buildMaterialRootSignature(renderer))
				{
					renderer->drop();
					os::Printer::log("CD3D12Driver: root signature d'un material renderer integre a echoue "
						"— createBuiltInMaterialRenderers() a echoue", ELL_ERROR);
					return false;
				}

				s32 idx = addMaterialRenderer(renderer, nullptr);
				renderer->drop(); // addMaterialRenderer() a fait un grab()

				if (idx != static_cast<s32>(i))
				{
					os::Printer::log("CD3D12Driver: index de material renderer integre desynchronise "
						"de E_MATERIAL_TYPE — createBuiltInMaterialRenderers() a echoue", ELL_ERROR);
					return false;
				}
			}

			return true;
		}

		//! lit un io::IReadFile en entier dans une core::stringc (source HLSL passee
		//! telle quelle a D3DCompile ensuite, voir registerUserShaderMaterial()). Fichier vide/nul
		//! -> chaine vide (contrat IGPUProgrammingServices : un shader vide pour un etage signifie
		//! "pas de shader pour cet etage", voir vertexShaderProgramFileName/pixelShaderProgramFileName
		//! dans IGPUProgrammingServices.h).
		static bool readShaderSource(io::IReadFile* file, core::stringc& out)
		{
			if (!file)
			{
				out = "";
				return true;
			}
			long size = file->getSize();
			if (size <= 0)
			{
				out = "";
				return true;
			}
			std::vector<char> buffer(static_cast<size_t>(size) + 1, 0);
			file->read(buffer.data(), static_cast<u32>(size));
			buffer[static_cast<size_t>(size)] = 0;
			out = buffer.data();
			return true;
		}

		static bool loadShaderSource(io::IFileSystem* fs, const io::path& filename, core::stringc& out)
		{
			if (filename.size() == 0)
			{
				out = "";
				return true;
			}
			io::IReadFile* file = fs->createAndOpenFile(filename);
			if (!file)
			{
				os::Printer::log("CD3D12Driver: impossible d'ouvrir le fichier shader ",
					filename.c_str(), ELL_ERROR);
				return false;
			}
			bool ok = readShaderSource(file, out);
			file->drop();
			return ok;
		}

		s32 CD3D12Driver::registerUserShaderMaterial(
			const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget,
			const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName,
			E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
			const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
			IVertexDescriptor* vertexTypeOut,
			IShaderConstantSetCallBack* callback, E_MATERIAL_TYPE baseMaterial, s32 userData)
		{
			// Meme pattern que le D3D11 : un shader utilisateur
			// est un CD3D12MaterialRenderer comme les ~24 types integres (voir
			// createBuiltInMaterialRenderers()) — la compilation/reflexion est deleguee a l'objet
			// lui-meme (CD3D12MaterialRenderer::compileFromHLSL(), voir CD3D12MaterialRenderer.cpp),
			// meme repartition des responsabilites que CD3D11Driver::addHighLevelShaderMaterial()/
			// CD3D11MaterialRenderer (le renderer compile+reflechit, le driver orchestre juste la
			// lecture des fichiers/callback/enregistrement).
			CD3D12MaterialRenderer* renderer = new CD3D12MaterialRenderer();
			if (!renderer->compileFromHLSL(vertexShaderProgram, vertexShaderEntryPointName, vsCompileTarget,
				pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
				geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
				hullShaderProgram, hullShaderEntryPointName, hsCompileTarget,
				domainShaderProgram, domainShaderEntryPointName, dsCompileTarget,
				ResourceOwner->ShaderCache, FileSystem, Dxil, queryFeature(EVDF_BINDLESS)))
			{
				renderer->drop();
				return -1;
			}

			// Milestone B : vertexTypeOut ne compte que si un GS a reellement ete fourni/compile —
			// sinon c'est un parametre orphelin (VS+PS seul, pas de stream-output possible).
			if (geometryShaderProgram && geometryShaderProgram[0] && vertexTypeOut)
			{
				vertexTypeOut->grab();
				renderer->StreamOutputVertexType = vertexTypeOut;
			}
			return registerCompiledMaterial(renderer, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addMeshShaderMaterial(const SMeshShaderDesc& desc)
		{
			if (!hasMeshShader("addMeshShaderMaterial"))
				return -1;
			CD3D12MaterialRenderer* renderer = new CD3D12MaterialRenderer();
			if (!desc.Mesh.isUsed() || !desc.Pixel.isUsed())
				refuse("addMeshShaderMaterial", "the mesh and the pixel shader have to be there");
			else if (renderer->compileMeshFromHLSL(desc, ResourceOwner->ShaderCache, FileSystem, Dxil, queryFeature(EVDF_BINDLESS)))
				return registerCompiledMaterial(renderer, desc.Callback, desc.BaseMaterial, desc.UserData);
			renderer->drop();
			return -1;
		}

		s32 CD3D12Driver::addRayTracingMaterial(const SRayTracingDesc& desc)
		{
			if (!resolveRayTracing(desc))
				return -1;
			CD3D12MaterialRenderer* const renderer = new CD3D12MaterialRenderer();
			s32 materialType = -1;
			if (renderer->compileRayTracing(desc, ResourceOwner->ShaderCache, FileSystem, Dxil, queryFeature(EVDF_BINDLESS)) && createRayPipeline(*renderer))
			{
				if (desc.Callback)
					desc.Callback->grab();
				renderer->CallBack = desc.Callback;
				renderer->UserData = desc.UserData;
				materialType = addMaterialRenderer(renderer, nullptr);
			}
			renderer->drop(); // the driver has its own reference
			return materialType;
		}

		s32 CD3D12Driver::registerCompiledMaterial(CD3D12MaterialRenderer* renderer, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, s32 userData)
		{
			// Root signature propre a ce shader, construite a partir de la reflexion que
			// compileFromHLSL() vient de faire (VSBuffers/PSBuffers/GSBuffers/HSBuffers/DSBuffers) :
			// les 7 parametres fixes du driver plus une table CBV par couple (etage, espace de
			// registres) reellement declare — voir buildMaterialRootSignature(). Doit venir APRES la
			// compilation (rien a reflechir avant) et AVANT addMaterialRenderer() : sans elle
			// getPSOForMaterial() ne peut construire aucun PSO, donc le materiau serait enregistre
			// mais indessinable.
			if (!buildMaterialRootSignature(renderer))
			{
				renderer->drop();
				return -1;
			}

			if (callback)
			{
				callback->grab();
				renderer->CallBack = callback;
			}
			renderer->UserData = userData;

			// Un shader utilisateur n'a pas d'etat de blend a lui : il herite de celui de son
			// E_MATERIAL_TYPE de base, comme un CD3D11MaterialRenderer delegue OnSetMaterial() a son
			// BaseRenderer. Sans ca, baseMaterial etait purement et simplement ignore et TOUT shader
			// utilisateur etait rendu opaque quel que soit son type de base — un materiau
			// EMT_TRANSPARENT_ALPHA_CHANNEL dessinait ses quads en opaque (boites noires autour des
			// glyphes RmlUI), un EMT_TRANSPARENT_ADD_COLOR masquait ce qu'il aurait du additionner
			// (lens flares).
			renderer->BaseMaterialType = baseMaterial;
			if (const CD3D12MaterialRenderer* base = getNativeRenderer(baseMaterial))
			{
				renderer->BlendMode = base->BlendMode;
				renderer->CustomSrcBlend = base->CustomSrcBlend;
				renderer->CustomDestBlend = base->CustomDestBlend;
				renderer->CustomSrcBlendAlpha = base->CustomSrcBlendAlpha;
				renderer->CustomDestBlendAlpha = base->CustomDestBlendAlpha;
				renderer->CustomBlendOp = base->CustomBlendOp;
			}

			s32 materialType = addMaterialRenderer(renderer, nullptr);
			renderer->drop(); // addMaterialRenderer() a fait un grab()
			return materialType;
		}

		s32 CD3D12Driver::addHighLevelShaderMaterial(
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
			return registerUserShaderMaterial(vertexShaderProgram, vertexShaderEntryPointName, vsCompileTarget,
				pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
				geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
				nullptr, nullptr, EHST_COUNT, nullptr, nullptr, EDST_COUNT,
				vertexTypeOut, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addHighLevelShaderMaterial(
			const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, const c8* pixelShaderProgram,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
			const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			return registerUserShaderMaterial(vertexShaderProgram, vertexShaderEntryPointName, vsCompileTarget,
				pixelShaderProgram, pixelShaderEntryPointName, psCompileTarget,
				geometryShaderProgram, geometryShaderEntryPointName, gsCompileTarget,
				hullShaderProgram, hullShaderEntryPointName, hsCompileTarget,
				domainShaderProgram, domainShaderEntryPointName, dsCompileTarget,
				vertexTypeOut, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addHighLevelShaderMaterialFromFiles(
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
			core::stringc vsSource, psSource, gsSource;
			if (!loadShaderSource(FileSystem, vertexShaderProgramFileName, vsSource) ||
				!loadShaderSource(FileSystem, pixelShaderProgramFileName, psSource))
				return -1;
			if (geometryShaderProgramFileName.size() != 0 &&
				!loadShaderSource(FileSystem, geometryShaderProgramFileName, gsSource))
				return -1;

			return registerUserShaderMaterial(vsSource.c_str(), vertexShaderEntryPointName, vsCompileTarget,
				psSource.c_str(), pixelShaderEntryPointName, psCompileTarget,
				gsSource.size() != 0 ? gsSource.c_str() : nullptr, geometryShaderEntryPointName, gsCompileTarget,
				nullptr, nullptr, EHST_COUNT, nullptr, nullptr, EDST_COUNT,
				vertexTypeOut, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addHighLevelShaderMaterialFromFiles(
			const io::path& vertexShaderProgramFile, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, const io::path& pixelShaderProgramFile,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			const io::path& geometryShaderProgramFileName, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			const io::path& hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
			const io::path& domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			core::stringc vsSource, psSource, gsSource;
			if (!loadShaderSource(FileSystem, vertexShaderProgramFile, vsSource) ||
				!loadShaderSource(FileSystem, pixelShaderProgramFile, psSource))
				return -1;
			if (geometryShaderProgramFileName.size() != 0 &&
				!loadShaderSource(FileSystem, geometryShaderProgramFileName, gsSource))
				return -1;
			core::stringc hsSource, dsSource;
			if (hullShaderProgram.size() != 0 && !loadShaderSource(FileSystem, hullShaderProgram, hsSource))
				return -1;
			if (domainShaderProgram.size() != 0 && !loadShaderSource(FileSystem, domainShaderProgram, dsSource))
				return -1;

			return registerUserShaderMaterial(vsSource.c_str(), vertexShaderEntryPointName, vsCompileTarget,
				psSource.c_str(), pixelShaderEntryPointName, psCompileTarget,
				gsSource.size() != 0 ? gsSource.c_str() : nullptr, geometryShaderEntryPointName, gsCompileTarget,
				hsSource.size() != 0 ? hsSource.c_str() : nullptr, hullShaderEntryPointName, hsCompileTarget,
				dsSource.size() != 0 ? dsSource.c_str() : nullptr, domainShaderEntryPointName, dsCompileTarget,
				vertexTypeOut, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addHighLevelShaderMaterialFromFiles(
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
			core::stringc vsSource, psSource, gsSource;
			if (!readShaderSource(vertexShaderProgram, vsSource) || !readShaderSource(pixelShaderProgram, psSource))
				return -1;
			if (geometryShaderProgram && !readShaderSource(geometryShaderProgram, gsSource))
				return -1;

			return registerUserShaderMaterial(vsSource.c_str(), vertexShaderEntryPointName, vsCompileTarget,
				psSource.c_str(), pixelShaderEntryPointName, psCompileTarget,
				gsSource.size() != 0 ? gsSource.c_str() : nullptr, geometryShaderEntryPointName, gsCompileTarget,
				nullptr, nullptr, EHST_COUNT, nullptr, nullptr, EDST_COUNT,
				vertexTypeOut, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addHighLevelShaderMaterialFromFiles(
			io::IReadFile* vertexShaderProgram, const c8* vertexShaderEntryPointName,
			E_VERTEX_SHADER_TYPE vsCompileTarget, io::IReadFile* pixelShaderProgram,
			const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
			io::IReadFile* geometryShaderProgram, const c8* geometryShaderEntryPointName,
			E_GEOMETRY_SHADER_TYPE gsCompileTarget,
			io::IReadFile* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
			io::IReadFile* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
			scene::E_PRIMITIVE_TYPE inType, scene::E_PRIMITIVE_TYPE outType,
			u32 verticesOut, IShaderConstantSetCallBack* callback,
			E_MATERIAL_TYPE baseMaterial, IVertexDescriptor* vertexTypeOut,
			s32 userData, E_GPU_SHADING_LANGUAGE shadingLang)
		{
			core::stringc vsSource, psSource, gsSource;
			if (!readShaderSource(vertexShaderProgram, vsSource) || !readShaderSource(pixelShaderProgram, psSource))
				return -1;
			if (geometryShaderProgram && !readShaderSource(geometryShaderProgram, gsSource))
				return -1;
			core::stringc hsSource, dsSource;
			if (hullShaderProgram && !readShaderSource(hullShaderProgram, hsSource))
				return -1;
			if (domainShaderProgram && !readShaderSource(domainShaderProgram, dsSource))
				return -1;

			return registerUserShaderMaterial(vsSource.c_str(), vertexShaderEntryPointName, vsCompileTarget,
				psSource.c_str(), pixelShaderEntryPointName, psCompileTarget,
				gsSource.size() != 0 ? gsSource.c_str() : nullptr, geometryShaderEntryPointName, gsCompileTarget,
				hsSource.size() != 0 ? hsSource.c_str() : nullptr, hullShaderEntryPointName, hsCompileTarget,
				dsSource.size() != 0 ? dsSource.c_str() : nullptr, domainShaderEntryPointName, dsCompileTarget,
				vertexTypeOut, callback, baseMaterial, userData);
		}

		s32 CD3D12Driver::addComputeShader(const c8* computeShaderProgram, const c8* computeShaderEntryPointName,
			E_COMPUTE_SHADER_TYPE csCompileTarget, IShaderConstantSetCallBack* callback, s32 userData)
		{
			// Meme repartition des responsabilites que registerUserShaderMaterial() : le renderer
			// compile+reflechit (CD3D12MaterialRenderer::compileComputeFromHLSL()), le driver
			// orchestre juste callback/enregistrement.
			CD3D12MaterialRenderer* renderer = new CD3D12MaterialRenderer();
			if (!renderer->compileComputeFromHLSL(computeShaderProgram, computeShaderEntryPointName, csCompileTarget, ResourceOwner->ShaderCache, FileSystem, Dxil, queryFeature(EVDF_BINDLESS)))
			{
				renderer->drop();
				return -1;
			}

			if (callback)
			{
				callback->grab();
				renderer->CallBack = callback;
			}
			renderer->UserData = userData;

			s32 materialType = addMaterialRenderer(renderer, nullptr);
			renderer->drop(); // addMaterialRenderer() a fait un grab()
			return materialType;
		}

		s32 CD3D12Driver::addComputeShaderFromFile(const io::path& computeShaderProgramFileName,
			const c8* computeShaderEntryPointName, E_COMPUTE_SHADER_TYPE csCompileTarget,
			IShaderConstantSetCallBack* callback, s32 userData)
		{
			core::stringc csSource;
			if (!loadShaderSource(FileSystem, computeShaderProgramFileName, csSource))
				return -1;

			return addComputeShader(csSource.c_str(), computeShaderEntryPointName, csCompileTarget, callback, userData);
		}

		// --- IMaterialRendererServices : voir bindDrawState() pour quand
		// ActiveMaterialRendererIndex est mis a jour. var.Buffer indexe VSBuffers/PSBuffers (plusieurs
		// cbuffers par etage possibles depuis le passage aux tables space1, voir
		// CD3D12MaterialRenderer::reflectCBuffer()). Un materiau integre a un Native valide mais des
		// VSVariables/PSVariables vides (voir createBuiltInMaterialRenderers()), donc ces methodes
		// echouent proprement (-1/false) sans avoir besoin de les distinguer explicitement d'un
		// shader utilisateur.

		namespace
		{
			//! Un nom de constante introuvable dans la reflexion fait echouer l'ecriture EN SILENCE :
			//! la variable garde 0 cote shader et le rendu est faux sans le moindre message (cas reel :
			//! "STemp" dans Star.hlsl, coordonnee de lecture du degrade de temperature -- a 0 l'etoile
			//! echantillonne le mauvais bout de la rampe et ressort de la mauvaise couleur). On le
			//! signale donc, une fois par nom pour ne pas inonder le log a chaque draw.
			void warnUnknownShaderConstantOnce(const char* stage, const c8* name)
			{
				static std::mutex mutex;
				static std::set<core::stringc> alreadyWarned;

				std::lock_guard<std::mutex> lock(mutex);
				if (!alreadyWarned.insert(core::stringc(name)).second)
					return;

				core::stringc msg = "CD3D12Driver: constante de shader introuvable dans la reflexion (";
				msg += stage;
				msg += ") : \"";
				msg += name;
				msg += "\" -- ecriture ignoree, la variable restera a 0 cote shader";
				os::Printer::log(msg.c_str(), ELL_WARNING);
			}
		}

		s32 CD3D12Driver::getVertexShaderConstantID(const c8* name)
		{
			if (ActiveMaterialRendererIndex < 0 || !name)
				return -1;
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return -1;
			const auto& vars = renderer->VSVariables;
			for (size_t i = 0; i < vars.size(); ++i)
				if (vars[i].Name == name)
					return static_cast<s32>(i);
			warnUnknownShaderConstantOnce("VS", name);
			return -1;
		}

		s32 CD3D12Driver::getPixelShaderConstantID(const c8* name)
		{
			if (ActiveMaterialRendererIndex < 0 || !name)
				return -1;
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return -1;
			const auto& vars = renderer->PSVariables;
			for (size_t i = 0; i < vars.size(); ++i)
				if (vars[i].Name == name)
					return static_cast<s32>(i);
			warnUnknownShaderConstantOnce("PS", name);
			return -1;
		}

		s32 CD3D12Driver::getGeometryShaderConstantID(const c8* name)
		{
			if (ActiveMaterialRendererIndex < 0 || !name)
				return -1;
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return -1;
			const auto& vars = renderer->GSVariables;
			for (size_t i = 0; i < vars.size(); ++i)
				if (vars[i].Name == name)
					return static_cast<s32>(i);
			return -1;
		}

		namespace
		{
			//! Ecrit `count` floats dans le miroir CPU (getConstants()) du cbuffer auquel appartient la
			//! variable `index`, en TRANSPOSANT si c'est un float4x4 column-major (voir
			//! SD3D12UserShaderVariable::TransposeFloats) -- meme regle que
			//! CD3D11MaterialRenderer::setVariable(), dont dependent tous les shaders du moteur.
			//! Factorise les six setters (VS/PS/GS/HS/DS/CS), qui n'avaient que ce corps en commun.
			//! Width-aware sibling of writeUserShaderConstant: the typed one assumes 4-byte elements,
			//! so a 64-bit type set through it would copy only half its bytes.
			bool writeUserShaderConstantRaw(CD3D12Driver& driver, const std::vector<SD3D12UserShaderCBuffer>& buffers,
				const std::vector<SD3D12UserShaderVariable>& vars, s32 index, const void* data, u32 byteCount)
			{
				if (!data || byteCount == 0)
					return false;
				if (index < 0 || static_cast<size_t>(index) >= vars.size())
					return false;
				const SD3D12UserShaderVariable& var = vars[index];
				if (var.Buffer < 0 || static_cast<size_t>(var.Buffer) >= buffers.size())
					return false;
				std::vector<u8>& scratch = driver.getConstants(buffers[var.Buffer]);
				if (var.Offset >= scratch.size())
					return false;

				size_t bytes = byteCount;
				const size_t avail = scratch.size() - var.Offset;
				if (bytes > avail)
					bytes = avail;

				memcpy(scratch.data() + var.Offset, data, bytes);
				return true;
			}

			bool writeUserShaderConstant(CD3D12Driver& driver, const std::vector<SD3D12UserShaderCBuffer>& buffers,
				const std::vector<SD3D12UserShaderVariable>& vars, s32 index, const f32* floats, int count)
			{
				if (!floats || count <= 0)
					return false;
				if (index < 0 || static_cast<size_t>(index) >= vars.size())
					return false;
				const SD3D12UserShaderVariable& var = vars[index];
				if (var.Buffer < 0 || static_cast<size_t>(var.Buffer) >= buffers.size())
					return false;
				std::vector<u8>& scratch = driver.getConstants(buffers[var.Buffer]);
				if (var.Offset >= scratch.size())
					return false;

				size_t bytes = static_cast<size_t>(count) * sizeof(f32);
				const size_t avail = scratch.size() - var.Offset;
				if (bytes > avail)
					bytes = avail;

				if (var.TransposeFloats && count >= var.TransposeFloats && bytes >= sizeof(f32) * var.TransposeFloats)
				{
					// Transposed in a local copy: the caller may use its matrix again. It is a whole
					// core::matrix4 for a float4x3 as well, as on D3D11.
					core::matrix4 m;
					memcpy(m.pointer(), floats, sizeof(f32) * 16);
					const core::matrix4 transposed = m.getTransposed();
					memcpy(scratch.data() + var.Offset, transposed.pointer(), sizeof(f32) * var.TransposeFloats);
					return true;
				}

				memcpy(scratch.data() + var.Offset, floats, bytes);
				return true;
			}
		}

		bool CD3D12Driver::setGeometryShaderConstant(s32 index, const f32* floats, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstant(*this, renderer->GSBuffers, renderer->GSVariables, index, floats, count);
		}

		s32 CD3D12Driver::getHullShaderConstantID(const c8* name)
		{
			if (ActiveMaterialRendererIndex < 0 || !name)
				return -1;
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return -1;
			const auto& vars = renderer->HSVariables;
			for (size_t i = 0; i < vars.size(); ++i)
				if (vars[i].Name == name)
					return static_cast<s32>(i);
			return -1;
		}

		bool CD3D12Driver::setHullShaderConstant(s32 index, const f32* floats, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstant(*this, renderer->HSBuffers, renderer->HSVariables, index, floats, count);
		}

		s32 CD3D12Driver::getDomainShaderConstantID(const c8* name)
		{
			if (ActiveMaterialRendererIndex < 0 || !name)
				return -1;
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return -1;
			const auto& vars = renderer->DSVariables;
			for (size_t i = 0; i < vars.size(); ++i)
				if (vars[i].Name == name)
					return static_cast<s32>(i);
			return -1;
		}

		bool CD3D12Driver::setDomainShaderConstant(s32 index, const f32* floats, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstant(*this, renderer->DSBuffers, renderer->DSVariables, index, floats, count);
		}

		s32 CD3D12Driver::getComputeShaderConstantID(const c8* name)
		{
			if (ActiveMaterialRendererIndex < 0 || !name)
				return -1;
			const CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return -1;
			const auto& vars = renderer->CSVariables;
			for (size_t i = 0; i < vars.size(); ++i)
				if (vars[i].Name == name)
					return static_cast<s32>(i);
			return -1;
		}

		bool CD3D12Driver::setComputeShaderConstant(s32 index, const f32* floats, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstant(*this, renderer->CSBuffers, renderer->CSVariables, index, floats, count);
		}

		bool CD3D12Driver::setVertexShaderConstant(s32 index, const u32* uints, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->VSBuffers, renderer->VSVariables, index, uints, (u32)(count * sizeof(u32)));
		}

		bool CD3D12Driver::setVertexShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->VSBuffers, renderer->VSVariables, index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CD3D12Driver::setVertexShaderConstant(s32 index, const s64* longs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->VSBuffers, renderer->VSVariables, index, longs, (u32)(count * sizeof(s64)));
		}

		bool CD3D12Driver::setVertexShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->VSBuffers, renderer->VSVariables, index, ulongs, (u32)(count * sizeof(u64)));
		}

		bool CD3D12Driver::setPixelShaderConstant(s32 index, const u32* uints, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->PSBuffers, renderer->PSVariables, index, uints, (u32)(count * sizeof(u32)));
		}

		bool CD3D12Driver::setPixelShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->PSBuffers, renderer->PSVariables, index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CD3D12Driver::setPixelShaderConstant(s32 index, const s64* longs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->PSBuffers, renderer->PSVariables, index, longs, (u32)(count * sizeof(s64)));
		}

		bool CD3D12Driver::setPixelShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->PSBuffers, renderer->PSVariables, index, ulongs, (u32)(count * sizeof(u64)));
		}

		bool CD3D12Driver::setGeometryShaderConstant(s32 index, const u32* uints, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->GSBuffers, renderer->GSVariables, index, uints, (u32)(count * sizeof(u32)));
		}

		bool CD3D12Driver::setGeometryShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->GSBuffers, renderer->GSVariables, index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CD3D12Driver::setGeometryShaderConstant(s32 index, const s64* longs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->GSBuffers, renderer->GSVariables, index, longs, (u32)(count * sizeof(s64)));
		}

		bool CD3D12Driver::setGeometryShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->GSBuffers, renderer->GSVariables, index, ulongs, (u32)(count * sizeof(u64)));
		}

		bool CD3D12Driver::setHullShaderConstant(s32 index, const u32* uints, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->HSBuffers, renderer->HSVariables, index, uints, (u32)(count * sizeof(u32)));
		}

		bool CD3D12Driver::setHullShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->HSBuffers, renderer->HSVariables, index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CD3D12Driver::setHullShaderConstant(s32 index, const s64* longs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->HSBuffers, renderer->HSVariables, index, longs, (u32)(count * sizeof(s64)));
		}

		bool CD3D12Driver::setHullShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->HSBuffers, renderer->HSVariables, index, ulongs, (u32)(count * sizeof(u64)));
		}

		bool CD3D12Driver::setDomainShaderConstant(s32 index, const u32* uints, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->DSBuffers, renderer->DSVariables, index, uints, (u32)(count * sizeof(u32)));
		}

		bool CD3D12Driver::setDomainShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->DSBuffers, renderer->DSVariables, index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CD3D12Driver::setDomainShaderConstant(s32 index, const s64* longs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->DSBuffers, renderer->DSVariables, index, longs, (u32)(count * sizeof(s64)));
		}

		bool CD3D12Driver::setDomainShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->DSBuffers, renderer->DSVariables, index, ulongs, (u32)(count * sizeof(u64)));
		}

		bool CD3D12Driver::setComputeShaderConstant(s32 index, const u32* uints, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->CSBuffers, renderer->CSVariables, index, uints, (u32)(count * sizeof(u32)));
		}

		bool CD3D12Driver::setComputeShaderConstant(s32 index, const f64* doubles, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->CSBuffers, renderer->CSVariables, index, doubles, (u32)(count * sizeof(f64)));
		}

		bool CD3D12Driver::setComputeShaderConstant(s32 index, const s64* longs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->CSBuffers, renderer->CSVariables, index, longs, (u32)(count * sizeof(s64)));
		}

		bool CD3D12Driver::setComputeShaderConstant(s32 index, const u64* ulongs, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstantRaw(*this, renderer->CSBuffers, renderer->CSVariables, index, ulongs, (u32)(count * sizeof(u64)));
		}

		bool CD3D12Driver::setComputeShaderConstant(s32 index, const s32* ints, int count)
		{
			return setComputeShaderConstant(index, reinterpret_cast<const f32*>(ints), count);
		}

		bool CD3D12Driver::setGeometryShaderConstant(s32 index, const s32* ints, int count)
		{
			return setGeometryShaderConstant(index, reinterpret_cast<const f32*>(ints), count);
		}

		bool CD3D12Driver::setHullShaderConstant(s32 index, const s32* ints, int count)
		{
			return setHullShaderConstant(index, reinterpret_cast<const f32*>(ints), count);
		}

		bool CD3D12Driver::setDomainShaderConstant(s32 index, const s32* ints, int count)
		{
			return setDomainShaderConstant(index, reinterpret_cast<const f32*>(ints), count);
		}

		// Note : les implementations ci-dessous tronquent silencieusement (au lieu de deborder)
		// si le shader declare une variable plus petite que ce que l'appelant fournit — meme
		// esprit defensif que le reste de ce driver (ex. allocateConstant() qui log plutot que
		// planter quand l'anneau est plein).

		bool CD3D12Driver::setVertexShaderConstant(s32 index, const f32* floats, int count)
		{
			if (ActiveMaterialRendererIndex < 0)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstant(*this, renderer->VSBuffers, renderer->VSVariables, index, floats, count);
		}

		bool CD3D12Driver::setVertexShaderConstant(s32 index, const s32* ints, int count)
		{
			return setVertexShaderConstant(index, reinterpret_cast<const f32*>(ints), count);
		}

		bool CD3D12Driver::setPixelShaderConstant(s32 index, const f32* floats, int count)
		{
			if (ActiveMaterialRendererIndex < 0 || !floats)
				return false;
			CD3D12MaterialRenderer* renderer = getNativeRenderer(ActiveMaterialRendererIndex);
			if (!renderer)
				return false;
			return writeUserShaderConstant(*this, renderer->PSBuffers, renderer->PSVariables, index, floats, count);
		}

		bool CD3D12Driver::setPixelShaderConstant(s32 index, const s32* ints, int count)
		{
			return setPixelShaderConstant(index, reinterpret_cast<const f32*>(ints), count);
		}

		void CD3D12Driver::setVertexShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CD3D12Driver::setVertexShaderConstant(register): shaders assembleur non "
				"supportes, utiliser la variante par nom (HLSL)", ELL_ERROR);
		}

		void CD3D12Driver::setPixelShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CD3D12Driver::setPixelShaderConstant(register): shaders assembleur non "
				"supportes, utiliser la variante par nom (HLSL)", ELL_ERROR);
		}

		void CD3D12Driver::setGeometryShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CD3D12Driver::setGeometryShaderConstant(register): shaders assembleur non "
				"supportes, utiliser la variante par nom (HLSL)", ELL_ERROR);
		}

		void CD3D12Driver::setHullShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CD3D12Driver::setHullShaderConstant(register): shaders assembleur non "
				"supportes, utiliser la variante par nom (HLSL)", ELL_ERROR);
		}

		void CD3D12Driver::setDomainShaderConstant(const f32* data, s32 startRegister, s32 constantAmount)
		{
			os::Printer::log("CD3D12Driver::setDomainShaderConstant(register): shaders assembleur non "
				"supportes, utiliser la variante par nom (HLSL)", ELL_ERROR);
		}

	} // end namespace video
} // end namespace irr

namespace irr
{
	namespace video
	{
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_
		//! Cree le driver D3D12 natif (distinct de createDirectX11On12Driver() = interop 11-on-12).
		IVideoDriver* createDirectX12Driver(const irr::SIrrlichtCreationParameters& params,
			io::IFileSystem* io, HWND window)
		{
			CD3D12Driver* driver = new CD3D12Driver(params, io, window);
			if (!driver->initDriver(window))
			{
				driver->drop();
				driver = nullptr;
			}
			return driver;
		}
#endif
	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
