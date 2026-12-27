// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#include "CShaderConstantServices.h"
#include "os.h"
#include <mutex>
#include <set>

namespace irr
{
	namespace video
	{
		bool CConstantHeap::write(SConstantMemory& memory, const void* data, u32 bytes)
		{
			memcpy(memory.Mapped, data, bytes);
			return true;
		}

		SConstantMemory* CConstantHeap::take(u32 bytes)
		{
			// Direct3D 12 wants 256 bytes, no device more.
			u32 size = 8;
			while (size < 31 && (1u << size) < bytes)
				++size;

			std::lock_guard<std::mutex> lock(Mutex);
			if (Closed)
				return nullptr;
			std::vector<SConstantMemory*>& free = Free[size];
			// Without frames nothing else does it.
			if (free.empty())
				reclaim();
			if (free.empty())
			{
				const u32 step = 1u << size;
				u32 page = PageSize[size] ? PageSize[size] : 64 * 1024;
				SConstantMemory first;
				if (!create(page, step, first))
					return nullptr;
				PageSize[size] = page < 1024 * 1024 ? page * 2 : page;
				for (u32 offset = 0; offset + step <= page; offset += step)
				{
					SConstantMemory memory = first;
					memory.Address += offset;
					if (memory.Mapped)
						memory.Mapped += offset;
					memory.Class = size;
					Memory.push_back(memory);
					free.push_back(&Memory.back());
				}
			}
			SConstantMemory* const memory = free.back();
			free.pop_back();
			return memory;
		}

		void CConstantHeap::give(SConstantMemory* memory, const SConstantUses& uses)
		{
			std::lock_guard<std::mutex> lock(Mutex);
			if (Closed)
				return;
			if (isRenamed())
				Free[memory->Class].push_back(memory);
			else
				Used.push_back(std::make_pair(uses, memory));
		}

		void CConstantHeap::complete(u64 recording)
		{
			std::lock_guard<std::mutex> lock(Mutex);
			Completed[ECQ_FRAME] = core::max_(Completed[ECQ_FRAME], recording);
			if (!Closed)
				reclaim();
		}

		void CConstantHeap::reclaim()
		{
			bool asked[ECQ_COUNT] = { true };
			for (size_t i = 0; i < Used.size();)
			{
				bool done = true;
				for (u32 queue = 0; done && queue < ECQ_COUNT; ++queue)
				{
					const u64 last = Used[i].first.Last[queue];
					if (last > Completed[queue] && !asked[queue])
					{
						asked[queue] = true;
						Completed[queue] = getCompleted((E_CONSTANT_QUEUE)queue);
					}
					done = last <= Completed[queue];
				}
				if (!done)
				{
					++i;
					continue;
				}
				Free[Used[i].second->Class].push_back(Used[i].second);
				Used[i] = Used.back();
				Used.pop_back();
			}
		}

		void CConstantHeap::close()
		{
			std::lock_guard<std::mutex> lock(Mutex);
			if (!Closed)
				destroy();
			Closed = true;
		}

		CMaterialConstantBuffers::CMaterialConstantBuffers(const std::shared_ptr<const void>& context,
			const std::shared_ptr<CConstantHeap>& heap, u32 count)
			: More(count > _countof(Few) ? new SBuffer[count] : nullptr), Count(count), Alive(context), Heap(heap)
		{
			Context = context.get();
		}

		CMaterialConstantBuffers::~CMaterialConstantBuffers()
		{
			for (u32 i = 0; i < Count; ++i)
				if (SConstantMemory* const memory = getBuffer(i).Memory)
					Heap->give(memory, Uses);
		}

		CShaderConstantRecorder::~CShaderConstantRecorder()
		{
			closeHeap();
		}

		void CShaderConstantRecorder::closeHeap()
		{
			for (auto& entry : Entries)
				if (entry.second.Kept)
					entry.second.Kept->drop();
			Entries.clear();
			Stream = CConstantStream();
			if (Heap)
				Heap->close();
		}

