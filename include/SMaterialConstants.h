// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __S_MATERIAL_CONSTANTS_H_INCLUDED__
#define __S_MATERIAL_CONSTANTS_H_INCLUDED__

#include "irrTypes.h"
#include "irrString.h"
#include "matrix4.h"
#include "EShaderTypes.h"
#include <atomic>
#include <memory>
#include <string.h>
#include <thread>
#include <vector>

namespace irr
{
namespace video
{
	//! One constant buffer (uniform block) that a shader declares
	struct SShaderConstantBuffer
	{
		//! Space of a push constant block, which is at no register
		static const u32 PUSH_CONSTANTS = ~0u;

		core::stringc Name;
		u32 Register = 0;	//!< b# in HLSL, the binding in GLSL
		u32 Space = 0;		//!< space# in HLSL, the set in GLSL
		u32 Element = 0;	//!< in an array of buffers, each a buffer of its own here
		u32 Size = 0;		//!< in bytes
		u32 Start = 0;		//!< of its values among those of the material, see SMaterialConstants
		u32 Memory = 0;		//!< which of the blocks of memory of a material it is, see SShaderConstantLayout::getMemorySize()
	};

	//! One variable in a constant buffer
	struct SShaderConstant
	{
		core::stringc Name;
		s32 Buffer = 0;		//!< index among the buffers of its stage
		u32 Offset = 0;		//!< in bytes, from the start of the buffer
		u32 Size = 0;		//!< in bytes
		//! Of a float matrix whose columns are stored one after the other, 4 floats each, or an array of them: 16 for a
		//! float4x4 or float3x4, 12 for a float4x3 or float3x3. 0 for the rest. core::matrix4 has its rows one after the
		//! other, so these are transposed when they are set.
		u8 TransposeFloats = 0;

		bool operator==(const SShaderConstant& other) const
		{
			return Name == other.Name && Buffer == other.Buffer && Offset == other.Offset && Size == other.Size &&
				TransposeFloats == other.TransposeFloats;
		}
	};

	//! Which constants the shaders of a material type have, and where
	/** The driver fills it in when it compiles the shaders; it does not change afterwards, so any number of threads may
	read it. See IMaterialRenderer::getConstantLayout(). */
	class SShaderConstantLayout
	{
	public:
		//! The stage whose constants a shader has
		/** Mesh and amplification shaders are set as vertex and hull shaders, those of a ray tracing material as compute
		shaders, and a geometry shader is the same with and without stream output. */
		static E_SHADER_TYPE getStage(E_SHADER_TYPE stage)
		{
			switch (stage)
			{
			case EST_STREAM_OUTPUT_SHADER:	return EST_GEOMETRY_SHADER;
			case EST_MESH_SHADER:			return EST_VERTEX_SHADER;
			case EST_AMPLIFICATION_SHADER:	return EST_HULL_SHADER;
			case EST_RAY_TRACING_SHADER:	return EST_COMPUTE_SHADER;
			default:						return stage;
			}
		}

		const std::vector<SShaderConstantBuffer>& getBuffers(E_SHADER_TYPE stage) const { return Stages[getIndex(stage)].Buffers; }
		const std::vector<SShaderConstant>& getConstants(E_SHADER_TYPE stage) const { return Stages[getIndex(stage)].Constants; }

		//! Bytes that the values of all the buffers take
		u32 getSize() const { return Size; }

		//! The buffers without those that are the same in several stages
		u32 getMemoryCount() const { return (u32)MemorySizes.size(); }
		//! In bytes: the largest one, where a stage declares less than another
		u32 getMemorySize(u32 memory) const { return MemorySizes[memory]; }
		//! Of its values among those of the material
		u32 getMemoryStart(u32 memory) const { return MemoryStarts[memory]; }

		//! \return Index of a variable among those of its stage, -1 if there is none of this name.
		s32 getID(const c8* name, E_SHADER_TYPE stage) const { return find(getConstants(stage), name); }

