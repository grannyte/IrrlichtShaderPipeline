// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// Vertex/index/compute buffers for the D3D12 driver. Mirrors the role of CD3D11HardwareBuffer.
//
// Two allocation strategies depending on Type/Mapping (chosen once at construction, see
// IsDefaultHeapPath):
//
// 1. Versioned upload-heap path -- EHBT_VERTEX/EHBT_INDEX with Mapping != EHM_STATIC. Each update()
//    or write lock() is a new version in a persistently mapped upload block, so a draw reads what was
//    current when it was recorded (D3D11's WRITE_DISCARD renaming); draws stamp it with their
//    recorder's fence, and its bytes are reused only once superseded and every stamp has completed.
//
// 2. Default-heap + one-shot copy path -- EHM_STATIC (vertex/index), any EHBT_COMPUTE, and any
//    EHBT_STREAM_OUTPUT (a stream-output target, scene::EBT_STREAM on the source IVertexBuffer --
//    see CD3D12Driver::setStreamOutputBuffer(); forced regardless of the mapping hint, since a
//    buffer the GS writes to must be able to transition to D3D12_RESOURCE_STATE_STREAM_OUT, which
//    an upload heap cannot). A single D3D12_HEAP_TYPE_DEFAULT (VRAM) resource, populated by a copy
//    recorded on the driver's pending compute list, no CPU wait (see createStaticOrComputeResource()).
//    No directly mapped pointer: lock()/unlock() go through a staging resource (upload for writes,
//    readback for reads -- needed by ComputeBuffer<T>::downloadFromGPU()). update() on this path
//    recreates the resource entirely rather than patching in place.
//
// Compute buffers (EHBT_COMPUTE) always create both a UAV and an SRV (same contract as
// CD3D11HardwareBuffer) -- dispatchComputeShader() decides at call time which of the two Src/Dst
// buffers plays which role.

#ifndef __C_DIRECTX12_HARDWARE_BUFFER_H_INCLUDED__
#define __C_DIRECTX12_HARDWARE_BUFFER_H_INCLUDED__

#include "IrrCompileConfig.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include <d3d12.h>
#include <wrl/client.h>
#include <vector>
#include <deque>
#include "IHardwareBuffer.h"
#include "IVertexBuffer.h"
#include "IIndexBuffer.h"
#include "IComputebuffer.h"
#include "CD3D12Helpers.h"

namespace irr
{
	namespace video
	{
		using Microsoft::WRL::ComPtr;

		class CD3D12Driver;

		//! Recorders (the immediate driver plus live deferred contexts) a dynamic buffer version tracks draws from.
		static const UINT MaxRecorderSlots = 16;

		class CD3D12HardwareBuffer : public IHardwareBuffer, private IDeviceObject
		{
		public:
			//! Generic construction (also used for EHBT_CONSTANTS in the future).
			CD3D12HardwareBuffer(CD3D12Driver* driver, E_HARDWARE_BUFFER_TYPE type,
				scene::E_HARDWARE_MAPPING mapping, u32 size, u32 flags, u32 stride,
				const void* initialData = nullptr);

			//! Construct from an existing IVertexBuffer / IIndexBuffer, like
			//! CD3D11HardwareBuffer -- matches the two overloads of
			//! CD3D12Driver::createHardwareBuffer().
			CD3D12HardwareBuffer(scene::IVertexBuffer* vertexBuffer, CD3D12Driver* driver);
			CD3D12HardwareBuffer(scene::IIndexBuffer* indexBuffer, CD3D12Driver* driver);

			//! Compute buffer. Always allocated on the default-heap path (must be able to carry
			//! the UNORDERED_ACCESS state, which a persistent mapped upload heap cannot) regardless
			//! of computeBuffer->getHardwareMappingHint().
			CD3D12HardwareBuffer(scene::IComputeBuffer* computeBuffer, CD3D12Driver* driver);

			virtual ~CD3D12HardwareBuffer();