		void CShaderConstantRecorder::begin(const std::shared_ptr<const SShaderConstantLayout>& layout,
			const SMaterial& material, bool callback)
		{
			Current = SCurrent();
			if (!layout)
				return;

			SEntry& entry = Entries[layout.get()];
			Current.Entry = &entry;
			SMaterialConstantBlock* const block = material.Constants.getBlock();
			if (block && !block->Automatic)
			{
				block->lock();
				if (block->getLayout() == layout)
				{
					// The material can be gone already, and a callback that sets another one lets go of these.
					block->grab();
					Current.Locked = true;
					Current.Read = block;
					Current.Written = callback ? block : nullptr;
					return;
				}
				block->unlock();
				if (!WarnedLayout)
					os::Printer::log("SMaterial::Constants are for another material type and are not used. Call "
						"IVideoDriver::createMaterialConstants() after setting SMaterial::MaterialType", ELL_WARNING);
				WarnedLayout = true;
			}

			if (!entry.Kept)
				entry.Kept = new SMaterialConstantBlock(layout);
			// Another thread can be drawing the same material, such as that of a mesh with several nodes. All the values
			// come from the callback and from the last draw here, so those kept here do as well.
			if (block && block->Automatic && callback && block->tryLock())
			{
				block->grab();
				Current.Locked = true;
				Current.Read = Current.Written = block;
				// A callback that draws its own material again goes on with what it has set so far.
				if (block->getDepth() > 1 && block->getLayout() == layout)
					return;
				if (block->getLayout() != layout)
					block->setLayout(layout);
				Current.Settles = true;
				if (Touched.size() < Depth)
					Touched.resize(Depth);
				std::vector<u64>& touched = Touched[Depth - 1];
				touched.assign(layout->getSize() / 256 + 1, 0);
				block->note(touched.data());
				return;
			}
			Current.Read = Current.Written = entry.Kept;
		}

		void CShaderConstantRecorder::settle()
		{
			if (!Current.Settles)
			{
				// Also what a callback has drawn in between counts.
				if (Current.Entry && Current.Entry->KeptChanged && Current.Read == Current.Entry->Kept)
				{
					Current.Entry->KeptChanged = false;
					Current.Read->changeAll();
				}
				return;
			}
			Current.Settles = false;
			Current.Read->settle(*Current.Entry->Kept);
			Current.Entry->KeptChanged = true;
		}

		void CShaderConstantRecorder::end()
		{
			settle();
			if (Current.Locked)
			{
				Current.Read->unlock();
				Current.Read->drop();
			}
		}

		CMaterialConstantBuffers* CShaderConstantRecorder::getBuffers()
		{
			if (Current.Searched)
				return Current.Buffers;
			Current.Searched = true;
			SMaterialConstantBlock& block = *Current.Read;
			IMaterialConstantBuffers* found = block.Buffers.get();
			while (found && found->Context != Context.get())
				found = found->Next.get();
			if (!found)
			{
				if (!block.Drawn)
				{
					block.Drawn = true;
					return nullptr;
				}
				for (std::unique_ptr<IMaterialConstantBuffers>* at = &block.Buffers; *at;)
				{
					if ((*at)->isOrphan())
						*at = std::move((*at)->Next);
					else
						at = &(*at)->Next;
				}
				found = new CMaterialConstantBuffers(Context, Heap, block.getLayout()->getMemoryCount());
				found->Next = std::move(block.Buffers);
				block.Buffers.reset(found);
			}
			Current.Buffers = static_cast<CMaterialConstantBuffers*>(found);
			Current.Again = Current.Buffers->Uses.Last[ECQ_FRAME] == Recording;
			return Current.Buffers;
		}

		CMaterialConstantBuffers::STable* CShaderConstantRecorder::getTable(size_t index)
		{
			CMaterialConstantBuffers* const buffers = getBuffers();
			if (!buffers || !Current.Again)
				return nullptr;
			if (buffers->Tables.size() <= index)
				buffers->Tables.resize(index + 1);
			return &buffers->Tables[index];
		}