		//! \return Index of a buffer among those of its stage, -1 if there is none of this name.
		/** An array of buffers has "name[0]", "name[1]" and so on; its bare name is the first. */
		s32 getBufferID(const c8* name, E_SHADER_TYPE stage) const
		{
			const std::vector<SShaderConstantBuffer>& buffers = getBuffers(stage);
			const s32 id = find(buffers, name);
			if (id >= 0 || !name)
				return id;
			const size_t length = strlen(name);
			for (size_t i = 0; i < buffers.size(); ++i)
				if (!strncmp(buffers[i].Name.c_str(), name, length) && !strcmp(buffers[i].Name.c_str() + length, "[0]"))
					return (s32)i;
			return -1;
		}

		//! For the drivers: adds a buffer and gives it room.
		/** \param shared Whether one register is the same buffer in all the stages, as in Vulkan. The values are then the
		same as well: what is set for one stage is set for the others.
		\return Its index among those of the stage. */
		s32 addBuffer(E_SHADER_TYPE stage, SShaderConstantBuffer buffer, bool shared)
		{
			u32 room = 0;
			std::vector<SShaderConstantBuffer*> same;
			for (u32 s = 0; shared && s < EST_COUNT; ++s)
				for (SShaderConstantBuffer& other : Stages[s].Buffers)
					if (other.Space == buffer.Space && other.Register == buffer.Register && other.Element == buffer.Element)
					{
						same.push_back(&other);
						room = other.Size > room ? other.Size : room;
					}
			if (room >= buffer.Size && !same.empty())
				buffer.Start = same[0]->Start;
			else
			{
				buffer.Start = Size;
				Size += (buffer.Size + 15) & ~15u;
				for (SShaderConstantBuffer* other : same)
					other->Start = buffer.Start;
			}
			buffer.Memory = same.empty() ? (u32)MemorySizes.size() : same[0]->Memory;
			if (same.empty())
			{
				MemorySizes.push_back(buffer.Size);
				MemoryStarts.push_back(buffer.Start);
			}
			else if (MemorySizes[buffer.Memory] < buffer.Size)
				MemorySizes[buffer.Memory] = buffer.Size;
			MemoryStarts[buffer.Memory] = buffer.Start;
			std::vector<SShaderConstantBuffer>& buffers = Stages[getIndex(stage)].Buffers;
			buffers.push_back(buffer);
			return (s32)buffers.size() - 1;
		}

		//! For the drivers: adds a variable of a buffer that is there.
		void addConstant(E_SHADER_TYPE stage, const SShaderConstant& constant) { Stages[getIndex(stage)].Constants.push_back(constant); }

	private:
		struct SStage
		{
			std::vector<SShaderConstantBuffer> Buffers;
			std::vector<SShaderConstant> Constants;
		};
		SStage Stages[EST_COUNT];
		std::vector<u32> MemorySizes;
		std::vector<u32> MemoryStarts;
		u32 Size = 0;

		static u32 getIndex(E_SHADER_TYPE stage)
		{
			stage = getStage(stage);
			return (u32)stage < (u32)EST_COUNT ? stage : EST_VERTEX_SHADER;
		}

		template <class T> static s32 find(const std::vector<T>& list, const c8* name)
		{
			for (size_t i = 0; name && i < list.size(); ++i)
				if (list[i].Name == name)
					return (s32)i;
			return -1;
		}
	};

	//! What a driver has made on the device out of the constants of a material, for one recording context. See SMaterialConstantBlock.
	class IMaterialConstantBuffers
	{
	public:
		virtual ~IMaterialConstantBuffers() {}

		//! Whether the context is gone
		virtual bool isOrphan() const = 0;

		//! Which context it is of
		const void* Context = 0;
		//! Those of the next context
		std::unique_ptr<IMaterialConstantBuffers> Next;
	};

	//! The values of all the shader constants of a material, and the constant buffers that hold them on the device
	/** SMaterialConstants is the way to it for applications. The driver that draws the material refers to the same block
	as the material does, so what the callback of the material type sets is in the material afterwards. */
	class SMaterialConstantBlock
	{
	public:
		explicit SMaterialConstantBlock(const std::shared_ptr<const SShaderConstantLayout>& layout = std::shared_ptr<const SShaderConstantLayout>())
		{
			setLayout(layout);
		}

