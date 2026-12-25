// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_VIDEO_DIRECTX_12_H_INCLUDED__
#define __C_VIDEO_DIRECTX_12_H_INCLUDED__
#include "os.h"
#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <vector>
#include <deque>
#include <array>
#include <mutex>
#include <functional>
#include <cstring>
#include <unordered_map>
#include <map>
#include <set>
#include <utility>
#include <memory>

#include "CNullDriver.h"
#include "SIrrCreationParameters.h"
#include "CDisplayHDRInfo.h"
#include "CDXGIFrameLatency.h"
#include "IMaterialRendererServices.h"
#include "IMaterialRenderer.h"
#include "IShaderConstantSetCallBack.h"
#include "IVertexBuffer.h"
#include "IIndexBuffer.h"
#include "CD3D12HardwareBuffer.h"
#include "CD3D12Texture.h"
#include "CD3D12PSOCache.h"
#include "CD3D12PipelineLibrary.h"
#include "CD3D12MaterialRenderer.h"
#include "CD3D12DefaultShaders.h"
#include "SMaterial.h"
#include "IDeferredContext.h"

// CD3DX12_* helpers shared with CD3D11On12Driver (interop) -- see CD3D12Helpers.h.
#include "CD3D12Helpers.h"

namespace irr
{
	namespace video
	{
		using Microsoft::WRL::ComPtr;

		static const UINT NativeFrameCount = 3;

		class CD3D12AccelerationStructure;
		struct SD3D12RayMemory;
		struct SD3D12RaySizes;
		struct SD3D12RayBuild;

		//! CPU-only (non shader-visible) descriptor heap allocator: RTV, DSV, CBV/SRV/UAV, Sampler.
		//! Simple linear free-list: descriptors are allocated one at a time and returned to the
		//! pool when their owning resource is destroyed.
		class CD3D12DescriptorHeapAllocator
		{
		public:
			CD3D12DescriptorHeapAllocator() = default;

			void init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
				UINT capacity, bool shaderVisible = false)
			{
				Device = device;
				Type = type;
				Capacity = capacity;

				D3D12_DESCRIPTOR_HEAP_DESC desc = {};
				desc.Type = type;
				desc.NumDescriptors = capacity;
				desc.Flags = shaderVisible ?
					D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE :
					D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

				HRESULT hr = Device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&Heap));
				if (FAILED(hr))
				{
					os::Printer::log("CD3D12DescriptorHeapAllocator: CreateDescriptorHeap failed", ELL_ERROR);
					return;
				}

				DescriptorSize = Device->GetDescriptorHandleIncrementSize(type);
				HeapStartCPU = Heap->GetCPUDescriptorHandleForHeapStart();
				if (shaderVisible)
					HeapStartGPU = Heap->GetGPUDescriptorHandleForHeapStart();

