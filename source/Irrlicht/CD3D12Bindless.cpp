// Copyright (C) 2002-2012 Nikolaus Gebhardt
// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

// The part of CD3D12Driver behind IVideoDriver::getBindlessIndex().
//
// Descriptors. Every index has a descriptor in a heap the shaders do not see (BindlessHeap). A recorder
// copies them all into its shader-visible heap once a frame or recording, with its first bindless draw. New
// indices are written into that copy: commands recorded before do not know them. A descriptor that changes,
// because a buffer got bigger, needs a new copy.
//
// States. A resource with an index is sampled state for every draw and dispatch that reads the arrays,
// unless that draw writes it. To keep that cheap each recorder has the sets of the indexed resources that are
// not (SRecordedStates::UnreadyTextures), fed by every change of state, and only walks these. A view has an
// index of its own; states and uses are those of the texture it is of.
//
// Order. What such a draw or dispatch reads is not known, so all of them together are one use, and so are
// the writes to anything with an index (BindlessReads, BindlessWrites).

#include "CD3D12Driver.h"
#ifdef _IRR_COMPILE_WITH_DIRECT3D_12_

#include "IComputebuffer.h"

namespace irr
{
	namespace video
	{
		namespace
		{
			const D3D12_RESOURCE_STATES Sampled =
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

			//! Calls f(range) for what a shader could read of a texture while bound(range) is written: one mip
			//! or slice may be drawn to and another one read, through a view.
			template <class B, class F>
			void forFreeParts(const CD3D12Texture* texture, B bound, F f)
			{
				const SSubresourceRange all = texture->getSampledRange(), whole = texture->getStates().whole();
				if (!bound(all))
				{
					f(all);
					return;
				}
				if (whole.MipCount * whole.SliceCount > 1)
					for (u32 slice = 0; slice < whole.SliceCount; ++slice)
						for (u32 mip = 0; mip < whole.MipCount; ++mip)
						{
							const SSubresourceRange part(mip, 1, slice, 1, 0, all.PlaneCount);
							if (!bound(part))
								f(part);
						}
			}
		}

		u32 CD3D12Driver::getBindlessIndex(ITexture* texture)
		{
			if (ResourceOwner != this)
				return ResourceOwner->getBindlessIndex(texture);
			if (!queryFeature(EVDF_BINDLESS))
				return CNullDriver::getBindlessIndex(texture);
			if (!canBeBindless(texture))
				return ~0u;
			CD3D12Texture* const native = texture->getDriverType() == EDT_DIRECT3D12 ? static_cast<CD3D12Texture*>(texture) : nullptr;
			if (!native || !native->hasShaderResourceView())
			{
				refuse("getBindlessIndex", "not a texture of this driver that shaders can read");
				return ~0u;
			}
			if (native->getTransientBlock())
			{
				// It must not be made readable while another one has the memory.
				refuse("getBindlessIndex", "a target that shares its memory has none");
				return ~0u;
			}
			return addBindless(native, nullptr, native->getSceneUse(), native->BindlessIndex);
		}

		u32 CD3D12Driver::getBindlessIndex(scene::IComputeBuffer* buffer)
		{
			if (ResourceOwner != this)
				return ResourceOwner->getBindlessIndex(buffer);
			if (!queryFeature(EVDF_BINDLESS))
				return CNullDriver::getBindlessIndex(buffer);
			CD3D12HardwareBuffer* const native = updateComputeBuffer(buffer);
			if (!native || native->size() < 4)
			{
				refuse("getBindlessIndex", "no buffer, or an empty one");
				return ~0u;
			}
			return addBindless(nullptr, native, native->getSceneUse(), native->BindlessIndex);
		}