		//! The values only: the buffers are made at the first draw. Waits for a draw of the other one that is being recorded.
		SMaterialConstantBlock(const SMaterialConstantBlock& other)
		{
			CLock lock(other);
			setLayout(other.Layout);
			copyValues(other);
			Automatic = other.Automatic;
		}
		SMaterialConstantBlock& operator=(const SMaterialConstantBlock&) = delete;

		void grab() const { References.fetch_add(1, std::memory_order_relaxed); }
		void drop() const
		{
			if (References.fetch_sub(1, std::memory_order_acq_rel) == 1)
				delete this;
		}

		const std::shared_ptr<const SShaderConstantLayout>& getLayout() const { return Layout; }

		//! Room for the constants of a material type, all 0
		void setLayout(const std::shared_ptr<const SShaderConstantLayout>& layout)
		{
			Layout = layout;
			const size_t count = Layout ? Layout->getMemoryCount() : 0;
			Data.reset(Layout ? new u64[count + (Layout->getSize() + 7) / 8]() : 0);
			Values = reinterpret_cast<u8*>(Data.get() + count);
			for (size_t i = 0; i < count; ++i)
				Data[i] = ++Version;
			Buffers.reset();
			Drawn = false;
		}

		//! See SMaterialConstants::set()
		bool set(s32 id, const f32* values, int count, E_SHADER_TYPE stage)
		{
			const SShaderConstant* const constant = getConstant(id, stage);
			if (!constant || !values || count <= 0)
				return false;
			const u32 floats = constant->TransposeFloats;
			if (!floats || count < (int)floats)
				return write(*constant, stage, 0, values, (size_t)count * sizeof(f32));

			const u32 bytes = floats * sizeof(f32), given = count < 16 ? 1 : (u32)count / 16;
			bool done = false;
			// A struct over the variables behind it as well; the matrices of the first one follow.
			if (floats == 16 && (size_t)count * sizeof(f32) > constant->Size)
				write(*constant, stage, 0, values, (size_t)count * sizeof(f32));
			for (u32 i = 0; i < given && i * bytes < constant->Size; ++i)
			{
				core::matrix4 matrix;
				memcpy(matrix.pointer(), values + i * 16, 16 * sizeof(f32));
				// The last column of a float3x3 is 3 floats, and another variable can be behind it.
				const u32 left = constant->Size - i * bytes;
				done = write(*constant, stage, i * bytes, matrix.getTransposed().pointer(), left < bytes ? left : bytes);
			}
			return done;
		}
		template <class T> bool set(s32 id, const T* values, int count, E_SHADER_TYPE stage)
		{
			const SShaderConstant* const constant = getConstant(id, stage);
			return constant && values && count > 0 && write(*constant, stage, 0, values, (size_t)count * sizeof(T));
		}

		//! See SMaterialConstants::setBuffer()
		bool setBuffer(s32 id, const void* data, size_t bytes, E_SHADER_TYPE stage, u32 offset = 0)
		{
			if (!Layout || id < 0 || (size_t)id >= Layout->getBuffers(stage).size() || !data)
				return false;
			const SShaderConstantBuffer& buffer = Layout->getBuffers(stage)[id];
			if (offset >= buffer.Size)
				return false;
			return write(buffer, offset, data, bytes < buffer.Size - offset ? bytes : buffer.Size - offset);
		}

		//! See SMaterialConstants::setRegisters()
		bool setRegisters(const f32* values, u32 startRegister, u32 count, E_SHADER_TYPE stage)
		{
			if (!Layout || startRegister > (~0u >> 5) || !count)
				return false;
			const std::vector<SShaderConstantBuffer>& buffers = Layout->getBuffers(stage);
			s32 first = -1;
			for (size_t i = 0; i < buffers.size(); ++i)
			{
				if (buffers[i].Name == "$Globals")
				{
					first = (s32)i;
					break;
				}
				if (first < 0 || buffers[i].Space < buffers[first].Space ||
					(buffers[i].Space == buffers[first].Space && buffers[i].Register < buffers[first].Register))
					first = (s32)i;
			}
			return setBuffer(first, values, (size_t)count * 16, stage, startRegister * 16);
		}