		bool CShaderConstantRecorder::writeShared(const SShaderConstantBuffer& declared, const CConstantStream& stream,
			SConstantAddress& out)
		{
			SMaterialConstantBlock& block = *Current.Read;
			const u32 bytes = block.getLayout()->getMemorySize(declared.Memory);
			const u8* const values = block.getData(declared);
			if (stream)
			{
				++block.Uploads;
				return stream(values, bytes, out);
			}

			SEntry& entry = *Current.Entry;
			if (entry.Shared.empty())
			{
				entry.Shared.resize(block.getLayout()->getMemoryCount());
				entry.Values.resize(block.getLayout()->getSize());
			}
			SEntry::SShared& shared = entry.Shared[declared.Memory];
			u8* const written = entry.Values.data() + declared.Start;
			if (!shared.Memory)
			{
				shared.Memory = Heap->take(bytes);
				if (!shared.Memory)
					return false;
			}
			if (shared.Written != Recording || memcmp(written, values, bytes))
			{
				shared.Written = 0;
				if (!Heap->write(*shared.Memory, values, bytes))
					return false;
				memcpy(written, values, bytes);
				shared.Written = Recording;
				++block.Uploads;
			}
			out = *shared.Memory;
			return true;
		}

		bool CShaderConstantRecorder::getAddress(const SShaderConstantBuffer& declared, SConstantAddress& out, const STarget* target)
		{
			settle();
			const CConstantStream& stream = target ? target->Stream : Stream;
			CMaterialConstantBuffers* const buffers = getBuffers();
			if (!buffers)
				return writeShared(declared, stream, out);
			const SConstantUses before = buffers->Uses;
			buffers->Uses.Last[target ? target->Queue : ECQ_FRAME] = target ? target->Value : Recording;

			SMaterialConstantBlock& block = *Current.Read;
			CMaterialConstantBuffers::SBuffer& buffer = buffers->getBuffer(declared.Memory);
			const u64 version = block.getVersion(declared.Memory);
			const bool renamed = Heap->isRenamed();
			// What another recording did does not count where memory is renamed: it may be executed later, or never.
			const bool same = buffer.Version == version && (!renamed || buffer.Drawn == Recording);
			buffer.Drawn = Recording;
			if (!same)
			{
				buffer.Version = version;
				buffer.Written = 0;
				return writeShared(declared, stream, out);
			}

			if (!buffer.Written || (renamed && buffer.Written != Recording))
			{
				const u32 bytes = block.getLayout()->getMemorySize(declared.Memory);
				if (!buffer.Memory || !renamed)
				{
					SConstantMemory* const memory = Heap->take(bytes);
					if (!memory)
						return false;
					if (buffer.Memory)
						Heap->give(buffer.Memory, before);
					buffer.Memory = memory;
					buffer.Address = *memory;
				}
				if (!Heap->write(*buffer.Memory, block.getData(declared), bytes))
					return false;
				buffer.Written = Recording;
				++block.Uploads;
			}
			out = buffer.Address;
			return true;
		}

		s32 CShaderConstantRecorder::getID(const c8* name, E_SHADER_TYPE stage) const
		{
			if (!Current.Read || !name)
				return -1;
			const s32 id = Current.Read->getLayout()->getID(name, stage);
			if (id >= 0)
				return id;

			static std::mutex mutex;
			static std::set<core::stringc> said;
			std::lock_guard<std::mutex> lock(mutex);
			static const c8* const stages[EST_COUNT] = { "vertex", "geometry", "pixel", "hull", "domain", "compute" };
			core::stringc message = "No constant of this name in the ";
			message += stages[SShaderConstantLayout::getStage(stage)];
			message += " shader, or nothing there reads it: ";
			message += name;
			if (said.insert(message).second)
				os::Printer::log(message.c_str(), ELL_WARNING);
			return -1;
		}

		void setConstantRegisters(SMaterialConstantBlock* constants, const f32* values, s32 startRegister, s32 count, E_SHADER_TYPE stage)
		{
			static std::atomic<bool> said(false);
			if (constants && (startRegister < 0 || count <= 0 || !constants->setRegisters(values, startRegister, count, stage)) &&
				!said.exchange(true))
				os::Printer::log("Setting shader constants by register: the shader has none at this register", ELL_WARNING);
		}
	}
}