		u32 CD3D12Driver::addBindless(CD3D12Texture* texture, CD3D12HardwareBuffer* buffer, SD3D12SceneUse& use,
			UINT& index)
		{
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			if (index != ~0u)
				return index;

			const UINT kind = texture ? 0 : 1;
			CD3D12DescriptorHeapAllocator& heap = BindlessHeap[kind];
			if (!heap.getHeap())
				heap.init(Device.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MaxBindlessIndices);
			UINT free = 0;
			CD3DX12_CPU_DESCRIPTOR_HANDLE handle;
			if (!heap.getHeap() || !heap.allocate(free, handle))
			{
				refuse("getBindlessIndex", "no index is left");
				return ~0u;
			}
			index = free;
			if (index >= BindlessEntries[kind].size())
				BindlessEntries[kind].resize(index + 1);
			SD3D12BindlessEntry& entry = BindlessEntries[kind][index];
			entry.Texture = texture;
			entry.Buffer = buffer;
			describeBindless(entry, index);
			entry.Added = ++BindlessSerial;
			entry.Replaced = 0;

			use.Indexed = true;
			// What was done with it so far concerns all that read by index from now on.
			// Nothing for what a loader thread has just made, beside the one that draws.
			if (use.Used > BindlessWrites.Written)
				BindlessWrites.Used = BindlessWrites.Written = use.Used;
			if (use.AsyncUsed > BindlessWrites.AsyncWritten)
				BindlessWrites.AsyncUsed = BindlessWrites.AsyncWritten = use.AsyncUsed;
			CD3D12Texture* const states = texture ? const_cast<CD3D12Texture*>(texture->getOwner()) : nullptr;
			if (buffer && needsTransition(buffer->getCurrentState(), Sampled))
				RecordedStates[0].UnreadyBuffers.insert(buffer);
			else if (states && !states->isBindlessReady(states->getStates()))
				RecordedStates[0].UnreadyTextures.insert(states);
			return index;
		}