			bool update(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data) _IRR_OVERRIDE_;
			//! Default-heap compute path: copies only the pending range in place instead of recreating.
			bool updateRange(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data) _IRR_OVERRIDE_;
			//! Records a copy of `length` bytes into the default-heap resource at `offset` on the
			//! driver's pending compute list; false (nothing recorded) when that list is unavailable.
			bool recordPendingCopy(u32 offset, const void* data, u32 length);
			void* lock(bool readOnly = false) override;
			void unlock() override;

			//! The default-heap resource, or the upload block holding the current version (at an offset).
			ID3D12Resource* getResource() const;

			//! Views of the current version for a draw recorded on `recorder`; stamps that version
			//! (and the shadow drawn from) with the recorder's next fence value.
			D3D12_VERTEX_BUFFER_VIEW getVertexBufferView(const CD3D12Driver* recorder);
			D3D12_INDEX_BUFFER_VIEW getIndexBufferView(const CD3D12Driver* recorder);

			//! Where the build of an acceleration structure reads the current version, recorded on `list`: the one of
			//! `recorder`, or the pending one for null. endBuildInput() after it, with the state from before.
			D3D12_GPU_VIRTUAL_ADDRESS getBuildInput(ID3D12GraphicsCommandList* list, const CD3D12Driver* recorder);
			void endBuildInput(ID3D12GraphicsCommandList* list, D3D12_RESOURCE_STATES before);

			//! Compute buffer views (EHBT_COMPUTE only, otherwise return false / a null handle).
			//! Always created together, see the file header comment. Their shape follows the
			//! E_HARDWARE_BUFFER_FLAGS the IComputeBuffer was created with, as on D3D11: raw
			//! (R32_TYPELESS, ByteAddressBuffer) for EHBF_COMPUTE_RAW / EHBF_DRAW_INDIRECT_ARGS /
			//! EHBF_VERTEX_ADDITIONAL_BIND / EHBF_INDEX_ADDITIONAL_BIND, structured otherwise, and the
			//! UAV of an EHBF_COMPUTE_APPEND/CONSUME buffer carries a hidden counter (see below).
			bool hasUnorderedAccessView() const { return HasUAV; }
			D3D12_CPU_DESCRIPTOR_HANDLE getUnorderedAccessView() const { return UAVHandle; }
			bool hasShaderResourceView() const { return HasSRV; }
			D3D12_CPU_DESCRIPTOR_HANDLE getShaderResourceView() const { return SRVHandle; }
			//! Whether they are those of a Buffer<T>/RWBuffer<T>, see IComputeBuffer::setElementFormat().
			bool isTyped() const { return ElementSize != 0; }

			//! The append/consume counter: D3D12 keeps it in a resource of its own rather than inside
			//! the view, so copyStructureCount()/resetStructureCount() copy 4 bytes from/into it.
			//! Only an EHBF_COMPUTE_APPEND/CONSUME buffer has one; it rests in UNORDERED_ACCESS.
			bool hasCounterResource() const { return CounterResource != nullptr; }
			ID3D12Resource* getCounterResource() const { return CounterResource.Get(); }
			void transitionCounterTo(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState);

			//! Readback slots behind IVideoDriver::beginComputeReadback()/tryReadComputeBuffer(). The
			//! copy is recorded on the pending compute list, stamped with the upload-fence value
			//! that list will signal; nothing waits until a read asks to.
			static const u32 ReadbackSlotCount = 4;
			bool beginAsyncReadback(u32 slot);
			//! Copies a completed readback into `dst` (at most `bytes`). False while nothing was
			//! queued in that slot, or while the copy is in flight and `wait` is false.
			bool tryAsyncReadback(u32 slot, void* dst, u32 bytes, bool wait);

			//! Emits a CurrentState -> newState barrier on cmdList if needed (no-op otherwise).
			//! Only relevant on the default-heap path (IsDefaultHeapPath): upload-heap resources
			//! stay fixed in GENERIC_READ, no barrier is ever valid for them. Public for
			//! stream-output: CD3D12Driver::setStreamOutputBuffer() uses it to transition the
			//! target buffer to D3D12_RESOURCE_STATE_STREAM_OUT and, once detached, back to
			//! VERTEX_AND_CONSTANT_BUFFER so a later draw can read what the geometry shader wrote.
			void transitionTo(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState);