		//! The values of a buffer of the layout, SShaderConstantBuffer::Size bytes
		const u8* getData(const SShaderConstantBuffer& buffer) const { return Values + buffer.Start; }

		//! Changes whenever one of the values does that share this memory, see SShaderConstantLayout::getMemorySize(). Never 0.
		u64 getVersion(u32 memory) const { return Data[memory]; }

		//! Takes over the values of one with the same layout
		void copyValues(const SMaterialConstantBlock& other)
		{
			for (u32 i = 0; Layout && i < Layout->getMemoryCount(); ++i)
			{
				const u32 start = Layout->getMemoryStart(i), bytes = Layout->getMemorySize(i);
				if (!memcmp(Values + start, other.Values + start, bytes))
					continue;
				memcpy(Values + start, other.Values + start, bytes);
				Data[i] = ++Version;
			}
		}

		bool hasSameValues(const SMaterialConstantBlock& other) const
		{
			return Layout == other.Layout && (!Layout || !memcmp(Values, other.Values, Layout->getSize()));
		}

		//! For the drivers: starts to note what is set from here on, see settle()
		/** \param touched One bit for every 4 bytes of the values, all 0 */
		void note(u64* touched) { Touched = touched; }

		//! For the drivers: takes over from `kept` what was not set since note(), and gives it the rest.
		void settle(SMaterialConstantBlock& kept)
		{
			const u64* const touched = Touched;
			Touched = 0;
			for (u32 at = 0, size = Layout->getSize(); at < size; at += 256)
			{
				const u32 bytes = size - at < 256 ? size - at : 256;
				const u64 all = bytes == 256 ? ~(u64)0 : ((u64)1 << (bytes / 4)) - 1, set = touched[at / 256] & all;
				if (set == all)
				{
					memcpy(kept.Values + at, Values + at, bytes);
					continue;
				}
				if (!set && !memcmp(Values + at, kept.Values + at, bytes))
					continue;
				for (u32 i = 0; i < bytes; i += 4)
				{
					if (set >> (i / 4) & 1)
						memcpy(kept.Values + at + i, Values + at + i, 4);
					else if (memcmp(Values + at + i, kept.Values + at + i, 4))
					{
						memcpy(Values + at + i, kept.Values + at + i, 4);
						change(at + i);
					}
				}
			}
		}

		//! For the drivers: as if all the values had changed
		void changeAll()
		{
			for (u32 i = 0; Layout && i < Layout->getMemoryCount(); ++i)
				Data[i] = ++Version;
		}

		//! One draw at a time. The thread that has it may take it again, as a callback that copies the material does.
		bool tryLock() const
		{
			const std::thread::id self = std::this_thread::get_id();
			std::thread::id nobody;
			if (Owner.load(std::memory_order_relaxed) != self &&
				!Owner.compare_exchange_strong(nobody, self, std::memory_order_acquire, std::memory_order_relaxed))
				return false;
			++Depth;
			return true;
		}
		void lock() const
		{
			while (!tryLock())
				std::this_thread::yield();
		}
		void unlock() const
		{
			if (!--Depth)
				Owner.store(std::thread::id(), std::memory_order_release);
		}
		//! How often the thread that has the lock took it
		u32 getDepth() const { return Depth; }

		//! Not a material's that an application gave constants to, but one that got them from a draw
		/** Each draw then starts from what the last one of the type had, as without constants per material, for the
		callbacks that only set what changes. */
		bool Automatic = false;

		//! How often a buffer was written to the device
		u32 Uploads = 0;

		//! Whether there was a draw with it. Those that are drawn again get buffers.
		bool Drawn = false;

		//! For the drivers, one per context that drew this. Only under the lock.
		std::unique_ptr<IMaterialConstantBuffers> Buffers;

	private:
		struct CLock
		{
			explicit CLock(const SMaterialConstantBlock& block) : Block(block) { Block.lock(); }
			~CLock() { Block.unlock(); }
			const SMaterialConstantBlock& Block;
		};

		std::shared_ptr<const SShaderConstantLayout> Layout;
		std::unique_ptr<u64[]> Data;	//!< a version for each memory, and the values behind them
		u8* Values = 0;
		u64 Version = 0;
		u64* Touched = 0;
		mutable std::atomic<u32> References{ 1 };
		mutable std::atomic<std::thread::id> Owner{ std::thread::id() };
		mutable u32 Depth = 0;

