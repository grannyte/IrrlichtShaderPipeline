// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CD3D12HardwareBuffer.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_
#include "CD3D12Driver.h"
#include "CDriverProfile.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			// Meets every vertex/index view and buffer copy offset rule.
			const UINT64 VersionAlignment = 256;
			// Upload blocks are committed resources, 64 KB granular anyway.
			const UINT64 BlockGranularity = 64 * 1024;

			UINT64 alignUp(UINT64 value, UINT64 alignment)
			{
				return (value + alignment - 1) & ~(alignment - 1);
			}

			// GetCompletedValue() per fence at most once per pass.
			struct SCompletedFences
			{
				explicit SCompletedFences(const CD3D12Driver* owner) : Owner(owner) {}

				UINT64 recorder(UINT slot)
				{
					if (!Read[slot])
					{
						Value[slot] = Owner->getRecorderFenceCompleted(slot);
						Read[slot] = true;
					}
					return Value[slot];
				}

				UINT64 upload()
				{
					if (!UploadRead)
					{
						Upload = Owner->getUploadFenceCompleted();
						UploadRead = true;
					}
					return Upload;
				}

				const CD3D12Driver* Owner;
				UINT64 Value[MaxRecorderSlots] = {};
				bool Read[MaxRecorderSlots] = {};
				UINT64 Upload = 0;
				bool UploadRead = false;
			};

			bool stampsComplete(const UINT64 (&stamps)[MaxRecorderSlots], SCompletedFences& fences)
			{
				for (UINT slot = 0; slot < MaxRecorderSlots; ++slot)
				{
					if (stamps[slot] && fences.recorder(slot) < stamps[slot])
						return false;
				}
				return true;
			}

			// Each recorder writes only its own slot, so draws on different threads never share a word.
			void stamp(UINT64 (&stamps)[MaxRecorderSlots], UINT slot, UINT64 value)
			{
				if (slot < MaxRecorderSlots && stamps[slot] < value)
					stamps[slot] = value;
			}
		}

		CD3D12HardwareBuffer::CD3D12HardwareBuffer(CD3D12Driver* driver, E_HARDWARE_BUFFER_TYPE type,
			scene::E_HARDWARE_MAPPING mapping, u32 size, u32 flags, u32 stride, const void* initialData)
			: IHardwareBuffer(mapping, flags, size, type, EDT_DIRECT3D12), Driver(driver), Stride(stride)
		{
			IsDefaultHeapPath = (mapping == scene::EHM_STATIC) || (type == EHBT_COMPUTE);
			if (IsDefaultHeapPath)
			{
				bool asUAV = (type == EHBT_COMPUTE);
				D3D12_RESOURCE_STATES finalState = asUAV ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS :
					(type == EHBT_INDEX ? D3D12_RESOURCE_STATE_INDEX_BUFFER : D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
				createStaticOrComputeResource(initialData, asUAV, finalState);
				if (asUAV)
					createComputeViews();
			}
			else
			{
				createDynamicResources(initialData);
			}
		}

		CD3D12HardwareBuffer::CD3D12HardwareBuffer(scene::IVertexBuffer* vertexBuffer, CD3D12Driver* driver)
			: IHardwareBuffer(vertexBuffer->getHardwareMappingHint(), 0,
				vertexBuffer->getVertexCount() * vertexBuffer->getVertexSize(),
				(vertexBuffer->getBufferType() == scene::EBT_STREAM) ? EHBT_STREAM_OUTPUT : EHBT_VERTEX,
				EDT_DIRECT3D12),
			Driver(driver), Stride(vertexBuffer->getVertexSize())
		{
			// A stream-output target must reach D3D12_RESOURCE_STATE_STREAM_OUT, which an upload heap never can.
			IsDefaultHeapPath = (Mapping == scene::EHM_STATIC) || (Type == EHBT_STREAM_OUTPUT);
			if (IsDefaultHeapPath)
				createStaticOrComputeResource(vertexBuffer->getVertices(), false, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
			else
				createDynamicResources(vertexBuffer->getVertices());
		}

		CD3D12HardwareBuffer::CD3D12HardwareBuffer(scene::IIndexBuffer* indexBuffer, CD3D12Driver* driver)
			: IHardwareBuffer(indexBuffer->getHardwareMappingHint(), 0,
				indexBuffer->getIndexCount() * indexBuffer->getIndexSize(),
				EHBT_INDEX, EDT_DIRECT3D12),
			Driver(driver), Stride(indexBuffer->getIndexSize()), IndexType(indexBuffer->getType())
		{
			IsDefaultHeapPath = (Mapping == scene::EHM_STATIC);
			if (IsDefaultHeapPath)
				createStaticOrComputeResource(indexBuffer->getIndices(), false, D3D12_RESOURCE_STATE_INDEX_BUFFER);
			else
				createDynamicResources(indexBuffer->getIndices());
		}

		CD3D12HardwareBuffer::CD3D12HardwareBuffer(scene::IComputeBuffer* computeBuffer, CD3D12Driver* driver)
			: IHardwareBuffer(computeBuffer->getHardwareMappingHint(), computeBuffer->getBufferFlags(),
				computeBuffer->getBufferSize(), EHBT_COMPUTE, EDT_DIRECT3D12),
			Driver(driver), Stride(computeBuffer->getStructureStride())
		{
			// Default heap whatever the hint: a compute buffer must be able to carry UNORDERED_ACCESS.
			IsDefaultHeapPath = true;
			if (computeBuffer->getElementFormat() != ECF_UNKNOWN)
			{
				ElementSize = CNullDriver::getElementFormatSize(computeBuffer->getElementFormat());
				D3D12_FEATURE_DATA_FORMAT_SUPPORT support = {};
				if (ElementSize)
					support.Format = getD3D12ColorFormat(computeBuffer->getElementFormat());
				if (!ElementSize || FAILED(Driver->getDevice()->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) ||
					!(support.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER))
				{
					os::Printer::log("CD3D12HardwareBuffer: the element format can not be used for a buffer", ELL_ERROR);
					ElementSize = 0;
				}
				else
					ElementFormat = support.Format;
				ElementWritable = (support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) != 0;
			}
			createStaticOrComputeResource(computeBuffer->getBufferPointer(), true, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			createComputeViews();
		}

		// Everything goes through the fenced retirement queue: an in-flight list may still read it.
		CD3D12HardwareBuffer::~CD3D12HardwareBuffer()
		{
			if (Link.leave())
				CD3D12HardwareBuffer::releaseDeviceObjects();
		}

		void CD3D12HardwareBuffer::releaseDeviceObjects()
		{
			DriverType = EDT_NULL;
			Driver->forgetRecordedStates(this);
			if (SceneUse.Bindless != ~0u)
				Driver->forgetBindless(SceneUse.Bindless);
			SceneUse.Bindless = ~0u;
			for (SVersionBlock& block : Blocks)
			{
				if (block.Resource)
					block.Resource->Unmap(0, nullptr);
			}

			if (HasUAV)
				Driver->retireDescriptor(Driver->getSRVHeap(), UAVHeapIndex);
			if (HasSRV)
				Driver->retireDescriptor(Driver->getSRVHeap(), SRVHeapIndex);

			for (size_t i = 0; i < Resources.size(); ++i)
				Driver->retireResource(std::move(Resources[i]));
			for (SVersionBlock& block : Blocks)
				Driver->retireResource(std::move(block.Resource));
			retireShadowResources();
			Driver->retireResource(std::move(StagingResource));
			Driver->retireResource(std::move(CounterResource));
			for (u32 i = 0; i < ReadbackSlotCount; ++i)
				Driver->retireResource(std::move(Readback[i].Resource));
			Driver = nullptr;
		}

		bool CD3D12HardwareBuffer::createCounterResource()
		{
			if (CounterResource)
				return true;

			ID3D12Device2* device = Driver->getDevice();
			if (!device)
				return false;

			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

			// One uint is all it holds; the size is the counter placement alignment so the offset
			// rules never come into play, and a default-heap buffer is 64 KB granular anyway.
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = D3D12_UAV_COUNTER_PLACEMENT_ALIGNMENT;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc = { 1, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

			CounterState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
			HRESULT hr = device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
				CounterState, nullptr, IID_PPV_ARGS(&CounterResource));
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12HardwareBuffer: CreateCommittedResource (append counter)", hr, device);
				CounterResource.Reset();
				return false;
			}
			// A fresh default-heap resource holds garbage: the counter must start at zero.
			return true;
		}

		void CD3D12HardwareBuffer::transitionCounterTo(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState)
		{
			if (!cmdList || !CounterResource)
				return;
			Driver->noteUse(SceneUse, cmdList, newState, false);
			if (CounterState == newState)
				return;

			CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(
				CounterResource.Get(), CounterState, newState);
			cmdList->ResourceBarrier(1, &barrier);
			CounterState = newState;
		}

		bool CD3D12HardwareBuffer::beginAsyncReadback(u32 slot)
		{
			if (slot >= ReadbackSlotCount || Resources.empty() || !Resources[0] || Size == 0)
				return false;

			ID3D12Device2* device = Driver->getDevice();
			if (!device)
				return false;

			SReadbackSlot& readback = Readback[slot];
			if (readback.Resource && readback.Size < Size)
			{
				Driver->retireResource(std::move(readback.Resource));
				readback = SReadbackSlot();
			}
			if (!readback.Resource)
			{
				D3D12_HEAP_PROPERTIES heapProps = {};
				heapProps.Type = D3D12_HEAP_TYPE_READBACK;

				D3D12_RESOURCE_DESC desc = {};
				desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
				desc.Width = Size;
				desc.Height = 1;
				desc.DepthOrArraySize = 1;
				desc.MipLevels = 1;
				desc.Format = DXGI_FORMAT_UNKNOWN;
				desc.SampleDesc = { 1, 0 };
				desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

				HRESULT hr = device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback.Resource));
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12HardwareBuffer: CreateCommittedResource (readback slot)", hr, device);
					readback.Resource.Reset();
					return false;
				}
				readback.Size = Size;
			}

			orderAfterScene(D3D12_RESOURCE_STATE_COPY_SOURCE);
			CD3D12Driver::PendingComputeScope pending(Driver, true);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			if (!cmdList)
				return false;

			if (readback.Async && !pending.isAsync())
				Driver->wantAsync(readback.FenceValue); // the slot's previous copy
			const D3D12_RESOURCE_STATES previous = CurrentState;
			transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_SOURCE);
			cmdList->CopyBufferRegion(readback.Resource.Get(), 0, Resources[0].Get(), 0, Size);
			transitionTo(cmdList, Driver->getBufferState(cmdList, previous));

			readback.FenceValue = Driver->pendingComputeFenceLocked();
			readback.Async = pending.isAsync();
			readback.Ready = true;
			if (profile::on())
				profile::add(profile::Counters.AsyncReadbacks, 1);
			return true;
		}

		bool CD3D12HardwareBuffer::tryAsyncReadback(u32 slot, void* dst, u32 bytes, bool wait)
		{
			if (slot >= ReadbackSlotCount || !dst || bytes == 0)
				return false;

			SReadbackSlot& readback = Readback[slot];
			if (!readback.Ready || !readback.Resource)
				return false;
			// Not reached yet: dst stays untouched, as a D3D11 DO_NOT_WAIT map.
			if (readback.FenceValue && !Driver->reachUploadFence(readback.FenceValue, wait, readback.Async))
				return false;
			readback.FenceValue = 0;

			const UINT64 count = (bytes < readback.Size) ? bytes : readback.Size;
			D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(count) };
			void* mapped = nullptr;
			if (FAILED(readback.Resource->Map(0, &readRange, &mapped)) || !mapped)
				return false;
			memcpy(dst, mapped, static_cast<size_t>(count));
			D3D12_RANGE noWrite = { 0, 0 };
			readback.Resource->Unmap(0, &noWrite);
			return true;
		}

		/**
		 * @brief Dynamic path: the first upload block, holding `initialData` as the first version.
		 * @param initialData Size bytes, or null for undefined content.
		 * @return False without a device, at zero size or when the block cannot be created.
		 */
		bool CD3D12HardwareBuffer::createDynamicResources(const void* initialData)
		{
			if (!Driver->getDevice() || Size == 0)
			{
				os::Printer::log("CD3D12HardwareBuffer: no device or zero size", ELL_ERROR);
				return false;
			}

			u8* version = allocateVersion();
			if (!version)
				return false;
			if (initialData)
				memcpy(version, initialData, Size);

			if (isDynamicStreamShadow() && Size >= DynamicStreamShadowMinBytes && (Type == EHBT_VERTEX || Type == EHBT_INDEX)
				&& createShadowResources())
				refreshShadow();

			RequiredUpdate = false;
			return true;
		}

		/**
		 * @brief Bytes one version occupies in a block.
		 * @return Size rounded up to VersionAlignment.
		 */
		UINT64 CD3D12HardwareBuffer::versionBytes() const
		{
			return alignUp(Size, VersionAlignment);
		}

		/**
		 * @brief Finds a block by id.
		 * @param id SVersionBlock::Id.
		 * @return The block, or null once it was retired.
		 */
		const CD3D12HardwareBuffer::SVersionBlock* CD3D12HardwareBuffer::findBlock(UINT64 id) const
		{
			for (size_t i = Blocks.size(); i-- > 0; )
			{
				if (Blocks[i].Id == id)
					return &Blocks[i];
			}
			return nullptr;
		}

		/**
		 * @brief Drops superseded versions no recorded draw or pending copy still reads, oldest first,
		 *        then retires every block no remaining version lives in. The current version always stays.
		 */
		void CD3D12HardwareBuffer::reclaimVersions()
		{
			SCompletedFences fences(Driver);
			while (Versions.size() > 1)
			{
				const SVersion& oldest = Versions.front();
				if ((oldest.PendingCopy && fences.upload() < oldest.PendingCopy) || !stampsComplete(oldest.Stamps, fences))
					break;
				Versions.pop_front();
			}

			const UINT64 oldestLiveBlock = Versions.empty() ? NextBlockId : Versions.front().Block;
			while (Blocks.size() > 1 && Blocks.front().Id < oldestLiveBlock)
			{
				Blocks.front().Resource->Unmap(0, nullptr);
				Driver->retireResource(std::move(Blocks.front().Resource));
				Blocks.erase(Blocks.begin());
			}
		}

		/**
		 * @brief Creates the next active block: one version for the first, else room for a frame-in-flight ring.
		 * @param minBytes Bytes of the version that did not fit.
		 * @return False when the upload resource cannot be created or mapped.
		 */
		bool CD3D12HardwareBuffer::growBlock(UINT64 minBytes)
		{
			ID3D12Device2* device = Driver->getDevice();
			if (!device)
				return false;

			UINT64 capacity = minBytes;
			if (!Blocks.empty())
				capacity = core::max_(Blocks.back().Capacity * 2, minBytes * Driver->getFrameCount());
			capacity = alignUp(capacity, BlockGranularity);

			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = capacity;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc = { 1, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			SVersionBlock block;
			HRESULT hr = device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&block.Resource));
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12HardwareBuffer: CreateCommittedResource (dynamic block)", hr, device);
				return false;
			}
			void* mapped = nullptr;
			D3D12_RANGE noRead = { 0, 0 };
			hr = block.Resource->Map(0, &noRead, &mapped);
			if (FAILED(hr) || !mapped)
			{
				logD3D12Failure("CD3D12HardwareBuffer: Map (dynamic block)", hr, device);
				return false;
			}
			block.Mapped = static_cast<u8*>(mapped);
			block.Capacity = capacity;
			block.Id = NextBlockId++;
			Blocks.push_back(std::move(block));
			return true;
		}

		/**
		 * @brief Appends a new current version after the live ones in the active block (a ring), or
		 *        in a new block when they leave no room. Earlier versions are never written again.
		 * @return CPU pointer to the version's versionBytes() bytes, or null when no block can be created.
		 */
		u8* CD3D12HardwareBuffer::allocateVersion()
		{
			reclaimVersions();

			const UINT64 bytes = versionBytes();
			UINT64 offset = 0;
			bool placed = false;
			if (!Blocks.empty())
			{
				const SVersionBlock& block = Blocks.back();
				size_t first = Versions.size();
				while (first > 0 && Versions[first - 1].Block == block.Id)
					--first;
				if (first == Versions.size())
					placed = bytes <= block.Capacity;
				else
				{
					const UINT64 tail = Versions[first].Begin;
					const UINT64 head = Versions.back().End;
					if (head > tail)
					{
						if (head + bytes <= block.Capacity)
						{
							offset = head;
							placed = true;
						}
						else
							placed = bytes <= tail;
					}
					else if (head + bytes <= tail)
					{
						offset = head;
						placed = true;
					}
				}
			}
			if (!placed)
			{
				if (!growBlock(bytes))
					return nullptr;
				offset = 0;
			}

			SVersion version;
			version.Id = NextVersionId++;
			version.Block = Blocks.back().Id;
			version.Begin = offset;
			version.End = offset + bytes;
			Versions.push_back(version);
			return Blocks.back().Mapped + offset;
		}

		/**
		 * @brief One default-heap shadow per frame in flight, sized to Size; none holds a version yet.
		 * @return False (and no shadows) when one cannot be created.
		 */
		bool CD3D12HardwareBuffer::createShadowResources()
		{
			ID3D12Device2* device = Driver->getDevice();
			if (!device)
				return false;
			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = Size;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc = { 1, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			Shadows.assign(Driver->getFrameCount(), SShadow());
			for (SShadow& shadow : Shadows)
			{
				HRESULT hr = device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&shadow.Resource));
				if (FAILED(hr))
				{
					logD3D12Failure("CD3D12HardwareBuffer: CreateCommittedResource (dynamic shadow)", hr, device);
					Shadows.clear();
					return false;
				}
			}
			CurrentShadow = -1;
			return true;
		}

		/**
		 * @brief Records version -> shadow on cmdList and leaves the shadow in its vertex/index read state.
		 * @param cmdList The pending compute list.
		 * @param shadow Destination.
		 * @param source Upload block holding the version.
		 * @param sourceOffset The version's offset in it.
		 */
		void CD3D12HardwareBuffer::recordShadowCopy(ID3D12GraphicsCommandList* cmdList, SShadow& shadow,
			ID3D12Resource* source, UINT64 sourceOffset)
		{
			const D3D12_RESOURCE_STATES rest = (Type == EHBT_INDEX) ? D3D12_RESOURCE_STATE_INDEX_BUFFER
				: D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
			if (shadow.State != D3D12_RESOURCE_STATE_COPY_DEST)
			{
				CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(shadow.Resource.Get(), shadow.State,
					D3D12_RESOURCE_STATE_COPY_DEST);
				cmdList->ResourceBarrier(1, &barrier);
			}
			cmdList->CopyBufferRegion(shadow.Resource.Get(), 0, source, sourceOffset, Size);
			CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(shadow.Resource.Get(),
				D3D12_RESOURCE_STATE_COPY_DEST, rest);
			cmdList->ResourceBarrier(1, &barrier);
			shadow.State = rest;
			if (profile::on())
			{
				profile::add(profile::Counters.ShadowCopies, 1);
				profile::add(profile::Counters.ShadowCopyBytes, Size);
			}
		}

		/**
		 * @brief Copies the current version into a shadow whose stamps all completed, on the pending
		 *        compute list (which reaches the queue ahead of every later frame or deferred list). A
		 *        shadow a recorded draw still reads is never rewritten, so with none free the version is
		 *        drawn from its upload block instead.
		 */
		void CD3D12HardwareBuffer::refreshShadow()
		{
			if (Shadows.empty() || Versions.empty())
				return;
			SVersion& current = Versions.back();
			if (CurrentShadow >= 0 && Shadows[CurrentShadow].Version == current.Id)
				return;
			CurrentShadow = -1;

			SCompletedFences fences(Driver);
			int target = -1;
			for (size_t i = 0; i < Shadows.size() && target < 0; ++i)
			{
				if (stampsComplete(Shadows[i].Stamps, fences))
					target = static_cast<int>(i);
			}
			const SVersionBlock* block = findBlock(current.Block);
			if (target < 0 || !block)
				return;

			CD3D12Driver::PendingComputeScope pending(Driver);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			if (!cmdList)
				return;
			SShadow& shadow = Shadows[target];
			recordShadowCopy(cmdList, shadow, block->Resource.Get(), current.Begin);
			current.PendingCopy = Driver->pendingComputeFenceLocked();
			shadow.Version = current.Id;
			memset(shadow.Stamps, 0, sizeof(shadow.Stamps));
			CurrentShadow = target;
		}

		void CD3D12HardwareBuffer::retireShadowResources()
		{
			for (SShadow& shadow : Shadows)
				Driver->retireResource(std::move(shadow.Resource));
			Shadows.clear();
			CurrentShadow = -1;
		}

		/**
		 * @brief Stamps the current version (and the shadow holding it) with `recorder`'s next fence value.
		 * @param recorder Driver whose command list records the draw.
		 * @return GPU address of the bytes the draw reads; 0 when the buffer has none.
		 */
		D3D12_GPU_VIRTUAL_ADDRESS CD3D12HardwareBuffer::bindCurrent(const CD3D12Driver* recorder)
		{
			if (IsDefaultHeapPath)
			{
				if (Resources.empty() || !Resources[0])
					return 0;
				if (recorder == Driver)
					Driver->noteUse(SceneUse, Driver->getSceneCommandList(), D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, false);
				return Resources[0]->GetGPUVirtualAddress();
			}
			if (Versions.empty())
				return 0;

			SVersion& current = Versions.back();
			const UINT slot = recorder ? recorder->getRecorderSlot() : MaxRecorderSlots;
			const UINT64 value = recorder ? recorder->getRecordingFenceValue() : 0;
			stamp(current.Stamps, slot, value);
			if (CurrentShadow >= 0 && Shadows[CurrentShadow].Version == current.Id)
			{
				SShadow& shadow = Shadows[CurrentShadow];
				stamp(shadow.Stamps, slot, value);
				return shadow.Resource->GetGPUVirtualAddress();
			}
			const SVersionBlock* block = findBlock(current.Block);
			return block ? block->Resource->GetGPUVirtualAddress() + current.Begin : 0;
		}

		bool CD3D12HardwareBuffer::createStaticOrComputeResource(const void* initialData, bool asUAV, D3D12_RESOURCE_STATES finalState)
		{
			ID3D12Device2* device = Driver->getDevice();
			if (!device || Size == 0)
			{
				os::Printer::log("CD3D12HardwareBuffer: no device or zero size (default-heap)", ELL_ERROR);
				return false;
			}

			// On an update() the old resource was most likely just drawn with: retired, not destroyed.
			for (size_t i = 0; i < Resources.size(); ++i)
			{
				if (Resources[i] && Driver)
					Driver->retireResource(std::move(Resources[i]));
			}
			Resources.assign(1, ComPtr<ID3D12Resource>());

			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Alignment = 0;
			desc.Width = Size;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc = { 1, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			desc.Flags = asUAV ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;

			CurrentState = D3D12_RESOURCE_STATE_COPY_DEST;
			HRESULT hr = device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
				CurrentState, nullptr, IID_PPV_ARGS(&Resources[0]));
			if (FAILED(hr))
			{
				logD3D12Failure("CD3D12HardwareBuffer: CreateCommittedResource (default heap)", hr, device);
				return false;
			}

			// The copy and the transition ride the pending compute list, which reaches the queue ahead
			// of every list submitted after it, so each later reader sees the data without a wait.
			CD3D12Driver::PendingComputeScope pending(Driver);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			if (!cmdList)
				return false;
			if (initialData)
			{
				ComPtr<ID3D12Resource> dedicated;
				ID3D12Resource* staging = nullptr;
				UINT64 stagingOffset = 0;
				u8* mapped = nullptr;
				if (!createPendingStaging(Size, dedicated, staging, stagingOffset, mapped))
					return false;
				memcpy(mapped, initialData, Size);
				if (dedicated)
					dedicated->Unmap(0, nullptr);
				cmdList->CopyBufferRegion(Resources[0].Get(), 0, staging, stagingOffset, Size);
				pending.keep(std::move(dedicated));
			}
			transitionTo(cmdList, finalState);

			RequiredUpdate = false;
			return true;
		}

		bool CD3D12HardwareBuffer::createPendingStaging(UINT64 size, ComPtr<ID3D12Resource>& dedicated,
			ID3D12Resource*& staging, UINT64& offset, u8*& mapped)
		{
			if (size <= PendingRingCopyMaxBytes)
				return Driver->allocatePendingUploadLocked(size, staging, offset, mapped);

			// Large copies get their own upload buffer, so the shared ring never grows to their size.
			D3D12_HEAP_PROPERTIES heapProps = {};
			heapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = size;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_UNKNOWN;
			desc.SampleDesc = { 1, 0 };
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
			ID3D12Device2* device = Driver->getDevice();
			void* map = nullptr;
			D3D12_RANGE noRead = { 0, 0 };
			if (!device || FAILED(device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&dedicated)))
				|| FAILED(dedicated->Map(0, &noRead, &map)) || !map)
			{
				os::Printer::log("CD3D12HardwareBuffer: CreateCommittedResource (intermediate upload) failed", ELL_ERROR);
				dedicated.Reset();
				return false;
			}
			staging = dedicated.Get();
			offset = 0;
			mapped = static_cast<u8*>(map);
			return true;
		}

		bool CD3D12HardwareBuffer::createComputeViews()
		{
			ID3D12Device2* device = Driver->getDevice();
			if (!device || Resources.empty() || !Resources[0])
				return false;

			// Also called from update(), where a UAV/SRV may already exist and describe the
			// resource that was just retired: without this we'd leak their heap slots on every
			// update and leave an in-flight command list reading a stale descriptor.
			if (HasUAV)
			{
				Driver->retireDescriptor(Driver->getSRVHeap(), UAVHeapIndex);
				HasUAV = false;
			}
			if (HasSRV)
			{
				Driver->retireDescriptor(Driver->getSRVHeap(), SRVHeapIndex);
				HasSRV = false;
			}

			// Same view shapes as CD3D11HardwareBuffer::createInternalBuffer() picks from the flags: an
			// indirect-args / vertex-bindable / raw buffer is addressed by byte (RWByteAddressBuffer),
			// everything else by structure.
			const bool raw = !isTyped() && (Flags & (EHBF_COMPUTE_RAW | EHBF_DRAW_INDIRECT_ARGS |
				EHBF_VERTEX_ADDITIONAL_BIND | EHBF_INDEX_ADDITIONAL_BIND)) != 0;
			const bool structured = !raw && !isTyped();
			const bool counted = structured && (Flags & (EHBF_COMPUTE_APPEND | EHBF_COMPUTE_CONSUME)) != 0;
			const UINT elementCount = raw ? (Size / 4) : isTyped() ? (Size / ElementSize) : ((Stride > 0) ? (Size / Stride) : 0);
			const DXGI_FORMAT format = raw ? DXGI_FORMAT_R32_TYPELESS : ElementFormat;

			if (counted && !createCounterResource())
				return false;

			if (!isTyped() || ElementWritable)
			{
				CD3DX12_CPU_DESCRIPTOR_HANDLE uavHandle;
				if (!Driver->getSRVHeap().allocate(UAVHeapIndex, uavHandle))
				{
					os::Printer::log("CD3D12HardwareBuffer: CBV/SRV/UAV heap full (UAV)", ELL_ERROR);
					return false;
				}
				D3D12_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
				uavDesc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
				uavDesc.Format = format;
				uavDesc.Buffer.FirstElement = 0;
				uavDesc.Buffer.NumElements = elementCount;
				uavDesc.Buffer.StructureByteStride = structured ? Stride : 0;
				uavDesc.Buffer.CounterOffsetInBytes = 0;
				uavDesc.Buffer.Flags = raw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE;
				device->CreateUnorderedAccessView(Resources[0].Get(), counted ? CounterResource.Get() : nullptr,
					&uavDesc, uavHandle);
				UAVHandle = uavHandle;
				HasUAV = true;
			}

			CD3DX12_CPU_DESCRIPTOR_HANDLE srvHandle;
			if (!Driver->getSRVHeap().allocate(SRVHeapIndex, srvHandle))
			{
				os::Printer::log("CD3D12HardwareBuffer: CBV/SRV/UAV heap full (SRV)", ELL_ERROR);
				return false;
			}
			D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
			srvDesc.Format = format;
			srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			srvDesc.Buffer.FirstElement = 0;
			srvDesc.Buffer.NumElements = elementCount;
			srvDesc.Buffer.StructureByteStride = structured ? Stride : 0;
			srvDesc.Buffer.Flags = raw ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE;
			device->CreateShaderResourceView(Resources[0].Get(), &srvDesc, srvHandle);
			SRVHandle = srvHandle;
			HasSRV = true;
			if (SceneUse.Bindless != ~0u)
				Driver->replaceBindless(this, SceneUse.Bindless);

			return true;
		}

		void CD3D12HardwareBuffer::transitionTo(ID3D12GraphicsCommandList* cmdList, D3D12_RESOURCE_STATES newState)
		{
			if (!cmdList || Resources.empty() || !Resources[0])
				return;
			// A buffer may be read in several states, and has none between two lists.
			Driver->noteUse(SceneUse, cmdList, newState, false);
			D3D12_RESOURCE_STATES before = newState;
			if (SceneUse.Bindless != ~0u)
				Driver->openBindlessState(cmdList, this, nullptr);
			if (!Driver->changeState(cmdList, this, nullptr, newState, CurrentState, before))
				return;
			if (SceneUse.Bindless != ~0u)
				Driver->noteBindlessState(cmdList, SceneUse.Bindless, newState);

			CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(
				Resources[0].Get(), Driver->getBufferState(cmdList, before), newState);
			cmdList->ResourceBarrier(1, &barrier);
			if (profile::on())
				profile::add(profile::Counters.Barriers, 1);
		}

		void CD3D12HardwareBuffer::orderAfterScene(D3D12_RESOURCE_STATES newState)
		{
			Driver->orderAfterScene(SceneUse, CurrentState != newState,
				(newState & (D3D12_RESOURCE_STATE_UNORDERED_ACCESS | D3D12_RESOURCE_STATE_COPY_DEST)) != 0);
		}

		bool CD3D12HardwareBuffer::recordPendingCopy(u32 offset, const void* data, u32 length)
		{
			if (!Driver || !data || length == 0 || Resources.empty() || !Resources[0] || offset + length > Size)
				return false;

			orderAfterScene(D3D12_RESOURCE_STATE_COPY_DEST);
			CD3D12Driver::PendingComputeScope pending(Driver, true);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			ID3D12Resource* staging = nullptr;
			UINT64 stagingOffset = 0;
			u8* mapped = nullptr;
			if (!cmdList || !Driver->allocatePendingUploadLocked(length, staging, stagingOffset, mapped))
				return false;
			memcpy(mapped, data, length);

			const D3D12_RESOURCE_STATES restore = CurrentState;
			transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_DEST);
			cmdList->CopyBufferRegion(Resources[0].Get(), offset, staging, stagingOffset, length);
			transitionTo(cmdList, Driver->getBufferState(cmdList, restore));
			return true;
		}

		bool CD3D12HardwareBuffer::update(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data)
		{
			if (IsDefaultHeapPath)
			{
				// Same size: the compute copy rides the driver's pending compute list, no recreate, no wait.
				if (Type == EHBT_COMPUTE && size == Size && data && recordPendingCopy(0, data, size))
				{
					Mapping = mapping;
					RequiredUpdate = false;
					return true;
				}

				// EHM_STATIC / EHBT_COMPUTE: no directly mapped pointer, so this recreates the resource.
				bool asUAV = (Type == EHBT_COMPUTE);
				D3D12_RESOURCE_STATES finalState = asUAV ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS :
					(Type == EHBT_INDEX ? D3D12_RESOURCE_STATE_INDEX_BUFFER : D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
				Mapping = mapping;
				Size = size;
				bool ok = createStaticOrComputeResource(data, asUAV, finalState);
				if (ok && asUAV)
					ok = createComputeViews();
				return ok;
			}

			if (size > Size)
			{
				// Later versions are carved at the new size; shadows are re-sized, re-decided as at creation.
				Size = size;
				retireShadowResources();
				if (isDynamicStreamShadow() && Size >= DynamicStreamShadowMinBytes && (Type == EHBT_VERTEX || Type == EHBT_INDEX))
					createShadowResources();
			}

			u8* version = allocateVersion();
			if (!version)
				return false;
			if (data)
				memcpy(version, data, size);
			if (profile::on())
			{
				profile::add(profile::Counters.DynamicUploads, 1);
				profile::add(profile::Counters.DynamicUploadBytes, size);
			}
			refreshShadow();
			Mapping = mapping;
			RequiredUpdate = false;
			return true;
		}

		bool CD3D12HardwareBuffer::updateRange(const scene::E_HARDWARE_MAPPING mapping, const u32 size, const void* data)
		{
			const u32 begin = RangeBegin;
			const u32 end = core::min_(RangeEnd, size);
			ID3D12Device2* device = Driver ? Driver->getDevice() : nullptr;
			if (!IsDefaultHeapPath || Type != EHBT_COMPUTE || !RangedUpdate || !data || !device || size != Size
				|| begin >= end || Resources.empty() || !Resources[0])
				return update(mapping, size, data);

			const u32 length = end - begin;
			if (recordPendingCopy(begin, (const u8*)data + begin, length))
			{
				Mapping = mapping;
				RequiredUpdate = false;
				RangedUpdate = false;
				return true;
			}

			D3D12_HEAP_PROPERTIES uploadHeapProps = {};
			uploadHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
			D3D12_RESOURCE_DESC uploadDesc = {};
			uploadDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			uploadDesc.Width = length;
			uploadDesc.Height = 1;
			uploadDesc.DepthOrArraySize = 1;
			uploadDesc.MipLevels = 1;
			uploadDesc.Format = DXGI_FORMAT_UNKNOWN;
			uploadDesc.SampleDesc = { 1, 0 };
			uploadDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			ComPtr<ID3D12Resource> uploadBuffer;
			HRESULT hr = device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &uploadDesc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&uploadBuffer));
			if (FAILED(hr))
				return update(mapping, size, data);

			void* mapped = nullptr;
			D3D12_RANGE noRead = { 0, 0 };
			if (FAILED(uploadBuffer->Map(0, &noRead, &mapped)) || !mapped)
				return update(mapping, size, data);
			memcpy(mapped, (const u8*)data + begin, length);
			uploadBuffer->Unmap(0, nullptr);

			orderAfterScene(D3D12_RESOURCE_STATE_COPY_DEST);
			CD3D12Driver::PendingComputeScope pending(Driver);
			ID3D12GraphicsCommandList* cmdList = pending.commandList();
			if (!cmdList)
				return false;
			const D3D12_RESOURCE_STATES restore = CurrentState;
			transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_DEST);
			cmdList->CopyBufferRegion(Resources[0].Get(), begin, uploadBuffer.Get(), 0, length);
			transitionTo(cmdList, restore);
			pending.keep(std::move(uploadBuffer));

			Mapping = mapping;
			RequiredUpdate = false;
			RangedUpdate = false;
			return true;
		}

		void* CD3D12HardwareBuffer::lock(bool readOnly)
		{
			if (!IsDefaultHeapPath)
			{
				if (Versions.empty())
					return nullptr;
				const SVersion current = Versions.back();
				const SVersionBlock* block = findBlock(current.Block);
				u8* currentData = block ? block->Mapped + current.Begin : nullptr;
				if (readOnly || !currentData)
					return currentData;
				// A write lock is a new version (WRITE_DISCARD), seeded with the current bytes for partial writes.
				u8* version = allocateVersion();
				if (version)
					memcpy(version, currentData, static_cast<size_t>(core::min_(current.End - current.Begin, versionBytes())));
				return version;
			}

			// Default-heap path (EHM_STATIC for writes, EHBT_COMPUTE for reads or writes): no
			// directly mapped pointer, goes through an intermediate staging resource -- same shape
			// as CD3D12Texture::lock().
			ID3D12Device2* device = Driver->getDevice();
			if (!device || Resources.empty() || !Resources[0])
				return nullptr;

			D3D12_HEAP_PROPERTIES stagingHeapProps = {};
			D3D12_RESOURCE_DESC stagingDesc = {};
			stagingDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			stagingDesc.Width = Size;
			stagingDesc.Height = 1;
			stagingDesc.DepthOrArraySize = 1;
			stagingDesc.MipLevels = 1;
			stagingDesc.Format = DXGI_FORMAT_UNKNOWN;
			stagingDesc.SampleDesc = { 1, 0 };
			stagingDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			StagingIsReadback = readOnly;

			if (readOnly)
			{
				// Read (compute buffer, via ComputeBuffer<T>::downloadFromGPU()): GPU->CPU copy
				// through a READBACK resource.
				stagingHeapProps.Type = D3D12_HEAP_TYPE_READBACK;
				HRESULT hr = device->CreateCommittedResource(&stagingHeapProps, D3D12_HEAP_FLAG_NONE, &stagingDesc,
					D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&StagingResource));
				if (FAILED(hr))
					return nullptr;

				orderAfterScene(D3D12_RESOURCE_STATE_COPY_SOURCE);
				CD3D12Driver::UploadScope upload(Driver, EDSS_BUFFER_READBACK);
				ID3D12GraphicsCommandList* cmdList = upload.commandList();
				if (!cmdList)
					return nullptr;

				D3D12_RESOURCE_STATES stateBeforeCopy = CurrentState;
				transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_SOURCE);
				cmdList->CopyBufferRegion(StagingResource.Get(), 0, Resources[0].Get(), 0, Size);
				transitionTo(cmdList, stateBeforeCopy);
				upload.endAndWait();

				D3D12_RANGE readRange = { 0, Size };
				StagingResource->Map(0, &readRange, &MappedStagingData);
			}
			else
			{
				// Write (EHM_STATIC, or a compute buffer reset from the CPU): upload heap, mapped
				// directly -- the copy to the default-heap resource happens in unlock().
				stagingHeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
				HRESULT hr = device->CreateCommittedResource(&stagingHeapProps, D3D12_HEAP_FLAG_NONE, &stagingDesc,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&StagingResource));
				if (FAILED(hr))
					return nullptr;

				D3D12_RANGE noRead = { 0, 0 };
				StagingResource->Map(0, &noRead, &MappedStagingData);
			}

			return MappedStagingData;
		}

		void CD3D12HardwareBuffer::unlock()
		{
			if (!IsDefaultHeapPath)
			{
				// No-op after a read lock: the current version already sits in its shadow.
				refreshShadow();
				return;
			}

			if (!StagingResource || !MappedStagingData)
				return;

			if (StagingIsReadback)
			{
				StagingResource->Unmap(0, nullptr);
			}
			else
			{
				D3D12_RANGE writtenRange = { 0, Size };
				StagingResource->Unmap(0, &writtenRange);

				orderAfterScene(D3D12_RESOURCE_STATE_COPY_DEST);
				CD3D12Driver::PendingComputeScope pending(Driver);
				ID3D12GraphicsCommandList* cmdList = pending.commandList();
				if (cmdList)
				{
					D3D12_RESOURCE_STATES stateBeforeCopy = CurrentState;
					transitionTo(cmdList, D3D12_RESOURCE_STATE_COPY_DEST);
					cmdList->CopyBufferRegion(Resources[0].Get(), 0, StagingResource.Get(), 0, Size);
					transitionTo(cmdList, stateBeforeCopy);
					pending.keep(std::move(StagingResource));
				}
			}

			StagingResource.Reset();
			MappedStagingData = nullptr;
		}

		ID3D12Resource* CD3D12HardwareBuffer::getResource() const
		{
			if (IsDefaultHeapPath)
				return Resources.empty() ? nullptr : Resources[0].Get();
			if (Versions.empty())
				return nullptr;
			const SVersionBlock* block = findBlock(Versions.back().Block);
			return block ? block->Resource.Get() : nullptr;
		}

		D3D12_VERTEX_BUFFER_VIEW CD3D12HardwareBuffer::getVertexBufferView(const CD3D12Driver* recorder)
		{
			D3D12_VERTEX_BUFFER_VIEW view = {};
			view.BufferLocation = bindCurrent(recorder);
			if (view.BufferLocation)
			{
				view.SizeInBytes = Size;
				view.StrideInBytes = Stride;
			}
			return view;
		}

		D3D12_INDEX_BUFFER_VIEW CD3D12HardwareBuffer::getIndexBufferView(const CD3D12Driver* recorder)
		{
			D3D12_INDEX_BUFFER_VIEW view = {};
			view.BufferLocation = bindCurrent(recorder);
			if (view.BufferLocation)
			{
				view.SizeInBytes = Size;
				view.Format = (IndexType == video::EIT_32BIT) ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
			}
			return view;
		}

	}
}

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