			//! To call before a pending or upload scope that moves this to `newState`: submits what the
			//! open scene recorded with it when that has to run first (see CD3D12Driver::orderAfterScene()).
			void orderAfterScene(D3D12_RESOURCE_STATES newState);
			D3D12_RESOURCE_STATES getCurrentState() const { return CurrentState; }
			SD3D12SceneUse& getSceneUse() { return SceneUse; }
			//! See CD3D12Driver::getBindlessIndex().
			UINT BindlessIndex = ~0u;

			//! Rewrites CurrentState WITHOUT emitting a barrier -- reserved for cases where the
			//! caller knows, by construction, that the real GPU state is already trueState due to
			//! something outside this class's view. Concrete case: a barrier recorded by
			//! transitionTo() that was never submitted via ExecuteCommandLists (because the
			//! command list was Reset() beforehand, see CD3D12Driver::beginScene()) leaves
			//! CurrentState lying about the real GPU state -- the caller must resync it before
			//! issuing a new (real) barrier via transitionTo(), otherwise that call would compute
			//! a transition from the wrong starting state. Only use this to fix that desync, never
			//! as a shortcut to skip a barrier that is actually needed.
			void resyncCurrentState(D3D12_RESOURCE_STATES trueState) { CurrentState = trueState; }

		private:
			//! Path 1 (see file header comment): the first upload block, holding the initial data.
			bool createDynamicResources(const void* initialData);

			//! Path 2 (see file header comment): a single default-heap resource, populated by a copy
			//! on the pending compute list. asUAV adds
			//! D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS; finalState is the state the resource
			//! should end up in (VERTEX_AND_CONSTANT_BUFFER/INDEX_BUFFER for static geometry,
			//! UNORDERED_ACCESS for a compute buffer).
			bool createStaticOrComputeResource(const void* initialData, bool asUAV, D3D12_RESOURCE_STATES finalState);

			DXGI_FORMAT ElementFormat = DXGI_FORMAT_UNKNOWN;
			UINT ElementSize = 0;
			bool ElementWritable = false;	//!< the device has a typed UAV of ElementFormat

			//! Upload staging for one copy on the open pending list (UploadMutex held): the driver's
			//! ring up to PendingRingCopyMaxBytes, else `dedicated`, which the caller retires.
			bool createPendingStaging(UINT64 size, ComPtr<ID3D12Resource>& dedicated,
				ID3D12Resource*& staging, UINT64& offset, u8*& mapped);
			static const UINT64 PendingRingCopyMaxBytes = 64 * 1024;

			//! One persistently mapped upload buffer that versions are carved from.
			struct SVersionBlock
			{
				ComPtr<ID3D12Resource> Resource;
				u8* Mapped = nullptr;
				UINT64 Capacity = 0;
				UINT64 Id = 0;
			};
			//! One update's bytes, [Begin, End) of block Block.
			struct SVersion
			{
				UINT64 Id = 0;
				UINT64 Block = 0;
				UINT64 Begin = 0;
				UINT64 End = 0;
				//! Upload-fence value of a pending-list shadow copy reading it; 0 = none.
				UINT64 PendingCopy = 0;
				//! Per recorder slot, the fence value its last draw of this version completes at.
				UINT64 Stamps[MaxRecorderSlots] = {};
			};
			//! A default-heap copy of one version, drawn from instead of its upload block.
			struct SShadow
			{
				ComPtr<ID3D12Resource> Resource;
				D3D12_RESOURCE_STATES State = D3D12_RESOURCE_STATE_COPY_DEST;
				UINT64 Version = 0;
				UINT64 Stamps[MaxRecorderSlots] = {};
			};