		~SMaterialConstantBlock() {}

		const SShaderConstant* getConstant(s32 id, E_SHADER_TYPE stage) const
		{
			return Layout && id >= 0 && (size_t)id < Layout->getConstants(stage).size() ? &Layout->getConstants(stage)[id] : 0;
		}

		bool write(const SShaderConstant& constant, E_SHADER_TYPE stage, u32 offset, const void* data, size_t bytes)
		{
			const SShaderConstantBuffer& buffer = Layout->getBuffers(stage)[constant.Buffer];
			offset += constant.Offset;
			if (offset >= buffer.Size)
				return false;
			return write(buffer, offset, data, bytes < buffer.Size - offset ? bytes : buffer.Size - offset);
		}

		bool write(const SShaderConstantBuffer& buffer, u32 offset, const void* data, size_t bytes)
		{
			const u32 start = buffer.Start + offset;
			if (!bytes)
				return true;
			if (Touched)
				for (size_t i = start / 4; i <= (start + bytes - 1) / 4; ++i)
					Touched[i / 64] |= (u64)1 << (i % 64);
			// Most of what a callback sets is what is there already, and then the buffer on the device is right as well.
			if (memcmp(Values + start, data, bytes))
			{
				memcpy(Values + start, data, bytes);
				Data[buffer.Memory] = ++Version;
			}
			return true;
		}

		void change(u32 at)
		{
			for (u32 i = 0; i < Layout->getMemoryCount(); ++i)
				if (at >= Layout->getMemoryStart(i) && at - Layout->getMemoryStart(i) < Layout->getMemorySize(i))
					Data[i] = ++Version;
		}
	};

	//! The shader constants of a material, see SMaterial::Constants
	/** They come with constant buffers that hold on the device what stays the same: a draw writes the values that have
	changed since the last one and binds the other buffers as they are. A copy has values and buffers of its own. */
	class SMaterialConstants
	{
	public:
		SMaterialConstants() : Block(0) {}

		//! Room for the constants of a material type, all 0
		explicit SMaterialConstants(const std::shared_ptr<const SShaderConstantLayout>& layout)
			: Block(layout ? new SMaterialConstantBlock(layout) : 0) {}

		SMaterialConstants(const SMaterialConstants& other) : Block(0) { *this = other; }
		~SMaterialConstants() { setBlock(0); }

		SMaterialConstants& operator=(const SMaterialConstants& other)
		{
			SMaterialConstantBlock* const from = other.getBlock();
			SMaterialConstantBlock* const to = getBlock();
			if (from == to)
				return *this;
			if (Refers)
			{
				if (from)
					from->grab();
				setBlock(from);
			}
			else if (!from || !from->getLayout())
				setBlock(0);
			else if (to && to->getLayout() == from->getLayout())
			{
				// The buffers stay, and need no upload where the values are the same.
				from->lock();
				to->copyValues(*from);
				to->Automatic = from->Automatic;
				from->unlock();
			}
			else
				setBlock(new SMaterialConstantBlock(*from));
			return *this;
		}

		//! Whether there are no values, as in a new material
		bool empty() const { return !getLayout(); }

		//! Back to no values
		void clear() { setBlock(0); }

		const std::shared_ptr<const SShaderConstantLayout>& getLayout() const
		{
			static const std::shared_ptr<const SShaderConstantLayout> none;
			return getBlock() ? getBlock()->getLayout() : none;
		}

		//! \return The id of a variable for set(), -1 if the shader has none of this name.
		/** The same for all materials of a type, so it can be kept. */
		s32 getID(const c8* name, E_SHADER_TYPE stage) const { return empty() ? -1 : getLayout()->getID(name, stage); }

		//! \return The id of a constant buffer for setBuffer(), -1 if the shader has none of this name.
		s32 getBufferID(const c8* name, E_SHADER_TYPE stage) const { return empty() ? -1 : getLayout()->getBufferID(name, stage); }