		void CD3D12Driver::describeBindless(const SD3D12BindlessEntry& entry, UINT index)
		{
			if (entry.Texture)
			{
				Device->CopyDescriptorsSimple(1, BindlessHeap[0].cpuHandle(index), entry.Texture->getShaderResourceView(),
					D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
				return;
			}
			D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
			desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
			desc.Format = DXGI_FORMAT_R32_TYPELESS;
			desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			desc.Buffer.NumElements = entry.Buffer->size() / 4;
			desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
			Device->CreateShaderResourceView(entry.Buffer->getResource(), &desc, BindlessHeap[1].cpuHandle(index));
		}

		void CD3D12Driver::replaceBindless(CD3D12HardwareBuffer* buffer)
		{
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			SD3D12BindlessEntry& entry = BindlessEntries[1][buffer->BindlessIndex];
			describeBindless(entry, buffer->BindlessIndex);
			entry.Replaced = ++BindlessSerial;
			if (needsTransition(buffer->getCurrentState(), Sampled))
				RecordedStates[0].UnreadyBuffers.insert(buffer);
		}

		void CD3D12Driver::forgetBindless(CD3D12Texture* texture, CD3D12HardwareBuffer* buffer, UINT& index)
		{
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			for (SRecordedStates& recorded : RecordedStates)
			{
				recorded.UnreadyTextures.erase(texture);
				recorded.UnreadyBuffers.erase(buffer);
			}
			if (index == ~0u) // only views had one
				return;
			const UINT kind = texture ? 0 : 1;
			BindlessEntries[kind][index] = SD3D12BindlessEntry();

			// The next copies must not name a resource that is gone.
			D3D12_SHADER_RESOURCE_VIEW_DESC desc = {};
			desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			desc.Texture2D.MipLevels = 1;
			Device->CreateShaderResourceView(nullptr, &desc, BindlessHeap[kind].cpuHandle(index));
			retireDescriptor(BindlessHeap[kind], index);
			index = ~0u;
		}

		void CD3D12Driver::openBindlessState(ID3D12GraphicsCommandList* list, CD3D12HardwareBuffer* buffer)
		{
			SRecordedStates* const recorded = findRecordedStates(list);
			if (!recorded || !recorded->BindlessSerial.load())
				return;
			// The recording may have read it by index: that is its first state, not the next one.
			std::lock_guard<std::mutex> lock(recorded->Mutex);
			recorded->Buffers.emplace(buffer, Sampled);
		}

		void CD3D12Driver::noteBindlessState(ID3D12GraphicsCommandList* list, CD3D12HardwareBuffer* buffer, D3D12_RESOURCE_STATES state)
		{
			SRecordedStates* const recorded = findRecordedStates(list);
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			std::set<CD3D12HardwareBuffer*>& unready = (recorded ? *recorded : RecordedStates[0]).UnreadyBuffers;
			if (needsTransition(state, Sampled))
				unready.insert(buffer);
			else
				unready.erase(buffer);
		}

		void CD3D12Driver::noteBindlessState(ID3D12GraphicsCommandList* list, CD3D12Texture* texture, bool ready)
		{
			SRecordedStates* const recorded = list ? findRecordedStates(list) : nullptr;
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			std::set<CD3D12Texture*>& unready = (recorded ? *recorded : RecordedStates[0]).UnreadyTextures;
			if (ready)
				unready.erase(texture);
			else
				unready.insert(texture);
		}

		bool CD3D12Driver::updateBindlessTable(SD3D12BindlessTable& table)
		{
			const UINT64 serial = BindlessSerial.load();
			if (table.Serial == serial)
				return true;
			for (UINT kind = 0; kind < BindlessKinds; ++kind)
			{
				if (BindlessEntries[kind].size() > table.Capacity[kind])
					return false;
				for (const SD3D12BindlessEntry& entry : BindlessEntries[kind])
					if (entry.Replaced > table.Serial && entry.Added <= table.Serial)
						return false;
			}
			for (UINT kind = 0; kind < BindlessKinds; ++kind)
				for (UINT i = 0; i < BindlessEntries[kind].size(); ++i)
					if (BindlessEntries[kind][i].Added > table.Serial)
					{
						D3D12_CPU_DESCRIPTOR_HANDLE target = table.CPU[kind];
						target.ptr += static_cast<SIZE_T>(i) * CBVSRVUAVDescriptorSize;
						Device->CopyDescriptorsSimple(1, target, BindlessHeap[kind].cpuHandle(i), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
					}
			table.Serial = serial;
			return true;
		}

		void CD3D12Driver::fillBindlessTable(SD3D12BindlessTable& table, ID3D12DescriptorHeap* heap, UINT descriptor)
		{
			table.Heap = heap;
			for (UINT kind = 0; kind < BindlessKinds; ++kind)
			{
				table.CPU[kind] = heap->GetCPUDescriptorHandleForHeapStart();
				table.CPU[kind].ptr += static_cast<SIZE_T>(descriptor) * CBVSRVUAVDescriptorSize;
				table.GPU[kind] = heap->GetGPUDescriptorHandleForHeapStart();
				table.GPU[kind].ptr += static_cast<UINT64>(descriptor) * CBVSRVUAVDescriptorSize;
				descriptor += table.Capacity[kind];
				if (!BindlessEntries[kind].empty())
					Device->CopyDescriptorsSimple(static_cast<UINT>(BindlessEntries[kind].size()), table.CPU[kind],
						BindlessHeap[kind].cpuHandle(0), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			}
			table.Serial = BindlessSerial.load();
		}

		bool CD3D12Driver::prepareBindless(UINT otherDescriptors)
		{
			CD3D12Driver& owner = *ResourceOwner;
			SD3D12FrameContext& frame = Frames[CurrentFrameIndex];
			std::unique_lock<std::recursive_mutex> lock(owner.BindlessMutex);
			if (BindlessTable.Heap != frame.ShaderVisibleSRVHeap.Get() || !owner.updateBindlessTable(BindlessTable))
			{
				UINT count = 0;
				for (UINT kind = 0; kind < BindlessKinds; ++kind)
				{
					// Some room for indices that come while the copy is in use.
					BindlessTable.Capacity[kind] = (static_cast<UINT>(owner.BindlessEntries[kind].size()) / 256 + 1) * 256;
					count += BindlessTable.Capacity[kind];
				}
				if (!reserveShaderVisibleSRVDescriptors(frame, count + otherDescriptors))
					return false;
				owner.fillBindlessTable(BindlessTable, frame.ShaderVisibleSRVHeap.Get(), frame.ShaderVisibleSRVNext);
				frame.ShaderVisibleSRVNext += count;
			}

			SRecordedStates& recorded = owner.RecordedStates[RecorderSlot];
			const UINT64 serial = owner.BindlessSerial.load();
			if (&owner != this && recorded.BindlessSerial.load() != serial)
			{
				// The state of what has got its index, or its first reader, since it was used here.
				std::lock_guard<std::mutex> entries(recorded.Mutex);
				for (const auto& entry : recorded.Textures)
					if (entry.first->getSceneUse().Indexed && !entry.first->isBindlessReady(entry.second.Last))
						recorded.UnreadyTextures.insert(entry.first);
				for (const auto& entry : recorded.Buffers)
				{
					CD3D12HardwareBuffer* const buffer = const_cast<CD3D12HardwareBuffer*>(static_cast<const CD3D12HardwareBuffer*>(entry.first));
					if (buffer->getSceneUse().Indexed && needsTransition(entry.second, Sampled))
						recorded.UnreadyBuffers.insert(buffer);
				}
				recorded.BindlessSerial = serial;
			}
			lock.unlock();
			std::unique_lock<std::mutex> uploads(UploadMutex, std::defer_lock);
			if (&owner == this && hasUnreadyBindless(false))
				uploads.lock(); // not in the middle of what another thread does to one of them
			readyBindless(CommandList.Get(), true, true, true);
			owner.noteBindlessRead(CommandList.Get());
			return true;
		}

		bool CD3D12Driver::prepareStreamBindlessLocked(SD3D12ComputeStream& stream)
		{
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			if (stream.Heap && stream.Bindless.Heap == stream.Heap.Get() && updateBindlessTable(stream.Bindless))
				return true;

			// A list that has not run yet may still read the old one.
			retireResource(std::move(stream.Heap));
			stream.Heap.Reset();
			std::fill(std::begin(stream.BlockFence), std::end(stream.BlockFence), 0);
			stream.Blocks.clear();
			for (UINT kind = 0; kind < BindlessKinds; ++kind)
			{
				UINT& capacity = stream.Bindless.Capacity[kind];
				for (capacity = 1024; capacity < BindlessEntries[kind].size();)
					capacity *= 2;
			}
			if (!ensureComputeDescriptorHeap(stream))
				return false;
			fillBindlessTable(stream.Bindless, stream.Heap.Get(), ComputeDescriptorsPerDispatch * ComputeDescriptorBlocks);
			return true;
		}

		bool CD3D12Driver::isBoundForOutput(const CD3D12HardwareBuffer* buffer) const
		{
			for (u32 i = 0; i < StreamOutputCount; ++i)
				if (StreamOutputBuffers[i] == buffer)
					return true;
			for (u32 i = CurrentRTVCount; i < MaxPixelUAVSlots; ++i)
				if (PixelUAV[i].Buffer && PixelUAV[i].Buffer->getHardwareBuffer().get() == buffer)
					return true;
			return false;
		}

		bool CD3D12Driver::hasUnreadyBindless(bool texturesOnly)
		{
			std::lock_guard<std::recursive_mutex> lock(BindlessMutex);
			bool unready = false;
			for (const CD3D12Texture* const texture : RecordedStates[0].UnreadyTextures)
				forFreeParts(texture, [&](const SSubresourceRange& part) { return isBoundForOutput(texture, part); },
					[&](const SSubresourceRange& part) { unready = unready || texture->needsTransition(texture->getBindlessState(), part); });
			if (!texturesOnly)
				for (const CD3D12HardwareBuffer* const buffer : RecordedStates[0].UnreadyBuffers)
					unready = unready || !isBoundForOutput(buffer);
			return unready;
		}

		void CD3D12Driver::readyBindless(ID3D12GraphicsCommandList* list, bool textures, bool buffers, bool skipOutputs)
		{
			CD3D12Driver& owner = *ResourceOwner;
			std::lock_guard<std::recursive_mutex> lock(owner.BindlessMutex);
			SRecordedStates& recorded = owner.RecordedStates[RecorderSlot];
			if (textures && !recorded.UnreadyTextures.empty())
			{
				const std::set<CD3D12Texture*> unready(recorded.UnreadyTextures); // each transition changes the set
				for (CD3D12Texture* const texture : unready)
				{
					forFreeParts(texture, [&](const SSubresourceRange& part) { return skipOutputs && isBoundForOutput(texture, part); },
						[&](const SSubresourceRange& part)
						{
							texture->resolveIfNeeded(list);
							texture->transitionTo(list, texture->getBindlessState(), part);
						});
				}
			}
			if (buffers && !recorded.UnreadyBuffers.empty())
			{
				const bool async = owner.Async.List && list == owner.Async.List.Get();
				const std::set<CD3D12HardwareBuffer*> unready(recorded.UnreadyBuffers);
				for (CD3D12HardwareBuffer* const buffer : unready)
				{
					if (skipOutputs && isBoundForOutput(buffer))
						continue;
					// The compute queue does not know the pixel shader: the next draw does the rest.
					buffer->transitionTo(list, async ? D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE : Sampled);
					if (!async)
						recorded.UnreadyBuffers.erase(buffer);
				}
			}
		}

		void CD3D12Driver::noteBindlessRead(ID3D12GraphicsCommandList* list)
		{
			noteUse(BindlessReads, list, Sampled, false);
			if ((SceneOpen && list == CommandList.Get()) || list == Direct.List.Get())
				wantAsync(BindlessWrites.AsyncWritten);
		}

	} // end namespace video
} // end namespace irr

#endif // _IRR_COMPILE_WITH_DIRECT3D_12_