			//! Appends a new current version, growing into a new block when in-flight versions fill the active one.
			u8* allocateVersion();
			//! Drops superseded versions no draw or copy still reads, then blocks no version lives in.
			void reclaimVersions();
			bool growBlock(UINT64 minBytes);
			const SVersionBlock* findBlock(UINT64 id) const;
			UINT64 versionBytes() const;

			//! Dynamic streams of 64 KB or more (setDynamicStreamShadow): default-heap copies, drawn from instead.
			bool createShadowResources();
			//! Copies the current version into a shadow nothing still reads; without one it draws from its block.
			void refreshShadow();
			void recordShadowCopy(ID3D12GraphicsCommandList* cmdList, SShadow& shadow, ID3D12Resource* source, UINT64 sourceOffset);
			void retireShadowResources();
			//! Stamps the current version for `recorder` and returns the address its draw reads.
			D3D12_GPU_VIRTUAL_ADDRESS bindCurrent(const CD3D12Driver* recorder);

			//! EHBT_COMPUTE only: allocates a UAV + SRV (structured or raw per Flags, see above)
			//! in Driver->getSRVHeap() -- same heap as textures' CBV/SRV/UAV, just a different view
			//! type created in it (D3D12 has no separate heap for UAVs).
			bool createComputeViews();

			//! The 4-byte (4096-byte allocated: UAV counter placement alignment) default-heap
			//! resource an append/consume UAV counts into. Kept across update()s so the count
			//! survives a CPU re-upload of the data, as it does on D3D11.
			bool createCounterResource();

			bool IsDefaultHeapPath = false; // true => EHM_STATIC (vertex/index), EHBT_COMPUTE, or EHBT_STREAM_OUTPUT

			//! Always the owning immediate driver; the recording driver is passed per draw.
			CD3D12Driver* Driver;
			void releaseDeviceObjects() _IRR_OVERRIDE_;
			CLiveDeviceObjects::CLink Link{ getLiveObjects(Driver), *this };
			//! Default-heap path only: its single resource.
			std::vector<ComPtr<ID3D12Resource>> Resources;
			std::vector<SVersionBlock> Blocks; // back() is the active block
			std::deque<SVersion> Versions;     // allocation order; back() is the current version
			UINT64 NextVersionId = 1;
			UINT64 NextBlockId = 1;
			std::vector<SShadow> Shadows;
			int CurrentShadow = -1;
			u32 Stride = 0;
			video::E_INDEX_TYPE IndexType = video::EIT_16BIT; // only relevant when Type == EHBT_INDEX

			//! Current state of Resources[0] -- only kept up to date on the default-heap path.
			D3D12_RESOURCE_STATES CurrentState = D3D12_RESOURCE_STATE_COMMON;
			SD3D12SceneUse SceneUse;

			bool HasUAV = false;
			CD3DX12_CPU_DESCRIPTOR_HANDLE UAVHandle;
			UINT UAVHeapIndex = 0;
			bool HasSRV = false;
			CD3DX12_CPU_DESCRIPTOR_HANDLE SRVHandle;
			UINT SRVHeapIndex = 0;

			//! Intermediate resource for lock()/unlock() on the default-heap path (EHM_STATIC for
			//! writes, EHBT_COMPUTE for reads via ComputeBuffer<T>::downloadFromGPU() or writes).
			//! Recreated on each lock, released on unlock -- same shape as
			//! CD3D12Texture::lock()/unlock().
			ComPtr<ID3D12Resource> StagingResource;
			void* MappedStagingData = nullptr;
			bool StagingIsReadback = false;

			//! See getCounterResource().
			ComPtr<ID3D12Resource> CounterResource;
			D3D12_RESOURCE_STATES CounterState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;

			//! One READBACK-heap copy per readback slot, sized to the buffer on first use.
			struct SReadbackSlot
			{
				ComPtr<ID3D12Resource> Resource;
				UINT64 Size = 0;
				UINT64 FenceValue = 0;	//!< upload-fence value the copy completes at; 0 once reached
				bool Async = false;	//!< of the compute queue's fence instead
				bool Ready = false;
			};
			SReadbackSlot Readback[ReadbackSlotCount];
		};

	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
#endif