				FreeList.clear();
				FreeList.reserve(capacity);
				for (UINT i = 0; i < capacity; ++i)
					FreeList.push_back(capacity - 1 - i); // pop_back() yields ascending order
			}

			//! Allocates a free descriptor. Returns false if the heap is full
			//! (grow Capacity on the next init() call; no dynamic heap growth here).
			bool allocate(UINT& outIndex, CD3DX12_CPU_DESCRIPTOR_HANDLE& outHandle)
			{
				std::lock_guard<std::mutex> lock(Mutex);
				if (FreeList.empty())
				{
					os::Printer::log("CD3D12DescriptorHeapAllocator: heap full", ELL_WARNING);
					return false;
				}
				outIndex = FreeList.back();
				FreeList.pop_back();
				outHandle = CD3DX12_CPU_DESCRIPTOR_HANDLE(HeapStartCPU, outIndex, DescriptorSize);
				return true;
			}

			void free(UINT index)
			{
				std::lock_guard<std::mutex> lock(Mutex);
				FreeList.push_back(index);
			}

			CD3DX12_CPU_DESCRIPTOR_HANDLE cpuHandle(UINT index) const
			{
				return CD3DX12_CPU_DESCRIPTOR_HANDLE(HeapStartCPU, index, DescriptorSize);
			}

			ID3D12DescriptorHeap* getHeap() const { return Heap.Get(); }
			UINT getDescriptorSize() const { return DescriptorSize; }

		private:
			ComPtr<ID3D12DescriptorHeap> Heap;
			ID3D12Device* Device = nullptr;
			D3D12_DESCRIPTOR_HEAP_TYPE Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
			D3D12_CPU_DESCRIPTOR_HANDLE HeapStartCPU = {};
			D3D12_GPU_DESCRIPTOR_HANDLE HeapStartGPU = {};
			UINT DescriptorSize = 0;
			UINT Capacity = 0;
			std::vector<UINT> FreeList;
			std::mutex Mutex;
		};

		//! Per frame-in-flight state: its own command allocator (never share an allocator between
		//! command lists recorded in parallel) plus the fence value marking "this frame has been
		//! fully consumed by the GPU".
		struct SD3D12FrameContext
		{
			ComPtr<ID3D12CommandAllocator> CommandAllocator;
			UINT64 FenceValue = 0;
			ComPtr<ID3D12Resource> BackBuffer;
			CD3DX12_CPU_DESCRIPTOR_HANDLE RTVHandle;

			// --- Per-frame constant buffer ring (b0/b1) + shader-visible SRV heap ---
			// A linear allocator reset every beginScene() (never freed individually): its contents
			// only need to survive a single frame.

			//! Upload heap mapped once for its lifetime; each drawMeshBuffer() call sub-allocates its
			//! CBV b0 (World) and CBV b1 (View+Proj) from it, at a 256-byte aligned offset
			//! (D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT).
			ComPtr<ID3D12Resource> ConstantRing;
			void* ConstantRingMapped = nullptr;
			UINT64 ConstantRingOffset = 0;
			//! Current capacity of ConstantRing (may exceed ConstantRingSizePerFrame after growing --
			//! see CD3D12Driver::growConstantRing()/allocateConstant()); initialized to
			//! ConstantRingSizePerFrame in createFrameDrawResources().
			UINT64 ConstantRingCapacity = 0;

			//! Shader-visible CBV/SRV/UAV heap (distinct from the driver's CPU-only CBVSRVUAVHeap):
			//! each drawMeshBuffer() call copies (CopyDescriptorsSimple) the current texture's SRV t0
			//! descriptor here from the CPU-only heap so it can be passed to
			//! SetGraphicsRootDescriptorTable (a descriptor table must point into a shader-visible
			//! heap, never directly into the CPU-only texture heap).
			ComPtr<ID3D12DescriptorHeap> ShaderVisibleSRVHeap;
			D3D12_CPU_DESCRIPTOR_HANDLE ShaderVisibleSRVHeapStartCPU = {};
			D3D12_GPU_DESCRIPTOR_HANDLE ShaderVisibleSRVHeapStartGPU = {};
			UINT ShaderVisibleSRVNext = 0;
			//! Current capacity of ShaderVisibleSRVHeap (may exceed ShaderVisibleSRVCapacityPerFrame
			//! after growing -- see CD3D12Driver::growShaderVisibleSRVHeap()); initialized to
			//! ShaderVisibleSRVCapacityPerFrame in createFrameDrawResources().
			UINT ShaderVisibleSRVCapacity = 0;

			//! Vertex ring (upload heap, mapped once) for geometry generated on the fly by the
			//! immediate 2D/3D draw functions (draw2DImage, draw3DLine, draw2DVertexPrimitiveList...)
			//! -- distinct from ConstantRing (no 256-byte alignment requirement for a vertex buffer)
			//! and from the persistent IHardwareBuffer objects used by drawMeshBuffer(). Same rule:
			//! cursor reset every beginScene().
			ComPtr<ID3D12Resource> VertexRing;
			void* VertexRingMapped = nullptr;
			UINT64 VertexRingOffset = 0;
			//! Current capacity of VertexRing (may exceed VertexRingSizePerFrame after growing -- see
			//! CD3D12Driver::growVertexRing()); initialized to VertexRingSizePerFrame in
			//! createFrameDrawResources().
			UINT64 VertexRingCapacity = 0;

			//! Named by the frame's commands, released when its allocator is reset. Also right for a
			//! deferred context's recording, which may run many of the owner's fence values later.
			std::vector<ComPtr<ID3D12DeviceChild>> Keep;
		};

		//! Depth/stencil buffer dedicated to a render-target-texture (see
		//! CD3D12Driver::checkRTTDepthBuffer()). A default-heap resource + its DSV, indexed in the
		//! pool by size -- unlike SD3D12FrameContext, this resource is NOT multi-buffered per frame
		//! (same reasoning as the driver's DepthStencilBuffer: fully replayed on each use, never read
		//! by a previous frame in parallel).
		struct SD3D12RTTDepthBuffer
		{
			core::dimension2d<u32> Size;
			//! The pool is keyed on (Size, SampleCount): a depth buffer paired with an MSAA RTV must
			//! have the same SampleDesc.Count as it (D3D12 rejects the draw otherwise), so a
			//! single-sample depth buffer already cached for a given size cannot be reused once an
			//! MSAA RTT of the same size appears.
			UINT SampleCount = 1;
			//! It was cleared with these.
			SSamplePositions SamplePositions;
			ComPtr<ID3D12Resource> Buffer;
			CD3DX12_CPU_DESCRIPTOR_HANDLE DSVHandle;
			UINT DSVHeapIndex = 0;
		};

		//! Initial size of the per-frame constant ring (1 MB => ~4096 CBVs at 256-byte alignment,
		//! comfortably enough for a reasonable number of drawMeshBuffer() calls per frame). Just a
		//! starting capacity (SD3D12FrameContext::ConstantRingCapacity): beyond it, allocateConstant()
		//! grows the ring on demand via growConstantRing() instead of failing.
		//! Number of SRV/sampler descriptors (t0..t8 / s0..s8) the TextureTableSlot/SamplerTableSlot
		//! tables expose for every draw call. Those two are among the 7 fixed parameters every material
		//! root signature carries (see getOrCreateRootSignature()), so this count is the same whichever
		//! material is bound. Sized from a survey of a real user shader catalog, whose most
		//! texture-hungry shaders declared up to 9 t0-t8 registers.
		//! A register not declared by a given shader (a built-in with 1-2 textures, or a user shader
		//! with gaps, e.g. one skipping t2) is still covered by the table -- see
		//! allocateSRVTableSlot()/allocateSamplerTableSlot(), which always fill all 9 slots
		//! (NullTexture/default sampler for unset registers). This makes non-contiguous registers
		//! transparent without needing to know precisely which registers a given shader uses: D3D12
		//! only requires the root signature to be a superset of the registers a shader actually
		//! declares, not an exact match.
		//! Single source of truth: MATERIAL_MAX_TEXTURES (SMaterial.h, = _IRR_MATERIAL_MAX_TEXTURES_ in
		//! IrrCompileConfig.h), the same budget CD3D11Driver already uses to size its
		//! CurrentTexture[]/SamplerDesc[] arrays and that SMaterial::TextureLayer[] uses. A user shader
		//! reflecting a register beyond a smaller, disconnected value (e.g. the water shader, which
		//! goes up to s11 for triplanar normal mapping) would otherwise make CreateGraphicsPipelineState
		//! fail silently.
		static const UINT MaxUserShaderTextureSlots = MATERIAL_MAX_TEXTURES;
		static const UINT64 ConstantRingSizePerFrame = 1 * 1024 * 1024;
		//! Initial capacity of the per-frame shader-visible SRV table (one group of
		//! MaxUserShaderTextureSlots entries per drawMeshBuffer() call, plus the user CBV tables --
		//! see allocateUserCBVTable()). Just a starting capacity
		//! (SD3D12FrameContext::ShaderVisibleSRVCapacity): beyond it, allocateSRVTableSlot()/
		//! allocateUserCBVTable()/allocateDescriptorTableSlot() grow the heap on demand via
		//! growShaderVisibleSRVHeap() instead of failing.
		static const UINT ShaderVisibleSRVCapacityPerFrame = 16384;
		//! Capacity of the shader-visible sampler heap, distinct from the "one slot per draw" scheme
		//! of the SRV heap above. Unlike textures (potentially hundreds, one per draw), the number of
		//! distinct filter/addressing combinations used by a scene stays small (deduplicated via
		//! SamplerCache): this heap is therefore persistent (created once, never reset per frame) --
		//! each unique combination gets a fixed slot the first time it is encountered.
		//! A hard hardware limit exists regardless (D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE = 2048):
		//! a "one slot per draw" scheme like the SRV heap's would overflow at the 2049th draw call of
		//! a frame.
		//! Initial capacity (CD3D12Driver::ShaderVisibleSamplerHeapCapacity exceeds it once a growth
		//! happens -- see growShaderVisibleSamplerHeap()); still capped by
		//! D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE above, which is a real hardware limit.
		// Targets ~64 deduplicated combinations (SamplerCombinationCache) before growth, regardless of
		// MaxUserShaderTextureSlots -- always well below D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE
		// (2048): with MaxUserShaderTextureSlots = MATERIAL_MAX_TEXTURES = 16, 64 x 16 = 1024.
		static const UINT ShaderVisibleSamplerCapacity = MaxUserShaderTextureSlots * 64;
		//! Initial size of the per-frame vertex ring (2 MB -- immediate 2D/3D drawing only, not
		//! persistent mesh geometry, which goes through CD3D12HardwareBuffer). Just a starting
		//! capacity (SD3D12FrameContext::VertexRingCapacity): beyond it, allocateVertices() grows the
		//! ring on demand via growVertexRing() instead of failing.
		static const UINT64 VertexRingSizePerFrame = 2 * 1024 * 1024;

		//! Native D3D12 driver, distinct from CD3D11On12Driver (the existing D3D11-on-12 interop
		//! implementation). Derives from CNullDriver exactly like CD3D11Driver: the refcounted
		//! texture cache, material renderer registry, image loaders/writers, mesh manipulator,
		//! vertex descriptors and driver attributes all come from the base class -- only the D3D12
		//! specifics are redefined here. The single entry point to hook for textures is
		//! createDeviceDependentTexture() (see below).
		class CD3D12Driver : public CNullDriver, public IMaterialRendererServices
		{
		public:
			// CD3D12DeferredContext shares the device/queue/root signature/default shaders with the
			// immediate driver and reads its current back buffer/depth-stencil at recording time --
			// this requires direct access to private members (same reasoning as
			// "friend class CD3D11DeferredContext;" in CD3D11Driver.h).
			friend class CD3D12DeferredContext;

			// A non-null `sharedResources` (CD3D12DeferredContext only) means this driver does not own
			// its own textures/heaps/upload pipeline -- it shares those of `sharedResources` (see
			// TextureCache/RTVHeap/.../ResourceOwner below). A deferred context is a command list
			// recorder, not an independent owner of GPU resources.
			CD3D12Driver(const irr::SIrrlichtCreationParameters& params,
				io::IFileSystem* io, HWND window, CD3D12Driver* sharedResources = nullptr);
			virtual ~CD3D12Driver();

			bool initDriver(HWND hwnd);

			// --- IVideoDriver: core scene lifecycle ---
			virtual bool beginScene(bool backBuffer = true, bool zBuffer = true,
				SColor color = SColor(255, 0, 0, 0),
				const SExposedVideoData& videoData = SExposedVideoData(),
				core::rect<s32>* sourceRect = 0) _IRR_OVERRIDE_;
			virtual bool endScene() _IRR_OVERRIDE_;
			virtual const wchar_t* getName() const _IRR_OVERRIDE_ { return Name.c_str(); }
			virtual E_DRIVER_TYPE getDriverType() const _IRR_OVERRIDE_ { return EDT_DIRECT3D12; } // native, distinct from EDT_DIRECT3D11ON12
			virtual void OnResize(const core::dimension2d<u32>& size) _IRR_OVERRIDE_;
			virtual bool setSwapchainColorSpace(E_SWAPCHAIN_COLOR_SPACE space) _IRR_OVERRIDE_;
			virtual E_SWAPCHAIN_COLOR_SPACE getSwapchainColorSpace() const _IRR_OVERRIDE_ { return SwapchainColorSpace; }
			virtual bool setVsync(bool enabled) _IRR_OVERRIDE_ { Params.Vsync = enabled; return true; }
			virtual bool getVsync() const _IRR_OVERRIDE_ { return Params.Vsync; }
			virtual bool setMaxFrameLatency(u32 frames) _IRR_OVERRIDE_;
			virtual void waitForNextFrame() _IRR_OVERRIDE_ { FrameLatency.wait(); }
			virtual bool setHDRMetadata(const SHDRMetadata& metadata) _IRR_OVERRIDE_;
			virtual bool getVideoMemoryInfo(SVideoMemoryInfo& out) const _IRR_OVERRIDE_;
			virtual SPipelineCacheStatistics getPipelineCacheStatistics() const _IRR_OVERRIDE_ { return ResourceOwner->PipelineLibrary.getStatistics(); }
			virtual void savePipelineCache() _IRR_OVERRIDE_ { ResourceOwner->PipelineLibrary.save(); }
			virtual ITexture* addSharedTexture(const core::dimension2d<u32>& size, const io::path& name,
				ECOLOR_FORMAT format, SSharedTexture& out) _IRR_OVERRIDE_;
			virtual ITexture* openSharedTexture(const SSharedTexture& shared, const io::path& name) _IRR_OVERRIDE_;
			virtual u64 sendSharedTexture(ITexture* texture, u64 after = 0) _IRR_OVERRIDE_ { return copySharedTexture(texture, after, true); }
			virtual u64 receiveSharedTexture(ITexture* texture, u64 after) _IRR_OVERRIDE_ { return copySharedTexture(texture, after, false); }
			//! Between the texture and the memory other devices see; the ticket, 0 on failure.
			u64 copySharedTexture(ITexture* texture, u64 after, bool send);
			virtual bool getDisplayColorInfo(SDisplayColorInfo& out) const _IRR_OVERRIDE_;

			// --- IVideoDriver: vertex/index buffers ---
			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IIndexBuffer* indexBuffer) _IRR_OVERRIDE_;
			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IVertexBuffer* vertexBuffer) _IRR_OVERRIDE_;

			// --- IVideoDriver: compute buffers ---
			// Default (VRAM) resource with both UAV and SRV views created (see CD3D12HardwareBuffer.h):
			// dispatchComputeShader() decides at call time which of the two buffers (Src/Dst) plays
			// which role, same as the D3D11 side.
			virtual std::shared_ptr<video::IHardwareBuffer> createHardwareBuffer(scene::IComputeBuffer* computeBuffer) _IRR_OVERRIDE_;

			//! Active compute material = MaterialRenderers[Material.MaterialType] (see setMaterial(),
			//! same state as the graphics pipeline -- no separate state for compute). Creates/
			//! refreshes the Src/Dst CD3D12HardwareBuffer objects if needed, transitions them to
			//! NON_PIXEL_SHADER_RESOURCE/UNORDERED_ACCESS (see CD3D12HardwareBuffer::transitionTo()),
			//! binds the compute PSO (getOrCreateComputePSO()) plus the SRV t0/UAV u0/user CBV b0..b7
			//! tables (see createComputeRootSignature()), then Dispatch()es. No-op (with a logged
			//! warning/error) if Src/Dst is null/empty or no compute material is active.
			virtual void dispatchComputeShader(const core::vector3d<u32>& groupCount,
				scene::IComputeBuffer* Src, scene::IComputeBuffer* Dst) _IRR_OVERRIDE_;

			//! Same as dispatchComputeShader() but Dst is a UAV-bindable texture (see
			//! addUAVTexture()) rather than a structured buffer, so a compute shader can write
			//! something directly sampleable afterward (e.g. an FFT displacement/normal map).
			virtual void dispatchComputeShaderToTexture(const core::vector3d<u32>& groupCount,
				scene::IComputeBuffer* Src, ITexture* Dst) _IRR_OVERRIDE_;

			//! The multi-slot compute path CD3D11Driver offers: buffers and textures bound to
			//! numbered t#/u# registers, then one dispatch (direct or indirect) against the active
			//! compute material. Nothing waits: the immediate driver records on its pending list, with
			//! tables from a dedicated shader-visible heap (ComputeDescriptorHeap) so a dispatch
			//! mid-scene never disturbs the frame's heap; a deferred context records on its own list.
			virtual void bindComputeBuffer(u32 slot, scene::IComputeBuffer* buffer,
				E_HARDWARE_BUFFER_TYPE binding) _IRR_OVERRIDE_;
			virtual void bindComputeTexture(u32 slot, ITexture* texture, bool asUAV, u32 mipSlice = 0) _IRR_OVERRIDE_;
			virtual void dispatchComputeShaderBound(const core::vector3d<u32>& groupCount) _IRR_OVERRIDE_;
			virtual void unbindComputeResources() _IRR_OVERRIDE_;
			virtual void computeBarrier(scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual void computeBarrierAll() _IRR_OVERRIDE_;
			virtual void dispatchComputeShaderIndirect(scene::IComputeBuffer* argBuffer, u32 byteOffset) _IRR_OVERRIDE_;
			//! The hidden counter of an EHBF_COMPUTE_APPEND/CONSUME buffer is a 4096-byte resource of
			//! its own (CD3D12HardwareBuffer::getCounterResource()): a copy out, and a copy in from a
			//! throwaway upload resource -- applied at once rather than on the next bind.
			virtual void copyStructureCount(scene::IComputeBuffer* dst, u32 dstByteOffset,
				scene::IComputeBuffer* appendBuffer) _IRR_OVERRIDE_;
			virtual void resetStructureCount(scene::IComputeBuffer* appendBuffer, u32 value = 0) _IRR_OVERRIDE_;
			virtual bool beginComputeReadback(scene::IComputeBuffer* buffer, u32 slot) _IRR_OVERRIDE_;
			virtual bool tryReadComputeBuffer(scene::IComputeBuffer* buffer, u32 slot, void* dst,
				u32 bytes, bool wait) _IRR_OVERRIDE_;
			//! A ticket is the value of the frame fence that the next submission signals, or of the compute
			//! queue's fence, times two; the lowest bit tells which.
			virtual bool beginQueue(E_GPU_QUEUE queue) _IRR_OVERRIDE_;
			virtual u64 endQueue() _IRR_OVERRIDE_;
			virtual u32 getBindlessIndex(ITexture* texture) _IRR_OVERRIDE_;
			virtual u32 getBindlessIndex(scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual u64 insertFence() _IRR_OVERRIDE_;
			virtual bool isTicketDone(u64 ticket) _IRR_OVERRIDE_ { return reachTicket(ticket, false); }
			virtual bool waitForTicket(u64 ticket) _IRR_OVERRIDE_ { return reachTicket(ticket, true); }
			//! ExecuteIndirect with a DrawIndexedInstanced command signature on the frame's command
			//! list; the per-instance stream comes from `instanceBuffer`. Both buffers are put back
			//! into UNORDERED_ACCESS right after, so the compute dispatches (which run on their own
			//! list, ahead of this frame's) keep seeing the resting state they track.
			virtual bool drawMeshBufferRange(const scene::IMeshBuffer* mb, const SDrawRange& range) override;

			virtual bool drawMeshBufferIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw) override;

			virtual bool dispatchMesh(const core::vector3d<u32>& groupCount) override;
			virtual bool dispatchMeshIndirect(const SIndirectDraw& draw) override;

			// --- acceleration structures, in CD3D12AccelerationStructure.cpp ---
			virtual IAccelerationStructure* createMeshAccelerationStructure(const core::array<SRayGeometry>& parts, bool allowUpdate = false) override;
			virtual IAccelerationStructure* createSceneAccelerationStructure(u32 maxInstances) override;
			virtual bool updateAccelerationStructure(IAccelerationStructure* mesh, bool rebuild = false) override;
			virtual bool dispatchRays(const core::vector3d<u32>& size) override;
			virtual bool buildSceneAccelerationStructure(IAccelerationStructure* scene, const SRayInstance* instances, u32 count) override;
			void freeRaySize(s32& slot);

			virtual void drawMeshBufferInstancedIndirect(const scene::IMeshBuffer* mb,
				scene::IComputeBuffer* instanceBuffer, u32 instanceStride,
				scene::IComputeBuffer* argBuffer, u32 byteOffset) _IRR_OVERRIDE_;

			// --- IVideoDriver: transformations and current material ---
			virtual void setTransform(E_TRANSFORMATION_STATE state, const core::matrix4& mat) _IRR_OVERRIDE_;
			virtual const core::matrix4& getTransform(E_TRANSFORMATION_STATE state) const _IRR_OVERRIDE_;
			virtual void setMaterial(const SMaterial& material) _IRR_OVERRIDE_;

			// --- IVideoDriver: drawing ---
			// drawMeshBuffer() supports multi-stream (up to D3D12_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT
			// vertex buffers, IASetVertexBuffers across all slots) and instancing (EIDSR_PER_INSTANCE
			// buffer(s) via mb->getVertexDescriptor() -> DrawIndexedInstanced/DrawInstanced with
			// InstanceCount>1), same logic as CD3D11Driver::drawMeshBuffer()/renderArray().
			virtual void drawMeshBuffer(const scene::IMeshBuffer* mb) _IRR_OVERRIDE_;
			virtual void drawMeshBufferNormals(const scene::IMeshBuffer* mb, f32 length = 10.f, SColor color = 0xffffffff) _IRR_OVERRIDE_;

			// --- IVideoDriver: render target management ---
			virtual const core::dimension2d<u32>& getScreenSize() const _IRR_OVERRIDE_ { return WindowSize; }
			virtual const core::dimension2d<u32>& getCurrentRenderTargetSize() const _IRR_OVERRIDE_ { return CurrentRenderTargetSize; }
			virtual ECOLOR_FORMAT getColorFormat() const _IRR_OVERRIDE_ { return ECF_A8R8G8B8; }
			virtual void clearZBuffer() _IRR_OVERRIDE_;

			//! Copies a whole texture to another of identical size and format.
			virtual bool copyTexture(ITexture* dest, ITexture* source, u32 destSlice = 0) _IRR_OVERRIDE_;
			virtual bool setRenderTarget(video::ITexture* texture, bool clearBackBuffer = true,
				bool clearZBuffer = true, SColor color = video::SColor(0, 0, 0, 0),
				video::ITexture* depthStencil = 0) _IRR_OVERRIDE_;
			virtual bool setRenderTarget(const core::array<video::IRenderTarget>& texture,
				const core::array<bool>& clearBackBuffer, bool clearZBuffer = true,
				SColor color = video::SColor(0, 0, 0, 0), video::ITexture* depthStencil = 0) _IRR_OVERRIDE_;
			virtual bool setRenderTarget(E_RENDER_TARGET target, bool clearTarget = true,
				bool clearZBuffer = true, SColor color = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;
			//! One slice of a render-target array (addRenderTargetTexture(..., arraySlices > 1)) as
			//! the only colour target, no depth: slices are filled by full-screen blits, the same
			//! choice CD3D11Driver and CVulkanDriver make. Restore with setRenderTarget(0).
			virtual bool setRenderTargetSlice(video::ITexture* texture, u32 arraySlice,
				bool clearTarget = true, SColor color = video::SColor(0, 0, 0, 0)) _IRR_OVERRIDE_;
			virtual bool setRenderPass(const SRenderPassDesc& desc) _IRR_OVERRIDE_;
			virtual ITexture* createTextureView(ITexture* texture, const STextureViewDesc& desc) _IRR_OVERRIDE_;
			virtual bool addTransientTargets(const core::array<STransientTarget>& wanted, core::array<ITexture*>& targets,
				STransientMemory* memory = 0) _IRR_OVERRIDE_;
			virtual bool startTransientTarget(ITexture* target) _IRR_OVERRIDE_;

			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format, u32 multiSamples, bool mipmap = false) _IRR_OVERRIDE_;

			// --- IVideoDriver: 2D drawing ---
			// All of these funnel through drawImmediate2D() (see the private section): same pipeline
			// as drawMeshBuffer() (default root signature/PSO/shader), but geometry generated on the
			// fly into the frame's vertex ring (VertexRing) instead of a persistent IHardwareBuffer,
			// with a pixel-perfect orthographic projection (World=Identity, View=Identity, Proj=ortho
			// screen -- same formula as CD3D11Driver::draw2DImage, see build2DProjection()).
			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos) _IRR_OVERRIDE_;
			virtual void draw2DImage(const video::ITexture* texture, const core::position2d<s32>& destPos,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255), bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			virtual void draw2DImage(const video::ITexture* texture, const core::rect<s32>& destRect,
				const core::rect<s32>& sourceRect, const core::rect<s32>* clipRect = 0,
				const video::SColor* const colors = 0, bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::position2d<s32>& pos,
				const core::array<core::rect<s32> >& sourceRects,
				const core::array<s32>& indices,
				s32 kerningWidth = 0,
				const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255),
				bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			virtual void draw2DImageBatch(const video::ITexture* texture,
				const core::array<core::position2d<s32> >& positions,
				const core::array<core::rect<s32> >& sourceRects,
				const core::rect<s32>* clipRect = 0,
				SColor color = SColor(255, 255, 255, 255),
				bool useAlphaChannelOfTexture = false) _IRR_OVERRIDE_;
			virtual void draw2DRectangle(SColor color, const core::rect<s32>& pos,
				const core::rect<s32>* clip = 0) _IRR_OVERRIDE_;
			virtual void draw2DRectangle(const core::rect<s32>& pos,
				SColor colorLeftUp, SColor colorRightUp,
				SColor colorLeftDown, SColor colorRightDown,
				const core::rect<s32>* clip = 0) _IRR_OVERRIDE_;
			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				const irr::core::array < SColor>& color,
				const irr::core::array <core::rect<s32>>* clip = 0) _IRR_OVERRIDE_;
			virtual void batchDraw2DRectangles(const irr::core::array<core::rect<s32>>& pos,
				irr::core::array < SColor>& colorLeftUp, irr::core::array < SColor>& colorRightUp,
				irr::core::array < SColor>& colorLeftDown, irr::core::array < SColor>& colorRightDown,
				const irr::core::array <core::rect<s32>>* clip = 0) _IRR_OVERRIDE_;
			virtual void draw2DRectangleOutline(const core::recti& pos,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void draw2DLine(const core::position2d<s32>& start,
				const core::position2d<s32>& end,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void drawPixel(u32 x, u32 y, const SColor& color) _IRR_OVERRIDE_;
			virtual void draw2DPolygon(core::position2d<s32> center,
				f32 radius,
				video::SColor color = SColor(100, 255, 255, 255),
				s32 vertexCount = 10) _IRR_OVERRIDE_;
			virtual void draw2DVertexPrimitiveList(const void* vertices, u32 vertexCount,
				const void* indexList, u32 primCount,
				E_VERTEX_TYPE vType = EVT_STANDARD,
				scene::E_PRIMITIVE_TYPE pType = scene::EPT_TRIANGLES,
				E_INDEX_TYPE iType = EIT_16BIT) _IRR_OVERRIDE_;

			// --- IVideoDriver: immediate 3D drawing ---
			// Same mechanism as 2D drawing (drawImmediate3D()), but World/View/Proj come from the
			// current transform state (Matrices[]) rather than an orthographic projection -- documented
			// contract ("drawn using the current transformation matrix and material"; the caller is
			// expected to have set ETS_WORLD if necessary).
			virtual void draw3DLine(const core::vector3df& start,
				const core::vector3df& end, SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void draw3DTriangle(const core::triangle3df& triangle,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;
			virtual void draw3DBox(const core::aabbox3d<f32>& box,
				SColor color = SColor(255, 255, 255, 255)) _IRR_OVERRIDE_;

			// --- IVideoDriver: stencil shadow volumes ---
			// Requires DepthStencilFormat == D24_UNORM_S8_UINT (see below): a stencil plane must exist.
			virtual void drawStencilShadowVolume(const core::array<core::vector3df>& triangles,
				bool zfail = true, u32 debugDataVisible = 0) _IRR_OVERRIDE_;
			virtual void drawStencilShadow(bool clearStencilBuffer = false,
				video::SColor leftUpEdge = video::SColor(255, 0, 0, 0),
				video::SColor rightUpEdge = video::SColor(255, 0, 0, 0),
				video::SColor leftDownEdge = video::SColor(255, 0, 0, 0),
				video::SColor rightDownEdge = video::SColor(255, 0, 0, 0)) _IRR_OVERRIDE_;

			// --- IVideoDriver: occlusion queries ---
			// D3D12_QUERY_TYPE_BINARY_OCCLUSION (visible/not visible, cheaper and sufficient for
			// getOcclusionQueryResult(), which only promises an approximation) via a single
			// ID3D12QueryHeap + a READBACK resource, indexed by a slot allocated per node (see
			// OcclusionQueryMap).
			virtual void addOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node,
				const scene::IMesh* mesh = 0) _IRR_OVERRIDE_;
			virtual void removeOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node) _IRR_OVERRIDE_;
			virtual void removeAllOcclusionQueries() _IRR_OVERRIDE_;
			virtual void runOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool visible = false) _IRR_OVERRIDE_;
			virtual void runAllOcclusionQueries(bool visible = false) _IRR_OVERRIDE_;
			virtual void updateOcclusionQuery(std::shared_ptr<irr::scene::ISceneNode> node, bool block = true) _IRR_OVERRIDE_;
			virtual void updateAllOcclusionQueries(bool block = true) _IRR_OVERRIDE_;
			virtual u32 getOcclusionQueryResult(std::shared_ptr<scene::ISceneNode> node) const _IRR_OVERRIDE_;

			// --- IVideoDriver: GPU timers ---
			// D3D12_QUERY_TYPE_TIMESTAMP pairs, resolved per frame; see the GpuTimer* members below.
			virtual void addGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void removeGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void removeAllGpuTimers() _IRR_OVERRIDE_;
			virtual void beginGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void endGpuTimer(const core::stringc& name) _IRR_OVERRIDE_;
			virtual void updateGpuTimer(const core::stringc& name, bool block = true) _IRR_OVERRIDE_;
			virtual void updateAllGpuTimers(bool block = true) _IRR_OVERRIDE_;
			virtual f32 getGpuTimerResult(const core::stringc& name) const _IRR_OVERRIDE_;

			// --- IVideoDriver: timers by id, pipeline statistics, predication ---
			virtual void beginTimer(u32 id) _IRR_OVERRIDE_;
			virtual void endTimer(u32 id) _IRR_OVERRIDE_;
			virtual bool getTimerResult(u32 id, u64& nanoseconds) const _IRR_OVERRIDE_;
			virtual bool getPipelineStatistics(SPipelineStatistics& out) const _IRR_OVERRIDE_;
			virtual void beginPredicatedDraws(std::shared_ptr<scene::ISceneNode> node) _IRR_OVERRIDE_;
			virtual void endPredicatedDraws() _IRR_OVERRIDE_;

			// --- IVideoDriver: pixel-stage UAVs ---
			virtual bool bindPixelShaderBuffer(u32 slot, scene::IComputeBuffer* buffer) _IRR_OVERRIDE_;
			virtual bool bindPixelShaderTexture(u32 slot, ITexture* texture) _IRR_OVERRIDE_;
			virtual void unbindPixelShaderResources() _IRR_OVERRIDE_;

			// --- IVideoDriver: tiled resources ---
			// Reserved resources over heaps. Mappings and uploads made inside a scene submit what the
			// scene recorded so far, so that they land between its draws.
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

			//! Open a capture-tool event group (PIX/RenderDoc) on the frame's command list.
			virtual void beginDebugEvent(const core::stringc& name) _IRR_OVERRIDE_;
			//! Close the innermost capture-tool event group.
			virtual void endDebugEvent() _IRR_OVERRIDE_;
			//! True while a PIX or RenderDoc capturer is loaded in the process.
			virtual bool areDebugEventsActive() const _IRR_OVERRIDE_;

			// --- IVideoDriver: screenshot capture ---
			// Copies the back buffer that was actually presented on the last endScene() (see
			// LastPresentedFrameIndex below, distinct from CurrentFrameIndex, which already points at
			// the next back buffer to draw once endScene() has returned) into a READBACK resource, same
			// scheme as CD3D12Texture::lock(ETLM_READ_ONLY). Only ERT_FRAME_BUFFER is supported (nullptr
			// otherwise); any ECOLOR_FORMAT goes through CNullDriver::convertColor() from A8R8G8B8.
			virtual IImage* createScreenShot(video::ECOLOR_FORMAT format = video::ECF_UNKNOWN, video::E_RENDER_TARGET target = video::ERT_FRAME_BUFFER) _IRR_OVERRIDE_;

			// --- IVideoDriver: D3D12-specific only. Everything not listed here (image loaders/
			// writers, createImage*/createImageFromFile/writeImageToFile, the name-based texture cache
			// -- getTexture()/findTexture()/renameTexture()/getTextureCount()/getTextureByIndex()/
			// removeTexture()/removeAllTextures(), makeColorKeyTexture()/makeNormalMapTexture(), texture
			// creation flags, dynamic lights, vertex descriptors, driver attributes, FPS/primitive
			// counters) is inherited as-is from CNullDriver, same as CD3D11Driver -- the only hook
			// needed is createDeviceDependentTexture() below.
			virtual bool queryFeature(E_VIDEO_DRIVER_FEATURE feature) const _IRR_OVERRIDE_;
			virtual bool checkDriverReset() _IRR_OVERRIDE_ { return false; }
			//! Geometry shader stream-output: the buffer must have been created/be recreatable as
			//! EHM_STATIC (the default-heap path of CD3D12HardwareBuffer, the only one that supports
			//! transitioning to D3D12_RESOURCE_STATE_STREAM_OUT -- an EHM_DYNAMIC/EHM_STREAM upload-heap
			//! buffer stays fixed in GENERIC_READ). buffer == nullptr detaches the current target
			//! (SOSetTargets(0, 0, nullptr)) and transitions it back to VERTEX_AND_CONSTANT_BUFFER so a
			//! later draw can read it as a normal vertex buffer (see CD3D12MaterialRenderer.h for the
			//! rest of the GS support).
			virtual bool setStreamOutputBuffer(scene::IVertexBuffer* buffer) _IRR_OVERRIDE_;

			virtual bool setStreamOutputBuffers(const core::array<scene::IVertexBuffer*>& buffers) override;

			virtual bool getStreamOutputResult(SStreamOutputResult& out, u32 stream = 0, bool wait = false) override;
			//! The registry itself (name + IMaterialRenderer*, grab/drop) is CNullDriver::
			//! MaterialRenderers -- only the D3D12 counterpart of each entry (CD3D12MaterialRenderer*,
			//! carrying the blobs/reflection getPSOForMaterial() needs) is stored alongside, in
			//! NativeRenderers, at the same index. addMaterialRenderer() also accepts a "foreign"
			//! IMaterialRenderer (not built by this driver): it is registered/queryable normally, but
			//! its NativeRenderers entry stays null and this driver cannot derive a PSO from it.
			virtual s32 addMaterialRenderer(IMaterialRenderer* renderer, const c8* name = 0) _IRR_OVERRIDE_;
			virtual IGPUProgrammingServices* getGPUProgrammingServices() _IRR_OVERRIDE_ { return this; }
			//! User-defined clip planes. Stored CPU-side (ClipPlanes/ClipPlaneEnabled) and evaluated in
			//! the pixel shader (clip() on dot(WorldPos, plane), see CD3D12DefaultShaders.h and
			//! bindTransformsAndTexture()) -- D3D12 has no fixed-function equivalent, unlike D3D9/OpenGL.
			virtual bool setClipPlane(u32 index, const core::plane3df& plane, bool enable = false) _IRR_OVERRIDE_;
			virtual void enableClipPlane(u32 index, bool enable) _IRR_OVERRIDE_;
			//! Not part of IVideoDriver (see CD3D11Driver::getClipPlane, same reasoning: used by tests /
			//! a future CD3D12MaterialRenderer rather than by the engine).
			//! Inline (like getDevice()/getRootSignature() below): a direct call on a concrete
			//! CD3D12Driver* (outside IVideoDriver virtuals) from another module (a test executable,
			//! say) would otherwise require a DLL export this class does not have.
			void getClipPlane(u32 index, core::plane3df& plane, bool& enable) const
			{
				if (index > 2)
				{
					enable = false;
					return;
				}
				plane = ClipPlanes[index];
				enable = ClipPlaneEnabled[index];
			}
			//! Number of quality levels available for a format at numSamples samples
			//! (D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS), 0 if numSamples isn't supported for that
			//! format -- same contract/signature as CD3D11Driver::queryMultisampleLevels(). Not part of
			//! IVideoDriver (like getClipPlane() just above): typical caller is CD3D12DriverTests, which
			//! has access to the concrete type. virtual (not _IRR_OVERRIDE_, nothing to override) to
			//! stay consistent with CD3D11Driver.h and let a future derived driver override it.
			virtual u32 queryMultisampleLevels(ECOLOR_FORMAT format, u32 numSamples) const;
			//! Vendor name from the adapter's PCI vendor id, as CD3D11Driver::getVendorInfo().
			virtual core::stringc getVendorInfo() _IRR_OVERRIDE_ { return ResourceOwner ? ResourceOwner->VendorName : VendorName; }
			//! Every D3D12 device is feature level 11_0 or above, where CD3D11Driver::getMaxTextureSize() answers 16384.
			virtual core::dimension2du getMaxTextureSize() const _IRR_OVERRIDE_
			{
				return core::dimension2du(D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION);
			}
			//! 8 == MAX_LIGHTS on the shader side (CD3D12DefaultShaders.h/bindLighting()) -- the
			//! CNullDriver default (0) would be misleading now that dynamic lighting actually works.
			//! Storage (CNullDriver::Lights) and the other five accessors belong to the base class.
			virtual u32 getMaximalDynamicLightAmount() const _IRR_OVERRIDE_ { return 8; }
			virtual u32 getMaximalPrimitiveCount() const _IRR_OVERRIDE_ { return 0xFFFFFFFF; }
			// setFog()/getFog() (stored in FogColor/FogType/...), getFPS() and getPrimitiveCountDrawn()
			// belong to CNullDriver -- bindFog() (CD3D12Driver.cpp) simply reads those same fields to
			// send them to the GPU.

			// --- IGPUProgrammingServices: user shader plugin system. CD3D12Driver returns itself via
			// getGPUProgrammingServices() above. HLSL only (D3DCompile/D3DReflect, see
			// CD3D12Driver.cpp) -- no geometry/hull/domain shader (already rejected by the root
			// signature, see createRootSignature()): any non-null GS/HS/DS parameter is ignored with a
			// warning rather than failing creation. See the CD3D12MaterialRenderer comment
			// (CD3D12Driver.h) for its limitations (one cbuffer per stage, same t0/s0 as built-in
			// materials).
			virtual s32 addHighLevelShaderMaterial(
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget, const c8* pixelShaderProgram,
				const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES, scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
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
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES, scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterialFromFiles(
				const io::path& vertexShaderProgramFileName, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget, const io::path& pixelShaderProgramFileName,
				const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				const io::path& geometryShaderProgramFileName, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES, scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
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
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES, scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			virtual s32 addHighLevelShaderMaterialFromFiles(
				io::IReadFile* vertexShaderProgram, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget, io::IReadFile* pixelShaderProgram,
				const c8* pixelShaderEntryPointName, E_PIXEL_SHADER_TYPE psCompileTarget,
				io::IReadFile* geometryShaderProgram, const c8* geometryShaderEntryPointName = "main",
				E_GEOMETRY_SHADER_TYPE gsCompileTarget = EGST_GS_4_0,
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES, scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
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
				scene::E_PRIMITIVE_TYPE inType = scene::EPT_TRIANGLES, scene::E_PRIMITIVE_TYPE outType = scene::EPT_TRIANGLE_STRIP,
				u32 verticesOut = 0, IShaderConstantSetCallBack* callback = 0,
				E_MATERIAL_TYPE baseMaterial = video::EMT_SOLID, IVertexDescriptor* vertexTypeOut = NULL,
				s32 userData = 0, E_GPU_SHADING_LANGUAGE shadingLang = EGSL_DEFAULT) _IRR_OVERRIDE_;
			//! No assembly shaders (vs_1_1/ps_1_1 etc.) under D3D12 -- unsupported stub, unlike
			//! addHighLevelShaderMaterial* above (see CD3D12Driver.cpp).
			virtual s32 addShaderMaterial(const c8* vertexShaderProgram = 0, const c8* pixelShaderProgram = 0,
				IShaderConstantSetCallBack* callback = 0, E_MATERIAL_TYPE baseMaterial = EMT_SOLID, s32 userData = 0) _IRR_OVERRIDE_ { return -1; }
			virtual s32 addShaderMaterialFromFiles(const io::path& vertexShaderProgramFileName, const io::path& pixelShaderProgramFileName,
				IShaderConstantSetCallBack* callback = 0, E_MATERIAL_TYPE baseMaterial = EMT_SOLID, s32 userData = 0) _IRR_OVERRIDE_ { return -1; }
			virtual s32 addShaderMaterialFromFiles(io::IReadFile* vertexShaderProgram, io::IReadFile* pixelShaderProgram,
				IShaderConstantSetCallBack* callback = 0, E_MATERIAL_TYPE baseMaterial = EMT_SOLID, s32 userData = 0) _IRR_OVERRIDE_ { return -1; }
			//! Compiles and reflects via CD3D12MaterialRenderer::compileComputeFromHLSL() and registers
			//! in the same MaterialRenderers registry as drawing materials (see addMaterialRenderer())
			//! -- a compute shader is selected like any other material, via
			//! setMaterial({MaterialType = this return value}) before dispatchComputeShader(), same
			//! convention as CD3D11Driver::setComputeState().
			virtual s32 addComputeShader(const c8* computeShaderProgram = 0, const c8* pixelShaderEntryPointName = 0,
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_4_0, IShaderConstantSetCallBack* callback = 0, s32 userData = 0) _IRR_OVERRIDE_;
			virtual s32 addComputeShaderFromFile(const io::path& computeShaderProgramFileName, const c8* pixelShaderEntryPointName = 0,
				E_COMPUTE_SHADER_TYPE csCompileTarget = ECST_CS_4_0, IShaderConstantSetCallBack* callback = 0, s32 userData = 0) _IRR_OVERRIDE_;
			virtual s32 addMeshShaderMaterial(const SMeshShaderDesc& desc) _IRR_OVERRIDE_;
			virtual s32 addRayTracingMaterial(const SRayTracingDesc& desc) _IRR_OVERRIDE_;

			// --- IVideoDriver: textures ---
			//! Single texture hook on CNullDriver (same role as
			//! CD3D11Driver::createDeviceDependentTexture()): addTexture(size/name/format),
			//! addTexture(name, IImage*), getTexture(file) and the whole refcounted cache
			//! (Textures/textureArrayLock, grabbed on insertion, dropped on removeTexture()) belong to
			//! the base class and all funnel through here to build the GPU resource. Returns nullptr if
			//! the D3D12 resource could not be created -- CNullDriver then propagates the nullptr to the
			//! caller instead of caching a half-built texture.
			virtual ITexture* createDeviceDependentTexture(IImage* surface, const io::path& name, void* mipmapData = 0) _IRR_OVERRIDE_;
			virtual ITexture* createDeviceDependentTexture(const core::array<ITexture*>& surfaces,
				const E_TEXTURE_TYPE Type, const io::path& name, void* mipmapData = 0) _IRR_OVERRIDE_;

			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name = "rt", const ECOLOR_FORMAT format = ECF_UNKNOWN) _IRR_OVERRIDE_;
			//! arraySlices > 1 creates a true render-target-texture array (see CD3D12Texture.h) -- a
			//! geometry shader writing SV_RenderTargetArrayIndex can route each primitive to its own
			//! slice in a single draw. Combining sampleCount > 1 with an array is rejected (warning +
			//! fallback to arraySlices=1, see CD3D12Driver.cpp) -- MSAA+array is out of scope, same
			//! choice as CD3D11Texture. sampleCount<=1, arraySlices<=1 reproduces the overload above
			//! exactly.
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices,
				E_TEXTURE_TYPE type = ETT_2D) _IRR_OVERRIDE_;
			//! mipLevels != 1 (0 = full chain) gives a single-sample colour target a mip chain (see CD3D12Texture.h).
			virtual ITexture* addRenderTargetTexture(const core::dimension2d<u32>& size,
				const io::path& name, const ECOLOR_FORMAT format,
				u32 sampleCount, u32 sampleQuality, u32 arraySlices,
				E_TEXTURE_TYPE type, u32 mipLevels) _IRR_OVERRIDE_;

			//! 2D array / cube / cube array / 3D texture from N loaded images (see CD3D12Texture.h).
			//! ETT_3D_ARRAY is treated as ETT_3D: no D3D API supports an array of 3D textures.
			virtual ITexture* addTextureArray(const core::array<IImage*>& images, E_TEXTURE_TYPE type, const io::path& name) _IRR_OVERRIDE_;

			//! addUAVTexture() creates a texture a compute shader can write to directly (see
			//! dispatchComputeShaderToTexture()), rather than only a structured buffer.
			virtual ITexture* addUAVTexture3D(const core::vector3d<u32>& size,
				const io::path& name = "uav3d", const ECOLOR_FORMAT format = ECF_A8R8G8B8, u32 mipLevels = 1) _IRR_OVERRIDE_;
			virtual ITexture* addUAVTexture(const core::dimension2d<u32>& size,
				const io::path& name = "uav", const ECOLOR_FORMAT format = ECF_A32B32G32R32F) _IRR_OVERRIDE_;

			// --- IVideoDriver: deferred context (see CD3D12DeferredContext.h) ---
			// Reuses the existing generic IDeferredContext rather than a lighter D3D12-specific
			// interface -- keeps a uniform driver->createDeferredContext()/executeDeferredContext() API
			// across all backends (D3D11/D3D12/generic). CD3D12Driver itself does NOT implement
			// IDeferredContext (unlike CD3D11Driver, which does for its older, now-legacy Option-A
			// path): only CD3D12DeferredContext (a dedicated subclass) implements it, so
			// getDeferredContextControl() keeps IVideoDriver's default body (returns nullptr) without
			// needing an override here.
			virtual IVideoDriver* createDeferredContext() _IRR_OVERRIDE_;
			virtual void executeDeferredContext(IDeferredContext* context) _IRR_OVERRIDE_;

			//! Synchronous upload context: for resources created OUTSIDE a beginScene()/endScene() pair
			//! (texture loading at startup, streaming...), CommandList (owned by the current frame)
			//! cannot be reused. A dedicated allocator + command list, executed immediately and waited
			//! on via the same Fence as endScene().
			//! Synchronous (blocks the CPU until the transfer finishes): only for readbacks. An upload
			//! goes through PendingComputeScope below, which does not wait.
			//!
			//! ALWAYS go through UploadScope below, never call beginUpload()/endUploadAndWait() by hand.
			//!
			//! Two reasons:
			//!  - Concurrency. The upload pipeline (UploadAllocator/UploadCommandList/UploadFence) is a
			//!    single instance shared by the driver and all its deferred contexts, but the engine
			//!    creates textures from multiple threads: CNullDriver::getTexture(files[],Type) loads
			//!    its slices via concurrency::parallel_for, and the game creates textures from PPL
			//!    tasks. Two concurrent Reset() calls on the same command list corrupt recording. D3D11
			//!    didn't have this problem (ID3D11Device is free-threaded and takes initial data
			//!    directly in CreateTexture2D(pInitialData), so no shared command list is involved) --
			//!    this is a D3D12-specific constraint.
			//!  - Early-return paths. Several callers `return` partway through recording on failure;
			//!    without RAII, UploadInProgress would stay true forever and every subsequent upload on
			//!    the driver would fail.
			class UploadScope
			{
			public:
				//! site: E_DRIVER_SYNC_SITE, only read by the profiling counters.
				explicit UploadScope(CD3D12Driver* driver, u32 site = 0);
				~UploadScope();
				UploadScope(const UploadScope&) = delete;
				UploadScope& operator=(const UploadScope&) = delete;

				//! nullptr if the upload pipeline isn't available: record nothing.
				ID3D12GraphicsCommandList* commandList() const { return CmdList; }

				//! Closes, submits and waits for the GPU. Call explicitly when the rest of the code
				//! needs the transfer to be complete (the common case). Idempotent; the destructor
				//! handles it otherwise, including on an early return.
				void endAndWait();

			private:
				CD3D12Driver* Driver;
				std::unique_lock<std::mutex> Lock;
				ID3D12GraphicsCommandList* CmdList;
				u32 Site;
			};

			//! Records GPU work that needs no CPU wait (dispatches, uploads, mip blits) on the owner's
			//! pending list. The list goes to the queue ahead of anything else submitted after it -- an
			//! UploadScope, a frame or deferred-context list, a fence signal -- so ordering matches an
			//! UploadScope's, minus the per-call wait. It also runs ahead of what the open scene recorded:
			//! see orderAfterScene(), to call before opening the scope.
			//!
			//! While the calling thread has the compute queue open (beginQueue()), a scope with `onOpenQueue`
			//! records on the list of that queue instead. The two lists keep their order: opening one for the
			//! direct queue submits the other first, which in turn runs behind all the direct queue has.
			class PendingComputeScope
			{
			public:
				explicit PendingComputeScope(CD3D12Driver* driver, bool onOpenQueue = false);
				//! Submits the list early once it holds a lot of upload memory.
				~PendingComputeScope();
				PendingComputeScope(const PendingComputeScope&) = delete;
				PendingComputeScope& operator=(const PendingComputeScope&) = delete;

				//! nullptr if the list could not be opened: record nothing.
				ID3D12GraphicsCommandList* commandList() const { return CmdList; }
				//! Whether the list is one of the compute queue, with fewer resource states.
				bool isAsync() const { return Owner->ScopeStream == &Owner->Async; }

				//! Keeps a resource alive until the GPU has run the list (staging of a recorded copy).
				void keep(ComPtr<ID3D12Resource> resource);
				//! ComputeDescriptorsPerDispatch slots of a shader-visible CBV/SRV/UAV heap, valid for this
				//! list, and binds that heap. May submit the list: call it first, then commandList().
				//! With `bindless` SD3D12ComputeStream::Bindless is in the same heap.
				bool allocateDescriptors(D3D12_CPU_DESCRIPTOR_HANDLE& cpu, D3D12_GPU_DESCRIPTOR_HANDLE& gpu, bool bindless = false);

			private:
				CD3D12Driver* Owner;
				std::unique_lock<std::mutex> Lock;
				ID3D12GraphicsCommandList* CmdList;
			};

			//! CommandList in a scene; outside one the pending list, so clears and barriers still land.
			class StateRecorder
			{
			public:
				explicit StateRecorder(CD3D12Driver* driver);
				StateRecorder(const StateRecorder&) = delete;
				StateRecorder& operator=(const StateRecorder&) = delete;

				//! nullptr if no list could be opened: record nothing.
				ID3D12GraphicsCommandList* commandList() const { return List; }

				//! Keeps a resource alive until the GPU has run what is recorded here.
				void keep(ComPtr<ID3D12Resource> resource);
				//! Memory to copy a texture from, valid for this list. False on failure (logged).
				bool allocateUpload(UINT64 bytes, ID3D12Resource*& resource, UINT64& offset, u8*& mapped);
				//! Notes when what is recorded here will have run.
				void stamp(CD3D12Texture::SReadbackSlot& readback) const;

			private:
				CD3D12Driver* Driver;
				std::unique_ptr<PendingComputeScope> Scope;
				ID3D12GraphicsCommandList* List;
			};

			//! Submits the pending compute list, if anything is recorded on it; `wait` also blocks until
			//! the GPU has run it. Takes UploadMutex.
			void flushPendingCompute(bool wait = false);

			//! The list an open scene records on.
			ID3D12GraphicsCommandList* getSceneCommandList() const { return CommandList.Get(); }
			//! Whether a resource in `current` needs a barrier to be used in `state`.
			static bool needsTransition(D3D12_RESOURCE_STATES current, D3D12_RESOURCE_STATES state);
			//! Notes that `list`, if it is the open scene's or the compute queue's, uses a resource in `state`,
			//! with a barrier (`transition`). The lists of the direct queue wait on the GPU for the compute
			//! queue when it wrote the resource, or when it uses it and this use writes or transitions.
			void noteUse(SD3D12SceneUse& use, ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES state, bool transition);
			//! Lets the direct queue wait for the compute queue, from its next submission on.
			void wantAsync(UINT64 value);
			//! Whether the calling thread records on the compute queue, see beginQueue().
			bool onComputeQueue() const { return ResourceOwner->ComputeThread.load() == ::GetCurrentThreadId(); }
			//! What a list of the compute queue may name in a barrier, besides COMMON.
			static const UINT ComputeQueueStates = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER |
				D3D12_RESOURCE_STATE_UNORDERED_ACCESS | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
				D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT | D3D12_RESOURCE_STATE_COPY_DEST | D3D12_RESOURCE_STATE_COPY_SOURCE;
			//! `before`, or COMMON when `list` may not name it: what a buffer falls back to between two lists.
			D3D12_RESOURCE_STATES getBufferState(ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES before) const
			{
				return (list == ResourceOwner->Async.List.Get() && (before & ~ComputeQueueStates)) ? D3D12_RESOURCE_STATE_COMMON : before;
			}
			//! Before recording work on a resource outside the scene's list: submits the scene so far, without
			//! waiting, when it already used the resource and this work writes it, needs it in another
			//! state (`changesState`), or reads what the scene wrote.
			void orderAfterScene(const SD3D12SceneUse& use, bool changesState, bool writes);
			//! The calling thread records into the open scene from now on, as any thread may in its turn. For
			//! whatever draws, sets a target, clears, dispatches or copies, not for what only creates or fills
			//! a resource: that may run on another thread at the same time.
			void followScene()
			{
				if (ResourceOwner == this && SceneOpen && SceneThread != ::GetCurrentThreadId())
					SceneThread = ::GetCurrentThreadId();
			}
			//! Whether the use of `buffer` in `state` on `list` needs a barrier, from `before`. Receives and
			//! updates `current`, the buffer's own state, unless a deferred context records `list`.
			bool changeState(ID3D12GraphicsCommandList* list, const void* buffer, D3D12_RESOURCE_STATES state,
				D3D12_RESOURCE_STATES& current, D3D12_RESOURCE_STATES& before);

			//! Resource states of one deferred recording, by slot. A resource's own state follows the
			//! order of submission and cannot describe a list that runs at some later execute().
			struct SRecordedStates
			{
				//! Of a subresource the recording has not used.
				static const D3D12_RESOURCE_STATES Untouched = static_cast<D3D12_RESOURCE_STATES>(-1);
				struct STexture
				{
					CSubresourceStates<D3D12_RESOURCE_STATES> First{ Untouched };	//!< What the recording expects when it starts.
					CSubresourceStates<D3D12_RESOURCE_STATES> Last{ Untouched };
					SSamplePositions SamplePositions;	//!< Of the depth when the recording starts, which may clear it with others.
				};
				std::atomic<ID3D12GraphicsCommandList*> List{ nullptr };
				std::mutex Mutex;	//!< Recorded on one thread, resources may be destroyed on another.
				std::unordered_map<CD3D12Texture*, STexture> Textures;
				std::unordered_map<const void*, D3D12_RESOURCE_STATES> Buffers;	//!< Every list finds a buffer in COMMON.
				//! The resources with a bindless index that are in no state to be read by it right now, and the
				//! BindlessSerial up to which that is known, 0 when the recording reads none. BindlessMutex.
				std::set<CD3D12Texture*> UnreadyTextures;
				std::set<CD3D12HardwareBuffer*> UnreadyBuffers;
				std::atomic<UINT64> BindlessSerial{ 0 };
			};
			//! Those of the deferred context recording `list`, null for any other list.
			SRecordedStates* findRecordedStates(ID3D12GraphicsCommandList* list) const;
			//! A texture or buffer being destroyed.
			void forgetRecordedStates(const void* resource);

			// Textures and buffers with a bindless index, see CD3D12Bindless.cpp.
			//! Before changeState() for such a buffer.
			void openBindlessState(ID3D12GraphicsCommandList* list, CD3D12HardwareBuffer* buffer);
			//! After its state on `list` has changed. The texture is no view. No list: that of the resource itself.
			void noteBindlessState(ID3D12GraphicsCommandList* list, CD3D12HardwareBuffer* buffer, D3D12_RESOURCE_STATES state);
			void noteBindlessState(ID3D12GraphicsCommandList* list, CD3D12Texture* texture, bool ready);
			//! The buffer has another ID3D12Resource than before.
			void replaceBindless(CD3D12HardwareBuffer* buffer);
			//! One of the two is being destroyed. Its index, if any, comes back once the GPU is done with it.
			void forgetBindless(CD3D12Texture* texture, CD3D12HardwareBuffer* buffer, UINT& index);

		private:
			ID3D12GraphicsCommandList* beginUpload();
			void endUploadAndWait(u32 site = 0);
			struct SD3D12ComputeStream;
			//! UploadMutex held by the caller for those below.
			ID3D12GraphicsCommandList* beginPendingComputeLocked(SD3D12ComputeStream& stream);
			void flushStreamLocked(SD3D12ComputeStream& stream);
			//! Both streams.
			void flushPendingComputeLocked();
			void waitUploadFenceLocked(UINT64 value) { waitStreamLocked(Direct, value); }
			void waitStreamLocked(SD3D12ComputeStream& stream, UINT64 value);
			//! The compute queue with its fences, created by the first beginQueue().
			bool createComputeQueue();
			//! The same for everything the compute queue was given so far, before work whose resources are not known.
			void wantAllAsync();
			//! Before each submission to the direct queue.
			void waitForAsync();
		public:

			//! Needed by CD3D12HardwareBuffer/CD3D12Texture to create their ID3D12Resource objects and
			//! allocate their descriptors.
			ID3D12Device2* getDevice() const { return Device.Get(); }

			//! CPU mirror of a material's cbuffer, zeros at first: the constant setters write into it
			//! and each draw or dispatch copies it into the constant ring. Per driver, so that a
			//! deferred context and the immediate driver can use one material from two threads.
			std::vector<u8>& getConstants(const SD3D12UserShaderCBuffer& buffer)
			{
				std::vector<u8>& bytes = Constants[&buffer];
				if (bytes.size() != buffer.Size)
					bytes.assign(buffer.Size, 0);
				return bytes;
			}

			//! Textures and buffers register here, see CLiveDeviceObjects.
			const std::shared_ptr<CLiveDeviceObjects>& getLiveObjects() const { return LiveObjects; }
			CD3D12DescriptorHeapAllocator& getRTVHeap() { return RTVHeap; }
			//! A texture of this driver, or null (logged).
			static CD3D12Texture* checkRegionTexture(ITexture* texture, const c8* caller);
			CD3D12DescriptorHeapAllocator& getSRVHeap() { return CBVSRVUAVHeap; }
			//! Needed by CD3D12Texture for the DSV of a depth render-target-texture
			//! (addRenderTargetTexture(ECF_D32/D24S8/...)).
			CD3D12DescriptorHeapAllocator& getDSVHeap() { return DSVHeap; }

			// ======================= Deferred GPU resource destruction =======================
			//
			// The D3D12 rule this driver used to violate, causing the client to crash at startup.
			//
			// An ID3D12GraphicsCommandList holds NO reference on the resources recorded into it: keeping
			// them alive until the GPU has finished executing the list is the application's
			// responsibility. Releasing an ID3D12Resource still referenced by an in-flight command list
			// produces "OBJECT_DELETED_WHILE_STILL_IN_USE" from the debug layer, then
			// DXGI_ERROR_DEVICE_REMOVED -- after which everything fails, including subsequent
			// CreateCommittedResource calls, and the first resulting texture is one with no Resource, on
			// which lock() crashes.
			//
			// D3D11 didn't have this problem: its runtime takes its own internal reference on anything
			// bound/recorded into a context and only truly releases the object after the GPU is done
			// (automatic deferred destruction). That's why CNullDriver::removeTexture() -- which drops
			// immediately -- is perfectly correct on D3D11 and other drivers, and isn't here. The fix
			// therefore lives in ~CD3D12Texture/~CD3D12HardwareBuffer (the single choke point through
			// which ALL releases pass, regardless of origin: removeTexture(), removeAllTextures(), a
			// replaced RTT, a caller's drop()...), not in removeTexture(), which is just one path among
			// others.
			//
			// Retired resources are stamped with the next fence value to be signaled and released only
			// once the GPU has passed it (drainRetiredResources()).

			//! Takes ownership of the resource and releases it once the GPU is done using it.
			void retireResource(ComPtr<ID3D12Resource>&& resource);

			//! Same, for an ENTIRE descriptor heap (not just a slot) -- used when a per-frame
			//! shader-visible ring/heap or the persistent sampler heap needs to grow (see
			//! growConstantRing()/growShaderVisibleSRVHeap()/growShaderVisibleSamplerHeap() below): the
			//! old heap stays referenced by commands already recorded in this command list until the GPU
			//! has passed them, exactly like an ID3D12Resource.
			void retireResource(ComPtr<ID3D12DescriptorHeap>&& heap);

			//! Same, for a tile pool heap: mappings still queued may name it.
			void retireResource(ComPtr<ID3D12Heap>&& heap);

			//! Same, for a single descriptor slot: reassigning it immediately would let an in-flight
			//! command list read a descriptor already overwritten by another texture.
			void retireDescriptor(CD3D12DescriptorHeapAllocator& heap, UINT index);

			//! Submits everything recorded since beginScene() and waits for the GPU to execute it, then
			//! reopens the command list, restoring its state (shader-visible heaps, render targets,
			//! viewport, scissor, stream-output).
			//!
			//! Call before any CPU readback of a render's result. On the D3D11 immediate context this
			//! problem doesn't exist: by the time the caller reads a texture back, everything it "drew"
			//! into it has already gone to the card. Under D3D12 those draws are still sitting in the
			//! open, unsubmitted command list (endScene() hasn't run yet): a readback copy issued on the
			//! queue would race ahead of them and read the texture as it was BEFORE the render. This is
			//! what made the engine's screenshot capture unreadable.
			//!
			//! With `wait` false the GPU is not waited for: what is submitted next runs after it.
			//! No-op outside beginScene()/endScene() (nothing recorded to submit).
			void flushCommandList(bool wait = true);

			UINT getCurrentFrameIndex() const { return CurrentFrameIndex; }
			UINT getFrameCount() const { return NativeFrameCount; }

			//! This recorder's slot in the owner's fence registry (0: the immediate driver).
			UINT getRecorderSlot() const { return RecorderSlot; }
			//! Fence value this recorder signals once everything recorded so far has executed.
			UINT64 getRecordingFenceValue() const { return FenceValue + 1; }
			//! Completed value of a registry slot's fence; UINT64 max for a slot without one.
			UINT64 getRecorderFenceCompleted(UINT slot) const;
			//! Completed value of the shared upload / pending-compute fence.
			UINT64 getUploadFenceCompleted() const { return UploadFence ? UploadFence->GetCompletedValue() : 0; }

			//! The DEFAULT root signature -- the built-in material layout, see createRootSignature()
			//! and the header comment of CD3D12PSOCache.h. NOT the signature every PSO uses: a user
			//! shader has its own (CD3D12MaterialRenderer::RootSignature). Exposed alongside the PSO
			//! cache so D3D12 material renderers can call CD3D12PSOCache::getOrCreate() directly.
			ID3D12RootSignature* getRootSignature() const { return RootSignature.Get(); }
			CD3D12PSOCache& getPSOCache() { return PSOCache; }

			//! Root signature/PSO/heap dedicated to pixel-shader-blit mipmap generation (see
			//! CD3D12Texture::generateMips() and the header comment of createMipGenPipeline()) --
			//! distinct from RootSignature/PSOCache above, which expect World/View/Proj/clip planes that
			//! this simple blit doesn't need.
			ID3D12RootSignature* getMipGenRootSignature() const { return MipGenRootSignature.Get(); }
			ID3D12PipelineState* getOrCreateMipGenPSO(DXGI_FORMAT rtvFormat);

			// --- Material renderers + arbitrary input layout ---
			// Covers EMT_SOLID, EMT_TRANSPARENT_ALPHA_CHANNEL, EMT_TRANSPARENT_ADD_COLOR,
			// EMT_TRANSPARENT_VERTEX_ALPHA, EMT_TRANSPARENT_ALPHA_CHANNEL_REF and
			// EMT_ONETEXTURE_BLEND via D3D12DefaultShaderHLSL (see CD3D12DefaultShaders.h).
			// No IMaterialRenderer plugin path via addHighLevelShaderMaterial/addShaderMaterial --
			// drawMeshBuffer() calls getPSOForMaterial() directly with the current SMaterial rather
			// than going through the engine's standard material renderer system.
			// descriptor: the IVertexDescriptor of the scene::IMeshBuffer currently being drawn -- null
			// for any caller without a relevant mesh buffer (2D/immediate drawing, shadow volumes,
			// occlusion queries), which then falls back to kS3DVertexInputLayout via
			// resolveInputLayout(). The SMaterial->PSO shader mapping remains EVT_STANDARD-only (VSMain
			// only reads POSITION/NORMAL/COLOR/TEXCOORD0): a "2tcoords"/"tangents" descriptor produces a
			// correct input layout (extra TEXCOORD1/TANGENT/BINORMAL attributes are declared with the
			// right offset/format) but those extra attributes are still ignored by the default shader.
			//! primitiveType: the topology actually submitted to IASetPrimitiveTopology by the caller
			//! (drawMeshBuffer()) -- determines key.TopologyType (POINT/LINE/TRIANGLE), unless an HS is
			//! bound on the active renderer (forces PATCH, see the implementation). Defaults to
			//! EPT_TRIANGLES for callers without a mesh buffer (2D/immediate drawing, shadow volumes,
			//! occlusion queries).
			SPSOKey buildPSOKeyFromMaterial(const SMaterial& material, IVertexDescriptor* descriptor = nullptr,
				scene::E_PRIMITIVE_TYPE primitiveType = scene::EPT_TRIANGLES) const;
			ID3D12PipelineState* getPSOForMaterial(const SMaterial& material, IVertexDescriptor* descriptor = nullptr,
				scene::E_PRIMITIVE_TYPE primitiveType = scene::EPT_TRIANGLES,
				D3D12_INDEX_BUFFER_STRIP_CUT_VALUE stripCut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED);

			//! Converts a generic IVertexDescriptor (the same attributes used for the input layout, see
			//! kS3DVertexInputLayout) into a D3D12_SO_DECLARATION_ENTRY declaration plus per-slot
			//! strides, for the D3D12_STREAM_OUTPUT_DESC of a geometry-shader stream-output PSO (see
			//! getPSOForMaterial()) -- same calculation as CD3D11VertexDescriptor::rebuildOutput() on the
			//! D3D11 side (semantic name/index/component count derived from
			//! E_VERTEX_ATTRIBUTE_SEMANTIC/TYPE/COUNT), but generic (IVertexAttribute) rather than a
			//! dedicated D3D11 subclass, since D3D12 doesn't need a separate CD3D12VertexDescriptor
			//! object for this. Returns false (outEntries empty) if descriptor is null or has no
			//! attributes.
			static bool buildStreamOutputDeclaration(IVertexDescriptor* descriptor,
				std::vector<D3D12_SO_DECLARATION_ENTRY>& outEntries, std::vector<UINT>& outStrides);

			//! Input-layout equivalent of buildStreamOutputDeclaration() above -- see its implementation
			//! comment (CD3D12Driver.cpp) for why it's generic rather than a dedicated
			//! CD3D12VertexDescriptor subclass. Returns false (outElements empty) if descriptor is null
			//! or has no attributes.
			static bool buildInputLayoutDescription(IVertexDescriptor* descriptor,
				std::vector<D3D12_INPUT_ELEMENT_DESC>& outElements);

			//! Resolves descriptor to a D3D12_INPUT_ELEMENT_DESC[]/count, via
			//! buildInputLayoutDescription() (stored in storage, which must outlive the use of
			//! outElements) if descriptor is non-null and valid, otherwise kS3DVertexInputLayout. Single
			//! resolution point shared by buildPSOKeyFromMaterial()/getPSOForMaterial() so they always
			//! agree on the same layout for the same descriptor.
			void resolveInputLayout(IVertexDescriptor* descriptor,
				std::vector<D3D12_INPUT_ELEMENT_DESC>& storage,
				const D3D12_INPUT_ELEMENT_DESC*& outElements, UINT& outCount) const;

			// --- IMaterialRendererServices, the IShaderConstantSetCallBack side of the API
			// (see addHighLevelShaderMaterial() above). All the methods below only make sense during
			// the call to CallBack->OnSetConstants() from bindDrawState() (see CD3D12Driver.cpp):
			// ActiveUserShader points at the active user shader's registration there, nullptr otherwise.
			virtual void setBasicRenderStates(const SMaterial& material, const SMaterial& lastMaterial,
				bool resetAllRenderstates) _IRR_OVERRIDE_ {}
			virtual s32 getVertexShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual s32 getPixelShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setVertexShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;
			virtual bool setPixelShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			//! GS-side counterparts of VS/PS above.
			virtual s32 getGeometryShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual bool setGeometryShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setGeometryShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			//! Same, for HS/DS (same -1/false defaults as IMaterialRendererServices.h for CS, not yet
			//! overridden below).
			virtual s32 getHullShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual bool setHullShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setHullShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			virtual s32 getDomainShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual bool setDomainShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setDomainShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;
			//! Same, for CS. ActiveMaterialRendererIndex (see dispatchComputeShader()) is updated
			//! before calling CallBack->OnSetConstants(), same convention as bindDrawState() for the
			//! graphics stages.
			virtual s32 getComputeShaderConstantID(const c8* name) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const f32* floats, int count) _IRR_OVERRIDE_;

			//! Int interface for the above.
			virtual bool setComputeShaderConstant(s32 index, const s32* ints, int count) _IRR_OVERRIDE_;

			//! Wider scalar types, every stage. Shader model decides what is usable, not the API.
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
			virtual bool setComputeShaderConstant(s32 index, const u32* uints, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const f64* doubles, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const s64* longs, int count) _IRR_OVERRIDE_;
			virtual bool setComputeShaderConstant(s32 index, const u64* ulongs, int count) _IRR_OVERRIDE_;

			//! Register-based path (assembly shaders): not applicable here, see addShaderMaterial().
			virtual void setVertexShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;
			virtual void setPixelShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;
			virtual void setGeometryShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;
			virtual void setHullShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;
			virtual void setDomainShaderConstant(const f32* data, s32 startRegister, s32 constantAmount = 1) _IRR_OVERRIDE_;
			virtual IVideoDriver* getVideoDriver() _IRR_OVERRIDE_ { return this; }

		private:
			bool createDeviceAndQueue();
			bool createSwapChain(HWND hwnd, const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space);
			bool createDescriptorHeaps();
			void updateRenderTargetViews();
			/** @brief Waits for the GPU, resizes the swap chain and rebuilds back-buffer RTVs and depth.
			 *  @param size New client size; never called with a scene open.
			 *  @param space Colour space to change to, or SwapchainColorSpace. */
			void applyResize(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space, s32 newFrameLatency = -1);
			bool createDepthStencilBuffer(UINT width, UINT height);
			//! Depth/stencil buffer dedicated to a render-target-texture, cached by size (same pooling
			//! strategy -- "one buffer per distinct size, reused across calls" -- as
			//! CD3D11Driver::DepthBuffers/checkDepthBuffer()). Created on demand from DSVHeap (see
			//! SD3D12RTTDepthBuffer below); never freed before the driver is destroyed (no
			//! removeDepthSurface() equivalent here: RTT sizes used by an application generally stay
			//! stable once the scene is loaded). Returns nullptr if DSVHeap is full or resource creation
			//! fails (error already logged) -- setRenderTarget() then simply disables depth-testing for
			//! that target (same fallback behavior as HasDepthStencilBuffer=false for the back buffer).
			//! sampleCount (default 1) selects/creates the pool entry matching that sample count -- see
			//! the SD3D12RTTDepthBuffer::SampleCount comment.
			SD3D12RTTDepthBuffer* checkRTTDepthBuffer(const core::dimension2d<u32>& size, UINT sampleCount = 1);
			//! Creates RootSignature, the DEFAULT layout: the 7 fixed driver parameters
			//! (WorldConstantSlot..FogConstantSlot) and no user CBV table, with GS/HS/DS root access
			//! denied. This is the signature the ~24 built-in materials share (none of them reflects a
			//! cbuffer, and compileBuiltIn() only ever produces a VS+PS), and the one every path that
			//! draws with the built-in solid shaders uses directly: getOrCreateAuxPSO() (shadow volumes,
			//! occlusion queries) and drawStencilShadow(). Just getOrCreateRootSignature() on the
			//! built-in layout key, so it populates the same cache rather than creating a private object.
			bool createRootSignature();

			//! Builds `renderer`'s own root signature (CD3D12MaterialRenderer::RootSignature) and its
			//! per-draw table bind plan (UserCBVTables) from the cbuffers reflectCBuffer() found on each
			//! stage. Emits the 7 fixed driver parameters, then one CBV b0..b7 descriptor table per
			//! (stage, register space) pair that stage actually declares a cbuffer at -- walked in
			//! E_D3D12_USER_CBV_STAGE order, space ascending, so the layout is a pure function of that
			//! set. Root access is denied for GS/HS/DS when `renderer` has no such blob, and
			//! ALLOW_STREAM_OUTPUT is set only for a material that has a GS.
			//!
			//! Deduplicates through getOrCreateRootSignature(): two materials whose shaders declare the
			//! same (stage, space) pairs and have the same stages present share one ID3D12RootSignature.
			//! Returns false (already logged) if serialization/creation fails -- the caller must then
			//! not register the material, since getPSOForMaterial() cannot build a PSO without it.
			bool buildMaterialRootSignature(CD3D12MaterialRenderer* renderer);

			//! The root signature to build a PSO against, to hash into SPSOKey::RootSignatureHash and
			//! to bind with SetGraphicsRootSignature() for a draw using `renderer` -- the SINGLE
			//! definition of that choice, deliberately not spelled out at each of its call sites
			//! (buildPSOKeyFromMaterial(), getPSOForMaterial(), bindDrawState(), runOcclusionQuery()).
			//! D3D12 requires the root signature bound at draw time to be the PSO's, and the PSO cache
			//! is keyed on it, so three separate copies of "renderer's own, or the default" would be
			//! three chances to drift apart into a silently mismatched draw.
			//!
			//! Falls back to the default layout (RootSignature) for a null renderer -- a "foreign"
			//! IMaterialRenderer or an unregistered MaterialType, which draws with the built-in
			//! EMT_SOLID shaders (see choosePixelShaderForMaterial()) and therefore wants exactly the
			//! signature those were compiled against.
			ID3D12RootSignature* rootSignatureForRenderer(const CD3D12MaterialRenderer* renderer) const
			{
				return (renderer && renderer->RootSignature) ? renderer->RootSignature.Get() : RootSignature.Get();
			}

			//! Returns the cached root signature for `layoutKey`, creating it on first use. `layoutKey`
			//! is the bitmask buildMaterialRootSignature() computes: bit
			//! (stage*MaxUserShaderRegisterSpaces + space) set = that pair needs a CBV table, and bit
			//! (UserCBVLayoutStageBit + stage) set = that stage's shader exists, and PixelUAVLayoutBit set =
			//! the pixel shader declares UAVs. Because the key fully
			//! determines the parameter list, one entry per distinct layout is enough -- every built-in
			//! material, and every user shader with the same cbuffer shape, resolves to the same object.
			//! Returns nullptr on failure (already logged).
			ID3D12RootSignature* getOrCreateRootSignature(u32 layoutKey);

			//! Bit offset, inside a getOrCreateRootSignature() layout key, of the 5 "this stage's shader
			//! exists" flags -- placed above the ED3D12UCS_COUNT*MaxUserShaderRegisterSpaces table bits.
			static const u32 UserCBVLayoutStageBit = ED3D12UCS_COUNT * MaxUserShaderRegisterSpaces;
			//! Set for a pixel shader that declares UAVs: the u0..u7 table comes last.
			static const u32 PixelUAVLayoutBit = 1u << (UserCBVLayoutStageBit + ED3D12UCS_COUNT);
			//! The vertex stage is a mesh shader and the hull stage an amplification shader.
			static const u32 MeshLayoutBit = PixelUAVLayoutBit << 1;
			//! Set for a shader that reads the arrays of IrrBindless.hlsl: their two tables come behind.
			static const u32 BindlessLayoutBit = MeshLayoutBit << 1;

			//! Compiles the mipmap-generation HLSL shader (D3D12MipGenShaderHLSL,
			//! CD3D12DefaultShaders.h -- full-screen triangle from SV_VertexID, bilinear sampling of the
			//! parent mip acting as an implicit 2x2 box filter) and creates its dedicated root signature
			//! (one SRV t0 table + a static linear/clamp sampler, pixel-shader visible only -- no
			//! b0/b1/b2: this blit has no transform or clip planes to apply), the blits
			//! taking their SRV from the pending list's descriptors. Called
			//! once from initDriver(), after createRootSignature(). Non-fatal on failure (like
			//! createStreamOutputResources()): only regenerateMipMapLevels()/texture loading with
			//! ETCF_CREATE_MIP_MAPS active are affected, not the rest of the driver.
			bool createMipGenPipeline();

			//! Registers the built-in CD3D12MaterialRenderer objects, one per E_MATERIAL_TYPE value,
			//! same order as the enum in EMaterialTypes.h (needed so the registration index
			//! (addMaterialRenderer()) matches MaterialType, same convention as
			//! CD3D11Driver::createMaterialRenderers()/CNullDriver::sBuiltInMaterialTypeNames). Each
			//! CD3D12MaterialRenderer compiles its own VS/PS (CD3D12MaterialRenderer::compileBuiltIn(),
			//! see CD3D12MaterialRenderer.h/.cpp) from D3D12DefaultShaderHLSL -- same division of
			//! responsibility as CD3D11Driver::createMaterialRenderers()/CD3D11MaterialRenderer (the
			//! renderer compiles, the driver just orchestrates which entry point/blend mode goes with
			//! which E_MATERIAL_TYPE). Called once from initDriver(), after createRootSignature().
			bool createBuiltInMaterialRenderers();

			//! Returns the CD3D12MaterialRenderer registered for material.MaterialType, or nullptr
			//! (index out of range, or a "foreign" renderer -- see SD3D12MaterialRendererEntry::Native).
			//! Factors out the same check made by
			//! choosePixelShaderForMaterial()/chooseVertexShaderForMaterial()/buildPSOKeyFromMaterial().
			const CD3D12MaterialRenderer* getNativeMaterialRenderer(const SMaterial& material) const;

			//! The VS/PS of the EMT_SOLID renderer (always registered first by
			//! createBuiltInMaterialRenderers(), see initDriver()) -- the fallback used wherever this
			//! driver needs a "base opaque shader":
			//! choosePixelShaderForMaterial()/chooseVertexShaderForMaterial() for a MaterialType that was
			//! never registered, buildShadowVolumeStencilKey()/getOrCreateAuxPSO()/drawStencilShadow()
			//! for the auxiliary shadow-volume PSOs (which have no relevant SMaterial). Returns nullptr
			//! before createBuiltInMaterialRenderers() has run (never happens in practice: initDriver()
			//! fails before anything else calls these functions).
			ID3DBlob* getSolidVertexShader() const;
			ID3DBlob* getSolidPixelShader() const;

			//! Chooses the pixel shader blob to use for this SMaterial -- read from the
			//! CD3D12MaterialRenderer registered for material.MaterialType (see MaterialRenderers),
			//! whether a built-in type (createBuiltInMaterialRenderers()) or a user shader
			//! (registerUserShaderMaterial()). Used both by buildPSOKeyFromMaterial() (to hash the right
			//! PS into the key) and getPSOForMaterial() (to compile the PSO with the right bytecode) --
			//! keeps the two in sync.
			//! A non-null descriptor with getID()==EVT_2TCOORDS switches to renderer->PS2TCoords when
			//! that renderer has one (the multi-texture materials), otherwise falls back silently to
			//! renderer->PS.
			ID3DBlob* choosePixelShaderForMaterial(const SMaterial& material, IVertexDescriptor* descriptor = nullptr) const;

			//! Vertex-shader counterpart of choosePixelShaderForMaterial() above; same
			//! descriptor->VS2TCoords switch.
			ID3DBlob* chooseVertexShaderForMaterial(const SMaterial& material, IVertexDescriptor* descriptor = nullptr) const;

			//! Shared registration path for addHighLevelShaderMaterial()/
			//! addHighLevelShaderMaterialFromFiles() (once the HLSL sources have been reduced to
			//! strings): builds a CD3D12MaterialRenderer, delegates compilation+reflection to it
			//! (CD3D12MaterialRenderer::compileFromHLSL(), see CD3D12MaterialRenderer.h/.cpp -- same
			//! division of responsibility as CD3D11Driver::addHighLevelShaderMaterial()/
			//! CD3D11MaterialRenderer), then registers it via addMaterialRenderer() -- returns the index
			//! obtained (the SMaterial::MaterialType to use), or -1 on a compilation/reflection failure
			//! (already logged). geometryShaderProgram is compiled/reflected, as are
			//! hullShaderProgram/domainShaderProgram (which must be supplied together -- see
			//! CD3D12MaterialRenderer::compileFromHLSL()). vertexTypeOut is only grabbed/stored
			//! (CD3D12MaterialRenderer::StreamOutputVertexType) if geometryShaderProgram is non-null.
			//! baseMaterial: the user shader inherits the blend state of the corresponding built-in
			//! material (see CD3D12MaterialRenderer::BaseMaterialType) -- same role as a
			//! CD3D11MaterialRenderer's BaseRenderer, whose OnSetMaterial() delegates blend states to the
			//! base renderer.
			s32 registerUserShaderMaterial(
				const c8* vertexShaderProgram, const c8* vertexShaderEntryPointName,
				E_VERTEX_SHADER_TYPE vsCompileTarget,
				const c8* pixelShaderProgram, const c8* pixelShaderEntryPointName,
				E_PIXEL_SHADER_TYPE psCompileTarget,
				const c8* geometryShaderProgram, const c8* geometryShaderEntryPointName,
				E_GEOMETRY_SHADER_TYPE gsCompileTarget,
				const c8* hullShaderProgram, const c8* hullShaderEntryPointName, E_HULL_SHADER_TYPE hsCompileTarget,
				const c8* domainShaderProgram, const c8* domainShaderEntryPointName, E_DOMAIN_SHADER_TYPE dsCompileTarget,
				IVertexDescriptor* vertexTypeOut,
				IShaderConstantSetCallBack* callback, E_MATERIAL_TYPE baseMaterial, s32 userData);
			//! The end of every registration: root signature, callback and blending of a compiled renderer, which
			//! this drops. Returns the material type, or -1.
			s32 registerCompiledMaterial(CD3D12MaterialRenderer* renderer, IShaderConstantSetCallBack* callback,
				E_MATERIAL_TYPE baseMaterial, s32 userData);

			//! Separate root signature for compute (no graphics state to share) -- SRV t0 table (Src
			//! buffer), UAV u0 table (Dst buffer), CBV b0..b7/space0 table (user cbuffers, same
			//! convention as MaxUserShaderCBVSlotsPerStage on the graphics side). Called once at init,
			//! like createRootSignature(). Kernels with IrrBindless.hlsl have one with two more tables.
			bool createComputeRootSignature();

			//! Compute PSO cache, keyed by a hash of the CS blob pointer (same scheme as VSHash/PSHash in
			//! SPSOKey) -- no need for a key as rich as SPSOKey here, a compute shader has no
			//! blend/depth/rasterizer/input layout to fix. Creates the PSO on the first call for a given
			//! blob, reuses it afterward.
			ID3D12PipelineState* getOrCreateComputePSO(ID3DBlob* computeShader, bool bindless);

			//! Brings a compute buffer's device copy up to date (creating it on first use) and returns
			//! it; 0 (logged) when the buffer is empty or the allocation failed. Mirrors
			//! CD3D11Driver::prepareComputeBuffer(). Must be called OUTSIDE an UploadScope: creating
			//! or updating a buffer opens one of its own and UploadMutex is not recursive.
			CD3D12HardwareBuffer* prepareComputeBuffer(scene::IComputeBuffer* buffer);
			//! The same without a place in the scene, for something a loader thread may do.
			CD3D12HardwareBuffer* updateComputeBuffer(scene::IComputeBuffer* buffer);
			//! For the buffers of a mesh, which must not be empty.
			CD3D12HardwareBuffer* updateMeshBuffer(scene::IVertexBuffer* buffer);
			CD3D12HardwareBuffer* updateMeshBuffer(scene::IIndexBuffer* buffer);

			// --- acceleration structures ---
			//! Brings the buffers up to date and describes the build of a mesh from them.
			bool describeRayMesh(const std::vector<SRayTriangles>& parts, bool allowUpdate, SD3D12RayBuild& build);
			void describeRayScene(D3D12_GPU_VIRTUAL_ADDRESS instances, u32 count, SD3D12RayBuild& build);
			//! On `list`: that of `recorder`, or the pending one for null.
			bool recordRayBuild(ID3D12GraphicsCommandList* list, const CD3D12Driver* recorder, const CD3D12AccelerationStructure& target,
				const SD3D12RayMemory& scratch, SD3D12RayBuild& build, bool refit);
			//! Moves a mesh to memory of the right size once the GPU has said what that is.
			void compactRayMesh(CD3D12AccelerationStructure& mesh);
			//! What `list` finds at t<slot>, 0 for nothing.
			D3D12_GPU_VIRTUAL_ADDRESS useRayScene(u32 slot, ID3D12GraphicsCommandList* list);
			//! The state object and the shader tables of a compiled material. False (logged) on failure.
			bool createRayPipeline(CD3D12MaterialRenderer& renderer);
			//! On a deferred context: what the open recording uses, and the meshes of the scenes it builds.
			void holdForRecording(CD3D12AccelerationStructure* structure);
			void finishRecordedRayScenes(bool executed);
			std::vector<CD3D12AccelerationStructure*> HeldForRecording;
			std::vector<std::pair<CD3D12AccelerationStructure*, std::vector<std::shared_ptr<SD3D12RayMemory> > > > RecordedRayScenes;
			//! The ResourceOwner's only: a place for the size of a compacted mesh, -1 for none left.
			s32 takeRaySize();
			std::shared_ptr<SD3D12RaySizes> RaySizes;
			SD3D12SceneUse RayUse; //!< Of all structures.
			bool HasRayQuery = false; //!< Raytracing tier 1.1, and Dxil has shader model 6.5.
			//! Brings the graphics buffers up to date that `material` reads. Before a draw takes anything of
			//! the scene's command list: an upload can submit it and start another one.
			void prepareGraphicsBuffers(const SMaterial& material);
			//! What a draw with `renderer` reads at t<slot>, null for zeros.
			CD3D12HardwareBuffer* getGraphicsBuffer(u32 slot, const CD3D12MaterialRenderer& renderer);
			//! PIXEL and NON_PIXEL_SHADER_RESOURCE when `material` reads the buffer at a graphics slot, else 0.
			D3D12_RESOURCE_STATES getGraphicsReadState(const scene::IComputeBuffer* buffer, const SMaterial& material);

			//! The shared tail of every compute dispatch: prepares the slots' buffers, transitions
			//! them, fills the three descriptor tables (16 SRV, 16 UAV, 8 CBV) from
			//! ComputeDescriptorHeap with null descriptors in the unbound slots, runs the material's
			//! OnSetConstants(), then Dispatch()es -- or ExecuteIndirect()s with `indirectArgs` -- with
			//! UAV barriers after. The immediate driver records on the pending compute list and does
			//! not wait; a deferred context still runs it on an UploadScope and waits.
			//! `rays`: for dispatchRays(), with the number of rays for groupCount and no arguments. False if nothing ran.
			bool dispatchBoundResources(const core::vector3d<u32>& groupCount,
				CD3D12HardwareBuffer* indirectArgs, u32 indirectOffset, bool rays = false);

			//! Creates the stream's descriptor heap and the two null buffer descriptors on first use.
			bool ensureComputeDescriptorHeap(SD3D12ComputeStream& stream);
			//! Creates the two ID3D12CommandSignatures (dispatch, draw-indexed) on first use.
			bool ensureCommandSignatures();

			ID3D12CommandSignature* getDrawSignature(D3D12_INDIRECT_ARGUMENT_TYPE type, u32 stride);

			//! The arguments are checked already. No mesh buffer: a dispatchMeshIndirect().
			bool drawIndirect(const scene::IMeshBuffer* mb, const SIndirectDraw& draw);

			//! Copies a CPU-only descriptor (SRV or UAV, same CBV/SRV/UAV heap as the CBVs -- see
			//! allocateUserCBVTable()) into the next free slot of the current frame's shader-visible
			//! heap. Generalization of allocateSRVTableSlot() for an already-resolved handle
			//! (CD3D12HardwareBuffer::getShaderResourceView()/getUnorderedAccessView()) rather than a
			//! CD3D12Texture -- reused by dispatchComputeShader().
			D3D12_GPU_DESCRIPTOR_HANDLE allocateDescriptorTableSlot(D3D12_CPU_DESCRIPTOR_HANDLE cpuHandle);

			//! Translates an E_BLEND_FACTOR (SMaterial.h, decoded from MaterialTypeParam via
			//! unpack_textureBlendFunc() for EMT_ONETEXTURE_BLEND) to the equivalent D3D12_BLEND.
			//! forAlphaChannel substitutes the "_COLOR" variants (not valid on
			//! SrcBlendAlpha/DestBlendAlpha under D3D12 -- the validation layer rejects them) with their
			//! closest "_ALPHA" equivalent; since this driver applies the same factor to RGB and alpha
			//! (see SPSOKey::CustomSrcBlend/CustomDestBlend), this is the least surprising approximation
			//! rather than decoding unpack_textureBlendFuncSeparate() (distinct RGB/alpha factors, not
			//! done here).
			static D3D12_BLEND getD3D12BlendFactor(E_BLEND_FACTOR factor, bool forAlphaChannel);
			//! E_BLEND_OPERATION to D3D12_BLEND_OP.
			static D3D12_BLEND_OP getD3D12BlendOp(u32 operation);
			//! Whether a draw with this material needs SMaterial::BlendConstant
			bool usesBlendConstant(const SMaterial& material, const CD3D12MaterialRenderer* renderer) const;
			void warnSecondSource() const;
			static D3D12_DEPTH_STENCILOP_DESC getD3D12StencilFace(const SStencilFace& face);

			//! Translates an E_COMPARISON_FUNC (SMaterial::ZBuffer) to the equivalent
			//! D3D12_COMPARISON_FUNC, a direct mapping with no inversion -- same approach as
			//! CD3D11Driver::getDepthFunction(). This fork uses a reversed depth convention (see
			//! clearZBuffer()/the SMaterial::ZBuffer=ECFN_GREATER default): this mapping just exposes the
			//! comparison requested by the material faithfully; the "reversed" semantics come from the
			//! 0.0f clear value and the projection matrix (CMatrix4::buildProjectionMatrixPerspectiveFovLH),
			//! not from here.
			static D3D12_COMPARISON_FUNC getD3D12DepthFunc(E_COMPARISON_FUNC func);

			void waitForFrame(UINT frameIndex);
			UINT64 signalFence();
			bool reachTicket(u64 ticket, bool wait);

			//! Creates, for each frame-in-flight, the constant buffer ring (b0/b1) and shader-visible SRV
			//! heap described on SD3D12FrameContext. Called once at init, after
			//! createRootSignature()/createBuiltInMaterialRenderers().
			bool createFrameDrawResources();

			//! Creates the pair of resources, with 8 bytes per target, used as the "buffer filled size" counter for
			//! SOSetTargets -- StreamOutputCounter (default heap, D3D12_RESOURCE_STATE_STREAM_OUT at
			//! rest, the only valid state for BufferFilledSizeLocation) and StreamOutputCounterUpload
			//! (upload heap, permanently holding zeros, the source for the reset copied in
			//! resetStreamOutputCounter() before each new SO target). Called once at init, like
			//! createFrameDrawResources()/createNullTexture().
			bool createStreamOutputResources();

			//! Resets StreamOutputCounter to 0 (CopyBufferRegion from StreamOutputCounterUpload) before
			//! binding it via SOSetTargets -- unlike D3D11's SOSetTargets(..., pOffsets), D3D12 offers no
			//! implicit reset of the fill counter: without this, a stream-output pass would keep writing
			//! after the previous call's contents instead of restarting from offset 0 of the target
			//! buffer.
			void resetStreamOutputCounter();

			//! Creates the 1x1 opaque white fallback texture used when SMaterial::getTexture(0) is null
			//! -- the default shader always samples BaseTexture, so the t0 descriptor table must always
			//! point at something valid (same reasoning as NullTexture in CD3D11Driver).
			bool createNullTexture();

			//! Sub-allocates sizeBytes from the current frame's constant ring (see SD3D12FrameContext),
			//! copies data into it, and returns the GPU address to pass to
			//! SetGraphicsRootConstantBufferView. Grows the ring on demand (growConstantRing()) if the
			//! current capacity is insufficient -- only returns 0 (logs a warning rather than crashing)
			//! if THAT growth attempt fails (CreateCommittedResource/Map, e.g. GPU memory exhausted).
			D3D12_GPU_VIRTUAL_ADDRESS allocateConstant(const void* data, size_t sizeBytes);

			//! Grows the frame's ConstantRing so it can hold at least minCapacity bytes: creates a new
			//! upload buffer (current capacity doubled until it covers minCapacity), maps it, then
			//! retires the old one via retireResource() -- GPU addresses already recorded in this command
			//! list for earlier allocations THIS frame stay valid (they point into the old buffer, kept
			//! alive until the GPU has consumed it), so no copy is needed: new allocations simply restart
			//! at offset 0 in the new buffer. Returns false if creation fails (the caller keeps the old
			//! ring as-is).
			bool growConstantRing(SD3D12FrameContext& frame, UINT64 minCapacity);

			//! Worst case number of descriptors a single draw could consume in the frame's shader-visible
			//! heap: the SRV t0..t8 table (MaxUserShaderTextureSlots) plus one CBV b0..b7 table
			//! (MaxUserShaderCBVSlotsPerStage) for every (stage, register space) pair that could exist --
			//! ED3D12UCS_COUNT stages (VS/PS/GS/HS/DS) x MaxUserShaderRegisterSpaces.
			//!
			//! bindDrawState() no longer reserves this: with a per-material root signature it knows
			//! exactly which tables the material declares (CD3D12MaterialRenderer::UserCBVTables) and
			//! reserves only those, so a built-in material asks for MaxUserShaderTextureSlots rather
			//! than this bound. What still uses it is the compute path
			//! (dispatchComputeShader()/readComputeShaderOutput()), as a deliberately conservative
			//! bound over the compute root signature's much smaller SRV+UAV+CBV table set --
			//! reserveShaderVisibleSRVDescriptors() only ENSURES capacity, it does not consume, so
			//! over-reserving there costs nothing but an earlier heap growth.
			//!
			//! The MaxUserShaderRegisterSpaces factor is NOT optional and was missing here: this used to
			//! reserve ED3D12UCS_COUNT tables while bindDrawState() allocated
			//! ED3D12UCS_COUNT * MaxUserShaderRegisterSpaces of them, so allocateUserCBVTable() could
			//! still hit its own growShaderVisibleSRVHeap() path midway through a draw -- exactly what
			//! reserving up front is meant to prevent (see reserveShaderVisibleSRVDescriptors() below).
			//! The SRV table handle already written into root argument TextureTableSlot then pointed
			//! into the abandoned heap: EXECUTION ERROR #554 SET_DESCRIPTOR_HEAP_INVALID / wrong
			//! textures, varying from frame to frame with when the growth happened.
			static const UINT MaxShaderVisibleSRVDescriptorsPerDraw =
				MaxUserShaderTextureSlots +
				ED3D12UCS_COUNT * MaxUserShaderRegisterSpaces * MaxUserShaderCBVSlotsPerStage;

			//! Ensures `frame`'s shader-visible heap has room for `count` more descriptors, growing it if
			//! needed.
			//!
			//! Must be called BEFORE a draw's first SetGraphicsRootDescriptorTable(), never in between.
			//! growShaderVisibleSRVHeap() creates a NEW heap and binds it to the command list
			//! (rebindShaderVisibleHeaps()): any GPU handle already placed in a root argument then points
			//! into the OLD heap, which is no longer the one bound at draw time. D3D12 rejects exactly
			//! that (EXECUTION ERROR #554 SET_DESCRIPTOR_HEAP_INVALID) and the draw samples wrong
			//! descriptors. Reserving a draw's worst case up front guarantees that, if growth happens, it
			//! happens BEFORE any root argument of that draw is set: all its handles then come from the
			//! same heap, the one that will be bound.
			bool reserveShaderVisibleSRVDescriptors(SD3D12FrameContext& frame, UINT count);

			//! Copies the CPU-only SRV descriptors of MaxUserShaderTextureSlots textures (or NullTexture
			//! for any null/SRV-less entry -- the normal case for any register beyond the number of
			//! layers actually used by the material, see SMaterial::TextureLayer[]) into the next free,
			//! CONTIGUOUS slots of the current frame's shader-visible heap, and returns the GPU handle of
			//! the first one (t0) to pass to SetGraphicsRootDescriptorTable -- the table covers t0..t8
			//! (see createRootSignature()). All 9 slots are always filled (rather than precisely
			//! reflecting the registers used by the current shader): this makes non-contiguous registers
			//! (e.g. a shader skipping t2) transparent for free, since D3D12 only requires the root
			//! signature to be a superset, not an exact match -- see the MaxUserShaderTextureSlots
			//! comment. Grows the frame's shader-visible heap on demand (growShaderVisibleSRVHeap()) if
			//! needed -- only returns a null handle if THAT growth fails, or if no fallback texture is
			//! available for slot 0.
			//! renderer: when non-null, an empty register whose shader declares a non-2D dimension
			//! (TextureCube, Texture3D, arrays...) gets a null descriptor of that dimension instead of
			//! NullTexture's 2D one; an empty 2D register still reads NullTexture.
			D3D12_GPU_DESCRIPTOR_HANDLE allocateSRVTableSlot(const std::array<CD3D12Texture*, MaxUserShaderTextureSlots>& textures,
				const CD3D12MaterialRenderer* renderer = nullptr);

			//! Grows the frame's ShaderVisibleSRVHeap so it can hold at least minCapacity more
			//! descriptors starting at ShaderVisibleSRVNext: creates a new shader-visible heap (current
			//! capacity doubled until it covers the need), retires the old one via retireResource() (same
			//! lifetime guarantees as an ID3D12Resource -- see its comment), resets ShaderVisibleSRVNext
			//! to 0 (nothing to copy, no allocation already made this frame will be requested at a
			//! different index) and binds the new heap to the current command list
			//! (rebindShaderVisibleHeaps()). Returns false if creation fails (the caller keeps the old
			//! heap as-is).
			bool growShaderVisibleSRVHeap(SD3D12FrameContext& frame, UINT minCapacity);

			//! Writes MaxUserShaderCBVSlotsPerStage contiguous CBV descriptors into the current frame's
			//! shader-visible heap (same CBV/SRV/UAV heap as allocateSRVTableSlot(), different descriptor
			//! type) for the ONE table at register space `space` (0..MaxUserShaderRegisterSpaces-1):
			//! one descriptor per buffer entry whose Space matches, placed at slot
			//! SD3D12UserShaderCBuffer::BindPoint (previously uploaded into the constant ring via
			//! allocateConstant()) -- entries for a DIFFERENT space in `buffers` are skipped, since
			//! each space gets its own root-signature table/call (see bindDrawState()). Remaining
			//! slots left as a null CBV (BufferLocation=0) so the whole bound table stays valid even
			//! if the shader doesn't read every register. Grows the frame's shader-visible heap on
			//! demand (growShaderVisibleSRVHeap()) if needed. Returns a null handle if no buffer
			//! matches `space` or if this growth fails.
			D3D12_GPU_DESCRIPTOR_HANDLE allocateUserCBVTable(const std::vector<SD3D12UserShaderCBuffer>& buffers, UINT space);

			//! Translates an SMaterialLayer's filtering/addressing settings into a D3D12_SAMPLER_DESC.
			//! Takes the MaxUserShaderTextureSlots layers (s0..s8, see
			//! createRootSignature()/allocateSRVTableSlot()) -- deduplicates the whole combination of all
			//! 9 via SamplerCombinationCache (not independent per-slot caches: the sampler table covers
			//! s0..s8 contiguously, so all 9 slots must be reserved/created together), then copies the
			//! CPU-only descriptors, contiguously, into the persistent shader-visible sampler heap -- same
			//! D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER heap as before, always allocated in groups of
			//! MaxUserShaderTextureSlots slots now (see ShaderVisibleSamplerCount/
			//! ShaderVisibleSamplerCapacity). Priority order per layer is bilinear > trilinear >
			//! anisotropic, same order as CD3D11Driver::setBasicRenderStates() (see CD3D11CallBridge.h)
			//! for consistent rendering between drivers.
			//! useMipMaps (SMaterial::UseMipMaps): applied uniformly to all MaxUserShaderTextureSlots
			//! samplers of this call -- see buildD3D12SamplerDesc(). True by default for callers that
			//! don't pass an SMaterial (2D/immediate drawing, shadow volumes). Grows the persistent
			//! shader-visible sampler heap on demand (growShaderVisibleSamplerHeap()) if needed.
			D3D12_GPU_DESCRIPTOR_HANDLE allocateSamplerTableSlot(const std::array<SMaterialLayer, MaxUserShaderTextureSlots>& layers, bool useMipMaps = true);

			//! Grows ShaderVisibleSamplerHeap so it can hold at least minCapacity descriptors: creates a
			//! new shader-visible sampler heap (current capacity doubled until it covers the need), COPIES
			//! IN the ShaderVisibleSamplerCount descriptors already cached (SamplerCombinationCache
			//! references these slots by INDEX, not pointer -- unlike ConstantRing/ShaderVisibleSRVHeap
			//! this heap is persistent, so its entries must stay valid across frames), retires the old heap
			//! via retireResource(), and binds the new heap to the current command list
			//! (rebindShaderVisibleHeaps()). Returns false if creation fails (the caller keeps the old
			//! heap as-is).
			bool growShaderVisibleSamplerHeap(UINT minCapacity);

			//! Same mapping as CD3D11Driver::getTextureWrapMode() (the D3D11_TEXTURE_ADDRESS_MODE/
			//! D3D12_TEXTURE_ADDRESS_MODE enums are identical).
			static D3D12_TEXTURE_ADDRESS_MODE getD3D12TextureWrapMode(u8 clamp);

			//! Sub-allocates vertexCount*stride bytes from the current frame's vertex ring (VertexRing,
			//! see SD3D12FrameContext) and copies data into it. No particular alignment requirement
			//! (unlike allocateConstant()). Grows the ring on demand (growVertexRing()) if needed -- the
			//! returned view's SizeInBytes is only 0 if that growth fails.
			D3D12_VERTEX_BUFFER_VIEW allocateVertices(const void* data, u32 vertexCount, u32 stride);

			//! Same principle as growConstantRing(), for the frame's vertex ring (VertexRing).
			bool growVertexRing(SD3D12FrameContext& frame, UINT64 minCapacity);

			//! Binds the current frame's shader-visible SRV/CBV/UAV heap
			//! (Frames[CurrentFrameIndex].ShaderVisibleSRVHeap) and the persistent shader-visible sampler
			//! heap (ShaderVisibleSamplerHeap) to the current command list -- call again after replacing
			//! either one (growShaderVisibleSRVHeap()/growShaderVisibleSamplerHeap()): an
			//! ID3D12GraphicsCommandList resolves descriptor tables of subsequent commands against the
			//! most recently bound heaps (SetDescriptorHeaps()); commands already recorded before the
			//! replacement keep resolving against the old heap (the one bound when they were emitted).
			void rebindShaderVisibleHeaps();

			//! Uploads and binds the buffers of a mesh buffer, and the state of the current material.
			//! instances replaces the per-instance buffers.
			bool bindMeshBuffer(const scene::IMeshBuffer* mb, const D3D12_VERTEX_BUFFER_VIEW* instances = nullptr);
			//! The same for dispatchMesh(), which has no buffers.
			bool bindMeshDispatch();

			//! Binds PSO/root signature/CBV b0-b1/SRV t0 table for this material and these transforms
			//! (transposed before upload, see drawMeshBuffer()). Shared by drawMeshBuffer() and all
			//! immediate 2D/3D draw functions -- touches neither topology nor vertex/index buffers, left
			//! to the caller. Returns false if no PSO could be obtained (nothing is bound).
			//! descriptor: passed through to getPSOForMaterial() as-is, see its comment -- null by
			//! default for drawImmediate()/2D/3D callers without a scene::IMeshBuffer (falls back to
			//! EVT_STANDARD).
			//! primitiveType: passed through to getPSOForMaterial()/buildPSOKeyFromMaterial() as-is --
			//! EPT_TRIANGLES by default.
			//! meshDraw: a dispatchMesh() follows. Refuses a material for the other kind of draw.
			bool bindDrawState(const SMaterial& material, const core::matrix4& world,
				const core::matrix4& view, const core::matrix4& proj, IVertexDescriptor* descriptor = nullptr,
				scene::E_PRIMITIVE_TYPE primitiveType = scene::EPT_TRIANGLES,
				D3D12_INDEX_BUFFER_STRIP_CUT_VALUE stripCut = D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED, bool meshDraw = false);

			//! The part of bindDrawState() that doesn't pick a PSO -- just the CBV b0/b1/b2, the SRV t0
			//! table and the sampler s0 table. Used directly by shadow volumes, which need to force a
			//! specific auxiliary PSO (getOrCreateAuxPSO()) rather than the one from
			//! getPSOForMaterial(). Occlusion queries USED to be the other such caller and no longer
			//! are: runOcclusionQuery() goes through the full bindDrawState() instead, because
			//! partially reproducing the bind protocol here is what made it drop the lighting/fog CBVs
			//! and then the user CBV tables -- see its comment.
			//! A caller of this function has no relevant SMaterial; a default layer
			//! (SMaterialLayer(), the same "normal" settings as a fresh SMaterial) is enough for them
			//! since they don't depend on texture filtering (stencil marking with no color write, debug
			//! lines).
			//! texture2/layer2: second texture layer (SMaterial::TextureLayer[1]) for multi-texture
			//! materials (EMT_SOLID_2_LAYER, EMT_LIGHTMAP*...) -- null by default for callers that don't
			//! have one (2D/3D immediate drawing, shadow volumes, occlusion queries), see
			//! allocateSRVTableSlot()/allocateSamplerTableSlot().
			//! extraTextures/extraLayers/extraCount: layers 2..8 (t2..t8/s2..s8) for a material using
			//! more than 2 textures -- only bindDrawState() (drawMeshBuffer) fills these in, from
			//! SMaterial::TextureLayer[2..8]; every other caller (2D/3D immediate drawing, shadow
			//! volumes, occlusion queries) leaves extraCount at 0, which falls back to
			//! NullTexture/default sampler for t2..t8.
			//! useMipMaps (SMaterial::UseMipMaps): true by default for all callers that don't pass an
			//! SMaterial (2D/immediate drawing, shadow volumes) -- only bindDrawState() fills it in from
			//! the material actually being drawn.
			//! renderer: the material's renderer, forwarded to allocateSRVTableSlot() so empty
			//! registers get null descriptors of the dimension the shader declares.
			void bindTransformsAndTexture(const core::matrix4& world, const core::matrix4& view,
				const core::matrix4& proj, video::ITexture* texture,
				const SMaterialLayer& layer = SMaterialLayer(),
				video::ITexture* texture2 = nullptr,
				const SMaterialLayer& layer2 = SMaterialLayer(),
				video::ITexture* const* extraTextures = nullptr,
				const SMaterialLayer* extraLayers = nullptr,
				UINT extraCount = 0,
				bool useMipMaps = true,
				const CD3D12MaterialRenderer* renderer = nullptr);

			//! CBV b3 (root descriptor, see createRootSignature()) -- dynamic lighting
			//! (SMaterial::Lighting/AmbientColor/DiffuseColor/SpecularColor/EmissiveColor/ColorMaterial/
			//! NormalizeNormals plus the CNullDriver::Lights list, see addDynamicLight()/
			//! getDynamicLight()). Called by bindDrawState() right after bindTransformsAndTexture() --
			//! see its implementation comment (CD3D12Driver.cpp) for the exact layout, which must stay
			//! identical to the LightingCB block in D3D12DefaultShaderHLSL (CD3D12DefaultShaders.h).
			void bindLighting(const SMaterial& material);

			//! CBV b4 (root descriptor, see createRootSignature()) -- fog (SMaterial::FogEnable plus the
			//! parameters set by setFog()/getFog(), see also
			//! CNullDriverCommon::FogColor/FogType/FogStart/FogEnd/FogDensity). Called by bindDrawState()
			//! right after bindLighting() -- see its implementation comment (CD3D12Driver.cpp) for the
			//! exact layout, which must stay identical to the FogCB block in D3D12DefaultShaderHLSL
			//! (CD3D12DefaultShaders.h).
			void bindFog(const SMaterial& material);

			//! Auxiliary PSO key for stencil-marking a shadow volume: no color write
			//! (RenderTargetWriteMask=0), no depth write. useDepthFailOp selects which stencil op field
			//! "op" is written to -- StencilPassOp (zpass technique, on depth-test success) or
			//! StencilDepthFailOp (zfail technique, on depth-test failure); the untouched field stays
			//! D3D12_STENCIL_OP_KEEP. cullMode determines which face of the volume this PSO handles
			//! (the same op is applied to FrontFace and BackFace, see the comment in
			//! CD3D12PSOCache.h -- irrelevant since cullMode already discards the other side).
			SPSOKey buildShadowVolumeStencilKey(D3D12_CULL_MODE cullMode, D3D12_STENCIL_OP op, bool useDepthFailOp) const;

			//! Draws vertices (already flattened, no indices) with the given topology, via
			//! bindDrawState() + allocateVertices(). Used by all immediate 2D/3D draw functions
			//! (draw2DImage, draw3DLine, etc.).
			void drawImmediate(const S3DVertex* vertices, u32 vertexCount, D3D_PRIMITIVE_TOPOLOGY topology,
				const SMaterial& material, const core::matrix4& world, const core::matrix4& view,
				const core::matrix4& proj);

			//! Pixel-perfect orthographic projection matrix for 2D drawing (used with World/View =
			//! Identity) -- same formula as CD3D11Driver::draw2DImage (buildProjectionMatrixOrthoLH +
			//! setTranslation), for consistent rendering across this engine's drivers.
			core::matrix4 build2DProjection() const;

			//! Material used by the 2D draw functions: no lighting/depth/culling, alpha blend if
			//! alphaBlend is true, texture = texture (NullTexture if null, see allocateSRVTableSlot()).
			SMaterial build2DMaterial(bool alphaBlend, video::ITexture* texture) const;

			//! Restricts the rasterizer (RSSetScissorRects) to the clip rectangle (screen coordinates,
			//! top-left origin) if non-null, otherwise to the whole current render target, and to
			//! setScissorRects() in both cases. Call before each clipped 2D draw.
			void setScissorFromClip(const core::rect<s32>* clip);

		public:
			//! CNullDriver::setViewPort() is an empty stub and its getViewPort() returns a ViewPort that
			//! was never set (zero width/height). Without these overrides, any caller driving the
			//! viewport itself was ignored -- and worse, one that reads getViewPort() back got an empty
			//! rectangle. This is what made the RmlUI interface disappear: IrrRocketRenderer::
			//! EnableScissorRegion() computes scale = screen / getViewPort().getWidth(), i.e. a division
			//! by zero, producing an infinite scale and geometry projected off-screen. Irrlicht's native
			//! UI never touches the viewport, which is why it kept rendering fine.
			virtual void setViewPort(const core::rect<s32>& area) _IRR_OVERRIDE_;

			//! Up to 16 viewports (D3D11.x feature set); the shader picks one with SV_ViewportArrayIndex.
			virtual void setViewPorts(const core::array<core::rect<s32> >& areas) _IRR_OVERRIDE_;
			virtual const core::rect<s32>& getViewPort() const _IRR_OVERRIDE_;
			virtual bool setViewPortRanges(const core::array<SViewport>& viewports) _IRR_OVERRIDE_;
			virtual bool setScissorRects(const core::array<core::rect<s32> >& rects) _IRR_OVERRIDE_;
			virtual bool queryTextureFormat(ECOLOR_FORMAT format, u32 usage = EFU_SAMPLE) const _IRR_OVERRIDE_;

		protected:
			//! The state behind the setViewPort() family. Takes the scissor away; false when no area is on the target.
			bool applyViewPorts(const SViewport* viewports, u32 count);
			//! One viewport over the whole target, no scissor. Records nothing.
			void resetViewports(const core::dimension2du& size);
			//! Puts the viewports in force on the open command list, which starts without any.
			void recordViewports();
			//! Same for the scissors, within `clip` if there is one.
			void recordScissors(const core::rect<s32>* clip);

		private:
			D3D12_VIEWPORT Viewports[D3D12_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
			UINT ViewportCount = 1;
			//! As given to setScissorRects(), empty for none.
			core::array<core::rect<s32> > ScissorRects;

			//! Auxiliary PSOs (shadow volumes) that don't go through buildPSOKeyFromMaterial() -- same
			//! default shader/root signature/input layout (see CD3D12PSOCache.h), but with stencil/
			//! write-mask states buildPSOKeyFromMaterial() never builds for a normal SMaterial.
			ID3D12PipelineState* getOrCreateAuxPSO(const SPSOKey& key);
			//! Built-in shaders of a pipeline for a pass with a ViewMask.
			void useDxilForViews(SD3D12PipelineInputs& inputs) const;

			//! Occlusion query resources (see OcclusionQueries below).
			//! Adds OcclusionBlockSize free query slots.
			bool addOcclusionQueryBlock();

			irr::SIrrlichtCreationParameters Params;
			core::stringw Name;

			ComPtr<IDXGIFactory6> DXGIFactory;
			ComPtr<IDXGIAdapter4> Adapter;
			//! Set by createDeviceAndQueue() from the adapter's vendor id; read through getVendorInfo().
			core::stringc VendorName;
			ComPtr<ID3D12Device2> Device;
			//! D3D12_FEATURE_D3D12_OPTIONS of Device, queried once in initDriver(): logic ops,
			//! conservative rasterization tier, ROVs, pixel-shader stencil ref, tiled resources tier.
			D3D12_FEATURE_DATA_D3D12_OPTIONS FeatureOptions = {};
			//! D3D12_FEATURE_D3D12_OPTIONS2: the depth bounds test.
			D3D12_FEATURE_DATA_D3D12_OPTIONS2 FeatureOptions2 = {};
			//! Bit n: SMaterial::ShadingRate may be E_SHADING_RATE n. 0 without variable rate shading.
			u32 ShadingRates = 0;
			D3D12_FEATURE_DATA_D3D12_OPTIONS3 FeatureOptions3 = {};
			//! How user shaders compile, see SIrrlichtCreationParameters::PreferShaderModel6.
			SD3D12DxilSupport Dxil;
			//! Mesh and amplification shaders, and Dxil has shader model 6.5.
			bool HasMeshShaders = false;
			//! One-time warnings for a material asking for what the device lacks (const key builder).
			mutable bool WarnedNoLogicOp = false;
			mutable bool WarnedLogicOpFormat = false;
			mutable bool WarnedNoConservativeRaster = false;
			mutable bool WarnedNoStencilPlane = false;
			mutable bool WarnedSrc1OnMrtSlot = false;
			//! D3D12_FORMAT_SUPPORT2_OUTPUT_MERGER_LOGIC_OP per format, asked once each: a PSO with a
			//! logic op on a format without it is refused by the runtime, so the key builder drops it.
			mutable std::map<DXGI_FORMAT, bool> LogicOpFormatSupport;
			bool formatSupportsLogicOp(DXGI_FORMAT format) const;
			//! False as well when they need a blend state each, which excludes a logic op.
			bool targetsSupportLogicOp(u32 colorMasks) const;

			ComPtr<ID3D12CommandQueue> DirectQueue;
			ComPtr<IDXGISwapChain4> SwapChain;
			//! The colour space obtained; decides the back buffer formats.
			E_SWAPCHAIN_COLOR_SPACE SwapchainColorSpace = ESCS_SRGB_NONLINEAR;
			mutable CDisplayHDRInfo DisplayHDRInfo;
			//! Resizes the swapchain and updates SwapchainColorSpace, while no reference to a buffer is held.
			void resizeBackBuffers(const core::dimension2d<u32>& size, E_SWAPCHAIN_COLOR_SPACE space);
			ComPtr<ID3D12GraphicsCommandList> CommandList;
			//! The same list, for the depth bounds and the shading rate. Null before Windows 10 1903.
			ComPtr<ID3D12GraphicsCommandList5> CommandList5;
			//! For dispatchMesh(). Null before Windows 10 2004.
			ComPtr<ID3D12GraphicsCommandList6> CommandList6;
			//! E_SHADING_RATE in force on CommandList, which forgets it when it is reset.
			u8 CurrentShadingRate = ESR_1X1;
			//! For a draw that is about to be recorded.
			void setShadingRate(u8 rate);
			//! In force on CommandList, like the shading rate.
			SSamplePositions CurrentSamplePositions;
			//! Those DepthStencilBuffer was cleared with.
			SSamplePositions DepthSamplePositions;
			void useSamplePositions(const SSamplePositions& positions);
			//! ViewMask and RateImage of the bound pass. CommandList has neither after a Reset().
			void recordPassState();
			CD3D12Texture* RateImage = nullptr;	//!< among the Outputs, which hold it
			bool RateImageRecorded = false;		//!< whether CommandList has one
			//! After a Reset() of CommandList.
			void forgetListState();
			//! Makes a depth buffer the current one, with the sample positions for it and the current sample count.
			//! `cmd` may be another list than CommandList; it gets the standard positions back.
			//! \param ofDepth The positions kept with the buffer, 0 without a buffer.
			void bindDepth(ID3D12GraphicsCommandList* cmd, D3D12_CPU_DESCRIPTOR_HANDLE view, DXGI_FORMAT format,
				SSamplePositions* ofDepth, D3D12_CLEAR_FLAGS clear);

			// The driver this CD3D12Driver shares resources with (Owned*Heap/OwnedTextureCache/
			// Owned*Upload*) -- itself for an immediate driver (self-owning), the immediate driver for a
			// CD3D12DeferredContext (see its constructor). Used to construct CD3D12Texture with a
			// pointer that outlives this context: a deferred context can be destroyed before the
			// textures it loaded (they live in the shared cache), so CD3D12Texture must never retain
			// "this" but always ResourceOwner (see addTexture()/getTexture()/addRenderTargetTexture()/
			// addTextureArray() in CD3D12Driver.cpp) -- ResourceOwner itself lives as long as the whole
			// GPU pipeline (the immediate driver).
			CD3D12Driver* ResourceOwner;

			// Actual storage -- always declared here even when this instance doesn't own the heaps (see
			// RTVHeap/DSVHeap/CBVSRVUAVHeap just below: references pointing either at these Owned*
			// members (immediate driver) or at a shared immediate driver's (CD3D12DeferredContext, see
			// its constructor)).
			CD3D12DescriptorHeapAllocator OwnedRTVHeap;
			CD3D12DescriptorHeapAllocator OwnedDSVHeap;
			CD3D12DescriptorHeapAllocator OwnedCBVSRVUAVHeap;

			// References actually used throughout the driver -- bound in the constructor. A
			// CD3D12DeferredContext shares the SAME heaps as its immediate driver (no independent copy):
			// a texture loaded from any context occupies a single descriptor slot, regardless of which
			// context requested it. No synchronization here: by contract, only one allocation
			// (upload/texture load) happens at a time, even though multiple contexts may draw in
			// parallel (read-only access to these heaps once descriptors are allocated).
			CD3D12DescriptorHeapAllocator& RTVHeap;
			CD3D12DescriptorHeapAllocator& DSVHeap;
			CD3D12DescriptorHeapAllocator& CBVSRVUAVHeap; // not shader-visible; copied to a shader-visible heap at bind time

			//! Persistent (not per-frame, see ShaderVisibleSamplerCapacity) shader-visible sampler heap
			//! -- each unique filter/addressing combination (D3D12_SAMPLER_DESC packed into a u64 key,
			//! see allocateSamplerTableSlot()) gets a slot created directly in it (Device->CreateSampler
			//! can write directly into a shader-visible heap, no CPU-only intermediate + copy needed as
			//! for texture SRVs) the first time it's encountered, then reuses that slot on every
			//! subsequent draw with the same settings.
			//! Always allocated in groups of MaxUserShaderTextureSlots contiguous slots (s0..s8, see
			//! allocateSamplerTableSlot()/SamplerCombinationCache below) -- the root signature's sampler
			//! table covers s0..s8 together.
			ComPtr<ID3D12DescriptorHeap> ShaderVisibleSamplerHeap;
			D3D12_CPU_DESCRIPTOR_HANDLE ShaderVisibleSamplerHeapStartCPU = {};
			D3D12_GPU_DESCRIPTOR_HANDLE ShaderVisibleSamplerHeapStartGPU = {};
			UINT SamplerDescriptorSize = 0;
			UINT ShaderVisibleSamplerCount = 0;
			//! Current capacity of ShaderVisibleSamplerHeap (may exceed ShaderVisibleSamplerCapacity
			//! after growing -- see growShaderVisibleSamplerHeap()); initialized to
			//! ShaderVisibleSamplerCapacity in createFrameDrawResources().
			UINT ShaderVisibleSamplerHeapCapacity = 0;
			//! Key = the MaxUserShaderTextureSlots D3D12_SAMPLER_DESC values packed together (see
			//! allocateSamplerTableSlot()), value = index of the first of the 9 contiguous slots (s0) in
			//! ShaderVisibleSamplerHeap (s1..s8 are always slot+1..slot+8). Since the table covers
			//! s0..s8 together, all 9 slots must be reserved/created as a single unit, not independently.
			std::map<std::array<std::pair<UINT64, UINT64>, MaxUserShaderTextureSlots>, UINT> SamplerCombinationCache;

			// Depth/stencil: a single resource shared across frames (unlike the back buffers). Unlike
			// the back buffer, it doesn't need to be distinct per frame-in-flight: it's fully replayed
			// (cleared + written) every frame and never read by a previous frame in parallel -- no
			// tearing risk since it's never "presented". Recreated in OnResize().
			ComPtr<ID3D12Resource> DepthStencilBuffer;
			CD3DX12_CPU_DESCRIPTOR_HANDLE DSVHandle;
			UINT DSVHeapIndex = 0;
			bool HasDepthStencilBuffer = false;
			//! True if the CURRENT scene actually bound a DSV via OMSetRenderTargets() in beginScene()
			//! (zBuffer==true AND HasDepthStencilBuffer) -- see its comment. buildPSOKeyFromMaterial()
			//! must read this flag rather than assume DepthStencilFormat unconditionally: a PSO whose
			//! DSVFormat != UNKNOWN requires a DSV to actually be bound at draw time, otherwise D3D12
			//! rejects the call. A caller doing beginScene(backBuffer, false, ...) (no zBuffer, e.g. a
			//! pure stream-output pass) would otherwise draw silently into the void without this flag.
			bool CurrentSceneHasDepthStencil = false;
			//! True if the CURRENT scene's beginScene(backBuffer, ...) transitioned the back buffer
			//! from PRESENT to RENDER_TARGET (backBuffer==true). endScene() must only transition it
			//! back to PRESENT when this is true -- a beginScene(false, ...) pass (e.g. a pure
			//! stream-output pass) leaves the back buffer in PRESENT the whole scene, and an
			//! unconditional RENDER_TARGET->PRESENT barrier in endScene() would be an invalid
			//! transition from the resource's actual state.
			bool CurrentSceneHasBackBuffer = false;
			//! Format of the DSV actually bound by the last OMSetRenderTargets() -- not necessarily
			//! DepthStencilFormat. A PSO must declare exactly the format of the DSV bound at draw time,
			//! or D3D12 rejects it. Three possible sources, two different formats:
			//!   - the back buffer's depth buffer and checkRTTDepthBuffer()'s pool: DepthStencilFormat.
			//!   - a depth texture passed explicitly to setRenderTarget(..., depthStencil): its own
			//!     format (a deferred G-buffer typically creates it as D32_FLOAT), which has no reason to match
			//!     DepthStencilFormat.
			//! buildPSOKeyFromMaterial() used to read DepthStencilFormat unconditionally, so every draw
			//! in the deferred render pass got a PSO in D24_UNORM_S8_UINT against a D32_FLOAT DSV and was
			//! rejected -- silently in release, hence the black screen.
			DXGI_FORMAT CurrentDSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
			//! D24_UNORM_S8_UINT since stencil shadow volumes require a stencil plane
			//! (drawStencilShadowVolume()/drawStencilShadow()). Used to be D32_FLOAT (no stencil).
			static const DXGI_FORMAT DepthStencilFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
			//! Pool of depth/stencil buffers dedicated to render-target-textures, one per distinct size
			//! encountered -- see checkRTTDepthBuffer()/SD3D12RTTDepthBuffer. Distinct from
			//! DepthStencilBuffer/DSVHandle above, which remain the back buffer's buffer (sized to
			//! WindowSize, recreated by OnResize()).
			std::vector<std::unique_ptr<SD3D12RTTDepthBuffer>> RTTDepthBuffers;
			//! DSV actually bound by the last setRenderTarget() call (back buffer -> DSVHandle above;
			//! render-target-texture -> the DSV of the matching SD3D12RTTDepthBuffer pool entry, or {} if
			//! creation failed). Read by clearZBuffer() (IVideoDriver, callable outside
			//! setRenderTarget()) to target the right DSV rather than assuming the back buffer.
			D3D12_CPU_DESCRIPTOR_HANDLE CurrentDSVHandle = {};
			//! What clears it, see SD3D12Attachment::ClearViews.
			std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> CurrentDepthClearViews;

			// Command allocator + command list + fence dedicated to beginUpload()/endUploadAndWait(),
			// separate from the per-frame allocators/Fence so they never conflict with a frame's Reset()
			// while an upload is in flight. Actual storage -- see UploadAllocator/UploadCommandList/
			// UploadInProgress/UploadFence* below for the references actually used.
			ComPtr<ID3D12CommandAllocator> OwnedUploadAllocator;
			ComPtr<ID3D12GraphicsCommandList> OwnedUploadCommandList;
			bool OwnedUploadInProgress = false;
			ComPtr<ID3D12Fence> OwnedUploadFence;
			UINT64 OwnedUploadFenceValue = 0;
			HANDLE OwnedUploadFenceEvent = nullptr;
			//! Serializes the upload pipeline above. Shared like it (a deferred context takes its
			//! immediate driver's), otherwise two threads going through different driver objects but the
			//! SAME UploadCommandList wouldn't exclude each other. See UploadScope for why this lock is
			//! necessary.
			std::mutex OwnedUploadMutex;

			// Same sharing mechanism as RTVHeap/DSVHeap/CBVSRVUAVHeap above: a CD3D12DeferredContext
			// shares its immediate driver's upload pipeline rather than keeping an independent one. Only
			// one upload at a time regardless of which context triggered it -- guaranteed by
			// UploadMutex. Distinct from Fence/FenceValue/FenceEvent below (never shared, used for
			// end-of-frame/occlusion queries, potentially signaled from multiple contexts drawing in
			// parallel -- sharing THAT fence would expose ++FenceValue to a real race).
			ComPtr<ID3D12CommandAllocator>& UploadAllocator;
			ComPtr<ID3D12GraphicsCommandList>& UploadCommandList;
			bool& UploadInProgress;
			ComPtr<ID3D12Fence>& UploadFence;
			UINT64& UploadFenceValue;
			HANDLE& UploadFenceEvent;
			std::mutex& UploadMutex;

			//! A GPU resource (or descriptor slot) pending release -- see
			//! retireResource()/retireDescriptor(). Non-null `Heap` means a descriptor slot, non-null
			//! `DescriptorHeapResource` means an entire descriptor heap (dynamic growth, see
			//! growConstantRing()/growShaderVisibleSRVHeap()/growShaderVisibleSamplerHeap()), otherwise
			//! it's `Resource`.
			struct SRetiredResource
			{
				UINT64 FenceValue = 0;
				UINT64 AsyncValue = 0; //!< of ComputeFence
				ComPtr<ID3D12Resource> Resource;
				ComPtr<ID3D12DescriptorHeap> DescriptorHeapResource;
				ComPtr<ID3D12Heap> TileHeap;
				CD3D12DescriptorHeapAllocator* Heap = nullptr;
				UINT DescriptorIndex = 0;
			};

			// Always the owner's (ResourceOwner): CD3D12Texture/CD3D12HardwareBuffer objects created
			// from a deferred context already receive ResourceOwner as their Driver, and it's the shared
			// DirectQueue (hence the immediate driver's Fence) that actually orders GPU work.
			std::vector<SRetiredResource> OwnedRetiredResources;
			std::mutex OwnedRetireMutex;

			//! Releases everything the GPU has finished using. Called every frame (beginScene());
			//! `force` (destructor, after a full GPU wait) empties the queue without checking the fence.
			void drainRetiredResources(bool force = false);

			// The texture cache (CNullDriver::Textures, refcounted and guarded by textureArrayLock), the
			// image loaders/writers (SurfaceLoader/SurfaceWriter) and the mesh manipulator belong to
			// CNullDriver -- no local copy here. CD3D12DeferredContext used to share OwnedTextureCache by
			// reference; it now delegates cache operations to its immediate driver (see
			// CD3D12DeferredContext.h), preserving the same semantics (a texture loaded once regardless
			// of which context requested it) without duplicating the cache.

			std::array<SD3D12FrameContext, NativeFrameCount> Frames;
			UINT CurrentFrameIndex = 0;

			//! Index of the frame whose back buffer was actually presented on the last endScene().
			//! Distinct from CurrentFrameIndex, already advanced to the next back buffer to draw
			//! (SwapChain->GetCurrentBackBufferIndex()) by the time createScreenShot() is typically
			//! called (after endScene()). HasPresentedFrame stays false until an endScene() has run (the
			//! back buffers exist from init but their contents aren't a valid render yet).
			UINT LastPresentedFrameIndex = 0;
			bool HasPresentedFrame = false;

			ComPtr<ID3D12Fence> Fence;
			UINT64 FenceValue = 0;
			HANDLE FenceEvent = nullptr;

			//! Owner only: deferred-context fences, kept for the owner's life so a slot's values never
			//! go backwards when the next context takes it (dynamic buffer stamps name slots, not contexts).
			ComPtr<ID3D12Fence> RecorderFences[MaxRecorderSlots];
			UINT64 RecorderFenceLast[MaxRecorderSlots] = {};
			bool RecorderSlotBusy[MaxRecorderSlots] = {};
			std::mutex RecorderSlotMutex;
			UINT RecorderSlot = 0;
			//! Owner only: a free slot's fence and the value its previous holder reached; false when all are taken.
			bool acquireRecorderSlot(UINT& slot, ComPtr<ID3D12Fence>& fence, UINT64& value);
			void releaseRecorderSlot(UINT slot, UINT64 value);

			SRecordedStates RecordedStates[MaxRecorderSlots];	//!< [0]: only what is unready, of the immediate driver
			std::atomic<u32> RecordedListCount{ 0 };

			//! Has every texture of the recording in `slot` moved to the state it starts from; recorded right
			//! before the list is submitted (owner only).
			void openRecordedStates(UINT slot, ID3D12GraphicsCommandList* list);
			//! The recording is submitted, or discarded (`submitted` false) (owner only).
			void closeRecordedStates(UINT slot, bool submitted);

			// --- Bindless, see CD3D12Bindless.cpp ---
			//! Textures and buffers: each has indices, a descriptor for each index and a root table of its own.
			static const UINT BindlessKinds = 2;
			static const UINT MaxBindlessIndices = 16384;
			struct SD3D12BindlessEntry
			{
				CD3D12Texture* Texture = nullptr;
				CD3D12HardwareBuffer* Buffer = nullptr;
				UINT64 Added = 0;		//!< BindlessSerial when the index was given out
				UINT64 Replaced = 0;	//!< and when its descriptor last changed since
			};
			//! A copy of all descriptors in a shader-visible heap.
			struct SD3D12BindlessTable
			{
				ID3D12DescriptorHeap* Heap = nullptr;
				D3D12_CPU_DESCRIPTOR_HANDLE CPU[BindlessKinds] = {};
				D3D12_GPU_DESCRIPTOR_HANDLE GPU[BindlessKinds] = {};
				UINT Capacity[BindlessKinds] = {};
				UINT64 Serial = 0;	//!< BindlessSerial it is up to date with
			};
			//! The owner's. BindlessMutex is taken after UploadMutex and before a SRecordedStates::Mutex.
			std::recursive_mutex BindlessMutex;
			CD3D12DescriptorHeapAllocator BindlessHeap[BindlessKinds];	//!< not shader-visible
			std::vector<SD3D12BindlessEntry> BindlessEntries[BindlessKinds];
			std::atomic<UINT64> BindlessSerial{ 1 };
			//! What a bindless draw or dispatch may have read, and writes to anything indexed.
			SD3D12SceneUse BindlessReads, BindlessWrites;
			//! Of each recorder, in the shader-visible heap of its frame.
			SD3D12BindlessTable BindlessTable;

			u32 addBindless(CD3D12Texture* texture, CD3D12HardwareBuffer* buffer, SD3D12SceneUse& use, UINT& index);
			void describeBindless(const SD3D12BindlessEntry& entry, UINT index);
			//! Adds new indices to a table of earlier commands; false when it has no room, or one of its descriptors changed.
			bool updateBindlessTable(SD3D12BindlessTable& table);
			//! Everything, at `descriptor` of `heap`. The capacities are set already.
			void fillBindlessTable(SD3D12BindlessTable& table, ID3D12DescriptorHeap* heap, UINT descriptor);
			//! Before a draw or dispatch on CommandList: its table, the states and the order with the compute
			//! queue. `otherDescriptors` stay free behind the table. Takes UploadMutex.
			bool prepareBindless(UINT otherDescriptors);
			//! The same table for a compute stream. Replaces its heap if necessary.
			bool prepareStreamBindlessLocked(SD3D12ComputeStream& stream);
			bool isBoundForOutput(const CD3D12HardwareBuffer* buffer) const;
			//! The owner's: whether readyBindless() would do something for the driver itself.
			bool hasUnreadyBindless(bool texturesOnly);
			//! Moves what is not ready to its state for a bindless read, except the bound outputs with `skipOutputs`.
			void readyBindless(ID3D12GraphicsCommandList* list, bool textures, bool buffers, bool skipOutputs);
			void noteBindlessRead(ID3D12GraphicsCommandList* list);

			bool TearingSupported = false;
			core::dimension2d<u32> WindowSize;
			//! An OnResize() arriving with a scene open, applied at the end of endScene().
			bool ResizePending = false;
			core::dimension2d<u32> PendingResize;
			//! Same for setSwapchainColorSpace().
			bool ColorSpacePending = false;
			E_SWAPCHAIN_COLOR_SPACE PendingColorSpace = ESCS_SRGB_NONLINEAR;
			CDXGIFrameLatency FrameLatency;
			//! Of the last setHDRMetadata(), for swapchains made after it.
			std::unique_ptr<SHDRMetadata> HDRMetadata;
			s32 PendingFrameLatency = -1;
			//! Creation flags; ResizeBuffers() must repeat them.
			UINT getSwapChainFlags() const { return (TearingSupported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0) | FrameLatency.getSwapchainFlags(); }
			//! Back-buffer RTVs live in these slots for the driver's lifetime; a resize rewrites them.
			bool BackBufferRTVsAllocated = false;

			//! SIrrlichtCreationParameters::AntiAlias: a flip-model swap chain has no multisampled buffers, so
			//! the default target is this texture, resolved into the back buffer by endScene(). It rests in
			//! RENDER_TARGET, and is null with a sample count of one.
			ComPtr<ID3D12Resource> MultisampledBackBuffer;
			CD3DX12_CPU_DESCRIPTOR_HANDLE MultisampledRTV = {};
			UINT BackBufferSamples = 1;
			void chooseBackBufferSamples();
			void createMultisampledBackBuffer();
			CD3DX12_CPU_DESCRIPTOR_HANDLE getBackBufferRTV() const
			{
				return MultisampledBackBuffer ? MultisampledRTV : Frames[CurrentFrameIndex].RTVHandle;
			}

			//! True between beginScene() and endScene(), i.e. exactly when CommandList is open (Reset()
			//! done, Close() not yet called). Unlike the D3D11 immediate context, which is always
			//! recording, a closed D3D12 command list ignores anything sent to it -- and submitting it
			//! anyway (Close() on an already-closed list, then ExecuteCommandLists) removes the device
			//! (DXGI_ERROR_INVALID_CALL). A caller drawing outside a scene, or calling endScene() without
			//! beginScene(), must be rejected here rather than taking down the whole device -- see
			//! endScene().
			bool SceneOpen = false;
			//! Set in a deferred context, to be filled with the fence value of the recording.
			SRecordingToken Recording;

			//! Id of the part of the scene being recorded: a new one each time the list is submitted.
			UINT64 SceneSegment = 1;
			//! Segment holding the last GPU timer stamp: a dispatch must not run ahead of it.
			UINT64 TimerSegment = 0;
			//! The thread recording the scene, the only one allowed to submit it early: the one that called
			//! beginScene(), then the last one that recorded something, see followScene().
			std::atomic<DWORD> SceneThread{ 0 };
			//! While set, orderAfterScene() leaves the list alone: a query or a draw's bindings are open on it.
			u32 SceneSplitLocks = 0;
			struct SSceneSplitLock
			{
				u32& Count;
				explicit SSceneSplitLock(u32& count) : Count(count) { ++Count; }
				~SSceneSplitLock() { --Count; }
			};
			bool canSplitScene() const { return SceneOpen && !SceneSplitLocks && SceneThread == ::GetCurrentThreadId(); }

			//! The parts of textures behind the bound render targets and depth buffer, and the state a draw needs
			//! them in. Grabbed, so what the application drops meanwhile stays until another pass is bound.
			struct SOutput
			{
				CD3D12Texture* Texture;
				SSubresourceRange Range;
				D3D12_RESOURCE_STATES State;
			};
			std::array<SOutput, 11> Outputs = {}; // 8 colors, two planes of depth, the shading rate image
			u32 OutputCount = 0;
			void addOutput(CD3D12Texture* texture, const SSubresourceRange& range, D3D12_RESOURCE_STATES state);
			void clearOutputs();
			//! Whether some of what `texture` shows is written by a draw. The depth of a pass that has it read only is not.
			bool isBoundForOutput(const CD3D12Texture* texture, const SSubresourceRange& range = SSubresourceRange()) const;
			//! Before a draw: outputs back in their write state, whatever a dispatch or copy left them in.
			void prepareOutputs();
			//! Of the bound depth buffer, to 0.
			void clearDepthPlanes(ID3D12GraphicsCommandList* cmd, D3D12_CLEAR_FLAGS planes);
			//! Sampled once per beginScene(): is a PIX or RenderDoc capturer loaded.
			bool DebugEventsActive = false;

			//! bindDrawState() refuses to draw outside a scene (see SceneOpen); a misbehaving caller
			//! typically does this thousands of times per second, so the warning is only logged once.
			bool WarnedDrawOutsideScene = false;

			//! Same reason: setRenderTarget() receiving a depthStencil texture without a DSV is called
			//! once per post-process pass and per frame. One warning is enough.
			bool WarnedDepthStencilWithoutDSV = false;

			// --- Root signatures + PSO cache ---
			// See the header comment of CD3D12PSOCache.h for the layout.
			//! DEFAULT root signature (see createRootSignature()): the 7 fixed driver parameters, no
			//! user CBV table. Shared by the ~24 built-in materials and used directly by the paths that
			//! draw with the built-in solid shaders (getOrCreateAuxPSO()/drawStencilShadow()). A user
			//! shader carries its OWN instead -- CD3D12MaterialRenderer::RootSignature. Also the
			//! fallback for a "foreign" IMaterialRenderer, which has no blobs to build one from.
			ComPtr<ID3D12RootSignature> RootSignature;
			//! Root signatures by layout key, so materials with identical cbuffer shapes share one
			//! object instead of each creating its own -- see getOrCreateRootSignature(). Owns the
			//! signatures; CD3D12MaterialRenderer::RootSignature is a counted reference into this.
			std::unordered_map<u32, ComPtr<ID3D12RootSignature>> RootSignatureCache;
			//! See getConstants(). Keyed by the reflected cbuffer, fixed once its material is registered.
			std::unordered_map<const SD3D12UserShaderCBuffer*, std::vector<u8>> Constants;
			CD3D12PSOCache PSOCache;
			//! The immediate driver's is the one in use, see ResourceOwner.
			CD3D12PipelineLibrary PipelineLibrary;

			// --- Mipmap generation via pixel-shader blit (see createMipGenPipeline() and
			// CD3D12Texture::generateMips()) -- reuses PSOCache above (distinct VS/PS hashes prevent any
			// collision with material PSOs), but needs its own root signature (no World/View/Proj/clip
			// planes) and its own shader-visible SRV heap (independent of SD3D12FrameContext's per-frame
			// one, since mipmap generation runs outside beginScene()/endScene()).
			ComPtr<ID3D12RootSignature> MipGenRootSignature;
			ComPtr<ID3DBlob> MipGenVS;
			ComPtr<ID3DBlob> MipGenPS;

			// --- Geometry shader stream-output (see createStreamOutputResources()/
			// resetStreamOutputCounter()/setStreamOutputBuffer()) ---
			ComPtr<ID3D12Resource> StreamOutputCounter;
			ComPtr<ID3D12Resource> StreamOutputCounterUpload;
			D3D12_RESOURCE_STATES StreamOutputCounterState = D3D12_RESOURCE_STATE_COMMON;
			//! Buffers currently bound as SO targets -- transitioned back to
			//! VERTEX_AND_CONSTANT_BUFFER by bindStreamOutput() as soon as they're replaced or
			//! detached, so a later draw can read them back.
			CD3D12HardwareBuffer* StreamOutputBuffers[D3D12_SO_BUFFER_SLOT_COUNT] = {};
			u32 StreamOutputCount = 0;

			//! The counts of one setStreamOutputBuffers(). A query lives on one command list, so every list of
			//! the capture has its own piece: a query for each stream, at 4 * piece.
			struct SStreamCapture
			{
				std::vector<UINT> Pieces;
				UINT64 FenceValue = 0;
			};
			static const UINT MaxStreamPieces = 64;
			ComPtr<ID3D12QueryHeap> StreamCountHeap;
			ComPtr<ID3D12Resource> StreamCountReadback;
			const D3D12_QUERY_DATA_SO_STATISTICS* StreamCountResults = nullptr;
			std::vector<UINT> FreeStreamPieces;
			std::deque<SStreamCapture> StreamCaptures; // the last one is open while CountingStreamOutput
			bool CountingStreamOutput = false;
			bool StreamPieceOpen = false;
			bool StreamCountsFailed = false;
			bool HasStreamCounts = false;
			SStreamOutputResult StreamCounts[4];

			//! Ends the last capture. A count of 0 leaves nothing bound.
			bool bindStreamOutput(scene::IVertexBuffer* const* buffers, u32 count);
			//! SOSetTargets() on the open list; restart fills the buffers from their beginning again.
			void recordStreamOutput(bool restart);
			bool createStreamCountResources();
			void beginStreamPiece();
			void endStreamPiece();
			//! Takes the counts of the captures that the GPU is done with.
			void readStreamCaptures(bool wait);

			// --- Compute (see createComputeRootSignature()/getOrCreateComputePSO()/
			// dispatchComputeShader()) -- root signature and PSO cache separate from the graphics
			// pipeline's; a compute shader shares no state with a VS/PS.
			ComPtr<ID3D12RootSignature> ComputeRootSignature;
			ComPtr<ID3D12RootSignature> ComputeBindlessRootSignature;	//!< with two more tables
			static const UINT ComputeBindlessRootSlot = 3;
			std::unordered_map<size_t, ComPtr<ID3D12PipelineState>> ComputePSOCache;
			std::mutex ComputePSOMutex;

			//! The multi-slot bindings for dispatchComputeShaderBound(), valid until
			//! unbindComputeResources(). A slot holds a buffer or a texture, never both.
			typedef SResourceSlot SD3D12ComputeSlot;
			SD3D12ComputeSlot ComputeSRV[EMCS_MAX_COMPUTE_SRV_SLOTS];
			SD3D12ComputeSlot ComputeUAV[EMCS_MAX_COMPUTE_UAV_SLOTS];

			//! Pixel-stage UAVs, each holding a reference on its resource. As on D3D11, a slot below the
			//! number of bound render targets is unbound.
			static const UINT MaxPixelUAVSlots = 8;
			SD3D12ComputeSlot PixelUAV[MaxPixelUAVSlots];
			//! A draw may have written one since the last UAV barrier.
			bool PixelUAVWritten = false;
			bool WarnedPixelUAVSlot = false;
			bool setPixelUAV(u32 slot, scene::IComputeBuffer* buffer, ITexture* texture, const c8* caller);
			//! Orders the pixel-stage writes recorded so far before whatever comes next.
			void finishPixelUAVs();
			//! Fills the u0..u7 table of a draw, the resources in their write state.
			D3D12_GPU_DESCRIPTOR_HANDLE allocatePixelUAVTable(const CD3D12MaterialRenderer& renderer);

			//! The record of a tiled texture of this driver; null, logged for `caller`, for any other.
			STiledTextureRecord* getTiledRecord(const ITexture* texture, const c8* caller) const;
			bool queryTileShape(CD3D12Texture* texture) const;

			//! Shader-visible heap the compute dispatches take their tables from: a ring of
			//! ComputeDescriptorsPerDispatch-sized blocks; a block is reused only once the submission
			//! that read it has completed (BlockFence below). Separate from the per-frame
			//! heaps: growing those mid-scene rebinds heaps behind the frame command list's back.
			static const UINT ComputeDescriptorsPerDispatch =
				EMCS_MAX_COMPUTE_SRV_SLOTS + EMCS_MAX_COMPUTE_UAV_SLOTS + MaxUserShaderCBVSlotsPerStage;
			static const UINT ComputeDescriptorBlocks = 1024;
			static const UINT64 PendingBlockFence = ~0ull;
			static const UINT PendingComputeAllocatorCount = 8;
			//! What the copies of each allocator slot's list read from, released once it has run.
			struct SPendingKeep
			{
				std::vector<ComPtr<ID3D12Resource>> Resources;
				UINT64 Bytes = 0;
			};
			//! Upload-heap staging each allocator slot's copies read from, rewound when the slot is.
			struct SPendingComputeUpload
			{
				ComPtr<ID3D12Resource> Buffer;
				u8* Mapped = nullptr;
				UINT64 Size = 0;
				UINT64 Used = 0;
			};
			//! A pending compute list (see PendingComputeScope) and the queue it goes to, on the immediate
			//! driver only.
			struct SD3D12ComputeStream
			{
				D3D12_COMMAND_LIST_TYPE Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
				ID3D12CommandQueue* Queue = nullptr;
				//! Signalled by each submission, with the values of FenceValue.
				ID3D12Fence* Fence = nullptr;
				UINT64* FenceValue = nullptr;
				//! The allocators rotate, each reused once its last submission's fence value is reached.
				ComPtr<ID3D12CommandAllocator> Allocators[PendingComputeAllocatorCount];
				UINT64 AllocatorFence[PendingComputeAllocatorCount] = {};
				SPendingKeep Keeps[PendingComputeAllocatorCount];
				SPendingComputeUpload Uploads[PendingComputeAllocatorCount];
				UINT Current = 0;
				ComPtr<ID3D12GraphicsCommandList> List;
				bool Open = false;
				ComPtr<ID3D12DescriptorHeap> Heap;
				D3D12_CPU_DESCRIPTOR_HANDLE HeapCPU = {};
				D3D12_GPU_DESCRIPTOR_HANDLE HeapGPU = {};
				UINT NextDescriptor = 0;
				SD3D12BindlessTable Bindless;	//!< behind the blocks, once a dispatch needed it
				//! The value each block's last reader was submitted with; PendingBlockFence while that
				//! reader is still on the unsubmitted list.
				UINT64 BlockFence[ComputeDescriptorBlocks] = {};
				std::vector<UINT> Blocks;
			};
			SD3D12ComputeStream Direct;	//!< UploadFence, on the direct queue
			SD3D12ComputeStream Async;	//!< on the compute queue
			SD3D12ComputeStream* ScopeStream = &Direct;	//!< the open PendingComputeScope's; UploadMutex held

			ComPtr<ID3D12CommandQueue> ComputeQueue;
			ComPtr<ID3D12Fence> ComputeFence;
			UINT64 ComputeFenceValue = 0;
			std::atomic<UINT64> AsyncSubmitted{ 0 };	//!< ComputeFenceValue, for other threads
			std::atomic<UINT64> AsyncRecorded{ 0 };	//!< the value past everything recorded for the compute queue
			//! What the direct queue signals ahead of each submission to the compute queue.
			ComPtr<ID3D12Fence> OrderFence;
			UINT64 OrderFenceValue = 0;
			//! The ComputeFence value the direct queue has to wait for, and the last one it was told to.
			std::atomic<UINT64> AsyncWanted{ 0 };
			UINT64 AsyncWaited = 0;
			std::mutex AsyncWaitMutex;
			//! The thread between beginQueue(EGQ_COMPUTE) and endQueue(), 0 without.
			std::atomic<DWORD> ComputeThread{ 0 };
			bool ComputeQueueFailed = false;

			static const UINT64 PendingKeepFlushBytes = 32ull << 20;	//!< submits the list early
			static const UINT64 PendingKeepMaxBytes = 256ull << 20;	//!< waits for the oldest list
			std::shared_ptr<CLiveDeviceObjects> LiveObjects = std::make_shared<CLiveDeviceObjects>();
			void keepForPendingLocked(SD3D12ComputeStream& stream, ComPtr<ID3D12Resource> resource);
			//! Releases what finished lists kept; waits for the oldest ones while more than PendingKeepMaxBytes stays.
			void releasePendingKeepsLocked(SD3D12ComputeStream& stream);
			//! Owner only, see PendingComputeScope::allocateDescriptors(). The list may be another one afterwards.
			bool allocatePendingDescriptorsLocked(SD3D12ComputeStream& stream, D3D12_CPU_DESCRIPTOR_HANDLE& cpu, D3D12_GPU_DESCRIPTOR_HANDLE& gpu,
				bool bindless);
		public:
			//! Staging for one copy on the open scope's list; UploadMutex held, list open. False on failure.
			bool allocatePendingUploadLocked(UINT64 size, ID3D12Resource*& resource, UINT64& offset, u8*& mapped);
			//! The fence value the open scope's list signals; UploadMutex held, list open. Every
			//! other increment of that value flushes the list first, so its flush is the next one.
			UINT64 pendingComputeFenceLocked() const { return *ScopeStream->FenceValue + 1; }
			//! True once the upload fence, or the compute queue's (`async`), reached value. Submits the pending
			//! lists if value is still on them, so a poll always makes progress; wait blocks without holding UploadMutex.
			bool reachUploadFence(UINT64 value, bool wait, bool async = false);
		private:
			//! Null buffer SRV/UAV in the CPU-only heap, copied into every unbound slot: a shader
			//! reading one gets zeros, writing one writes nowhere -- the D3D11 null-view semantics.
			bool HasNullBufferViews = false;
			UINT NullBufferSRVIndex = 0;
			UINT NullBufferUAVIndex = 0;
			CD3DX12_CPU_DESCRIPTOR_HANDLE NullBufferSRV;
			CD3DX12_CPU_DESCRIPTOR_HANDLE NullBufferUAV;

			ComPtr<ID3D12CommandSignature> DispatchIndirectSignature;
			//! By type and stride.
			std::map<std::pair<D3D12_INDIRECT_ARGUMENT_TYPE, u32>, ComPtr<ID3D12CommandSignature>> DrawSignatures;

			// --- Material registry (built-in types + user shaders) ---
			// Each CD3D12MaterialRenderer compiles its own blobs (see createBuiltInMaterialRenderers()/
			// CD3D12MaterialRenderer::compileBuiltIn()) so the MaterialRenderers registry below is the
			// single source of truth -- no shared blobs stored directly on the driver.
			//! Number of built-in E_MATERIAL_TYPE values (EMT_SOLID..EMT_ONETEXTURE_BLEND = 24 values,
			//! see EMaterialTypes.h) registered by createBuiltInMaterialRenderers() before any user
			//! shader -- also the index (SMaterial::MaterialType) of the first user shader ever
			//! registered by registerUserShaderMaterial(). Kept as a named constant (rather than reading
			//! MaterialRenderers.size() at init) purely for the consistency check in
			//! createBuiltInMaterialRenderers() -- actual per-draw indexing goes straight through
			//! MaterialRenderers[material.MaterialType], which no longer distinguishes built-in from
			//! user (see choosePixelShaderForMaterial()).
			static const s32 UserShaderMaterialTypeBase = 24;
			// --- Fixed root parameter indices, identical in EVERY material root signature ---
			// buildMaterialRootSignature() always emits these 7 first and in this order, so
			// bindTransformsAndTexture()/bindLighting()/bindFog() can hardcode them regardless of which
			// material is bound. They are emitted even for a shader that reads none of them: a root
			// signature only has to be a SUPERSET of what the shader declares (an unused parameter
			// costs its DWORDs and nothing else), whereas a MISSING one fails
			// CreateGraphicsPipelineState outright. Only the user CBV tables below are pruned.
			//! CBV b0, space DriverConstantRegisterSpace -- per-object world matrix, VS.
			static const UINT WorldConstantSlot = 0;
			//! CBV b1 -- per-frame view+projection+camera position, VS.
			static const UINT ViewProjConstantSlot = 1;
			//! Descriptor table, MaxUserShaderTextureSlots SRVs t0.. in space0 -- ALL stages (vertex
			//! texture fetch, see createRootSignature()'s note on displacement-mapped terrain).
			static const UINT TextureTableSlot = 2;
			//! Descriptor table, MaxUserShaderTextureSlots samplers s0.. in space0 -- ALL stages.
			static const UINT SamplerTableSlot = 3;
			//! CBV b2 -- user clip planes, PS.
			static const UINT ClipPlaneConstantSlot = 4;
			//! CBV b3 -- dynamic lighting, ALL (per-vertex in VSMain, per-pixel in
			//! PSMainNormalMap*/PSMainParallaxMap*).
			static const UINT LightingConstantSlot = 5;
			//! CBV b4 -- fog, PS.
			static const UINT FogConstantSlot = 6;
			//! First root parameter index available to a material's own user CBV tables. Everything
			//! from here up is per-material: see CD3D12MaterialRenderer::UserCBVTables, filled by
			//! buildMaterialRootSignature() with one entry per (stage, register space) pair the
			//! shader actually declares a cbuffer at -- so a built-in material stops here (7 root
			//! parameters, 12 DWORDs) instead of carrying 20 unused tables.
			static const UINT FirstUserCBVRootSlot = 7;
			//! Upper bound on a material root signature's parameter count -- the 7 fixed slots plus
			//! the worst case of every stage declaring a cbuffer in every space. Only sizes the
			//! D3D12_ROOT_PARAMETER1 array in buildMaterialRootSignature(); real signatures are
			//! almost always far smaller.
			static const UINT MaxRootParameters =
				FirstUserCBVRootSlot + ED3D12UCS_COUNT * MaxUserShaderRegisterSpaces + 1 + BindlessKinds; // the pixel UAV table
			//! D3D12 counterpart of CNullDriver::MaterialRenderers, at the SAME index: NativeRenderers[i]
			//! is the CD3D12MaterialRenderer* for MaterialRenderers[i].Renderer when that renderer was
			//! actually built by this driver (compiled blobs + reflection needed by
			//! getPSOForMaterial()/setVertexShaderConstant()), otherwise nullptr (a "foreign" renderer
			//! registered via addMaterialRenderer()). The name, the IMaterialRenderer* pointer and its
			//! grab/drop belong to the base class -- this vector owns nothing, it only indexes. Filled by
			//! createBuiltInMaterialRenderers() (indices 0..23) then registerUserShaderMaterial() (indices
			//! 24+).
			//!
			//! Only truly populated on the immediate driver (ResourceOwner): a CD3D12DeferredContext
			//! leaves its own empty and reads its owner's via getNativeRenderer() below. This registry
			//! must never be copied when a deferred context is constructed -- a user shader material
			//! registered AFTER that (addHighLevelShaderMaterial()) would otherwise be invisible to the
			//! context, and its SMaterial::MaterialType would fall outside the copy's bounds.
			std::vector<CD3D12MaterialRenderer*> NativeRenderers;

			//! CD3D12MaterialRenderer* of entry idx, or nullptr if that index doesn't exist / the
			//! renderer isn't a native D3D12 material. Always read from ResourceOwner (== this for the
			//! immediate driver, == the immediate driver for a deferred context), so it's always current,
			//! including for materials registered after the context was created.
			CD3D12MaterialRenderer* getNativeRenderer(s32 idx) const
			{
				std::shared_lock<std::shared_mutex> lck(ResourceOwner->shaderArrayLock);
				const std::vector<CD3D12MaterialRenderer*>& renderers = ResourceOwner->NativeRenderers;
				if (idx < 0 || static_cast<size_t>(idx) >= renderers.size())
					return nullptr;
				return renderers[idx];
			}
			//! MaterialType of the active material (the one whose PSO was just bound in
			//! bindDrawState()), or -1 -- see setVertexShaderConstant()/getVertexShaderConstantID() etc.,
			//! which read MaterialRenderers[ActiveMaterialRendererIndex].Native. Valid (non-negative) for
			//! both built-in and user materials, but Native only has reflected cbuffers/variables for a
			//! user shader (see createBuiltInMaterialRenderers(): VSBuffers/PSBuffers/VSVariables/
			//! PSVariables stay empty for built-in types).
			s32 ActiveMaterialRendererIndex = -1;

			// --- Current transform/material state (IVideoDriver::setTransform/setMaterial have no
			// default implementation in CNullDriverCommon -- each driver carries its own state, like
			// CD3D11Driver::Matrices/Material). ---
			core::matrix4 Matrices[ETS_COUNT];
			SMaterial Material;

			//! See setClipPlane()/enableClipPlane() above. Three planes, same as CD3D11Driver
			//! (MaxUserClipPlanes has never exceeded 3 on any driver in this fork); uploaded to b2 on
			//! every draw in bindTransformsAndTexture() -- changes rarely, but the cost of one extra
			//! 64-byte CBV per draw is negligible next to b0/b1 already there.
			core::array<core::plane3df> ClipPlanes;
			bool ClipPlaneEnabled[3] = { false, false, false };

			//! 1x1 white fallback texture (see createNullTexture()). Owned by CNullDriver's cache like
			//! any other addTexture() result: this raw pointer is just a shortcut, it holds no reference
			//! of its own and isn't dropped here.
			ITexture* NullTexture = nullptr;

			//! Size of a descriptor (identical for the CPU-only heap and the per-frame shader-visible
			//! heaps, same D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV type) -- cached in
			//! createFrameDrawResources() rather than calling GetDescriptorHandleIncrementSize() on every
			//! allocateSRVTableSlot().
			UINT CBVSRVUAVDescriptorSize = 0;

			// --- Current render target (setRenderTarget(), setRenderPass()) ---
			// setRenderTarget(0) / setRenderTarget(ERT_FRAME_BUFFER) ALWAYS
			// reverts to the back buffer -- same as CD3D11Driver::setRenderTarget()
			// (CurrentBackBuffer = DefaultBackBuffer when tex == NULL), and what the engine relies on.
			// This driver used to "restore" a remembered PreviousRenderTarget instead, under a
			// "setRenderTarget(0) restores the previous target" contract that doesn't actually exist:
			// the PostProcessManager's final compositing and the whole UI (RmlUI + GUI) ended up back in
			// the last bound render-target-texture instead of the back buffer, which stayed at the color
			// it was cleared to in beginScene(). That was the cause of a black screen even though the
			// whole pipeline ran without a single D3D12 error.
			bool BackBufferBound = true;
			core::dimension2d<u32> CurrentRenderTargetSize;

			//! Number of targets/formats actually bound by the last setRenderTarget() call (1 for the
			//! back buffer or the single-target path, up to 8 for MRT) -- read by
			//! buildPSOKeyFromMaterial() so SPSOKey::NumRenderTargets/RTVFormats exactly match what
			//! OMSetRenderTargets() bound (D3D12 requires this). Initialized to the back-buffer state (1
			//! x R8G8B8A8_UNORM) in the constructor.
			UINT CurrentRTVCount = 1;
			DXGI_FORMAT CurrentRTVFormats[8] = {};
			//! Sample count of the currently bound target --
			//! read by buildPSOKeyFromMaterial()/buildShadowVolumeStencilKey()/drawStencilShadow() so
			//! that SPSOKey::SampleCount exactly matches what OMSetRenderTargets() bound, same reasoning
			//! as CurrentRTVFormats above. BackBufferSamples for the back buffer.
			UINT CurrentRTVSampleCount = 1;

			//! The RTV handles actually passed to the last OMSetRenderTargets() -- remembered so the
			//! same target can be RE-bound after a flushCommandList() (a reset command list retains no
			//! bindings). Without these, anything following a mid-frame flush would draw with no render
			//! target.
			D3D12_CPU_DESCRIPTOR_HANDLE CurrentRTVHandles[8] = {};

			//! Per-target blend and colour mask of the bound MRT set, from the IRenderTarget entries of
			//! the last setRenderTarget(array); copied into SPSOKey::TargetOverrideMask and friends by
			//! buildPSOKeyFromMaterial(). Bit 0 is never set (slot 0 follows the material, as on
			//! D3D11); cleared by every other setRenderTarget() form.
			struct SD3D12MrtBlend
			{
				UINT8 Mask = 0;
				BOOL Enable[8] = {};
				D3D12_BLEND Src[8] = {};
				D3D12_BLEND Dest[8] = {};
				D3D12_BLEND SrcAlpha[8] = {};
				D3D12_BLEND DestAlpha[8] = {};
				UINT8 Write[8] = {};
				bool Constant = false; // a factor takes SMaterial::BlendConstant
				void reset() { Mask = 0; Constant = false; }
			};
			SD3D12MrtBlend MrtBlend;

			//! CNullDriver::packColorMasks() of the bound targets, for SPSOKey::PassColorMask.
			u32 PassColorMask = 0xffffffff;

			//! What bindPass() binds: every setRenderTarget() form and setRenderPass() fills one.
			struct SD3D12Attachment
			{
				CD3D12Texture* Texture = nullptr;	//!< Null for the back buffer and a pooled depth buffer.
				SSubresourceRange Range;
				D3D12_CPU_DESCRIPTOR_HANDLE View = {};
				//! The slices a clear goes to one by one, when a ViewMask leaves out some of View. Empty: all of View.
				std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> ClearViews;
				DXGI_FORMAT Format = DXGI_FORMAT_UNKNOWN;
				SSamplePositions* SamplePositions = nullptr;	//!< Those kept with a depth buffer.
				bool Clear = false;
				FLOAT ClearColor[4] = {};
				void clear(const SColorf& color)
				{
					Clear = true;
					ClearColor[0] = color.r;
					ClearColor[1] = color.g;
					ClearColor[2] = color.b;
					ClearColor[3] = color.a;
				}
			};
			struct SD3D12Pass
			{
				SD3D12Attachment Color[8];
				u32 ColorCount = 0;
				SD3D12Attachment Depth;		//!< No View: no depth buffer.
				D3D12_CLEAR_FLAGS ClearDepth = {};
				core::dimension2d<u32> Size;
				u32 SampleCount = 1;
				u32 ColorMask = 0xffffffff;
				u32 ViewMask = 0;
				CD3D12Texture* RateImage = nullptr;
				bool BackBuffer = false;
				bool ReadOnlyDepth = false;
				bool ReadOnlyStencil = false;
			};
			bool bindPass(const SD3D12Pass& pass);
			//! \return false, logged, when there is no descriptor for it.
			static bool attachPart(SD3D12Attachment& attachment, CD3D12Texture* texture, u32 mip, u32 firstSlice, u32 sliceCount,
				u32 readOnly = 0, u32 viewMask = 0);
			void attachDepth(SD3D12Pass& pass, video::ITexture* depthStencil, u32 slices);
			virtual STextureInfo getTextureInfo(const ITexture* texture) const _IRR_OVERRIDE_;

			//! The formats and sample count a pipeline has to declare: those of the bound targets.
			void setTargetFormats(SPSOKey& key) const
			{
				key.NumRenderTargets = CurrentRTVCount;
				for (UINT i = 0; i < 8; ++i)
					key.RTVFormats[i] = i < CurrentRTVCount ? CurrentRTVFormats[i] : DXGI_FORMAT_UNKNOWN;
				key.SampleCount = CurrentRTVSampleCount;
				key.PassColorMask = PassColorMask;
				key.ViewCount = static_cast<UINT8>(getViewCount(ViewMask));
			}

			// --- Occlusion queries ---
			// Blocks of one ID3D12QueryHeap + one READBACK buffer mapped for good, added as nodes are
			// registered and never freed before the driver. A runOcclusionQuery() result is only
			// reliable starting from the next beginScene() (no mid-frame flush/wait) -- see the comment
			// on updateOcclusionQuery() in the .cpp. Sufficient for the normal usage pattern (run this
			// frame, update the next), not for an update(block=true) in the same frame as the run.
			struct SD3D12OcclusionQuery
			{
				UINT Slot = 0;
				UINT64 PendingFenceValue = 0; // 0 = no GPU request in flight for this slot
				bool HasRun = false; // the slot holds a result, or will before anything recorded from here on
				u32 LastResult = ~0u; // "no result yet", as SOccQuery::Result on D3D11; the mesh lives in CNullDriver::OcclusionQueries
			};
			std::unordered_map<std::shared_ptr<scene::ISceneNode>, SD3D12OcclusionQuery> OcclusionQueries;
			std::vector<UINT> FreeOcclusionSlots;
			struct SD3D12OcclusionBlock
			{
				ComPtr<ID3D12QueryHeap> Heap;
				ComPtr<ID3D12Resource> Readback;
				const UINT64* Results = nullptr;
			};
			//! Slot s is query s % OcclusionBlockSize of block s / OcclusionBlockSize.
			std::vector<SD3D12OcclusionBlock> OcclusionBlocks;
			static const UINT OcclusionBlockSize = 256;

			// --- Predication ---
			// The node's latest result, copied by the GPU for SetPredication(). That one also skips
			// copies, clears and dispatches, so it is only set around each draw.
			ComPtr<ID3D12Resource> PredicationBuffer;
			UINT64 PredicationOffset = 0;
			bool PredicationActive = false;
			struct SPredicatedDraw
			{
				explicit SPredicatedDraw(CD3D12Driver& driver)
					: List(driver.PredicationActive ? driver.CommandList.Get() : nullptr)
				{
					if (List)
						List->SetPredication(driver.PredicationBuffer.Get(), driver.PredicationOffset, D3D12_PREDICATION_OP_EQUAL_ZERO);
				}
				~SPredicatedDraw()
				{
					if (List)
						List->SetPredication(nullptr, 0, D3D12_PREDICATION_OP_EQUAL_ZERO);
				}
				ID3D12GraphicsCommandList* const List;
			};

			// --- GPU timers ---
			// GpuTimerRingSize rings of GpuTimerCapacity begin/end pairs, one mapped READBACK
			// buffer of the same layout. Direct queue only; a ring is read once its fence passes.
			static const UINT GpuTimerRingSize = 8;
			struct SD3D12GpuTimer
			{
				UINT Slot = 0;
				bool BeginIssued[GpuTimerRingSize] = {};
				bool EndIssued[GpuTimerRingSize] = {};
			};
			ComPtr<ID3D12QueryHeap> GpuTimerQueryHeap;
			ComPtr<ID3D12Resource> GpuTimerReadback;
			void* GpuTimerReadbackMapped = nullptr;
			std::vector<UINT> FreeGpuTimerSlots;
			UINT64 GpuTimerSlotFence[GpuTimerRingSize] = {}; // 0 = nothing resolvable in this ring
			UINT64 GpuTimerFrequency = 0;                    // GetTimestampFrequency(), ticks per second
			UINT GpuTimerWriteSlot = 0;
			static const UINT GpuTimerNamedSlots = 64;
			static const UINT GpuTimerCapacity = GpuTimerNamedSlots + EMCS_MAX_TIMER_QUERIES;
			//! beginTimer()/endTimer(): their slots follow those of the named timers.
			SD3D12GpuTimer IdTimers[EMCS_MAX_TIMER_QUERIES];
			u64 IdTimerResults[EMCS_MAX_TIMER_QUERIES] = {};
			bool IdTimerValid[EMCS_MAX_TIMER_QUERIES] = {};
			bool WarnedTimerReuse = false;
			bool createGpuTimerResources();
			void drainGpuTimerSlot(UINT ring, bool block);
			//! EndQuery for a timer's begin, without beginGpuTimer()'s SceneOpen gate.
			void stampGpuTimerBegin(const core::stringc& name);
			void stampGpuTimerBegin(SD3D12GpuTimer& timer);
			//! EndQuery for its end, and the copy of the pair to the readback buffer.
			void stampGpuTimerEnd(SD3D12GpuTimer& timer);
			//! The begin and end ticks of a ring drained after its fence, false without a full pair.
			bool takeGpuTimerPair(SD3D12GpuTimer& timer, UINT ring, UINT64& start, UINT64& end);
			UINT gpuTimerQueryIndex(UINT ring, UINT slot) const { return (ring * GpuTimerCapacity + slot) * 2; }
			static const UINT GpuTimerQueryCount = GpuTimerCapacity * 2 * GpuTimerRingSize;

			// --- Pipeline statistics ---
			// In the same rings as the timers. A query cannot span two lists, so each part of a split
			// scene has its own, and so has each pending compute list of the frame, for its dispatches.
			static const UINT StatisticsPieces = 64; // of each kind in a ring
			static const UINT StatisticsNone = ~0u;
			ComPtr<ID3D12QueryHeap> StatsQueryHeap;
			ComPtr<ID3D12Resource> StatsReadback;
			const D3D12_QUERY_DATA_PIPELINE_STATISTICS* StatsResults = nullptr;
			UINT StatsPieces[GpuTimerRingSize] = {};
			UINT StatsComputePieces[GpuTimerRingSize] = {};
			bool StatsOpen = false;
			bool StatsFailed = false;
			//! Under UploadMutex: the ring of the open scene, and the query open on the pending list.
			UINT StatsComputeRing = StatisticsNone;
			UINT StatsComputeOpen = StatisticsNone;
			//! Set by the first getPipelineStatistics() (const).
			mutable bool StatsArmed = false;
			bool StatsValid = false;
			SPipelineStatistics LastStats;
			static UINT statisticsIndex(UINT ring, UINT piece) { return ring * 2 * StatisticsPieces + piece; }
			bool createStatisticsResources();
			void beginStatistics();
			void endStatistics();
			//! Submits the pending compute list, then has the next ones counted in `ring` (or none).
			void setComputeStatisticsRing(UINT ring);

			// --- Profiling only (profile::on()): pending compute list timestamps, Present classification ---
			static const UINT ProfComputePairs = 64;
			static const UINT ProfComputeNone = ~0u;
			ComPtr<ID3D12QueryHeap> ProfComputeQueryHeap;
			ComPtr<ID3D12Resource> ProfComputeReadback;
			void* ProfComputeReadbackMapped = nullptr;
			UINT64 ProfComputePairFence[ProfComputePairs] = {}; // UploadFence value; 0 = free
			UINT ProfComputeNext = 0;
			UINT ProfComputeOpenPair = ProfComputeNone;
			bool ProfComputeFailed = false;
			ComPtr<ID3D12Fence> ProfFrameFence;
			UINT64 ProfFrameFenceValue = 0;
			bool ensureProfComputeResources();
			//! Reads every finished pair into the profile counters; UploadMutex held.
			void drainProfComputePairsLocked();
			//! Present, timed and classified against the GPU's progress when profiling; returns its HRESULT.
			HRESULT presentProfiled(UINT syncInterval, UINT flags);

			// DriverAttributes and the vertex descriptors (CNullDriver::VertexDescriptor, pre-filled
			// with "standard"/"2tcoords"/"tangents"/"standardcolorf" by
			// CNullDriver::createVertexDescriptors()) come from the base class -- initDriver() only
			// adjusts the attributes that actually depend on the D3D12 device.
		};

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_

#endif // __C_VIDEO_DIRECTX_12_H_INCLUDED__