		//! Sets a variable
		/** More than fits in the buffer is left out. A matrix, or each one of an array, takes a whole core::matrix4: 16
		floats, also for a count of 12.
		\param id See getID()
		\param values What to set it to: f32, s32, u32, f64, s64 or u64
		\param count How many values, not bytes
		\param stage Which shader
		\return False if there is no such variable. */
		template <class T> bool set(s32 id, const T* values, int count, E_SHADER_TYPE stage)
		{
			SMaterialConstantBlock* const block = own();
			return block && block->set(id, values, count, stage);
		}

		//! The same by name
		template <class T> bool set(const c8* name, const T* values, int count, E_SHADER_TYPE stage)
		{
			return set(getID(name, stage), values, count, stage);
		}

		//! Sets a whole constant buffer, or a part of it, from a struct that is laid out as in the shader. No matrix is transposed.
		/** \param id See getBufferID()
		\param offset Where in the buffer to start, in bytes. What does not fit behind it is left out.
		\return False if there is no such buffer or it ends before the offset. */
		bool setBuffer(s32 id, const void* data, size_t bytes, E_SHADER_TYPE stage, u32 offset = 0)
		{
			SMaterialConstantBlock* const block = own();
			return block && block->setBuffer(id, data, bytes, stage, offset);
		}

		//! Sets constants by register, as in Direct3D 9: 4 floats each, and no matrix is transposed.
		/** The registers are those of the variables outside of any buffer, or else of the buffer at the first register. For
		a shader whose layout does not change.
		\return False if the stage has no such register. */
		bool setRegisters(const f32* values, u32 startRegister, u32 count, E_SHADER_TYPE stage)
		{
			SMaterialConstantBlock* const block = own();
			return block && block->setRegisters(values, startRegister, count, stage);
		}

		//! The values of a buffer of the layout, SShaderConstantBuffer::Size bytes. Not for one that is empty().
		const u8* getData(const SShaderConstantBuffer& buffer) const { return getBlock()->getData(buffer); }

		//! How often draws of this material have written the values of a constant buffer to the device, for profiling
		/** Does not grow while nothing changes, apart from the first draws. Drawing in a deferred context writes them once
		more for that context, on Direct3D 11 for each recording. */
		u32 getUploadCount() const { return getBlock() ? getBlock()->Uploads : 0; }

		//! Constants that a material got from being drawn count as none
		bool operator!=(const SMaterialConstants& other) const
		{
			const SMaterialConstantBlock* const mine = getCompared();
			const SMaterialConstantBlock* const others = other.getCompared();
			if (mine == others)
				return false;
			return !mine || !others || Refers || other.Refers || !mine->hasSameValues(*others);
		}
		bool operator==(const SMaterialConstants& other) const { return !(*this != other); }

		//! For the drivers: null for a material that has none and was never set
		SMaterialConstantBlock* getBlock() const { return Block.load(std::memory_order_acquire); }

		//! For the drivers: from now on this has the constants of what is assigned to it, not a copy of them.
		void setRefers() { Refers = true; }

		//! For the drivers: gives a material without constants something that they can go to when it is drawn.
		/** Several threads may set one material at once. */
		void prepare() const
		{
			if (getBlock())
				return;
			SMaterialConstantBlock* const block = new SMaterialConstantBlock();
			block->Automatic = true;
			SMaterialConstantBlock* none = 0;
			if (!Block.compare_exchange_strong(none, block, std::memory_order_acq_rel))
				block->drop();
		}

	private:
		mutable std::atomic<SMaterialConstantBlock*> Block;
		bool Refers = false;

		//! For a change by the application, whose values are then no longer replaced
		SMaterialConstantBlock* own()
		{
			SMaterialConstantBlock* const block = getBlock();
			if (block && block->getLayout())
				block->Automatic = false;
			return block;
		}

		const SMaterialConstantBlock* getCompared() const
		{
			const SMaterialConstantBlock* const block = getBlock();
			return block && !block->Automatic && block->getLayout() ? block : 0;
		}

		void setBlock(SMaterialConstantBlock* block)
		{
			if (SMaterialConstantBlock* const old = Block.exchange(block, std::memory_order_acq_rel))
				old->drop();
		}
	};

} // end namespace video
} // end namespace irr

#endif
